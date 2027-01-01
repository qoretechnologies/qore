/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJIT.cpp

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
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreIRAnalysis.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_program_private.h"

#include <algorithm>
#include <cmath>
#include <bit>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <unistd.h>
#include <array>
#include <memory>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/ExecutionEngine/Orc/Debugging/DebuggerSupport.h>
#include <llvm/ExecutionEngine/Orc/ObjectLinkingLayer.h>
#include <llvm/ExecutionEngine/Orc/TargetProcess/JITLoaderGDB.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Metadata.h>
#ifdef DEBUG
// qore_jit_dbg_pipeline_uninitialized_level()
#include <llvm/IR/IRBuilder.h>
#endif
#include <llvm/Target/TargetMachine.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>
#include <llvm/ExecutionEngine/Orc/CompileUtils.h>
#include <llvm/ExecutionEngine/Orc/IRCompileLayer.h>
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/MC/MCContext.h>
#include <llvm/Support/SmallVectorMemoryBuffer.h>
#include "qore/intern/QoreIRFrameCheck.h"
#include "qore/intern/QoreIRToLLVM.h"
#include "qore/intern/JITRuntime.h"

#include <cstring>

#include "qore/intern/QoreIR.h"
#include "qore/intern/Function.h"
#include "qore/intern/QoreIRInterpreter.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreDiagnosticOutput.h"

// Thread-local flag to detect when JIT cleared the stack location for exception safety
thread_local bool jit_cleared_stack_location = false;

void QoreOnceInit::ensureSlow() {
    std::unique_lock<std::mutex> lock(m, std::try_to_lock);
    if (!lock.owns_lock()) {
#ifdef DEBUG
        if (void (*hook)(QoreOnceInit&) = contended_hook.load()) {
            hook(*this);
        }
#endif
        lock.lock();
    }
    if (done.load(std::memory_order_relaxed)) {
        // another caller completed it while this one waited
        return;
    }
    // if it throws, nothing is recorded and the lock is released
    init();
    assert(!run_count.load(std::memory_order_relaxed));
    run_count.fetch_add(1, std::memory_order_release);
    done.store(true, std::memory_order_release);
}

namespace {
//! registers every LLVM target; see qore_llvm_initialize_targets()
void qore_llvm_register_all_targets() {
    // InitializeAllTargets() registers the target infos too; the native target is one of the targets
    llvm::InitializeAllTargets();
    llvm::InitializeAllTargetMCs();
    llvm::InitializeAllAsmPrinters();
    llvm::InitializeAllAsmParsers();
}

static QoreNeverDestroyed<QoreOnceInit> qore_llvm_targets_storage(qore_llvm_register_all_targets);
QoreOnceInit& qore_llvm_targets = qore_llvm_targets_storage.value;
//! fork() waits for a thread registering the targets, so that the registry is consistent in the child
QoreNeverDestroyed<QoreForkStdMutex> qore_llvm_targets_fork_handler(qore_llvm_targets.getMutex(),
    QFLR_LLVM_TARGET_INIT, "llvm_target_init");
}

void qore_llvm_initialize_targets() {
    qore_llvm_targets.ensure();
}

QoreOnceInit& qore_llvm_target_init() {
    return qore_llvm_targets;
}

DLLLOCAL void set_jit_cleared_stack_flag(bool cleared) {
    jit_cleared_stack_location = cleared;
}

DLLLOCAL bool is_jit_cleared_stack() {
    return jit_cleared_stack_location;
}

static void qore_ir_add_successor(std::vector<const QoreIRBasicBlock*>& successors,
        const QoreIRBasicBlock* target) {
    if (target) {
        successors.push_back(target);
    }
}

static std::vector<const QoreIRBasicBlock*> qore_ir_get_normal_successors(
        const QoreIRFunction& ir_func, size_t block_index, bool* cancelled = nullptr) {
    std::vector<const QoreIRBasicBlock*> successors;
    const QoreIRBasicBlock* block = ir_func.blocks[block_index].get();
    const QoreIRBasicBlock* next_block = block_index + 1 < ir_func.blocks.size()
        ? ir_func.blocks[block_index + 1].get() : nullptr;
    if (!block || block->instructions.empty()) {
        qore_ir_add_successor(successors, next_block);
        return successors;
    }

    const QoreIRInstruction* inst = block->instructions.back().get();
    switch (inst->opcode) {
        case QoreIROpcode::Br: {
            const auto* br = static_cast<const QoreIRBranchInstruction*>(inst);
            qore_ir_add_successor(successors, br->target);
            break;
        }
        case QoreIROpcode::BrIf: {
            const auto* br = static_cast<const QoreIRBranchIfInstruction*>(inst);
            qore_ir_add_successor(successors, br->true_target);
            qore_ir_add_successor(successors, br->false_target);
            break;
        }
        case QoreIROpcode::Invoke: {
            const auto* invoke = static_cast<const QoreIRInvokeInstruction*>(inst);
            qore_ir_add_successor(successors, invoke->normal_target);
            break;
        }
        case QoreIROpcode::InvokeMethodDirect: {
            const auto* invoke = static_cast<const QoreIRInvokeMethodDirectInstruction*>(inst);
            qore_ir_add_successor(successors, invoke->normal_target);
            break;
        }
        case QoreIROpcode::InvokeDotEvalMethodDirect: {
            const auto* invoke = static_cast<const QoreIRInvokeDotEvalMethodDirectInstruction*>(inst);
            qore_ir_add_successor(successors, invoke->normal_target);
            break;
        }
        case QoreIROpcode::SwitchInt: {
            const auto* sw = static_cast<const QoreIRSwitchIntInstruction*>(inst);
            qore_ir_add_successor(successors, sw->default_target);
            size_t case_count = 0;
            for (const auto& c : sw->cases) {
                if (++case_count % 100 == 0
                        && qore_check_cancel(nullptr, "IR native local switch successor analysis")) {
                    if (cancelled) {
                        *cancelled = true;
                    }
                    return {};
                }
                qore_ir_add_successor(successors, c.target);
            }
            break;
        }
        case QoreIROpcode::SwitchString: {
            const auto* sw = static_cast<const QoreIRSwitchStringInstruction*>(inst);
            qore_ir_add_successor(successors, sw->default_target);
            size_t case_count = 0;
            for (const auto& c : sw->cases) {
                if (++case_count % 100 == 0
                        && qore_check_cancel(nullptr, "IR native local switch successor analysis")) {
                    if (cancelled) {
                        *cancelled = true;
                    }
                    return {};
                }
                qore_ir_add_successor(successors, c.target);
            }
            break;
        }
        case QoreIROpcode::IteratorNext:
        case QoreIROpcode::IteratorNextSelectors:
        case QoreIROpcode::TypedForeachNextInt:
        case QoreIROpcode::TypedForeachNextFloat:
        case QoreIROpcode::TypedForeachNextBool:
        case QoreIROpcode::TypedForeachNextString: {
            const auto* iter = static_cast<const QoreIRIteratorNextInstruction*>(inst);
            qore_ir_add_successor(successors, iter->continue_target);
            qore_ir_add_successor(successors, iter->done_target);
            break;
        }
        case QoreIROpcode::BranchIfLtLocalInt: {
            const auto* br = static_cast<const QoreIRBranchIfLtLocalIntInstruction*>(inst);
            qore_ir_add_successor(successors, br->true_target);
            qore_ir_add_successor(successors, br->false_target);
            break;
        }
        case QoreIROpcode::Return:
        case QoreIROpcode::ReturnNothing:
        case QoreIROpcode::Throw:
        case QoreIROpcode::Rethrow:
            break;
        default:
            qore_ir_add_successor(successors, next_block);
            break;
    }
    return successors;
}

static bool qore_ir_opcode_uses_expr_lvalue_mutation(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::PopAny:
        case QoreIROpcode::PushAny:
        case QoreIROpcode::ExtractAny:
        case QoreIROpcode::ExtractList:
        case QoreIROpcode::ExtractString:
        case QoreIROpcode::ExtractBinary:
        case QoreIROpcode::RemoveAny:
        case QoreIROpcode::RemoveList:
        case QoreIROpcode::RemoveHash:
        case QoreIROpcode::RemoveObject:
        case QoreIROpcode::RemoveString:
        case QoreIROpcode::RemoveBinary:
        case QoreIROpcode::RegexSubstAny:
        case QoreIROpcode::RegexSubstString:
        case QoreIROpcode::TrimAny:
        case QoreIROpcode::TrimString:
        case QoreIROpcode::ChompAny:
        case QoreIROpcode::ChompString:
        case QoreIROpcode::TransliterateAny:
        case QoreIROpcode::TransliterateString:
        case QoreIROpcode::ListAssignAny:
            return true;
        default:
            return false;
    }
}

static void qore_ir_insert_local_key(std::unordered_set<const void*>& keys, const LocalVar* local) {
    if (local) {
        keys.insert(reinterpret_cast<const void*>(local));
    }
}

static const void* qore_ir_get_lvalue_path_root_key(const QoreIRLValuePathInstruction& inst,
        const std::unordered_map<uint32_t, const void*>& slot_to_key) {
    if (inst.path.empty()) {
        return nullptr;
    }
    const LVPathStep& root = inst.path.front();
    if (root.kind != LVPathStepKind::LocalVar) {
        return nullptr;
    }
    if (root.ref_ptr) {
        return root.ref_ptr;
    }
    auto it = slot_to_key.find(root.slot_id);
    return it == slot_to_key.end() ? nullptr : it->second;
}

static const void* qore_ir_get_lvalue_instruction_key(const QoreIRLValueInstruction& inst,
        const std::unordered_map<uint32_t, const void*>& slot_to_key) {
    if (!inst.hasLocalTarget()) {
        return nullptr;
    }
    auto it = slot_to_key.find(inst.lvalue_slot_id);
    return it == slot_to_key.end() ? nullptr : it->second;
}

static const void* qore_ir_get_local_instruction_key(const QoreIRLocalInstruction& inst,
        const std::unordered_map<uint32_t, const void*>& slot_to_key) {
    if (inst.local) {
        return reinterpret_cast<const void*>(inst.local);
    }
    auto it = slot_to_key.find(inst.slot_id);
    return it == slot_to_key.end() ? nullptr : it->second;
}

//! Returns every local of the function
/** The set is always complete: a local that it does not hold counts as one that is always assigned
    (qore_ir_analyze_local_assignment()).  The time is proportional to the size of the function (qore#9787).
*/
static std::unordered_set<const void*> qore_ir_collect_local_keys(const QoreIRFunction& ir_func) {
    std::unordered_set<const void*> keys;
    for (const auto& entry : ir_func.param_local_vars) {
        qore_ir_insert_local_key(keys, entry.second);
    }

    std::unordered_map<uint32_t, const void*> slot_to_key;
    for (const auto& entry : ir_func.local_var_slots) {
        const void* key = reinterpret_cast<const void*>(entry.first);
        slot_to_key.emplace(entry.second, key);
        keys.insert(key);
    }

    for (const auto& block : ir_func.blocks) {
        for (const auto& inst_ptr : block->instructions) {
            const QoreIRInstruction* inst = inst_ptr.get();
            if (!inst) {
                continue;
            }
            if (inst->opcode == QoreIROpcode::LoadLocal
                    || inst->opcode == QoreIROpcode::StoreLocal
                    || inst->opcode == QoreIROpcode::UninstantiateLocal
                    || inst->opcode == QoreIROpcode::InstantiateLocal) {
                const auto* linst = static_cast<const QoreIRLocalInstruction*>(inst);
                if (const void* key = qore_ir_get_local_instruction_key(*linst, slot_to_key)) {
                    keys.insert(key);
                }
            } else if (inst->opcode == QoreIROpcode::AddAssignLocalInt) {
                const auto* fused = static_cast<const QoreIRAddAssignLocalIntInstruction*>(inst);
                qore_ir_insert_local_key(keys, fused->target);
                qore_ir_insert_local_key(keys, fused->source);
            } else if (inst->opcode == QoreIROpcode::IncrementLocalInt) {
                const auto* fused = static_cast<const QoreIRIncrementLocalIntInstruction*>(inst);
                qore_ir_insert_local_key(keys, fused->local);
            } else if (inst->opcode == QoreIROpcode::BranchIfLtLocalInt) {
                const auto* fused = static_cast<const QoreIRBranchIfLtLocalIntInstruction*>(inst);
                qore_ir_insert_local_key(keys, fused->lhs);
                qore_ir_insert_local_key(keys, fused->rhs);
            } else if (inst->opcode == QoreIROpcode::LValuePathAssign
                    || inst->opcode == QoreIROpcode::LValuePathCompound
                    || inst->opcode == QoreIROpcode::LValuePathUnary
                    || inst->opcode == QoreIROpcode::LValuePathBinaryMut
                    || inst->opcode == QoreIROpcode::LValuePathTernary) {
                const auto* lvalue = static_cast<const QoreIRLValuePathInstruction*>(inst);
                if (const void* key = qore_ir_get_lvalue_path_root_key(*lvalue, slot_to_key)) {
                    keys.insert(key);
                }
            } else if (inst->opcode == QoreIROpcode::StoreLValue
                    || inst->opcode == QoreIROpcode::PreIncLValue
                    || inst->opcode == QoreIROpcode::PreDecLValue
                    || inst->opcode == QoreIROpcode::PostIncLValue
                    || inst->opcode == QoreIROpcode::PostDecLValue
                    || inst->opcode == QoreIROpcode::AddAssignLValue
                    || inst->opcode == QoreIROpcode::SubAssignLValue
                    || inst->opcode == QoreIROpcode::MulAssignLValue
                    || inst->opcode == QoreIROpcode::DivAssignLValue
                    || inst->opcode == QoreIROpcode::ModAssignLValue
                    || inst->opcode == QoreIROpcode::AndAssignLValue
                    || inst->opcode == QoreIROpcode::OrAssignLValue
                    || inst->opcode == QoreIROpcode::XorAssignLValue
                    || inst->opcode == QoreIROpcode::ShlAssignLValue
                    || inst->opcode == QoreIROpcode::ShrAssignLValue
                    || inst->opcode == QoreIROpcode::ShiftLValue
                    || inst->opcode == QoreIROpcode::UnshiftLValue
                    || inst->opcode == QoreIROpcode::SpliceLValue) {
                const auto* lvalue = static_cast<const QoreIRLValueInstruction*>(inst);
                if (const void* key = qore_ir_get_lvalue_instruction_key(*lvalue, slot_to_key)) {
                    keys.insert(key);
                }
            }
        }
    }
    return keys;
}

namespace {
//! a word of a set of locals: one bit per local, by the local's number in the analysis
using QoreIRLocalWord = uint64_t;
constexpr size_t qore_ir_local_word_bits = 64;

//! The sets of locals that qore_ir_analyze_local_assignment() keeps for its blocks, one per row
/** A row is a bitset (one bit per local of the function) or the sorted numbers of the locals in it (32 bits per local
    in the set), whichever takes less memory for the set stored in it: a row of a set with fewer locals than twice its
    number of words is a list.  The memory of a row is so at most that of a bitset, and at most what the locals in
    its largest set take as a list; the rows of a function whose sets hold few of its locals take memory for those
    locals, not for every local of the function in every block (qore#8329).  The storage can be forced to bitsets or
    lists for tests.  The operations give a row to a working set, which is always a bitset, and return their work
    units: the words of the working set, and the locals of a list.
*/
class QoreIRLocalSetRows {
public:
    QoreIRLocalSetRows(size_t rows, size_t words, QoreIRLocalSetStorage storage)
            : rows(rows), words(words), storage(storage) {
    }

    //! stores \a set in \a row
    size_t store(size_t row, const QoreIRLocalWord* set) {
        Row& r = rows[row];
        size_t count = 0;
        if (storage == QoreIRLocalSetStorage::Auto) {
            for (size_t w = 0; w < words; ++w) {
                count += std::popcount(set[w]);
            }
        }
        size_t before = r.bytes();
        bool list = storage == QoreIRLocalSetStorage::Sparse
            || (storage == QoreIRLocalSetStorage::Auto && count < 2 * words);
        size_t work = words;
        if (list) {
            if (!r.list_row) {
                std::vector<QoreIRLocalWord>().swap(r.bits);
                r.list_row = true;
            }
            r.list.clear();
            if (storage == QoreIRLocalSetStorage::Auto) {
                // the list takes the memory of its largest set, which is less than that of a bitset
                r.list.reserve(count);
            }
            for (size_t w = 0; w < words; ++w) {
                for (QoreIRLocalWord b = set[w]; b; b &= b - 1) {
                    r.list.push_back(static_cast<uint32_t>(w * qore_ir_local_word_bits + std::countr_zero(b)));
                }
            }
            work += r.list.size();
            ++list_stores;
        } else {
            if (r.list_row) {
                std::vector<uint32_t>().swap(r.list);
                r.list_row = false;
            }
            r.bits.assign(set, set + words);
        }
        bytes = bytes - before + r.bytes();
        if (bytes > peak_bytes) {
            peak_bytes = bytes;
        }
        return work;
    }

    //! sets \a set to \a row
    size_t load(size_t row, QoreIRLocalWord* set) const {
        const Row& r = rows[row];
        if (!r.list_row) {
            assert(r.bits.size() == words);
            std::copy(r.bits.begin(), r.bits.end(), set);
            return words;
        }
        std::fill(set, set + words, QoreIRLocalWord(0));
        for (uint32_t bit : r.list) {
            set[bit / qore_ir_local_word_bits] |= QoreIRLocalWord(1) << (bit % qore_ir_local_word_bits);
        }
        return words + r.list.size();
    }

    //! removes the locals that are not in \a row from \a set
    size_t intersect(size_t row, QoreIRLocalWord* set) const {
        const Row& r = rows[row];
        if (!r.list_row) {
            assert(r.bits.size() == words);
            for (size_t w = 0; w < words; ++w) {
                set[w] &= r.bits[w];
            }
            return words;
        }
        size_t k = 0;
        for (size_t w = 0; w < words; ++w) {
            set[w] &= wordOf(r.list, k, w);
        }
        return words + r.list.size();
    }

    //! returns true if \a set is \a row
    bool equals(size_t row, const QoreIRLocalWord* set, size_t& work) const {
        const Row& r = rows[row];
        if (!r.list_row) {
            assert(r.bits.size() == words);
            work += words;
            return std::equal(r.bits.begin(), r.bits.end(), set);
        }
        work += words + r.list.size();
        size_t k = 0;
        for (size_t w = 0; w < words; ++w) {
            if (set[w] != wordOf(r.list, k, w)) {
                return false;
            }
        }
        return true;
    }

    //! the most memory that the sets of the rows took (the capacity of their storage)
    size_t peakBytes() const {
        return peak_bytes;
    }

    //! the number of sets stored as lists
    size_t listStores() const {
        return list_stores;
    }

private:
    struct Row {
        std::vector<QoreIRLocalWord> bits;
        std::vector<uint32_t> list;
        // a row that was never stored is an empty list
        bool list_row = true;

        size_t bytes() const {
            return bits.capacity() * sizeof(QoreIRLocalWord) + list.capacity() * sizeof(uint32_t);
        }
    };

    //! the bits of word \a w of a list, whose numbers before \a k are in the words before \a w
    static QoreIRLocalWord wordOf(const std::vector<uint32_t>& list, size_t& k, size_t w) {
        QoreIRLocalWord rv = 0;
        while (k < list.size() && list[k] / qore_ir_local_word_bits == w) {
            rv |= QoreIRLocalWord(1) << (list[k] % qore_ir_local_word_bits);
            ++k;
        }
        return rv;
    }

    std::vector<Row> rows;
    size_t words;
    QoreIRLocalSetStorage storage;
    size_t bytes = 0;
    size_t peak_bytes = 0;
    size_t list_stores = 0;
};
}

std::unordered_set<const void*> qore_ir_get_native_unsafe_locals(
        const QoreIRFunction& ir_func, const std::unordered_set<const void*>& initially_assigned) {
    return qore_ir_analyze_local_assignment(ir_func, initially_assigned).unsafe_locals;
}

QoreIRLocalAssignment qore_ir_analyze_local_assignment(const QoreIRFunction& ir_func,
        const std::unordered_set<const void*>& initially_assigned, QoreIRLocalSetStorage storage) {
    QoreIRLocalAssignment rv;
    std::unordered_set<const void*> all_keys = qore_ir_collect_local_keys(ir_func);
    // the result of a cancelled analysis: every local is unsafe
    auto incomplete = [&]() -> QoreIRLocalAssignment {
        rv.unsafe_locals = all_keys;
        rv.unassigned_loads.clear();
        rv.complete = false;
        return std::move(rv);
    };
    if (ir_func.blocks.empty()) {
        return incomplete();
    }

    const size_t block_count = ir_func.blocks.size();
    std::unordered_map<const QoreIRBasicBlock*, size_t> block_index;
    for (size_t i = 0; i < block_count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "IR native local block index setup")) {
            return incomplete();
        }
        block_index.emplace(ir_func.blocks[i].get(), i);
    }

    std::vector<std::vector<size_t>> preds(block_count);
    std::vector<std::vector<size_t>> succs(block_count);
    // the block of the step event of each block that a debugger's flow request enters
    std::unordered_map<size_t, size_t> flow_source;
    for (size_t i = 0; i < block_count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "IR native local successor analysis")) {
            return incomplete();
        }
        bool successor_cancelled = false;
        for (const QoreIRBasicBlock* succ : qore_ir_get_normal_successors(
                    ir_func, i, &successor_cancelled)) {
            auto it = block_index.find(succ);
            if (it != block_index.end()) {
                preds[it->second].push_back(i);
                succs[i].push_back(it->second);
            }
        }
        if (successor_cancelled) {
            return incomplete();
        }
        // the paths of the debugger's flow requests at the block's step events, which leave it at their events
        // (#6201): the block of a path has the block as its only predecessor, and the assigned set at the event
        qore_ir_visit_debug_flow_targets(*ir_func.blocks[i], [&](size_t, QoreIRBasicBlock* target) {
            auto it = block_index.find(target);
            if (it != block_index.end()) {
                preds[it->second].push_back(i);
                succs[i].push_back(it->second);
                flow_source.emplace(it->second, i);
            }
        });
    }

    std::unordered_map<uint32_t, const void*> slot_to_key;
    size_t slot_count = 0;
    for (const auto& entry : ir_func.local_var_slots) {
        if (++slot_count % 100 == 0
                && qore_check_cancel(nullptr, "IR native local transfer slot setup")) {
            return incomplete();
        }
        slot_to_key.emplace(entry.second, reinterpret_cast<const void*>(entry.first));
    }

    // The sets of locals are over a dense numbering of every local that a set can hold: the locals of the
    // function's instructions (all_keys), the locals assigned on entry and the shared locals that outlined helpers
    // write.  The working sets are bitsets, and the stored sets of the blocks are bitsets or sorted lists
    // (QoreIRLocalSetRows); a hash set of the same locals cost an allocation per element (qore#8329).
    std::unordered_map<const void*, size_t> key_index;
    std::vector<const void*> index_key;
    key_index.reserve(all_keys.size() + initially_assigned.size());
    index_key.reserve(all_keys.size() + initially_assigned.size());
    auto add_key = [&](const void* key) {
        if (key_index.emplace(key, index_key.size()).second) {
            index_key.push_back(key);
        }
    };
    for (const void* key : all_keys) {
        add_key(key);
    }
    for (const void* key : initially_assigned) {
        add_key(key);
    }
    {
        size_t inst_count = 0;
        for (const auto& block : ir_func.blocks) {
            for (const auto& inst_ptr : block->instructions) {
                if (++inst_count % 1000 == 0
                        && qore_check_cancel(nullptr, "IR native local numbering")) {
                    return incomplete();
                }
                const QoreIRInstruction* inst = inst_ptr.get();
                if (inst && inst->opcode == QoreIROpcode::CallAOTHelper) {
                    for (const LocalVar* lv : static_cast<const QoreIRCallAOTHelperInstruction*>(inst)
                            ->written_shared_locals) {
                        add_key(reinterpret_cast<const void*>(lv));
                    }
                }
            }
        }
    }

    // a list holds the numbers of its locals as 32-bit integers
    if (index_key.size() > UINT32_MAX) {
        storage = QoreIRLocalSetStorage::Dense;
    }
    using Word = QoreIRLocalWord;
    constexpr size_t word_bits = qore_ir_local_word_bits;
    // the number of words of a set
    const size_t words = (index_key.size() + word_bits - 1) / word_bits;
    auto set_bit = [](Word* set, size_t bit) {
        set[bit / word_bits] |= Word(1) << (bit % word_bits);
    };
    auto clear_bit = [](Word* set, size_t bit) {
        set[bit / word_bits] &= ~(Word(1) << (bit % word_bits));
    };
    auto test_bit = [](const Word* set, size_t bit) -> bool {
        return (set[bit / word_bits] >> (bit % word_bits)) & 1;
    };
    auto copy_set = [&](Word* dst, const Word* src) {
        std::copy(src, src + words, dst);
        rv.work_units += words;
    };
    // the number of a local that the analysis found: a key not numbered cannot occur, as the numbering covers each
    // key that an instruction gives; if one did, the analysis is incomplete
    auto find_bit = [&](const void* key, size_t& bit) -> bool {
        auto it = key_index.find(key);
        if (it == key_index.end()) {
            assert(false);
            return false;
        }
        bit = it->second;
        return true;
    };

    // the locals assigned on entry, every local of the function (the top element of the assigned sets) and the
    // locals of its instructions
    std::vector<Word> entry_set(words), universe_set(words), all_keys_set(words);
    for (const void* key : all_keys) {
        size_t bit = key_index[key];
        set_bit(universe_set.data(), bit);
        set_bit(all_keys_set.data(), bit);
    }
    for (const void* key : initially_assigned) {
        size_t bit = key_index[key];
        set_bit(universe_set.data(), bit);
        set_bit(entry_set.data(), bit);
    }

    // the row of the assigned set at the step event of the flow request that enters each block that one enters
    std::unordered_map<size_t, size_t> flow_row;
    for (const auto& entry : flow_source) {
        flow_row.emplace(entry.first, flow_row.size());
    }
    // the assigned sets at the starts and ends of the blocks; a block not visited yet has the top element (every
    // local assigned) as its end set, which is not stored
    QoreIRLocalSetRows in_sets(block_count, words, storage);
    QoreIRLocalSetRows out_sets(block_count, words, storage);
    QoreIRLocalSetRows flow_in(flow_row.size(), words, storage);
    // true for each row of flow_in that a flow request's step event stored
    std::vector<char> flow_in_set(flow_row.size(), 0);
    std::vector<char> visited(block_count, 0);

    // the blocks are visited in reverse postorder of the normal edges from the entry block, then from each block
    // that they do not reach (a landing pad, for example), so that a block comes after its predecessors except
    // across a loop's back edge; the result does not depend on the order, but the number of passes and of the
    // assigned sets computed from the top element of a predecessor not visited yet does
    std::vector<size_t> order;
    order.reserve(block_count);
    {
        std::vector<char> seen(block_count, 0);
        std::vector<std::pair<size_t, size_t>> stack;
        size_t steps = 0;
        for (size_t root = 0; root < block_count; ++root) {
            if (seen[root]) {
                continue;
            }
            // the blocks that this root reaches first, in reverse postorder
            size_t root_start = order.size();
            seen[root] = 1;
            stack.emplace_back(root, 0);
            while (!stack.empty()) {
                if (!(++steps % 1000) && qore_check_cancel(nullptr, "IR native local block order")) {
                    return incomplete();
                }
                auto& top = stack.back();
                if (top.second < succs[top.first].size()) {
                    size_t succ = succs[top.first][top.second++];
                    if (!seen[succ]) {
                        seen[succ] = 1;
                        stack.emplace_back(succ, 0);
                    }
                    continue;
                }
                order.push_back(top.first);
                stack.pop_back();
            }
            std::reverse(order.begin() + root_start, order.end());
        }
    }

    // sets \a assigned to the locals assigned on entry to a block: the intersection of the assigned sets of its
    // predecessors; a predecessor not visited yet has the top element (every local assigned), the identity of the
    // intersection, so it is left out; with no predecessor visited, the result is the top element.  A block without
    // predecessors has none.
    auto intersect_assigned = [&](Word* assigned, const std::vector<size_t>& block_preds) -> bool {
        size_t first = 0;
        while (first < block_preds.size() && !visited[block_preds[first]]) {
            ++first;
        }
        if (block_preds.empty()) {
            std::fill(assigned, assigned + words, Word(0));
            rv.work_units += words;
            return true;
        }
        if (first == block_preds.size()) {
            copy_set(assigned, universe_set.data());
            return true;
        }
        rv.work_units += out_sets.load(block_preds[first], assigned);
        for (size_t i = first + 1; i < block_preds.size(); ++i) {
            if (!(i % 100) && qore_check_cancel(nullptr, "IR native local predecessor intersection")) {
                return false;
            }
            if (!visited[block_preds[i]]) {
                continue;
            }
            rv.work_units += out_sets.intersect(block_preds[i], assigned);
        }
        return true;
    };

    // runs the instructions of a block on \a assigned; with \a classify, records the unassigned loads and adds the
    // unsafe locals to \a unsafe (which has no storage if the function has no locals)
    auto transfer_block = [&](size_t block_id, Word* assigned, bool classify, Word* unsafe) -> bool {
        size_t inst_count = 0;
        // the paths of the debugger's flow requests leave the block before an instruction
        QoreIRDebugFlowCursor flow_cursor;
        for (const auto& inst_ptr : ir_func.blocks[block_id]->instructions) {
            const QoreIRInstruction* inst = inst_ptr.get();
            if (!inst) {
                continue;
            }
            ++rv.work_units;
            if (++inst_count % 100 == 0
                    && qore_check_cancel(nullptr, "IR native local assigned-state transfer")) {
                return false;
            }
            if (!flow_source.empty()) {
                flow_cursor.visit(inst, [&](QoreIRBasicBlock* target) {
                        // only the assigned set at the step event of a block in flow_source is read
                        auto it = target ? block_index.find(target) : block_index.end();
                        auto row_it = it != block_index.end() ? flow_row.find(it->second) : flow_row.end();
                        if (row_it != flow_row.end()) {
                            rv.work_units += flow_in.store(row_it->second, assigned);
                            flow_in_set[row_it->second] = 1;
                        }
                    });
            }

            size_t bit = 0;
            if (inst->opcode == QoreIROpcode::LoadLocal) {
                if (classify) {
                    const auto* linst = static_cast<const QoreIRLocalInstruction*>(inst);
                    const void* key = qore_ir_get_local_instruction_key(*linst, slot_to_key);
                    if (key && !find_bit(key, bit)) {
                        return false;
                    }
                    // a load of a local that the analysis does not identify is not known to observe an assignment
                    if (!key || !test_bit(assigned, bit)) {
                        rv.unassigned_loads.insert(inst);
                        if (key) {
                            set_bit(unsafe, bit);
                        }
                    }
                }
            } else if (inst->opcode == QoreIROpcode::StoreLocal) {
                const auto* linst = static_cast<const QoreIRLocalInstruction*>(inst);
                if (const void* key = qore_ir_get_local_instruction_key(*linst, slot_to_key)) {
                    if (!find_bit(key, bit)) {
                        return false;
                    }
                    set_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::UninstantiateLocal) {
                const auto* linst = static_cast<const QoreIRLocalInstruction*>(inst);
                if (const void* key = qore_ir_get_local_instruction_key(*linst, slot_to_key)) {
                    if (!find_bit(key, bit)) {
                        return false;
                    }
                    clear_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::AddAssignLocalInt) {
                const auto* fused = static_cast<const QoreIRAddAssignLocalIntInstruction*>(inst);
                if (classify && fused->source) {
                    if (!find_bit(reinterpret_cast<const void*>(fused->source), bit)) {
                        return false;
                    }
                    if (!test_bit(assigned, bit)) {
                        set_bit(unsafe, bit);
                    }
                }
                if (fused->target) {
                    if (!find_bit(reinterpret_cast<const void*>(fused->target), bit)) {
                        return false;
                    }
                    set_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::IncrementLocalInt) {
                const auto* fused = static_cast<const QoreIRIncrementLocalIntInstruction*>(inst);
                if (fused->local) {
                    if (!find_bit(reinterpret_cast<const void*>(fused->local), bit)) {
                        return false;
                    }
                    set_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::BranchIfLtLocalInt) {
                if (classify) {
                    const auto* fused = static_cast<const QoreIRBranchIfLtLocalIntInstruction*>(inst);
                    for (const LocalVar* operand : {fused->lhs, fused->rhs}) {
                        if (!operand) {
                            continue;
                        }
                        if (!find_bit(reinterpret_cast<const void*>(operand), bit)) {
                            return false;
                        }
                        if (!test_bit(assigned, bit)) {
                            set_bit(unsafe, bit);
                        }
                    }
                }
            } else if (qore_ir_opcode_uses_expr_lvalue_mutation(inst->opcode)) {
                if (classify) {
                    for (size_t w = 0; w < words; ++w) {
                        unsafe[w] |= all_keys_set[w];
                    }
                    rv.work_units += words;
                }
                std::fill(assigned, assigned + words, Word(0));
                rv.work_units += words;
            } else if (inst->opcode == QoreIROpcode::CallAOTHelper) {
                // an outlined function-body helper can assign, remove or delete the locals that it shares with the
                // coordinator and can write: a value of the local's type is no longer known after the call, as the
                // function's own removal would show (qore#6653)
                const auto* cah = static_cast<const QoreIRCallAOTHelperInstruction*>(inst);
                for (const LocalVar* lv : cah->written_shared_locals) {
                    if (!find_bit(reinterpret_cast<const void*>(lv), bit)) {
                        return false;
                    }
                    if (classify) {
                        set_bit(unsafe, bit);
                    }
                    clear_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::LValuePathAssign
                    || inst->opcode == QoreIROpcode::LValuePathCompound
                    || inst->opcode == QoreIROpcode::LValuePathUnary
                    || inst->opcode == QoreIROpcode::LValuePathBinaryMut
                    || inst->opcode == QoreIROpcode::LValuePathTernary) {
                const auto* lvalue = static_cast<const QoreIRLValuePathInstruction*>(inst);
                if (const void* key = qore_ir_get_lvalue_path_root_key(*lvalue, slot_to_key)) {
                    if (!find_bit(key, bit)) {
                        return false;
                    }
                    if (classify) {
                        set_bit(unsafe, bit);
                    }
                    clear_bit(assigned, bit);
                }
            } else if (inst->opcode == QoreIROpcode::StoreLValue
                    || inst->opcode == QoreIROpcode::PreIncLValue
                    || inst->opcode == QoreIROpcode::PreDecLValue
                    || inst->opcode == QoreIROpcode::PostIncLValue
                    || inst->opcode == QoreIROpcode::PostDecLValue
                    || inst->opcode == QoreIROpcode::AddAssignLValue
                    || inst->opcode == QoreIROpcode::SubAssignLValue
                    || inst->opcode == QoreIROpcode::MulAssignLValue
                    || inst->opcode == QoreIROpcode::DivAssignLValue
                    || inst->opcode == QoreIROpcode::ModAssignLValue
                    || inst->opcode == QoreIROpcode::AndAssignLValue
                    || inst->opcode == QoreIROpcode::OrAssignLValue
                    || inst->opcode == QoreIROpcode::XorAssignLValue
                    || inst->opcode == QoreIROpcode::ShlAssignLValue
                    || inst->opcode == QoreIROpcode::ShrAssignLValue
                    || inst->opcode == QoreIROpcode::ShiftLValue
                    || inst->opcode == QoreIROpcode::UnshiftLValue
                    || inst->opcode == QoreIROpcode::SpliceLValue) {
                const auto* lvalue = static_cast<const QoreIRLValueInstruction*>(inst);
                if (const void* key = qore_ir_get_lvalue_instruction_key(*lvalue, slot_to_key)) {
                    if (!find_bit(key, bit)) {
                        return false;
                    }
                    if (classify) {
                        set_bit(unsafe, bit);
                    }
                    clear_bit(assigned, bit);
                }
            }
        }
        return true;
    };

    // Definite assignment is a forward must-analysis. Start non-entry blocks at
    // the top element and converge before inspecting reads; recording unsafe
    // reads during convergence would permanently reject locals on loop
    // backedges based on incomplete predecessor facts.
    std::vector<Word> assigned(words);
    bool changed = true;
    size_t iterations = 0;
    while (changed) {
        changed = false;
        if (++iterations % 10 == 0 && qore_check_cancel(nullptr, "IR native local assigned-state analysis")) {
            return incomplete();
        }
        for (size_t oi = 0; oi < order.size(); ++oi) {
            if (oi && !(oi % 100)
                    && qore_check_cancel(nullptr, "IR native local assigned-state block transfer")) {
                return incomplete();
            }
            size_t i = order[oi];
            if (!i) {
                copy_set(assigned.data(), entry_set.data());
            } else {
                auto flow_it = flow_source.find(i);
                if (flow_it != flow_source.end()) {
                    // the block that a debugger's flow request enters has the set at the request's step event
                    if (!visited[flow_it->second]) {
                        copy_set(assigned.data(), universe_set.data());
                    } else {
                        size_t row = flow_row.find(i)->second;
                        if (!flow_in_set[row]) {
                            std::fill(assigned.begin(), assigned.end(), Word(0));
                            rv.work_units += words;
                        } else {
                            rv.work_units += flow_in.load(row, assigned.data());
                        }
                    }
                } else if (!intersect_assigned(assigned.data(), preds[i])) {
                    return incomplete();
                }
            }
            rv.work_units += in_sets.store(i, assigned.data());
            if (!transfer_block(i, assigned.data(), false, nullptr)) {
                return incomplete();
            }

            if (!visited[i]) {
                // a successor visited before this block (across a back edge) took the top element for it
                visited[i] = 1;
                for (size_t succ : succs[i]) {
                    if (visited[succ]) {
                        changed = true;
                        break;
                    }
                }
                rv.work_units += out_sets.store(i, assigned.data());
            } else if (!out_sets.equals(i, assigned.data(), rv.work_units)) {
                rv.work_units += out_sets.store(i, assigned.data());
                changed = true;
            }
        }
    }

    std::vector<Word> unsafe(words);
    for (size_t i = 0; i < block_count; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr, "IR native local unsafe-use classification")) {
            return incomplete();
        }
        rv.work_units += in_sets.load(i, assigned.data());
        if (!transfer_block(i, assigned.data(), true, unsafe.data())) {
            return incomplete();
        }
    }
    for (size_t w = 0; w < words; ++w) {
        for (Word bits = unsafe[w]; bits; bits &= bits - 1) {
            rv.unsafe_locals.insert(index_key[w * word_bits + std::countr_zero(bits)]);
        }
    }
    rv.set_storage_bytes = in_sets.peakBytes() + out_sets.peakBytes() + flow_in.peakBytes();
    rv.list_set_stores = in_sets.listStores() + out_sets.listStores() + flow_in.listStores();
    rv.complete = true;
    return rv;
}

std::vector<BatchCalleeParamKind> qore_ir_get_fast_entry_param_kinds(
        const QoreIRFunction& ir_func, const UserSignature* sig) {
    unsigned num_params = sig ? sig->numParams() : 0;
    std::vector<BatchCalleeParamKind> kinds(num_params, BatchCalleeParamKind::Boxed);
    if (!sig || ir_func.ir_only_locals.empty()) {
        return kinds;
    }

    std::unordered_set<const void*> initially_assigned;
    for (unsigned i = 0; i < num_params; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr, "IR fast-entry parameter assigned-state setup")) {
            return kinds;
        }
        qore_ir_insert_local_key(initially_assigned, sig->lv[i]);
    }
    std::unordered_set<const void*> native_unsafe_locals
        = qore_ir_get_native_unsafe_locals(ir_func, initially_assigned);

    for (unsigned i = 0; i < num_params; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr, "IR fast-entry parameter kind analysis")) {
            return kinds;
        }
        const LocalVar* lv = sig->lv[i];
        if (!lv) {
            continue;
        }
        const void* key = reinterpret_cast<const void*>(lv);
        if (!qore_ir_fast_entry_param_is_private(ir_func, lv)
                || native_unsafe_locals.count(key)) {
            continue;
        }

        const QoreTypeInfo* ti = ir_func.specializeType(lv->getTypeInfo());
        if (QoreTypeInfo::isPlainType(ti, NT_INT)) {
            kinds[i] = BatchCalleeParamKind::NativeInt;
        } else if (QoreTypeInfo::isPlainType(ti, NT_FLOAT)) {
            kinds[i] = BatchCalleeParamKind::NativeFloat;
        } else if (QoreTypeInfo::isPlainType(ti, NT_BOOLEAN)) {
            kinds[i] = BatchCalleeParamKind::NativeBool;
        }
    }
    return kinds;
}

void qore_ir_clear_runtime_reference_param_nothing_checks(const AbstractQoreFunctionVariant* variant,
        BatchCalleeInfo& info) {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    if (!sig) {
        return;
    }
    for (unsigned i = 0; i < sig->numParams() && i < info.param_rejects_nothing.size(); ++i) {
        if (qore_ir_fast_entry_param_is_runtime_reference(sig->lv[i])) {
            info.param_rejects_nothing[i] = 0;
        }
    }
}

bool qore_ir_fast_entry_param_is_runtime_reference(const LocalVar* local) {
    // a closure-bound parameter lives on the closure variable stack, which the binding does not set up; nor does it
    // instantiate a top-level local
    return local && !local->closureUse() && !local->isTopLevel() && QoreTypeInfo::isReference(local->getTypeInfo());
}

bool qore_ir_fast_entry_param_is_private(
        const QoreIRFunction& ir_func, const LocalVar* local) {
    if (!local || local->closureUse()
            || QoreTypeInfo::isReference(local->getTypeInfo())) {
        return false;
    }
    // An untyped ("auto") parameter can hold a reference too — the caller decides what it
    // receives — and a fast entry keeps the value off the runtime local stack, so a write to
    // it would land on the private copy instead of the caller's variable.  Reads are safe
    // either way (the private slot holds the dereferenced value), so only a written one has
    // to give up its private slot.
    if (qore_ir_local_may_hold_reference(local) && qore_ir_local_is_written(ir_func, local)) {
        return false;
    }
    const void* key = reinterpret_cast<const void*>(local);
    if (ir_func.ir_only_locals.count(key)) {
        return true;
    }
    if (QORE_ENV_IS_SET("QORE_DISABLE_UNUSED_FAST_ENTRY_PARAMS")) {
        return false;
    }

    // A safe local referenced by lowered IR would be in ir_only_locals.
    // Therefore absence from both local inventories proves that the parameter
    // is unused. Object locals are excluded because their lifetime still
    // requires the runtime stack even when their value is not loaded.  A written
    // parameter is not unused, whatever kept it off the IR-only path: its store
    // goes to the runtime stack, where the fast entry would not have instantiated
    // it (an optional object, *T, which has no unique class; issue #6148)
    return !ir_func.has_opaque_ast_local_access
        && !qore_ir_local_is_written(ir_func, local)
        && !ir_func.isAstVisibleLocal(key)
        && !local->isTopLevel()
        && !QoreTypeInfo::getUniqueReturnClass(local->getTypeInfo());
}

std::vector<BatchCalleeParamKind> qore_ir_get_signature_param_kinds(
        const UserSignature* sig) {
    unsigned num_params = sig ? sig->numParams() : 0;
    std::vector<BatchCalleeParamKind> kinds(num_params, BatchCalleeParamKind::Boxed);
    for (unsigned i = 0; i < num_params; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr,
                    "IR typed signature parameter ABI analysis")) {
            return std::vector<BatchCalleeParamKind>(
                num_params, BatchCalleeParamKind::Boxed);
        }
        const LocalVar* lv = sig->lv[i];
        const QoreTypeInfo* ti = lv ? lv->getTypeInfo() : nullptr;
        if (QoreTypeInfo::isPlainType(ti, NT_INT)) {
            kinds[i] = BatchCalleeParamKind::NativeInt;
        } else if (QoreTypeInfo::isPlainType(ti, NT_FLOAT)) {
            kinds[i] = BatchCalleeParamKind::NativeFloat;
        } else if (QoreTypeInfo::isPlainType(ti, NT_BOOLEAN)) {
            kinds[i] = BatchCalleeParamKind::NativeBool;
        }
    }
    return kinds;
}

BatchCalleeParamKind qore_ir_get_scalar_local_kind(const LocalVar* local) {
    const QoreTypeInfo* type = local ? local->getTypeInfo() : nullptr;
    if (!type || QoreTypeInfo::isReference(type)
            || QoreTypeInfo::parseAcceptsReturns(type, NT_NOTHING)) {
        return BatchCalleeParamKind::Boxed;
    }
    if (QoreTypeInfo::isPlainType(type, NT_INT)) {
        return BatchCalleeParamKind::NativeInt;
    }
    if (QoreTypeInfo::isPlainType(type, NT_FLOAT)) {
        return BatchCalleeParamKind::NativeFloat;
    }
    if (QoreTypeInfo::isPlainType(type, NT_BOOLEAN)) {
        return BatchCalleeParamKind::NativeBool;
    }
    return BatchCalleeParamKind::Boxed;
}

std::vector<uint8_t> qore_ir_get_fast_entry_param_rejects_nothing(
        const UserSignature* sig, const QoreIRFunction* ir_func) {
    unsigned num_params = sig ? sig->numParams() : 0;
    std::vector<uint8_t> rejects(num_params, 0);
    if (!sig) {
        return rejects;
    }

    // the result is always complete: a parameter whose element is 0 takes NOTHING, and its fast entry does not check
    // the argument; the time is proportional to the number of parameters (qore#9787)
    for (unsigned i = 0; i < num_params; ++i) {
        const LocalVar* lv = sig->lv[i];
        if (!lv) {
            continue;
        }
        const QoreTypeInfo* ti = ir_func
            ? ir_func->specializeType(lv->getTypeInfo()) : lv->getTypeInfo();
        rejects[i] = QoreTypeInfo::hasType(ti)
            && !QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING);
    }
    return rejects;
}

std::vector<uint8_t> qore_ir_get_fast_entry_param_dead_value_checks(
        const UserSignature* sig, const QoreIRFunction* ir_func) {
    unsigned num_params = sig ? sig->numParams() : 0;
    std::vector<uint8_t> checks(num_params, 0);
    for (unsigned i = 0; i < num_params; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr, "IR fast-entry parameter dead-value metadata analysis")) {
            // unknown: every argument that can be such a value is checked
            return {};
        }
        const LocalVar* lv = sig->lv[i];
        if (!lv) {
            continue;
        }
        const QoreTypeInfo* ti = ir_func
            ? ir_func->specializeType(lv->getTypeInfo()) : lv->getTypeInfo();
        if (!QoreTypeInfo::hasType(ti)) {
            // auto keeps the value
            continue;
        }
        // a type that can take an object, a class type too (qore#7779)
        if (QoreTypeInfo::parseReturns(ti, NT_OBJECT) != QTI_NOT_EQUAL) {
            checks[i] |= QFE_DEAD_OBJECT;
        }
        if (QoreTypeInfo::parseReturns(ti, NT_LIST) != QTI_NOT_EQUAL
                || QoreTypeInfo::parseReturns(ti, NT_HASH) != QTI_NOT_EQUAL) {
            checks[i] |= QFE_FREED_CONTAINER;
        }
    }
    return checks;
}

BatchCalleeReturnKind qore_ir_get_fast_entry_return_kind(
        const AbstractQoreFunctionVariant* variant, bool never_returns_nothing,
        const QoreIRFunction* ir_func) {
    if (!variant || !never_returns_nothing || QORE_ENV_IS_SET("QORE_DISABLE_NATIVE_FAST_RETURNS")) {
        return BatchCalleeReturnKind::Boxed;
    }
    const AbstractFunctionSignature* sig
        = const_cast<AbstractQoreFunctionVariant*>(variant)->getSignature();
    if (!sig) {
        return BatchCalleeReturnKind::Boxed;
    }
    const QoreTypeInfo* ti = ir_func
        ? ir_func->specializeType(sig->getReturnTypeInfo())
        : sig->getReturnTypeInfo();
    if (QoreTypeInfo::isPlainType(ti, NT_INT)) {
        return BatchCalleeReturnKind::NativeInt;
    }
    if (QoreTypeInfo::isPlainType(ti, NT_FLOAT)) {
        return BatchCalleeReturnKind::NativeFloat;
    }
    if (QoreTypeInfo::isPlainType(ti, NT_BOOLEAN)) {
        return BatchCalleeReturnKind::NativeBool;
    }
    return BatchCalleeReturnKind::Boxed;
}

static llvm::Type* qore_jit_fast_entry_param_type(BatchCalleeParamKind kind,
        llvm::Type* i64_ty, llvm::Type* double_ty) {
    if (kind == BatchCalleeParamKind::NativeFloat) {
        return double_ty;
    }
    if (kind == BatchCalleeParamKind::NativeBool) {
        return llvm::Type::getInt1Ty(i64_ty->getContext());
    }
    return i64_ty;
}

// Tiered compilation threshold defaults (overridable via QORE_IR_THRESHOLD / QORE_JIT_THRESHOLD env vars)
uint64_t QoreJIT::ir_threshold = []() -> uint64_t {
    QoreEnvironmentValue env_holder("QORE_IR_THRESHOLD");
    const char* env = env_holder.c_str();
    return env ? strtoull(env, nullptr, 10) : 100;
}();
uint64_t QoreJIT::jit_threshold = []() -> uint64_t {
    QoreEnvironmentValue env_holder("QORE_JIT_THRESHOLD");
    const char* env = env_holder.c_str();
    return env ? strtoull(env, nullptr, 10) : 1000;
}();

// Process-wide JIT optimization level: default O3, matching the qcc AOT compiler's own default,
// overridable with QORE_JIT_OPT_LEVEL or
// QoreJIT::setJITOptLevel(); a Program may override it with QoreProgram::setJitOptimizationLevel()
std::atomic<int> QoreJIT::jit_opt_level{-1};  // -1 = not yet initialized

int QoreJIT::getJITOptLevel() {
    int current = jit_opt_level.load(std::memory_order_acquire);
    if (current < 0) {
        constexpr int default_level = 3;
        QoreEnvironmentValue env_holder("QORE_JIT_OPT_LEVEL");
        const char* env = env_holder.c_str();
        // atoi() cannot tell "0" from an unparsable value, and 0 is in range, so a malformed or
        // empty value selected -O0 silently instead of falling back to the default
        int level = default_level;
        if (env && *env) {
            char* end = nullptr;
            long value = strtol(env, &end, 10);
            if (end && end != env && !*end && value >= 0 && value <= 3) {
                level = static_cast<int>(value);
            }
        }
        // two threads racing here compute the same value from the same environment
        jit_opt_level.store(level, std::memory_order_release);
        current = level;
    }
    return current;
}

int QoreJIT::setJITOptLevel(int level) {
    if (level < 0 || level > 3) {
        return -1;
    }
    jit_opt_level.store(level, std::memory_order_release);
    return 0;
}

int QoreJIT::getEffectiveJITOptLevel(const QoreProgram* pgm) {
    // QoreProgram::getJitOptimizationLevel() already resolves an unset Program override to the
    // process-wide default; a batch module uses the root function's Program, which owns the entry
    // point the module is compiled for
    return pgm ? pgm->getJitOptimizationLevel() : getJITOptLevel();
}

//! Returns true if the JIT emits debug information for debuggers (QORE_JIT_DEBUG_INFO, qore#8142)
/** Off by default: the DWARF of the code and its registration with the GDB JIT interface cost compile time
    (debug-value tracking in code generation) and memory, and only a debugger attached to the process uses them.
    Read once, when the JIT is initialized.
*/
static bool qore_jit_emit_debug_info() {
    static const bool emit = []() -> bool {
        QoreEnvironmentValue env_holder("QORE_JIT_DEBUG_INFO");
        const char* env = env_holder.c_str();
        return env && *env && strcmp(env, "0");
    }();
    return emit;
}

//! the name of the module flag that holds the JIT optimization level of a module (see QoreFrameCheckCompiler)
static constexpr const char* QORE_JIT_OPT_LEVEL_FLAG = "qore.jit.opt.level";

//! Records the JIT optimization level of a module for its code generation (see QoreFrameCheckCompiler)
static void qore_jit_set_module_opt_level(llvm::Module& module, int opt_level) {
    if (opt_level < 0) {
        opt_level = 0;
    } else if (opt_level > 3) {
        opt_level = 3;
    }
    module.setModuleFlag(llvm::Module::Warning, QORE_JIT_OPT_LEVEL_FLAG, static_cast<uint32_t>(opt_level));
}

//! Returns the JIT optimization level of a module, or 3 if it has none (see qore_jit_set_module_opt_level())
static int qore_jit_get_module_opt_level(const llvm::Module& module) {
    if (auto* level = llvm::mdconst::extract_or_null<llvm::ConstantInt>(
            module.getModuleFlag(QORE_JIT_OPT_LEVEL_FLAG))) {
        uint64_t v = level->getZExtValue();
        return v > 3 ? 3 : static_cast<int>(v);
    }
    return 3;
}

//! Run LLVM optimization passes on a module before JIT compilation
/** @param module the module to optimize
    @param opt_level the optimization level
    @param detached if not null, set when the compile is detached (see QoreJIT::waitForBgCompileQueue(QoreProgram*)):
    the optional passes that remain are skipped then, as the result is discarded.  A pass that is running is not
    interrupted.
*/
static void optimizeModule(llvm::Module& module, int opt_level, const std::atomic<bool>* detached) {
    // the code generation of the module follows its optimization level (see QoreFrameCheckCompiler), also at level 0,
    // where no IR pass runs (qore#8142)
    qore_jit_set_module_opt_level(module, opt_level);
    if (opt_level <= 0) {
        return;
    }

    llvm::OptimizationLevel llvm_opt;
    switch (opt_level) {
        case 1: llvm_opt = llvm::OptimizationLevel::O1; break;
        case 3: llvm_opt = llvm::OptimizationLevel::O3; break;
        default: llvm_opt = llvm::OptimizationLevel::O2; break;
    }

    // Create a target machine for the native target (needed by PassBuilder for target-specific opts)
    std::string triple_str = llvm::sys::getDefaultTargetTriple();
    llvm::Triple triple(triple_str);
    std::string target_error;
#if LLVM_VERSION_MAJOR >= 21
    auto* target = llvm::TargetRegistry::lookupTarget(triple, target_error);
#else
    auto* target = llvm::TargetRegistry::lookupTarget(triple_str, target_error);
#endif
    if (!target) {
        return;  // Fall back to unoptimized if target lookup fails
    }
#if LLVM_VERSION_MAJOR >= 21
    // LLVM 21+: createTargetMachine expects Triple object
    auto* tm = target->createTargetMachine(triple, "generic", "",
        llvm::TargetOptions{}, llvm::Reloc::PIC_);
#else
    // LLVM 18-20: createTargetMachine expects StringRef
    auto* tm = target->createTargetMachine(triple_str, "generic", "",
        llvm::TargetOptions{}, llvm::Reloc::PIC_);
#endif
    if (!tm) {
        return;
    }

    // the instrumentation only answers whether an optional pass runs, so the pipeline of a background compile is the
    // same as that of a synchronous compile until the compile is detached; the callback is only registered for a
    // background compile, which can be detached.  It is declared before the analysis managers, whose results refer
    // to it.
    llvm::PassInstrumentationCallbacks PIC;
    if (detached) {
        PIC.registerShouldRunOptionalPassCallback([detached](llvm::StringRef, llvm::Any) -> bool {
            return !detached->load(std::memory_order_relaxed);
        });
    }
    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;
    llvm::PassBuilder PB(tm, llvm::PipelineTuningOptions(), std::nullopt, detached ? &PIC : nullptr);
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
    auto MPM = PB.buildPerModuleDefaultPipeline(llvm_opt);
    MPM.run(module, MAM);
    size_t pruned_calls = QoreIRToLLVM::pruneNoopDecrefs(module);
    if (pruned_calls && QORE_ENV_IS_SET("QORE_IR_OPT_STATS")) {
        qore_stderr_printf("IR-OPT-LLVM: pruned-noop-decrefs=%zu\n",
            pruned_calls);
    }

    delete tm;
}

#ifdef DEBUG
// builds and runs the optimization pipeline of a module of one function with the calls of optimizeModule(), with an
// optimization level whose bytes were never written, so that valgrind reports an uninitialised value that Qore's code
// passes to LLVM (see examples/test/qore/misc/ValgrindSuppressions.qc: the suppressions of
// examples/test/valgrind.supp must not hide it)
int qore_jit_dbg_pipeline_uninitialized_level() {
    // the native target, once for the process, as the JIT sets it up (the process may not have compiled code yet)
    qore_llvm_initialize_targets();
    llvm::LLVMContext ctx;
    llvm::Module module("dbg", ctx);
    llvm::Function* f = llvm::Function::Create(llvm::FunctionType::get(llvm::Type::getInt64Ty(ctx),
        {llvm::Type::getInt64Ty(ctx)}, false), llvm::Function::ExternalLinkage, "f", module);
    llvm::IRBuilder<> b(llvm::BasicBlock::Create(ctx, "entry", f));
    b.CreateRet(b.CreateAdd(f->getArg(0), b.getInt64(1)));
    std::string triple_str = llvm::sys::getDefaultTargetTriple();
    llvm::Triple triple(triple_str);
    std::string target_error;
#if LLVM_VERSION_MAJOR >= 21
    auto* target = llvm::TargetRegistry::lookupTarget(triple, target_error);
#else
    auto* target = llvm::TargetRegistry::lookupTarget(triple_str, target_error);
#endif
    if (!target) {
        return -1;
    }
#if LLVM_VERSION_MAJOR >= 21
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(triple, "generic", "",
        llvm::TargetOptions{}, llvm::Reloc::PIC_));
#else
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(triple_str, "generic", "",
        llvm::TargetOptions{}, llvm::Reloc::PIC_));
#endif
    if (!tm) {
        return -1;
    }
    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;
    llvm::PassBuilder PB(tm.get(), llvm::PipelineTuningOptions(), std::nullopt, nullptr);
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
    // the level is copied from memory that was never written, as a bug of Qore's code could pass one
    std::unique_ptr<unsigned char[]> raw(new unsigned char[sizeof(llvm::OptimizationLevel)]);
    // the compiler must not know that the buffer was never written: reading it is undefined behavior, and clang
    // replaced the copy below with a constant level, so that no uninitialised value reached LLVM; the empty asm
    // statement, which writes nothing, may write any memory that it can reach for all the compiler knows, so the copy
    // reads the buffer at run time, and memcheck still sees its bytes as never written
    unsigned char* raw_ptr = raw.get();
    __asm__ __volatile__("" : : "r"(raw_ptr) : "memory");
    llvm::OptimizationLevel level = llvm::OptimizationLevel::O2;
    memcpy(static_cast<void*>(&level), raw_ptr, sizeof(level));
    auto MPM = PB.buildPerModuleDefaultPipeline(level);
    MPM.run(module, MAM);
    return 0;
}
#endif

//! stops the background compile thread at process exit
/** ~QoreJIT() used to do this; the singleton is immortal now, so the stop is registered from the
    constructor instead, which puts it at the same point in the teardown order.  It matters for a
    process that exits without going through qore_exit_process() or qore_main_intern(): the
    background thread must not still be compiling while LLVM's process-wide state is torn down.
    Only the compiler is stopped here.  Other atexit callbacks and static destructors can still
    destroy Programs and execute their cleanup code after this handler runs, so releasing the LLVM
    engine here would invalidate native entry points that those callbacks can still reach.
*/
static void qore_jit_shutdown_at_exit() {
    QoreJIT& jit = QoreJIT::instance();
    jit.stopBackgroundCompiler();
    // a compile still running in LLVM is waited for here, so that the static objects of LLVM that are destroyed after
    // this handler runs (those registered before it, as LLVM's global options are when the library is loaded) are not
    // destroyed under it; function-local statics that LLVM creates later, during its first compile, are destroyed
    // before this handler runs, so a process should not rely on this: qore_cleanup() waits for the compile (see
    // QoreJIT::shutdown()), and qore_exit_process() ends the process with _exit() if it still runs (see
    // QoreJIT::exitQuickly()).
    jit.joinAbandonedCompileThread();
}

// The singleton is allocated once and deliberately never destroyed.  Programs are torn down from
// static destructors and atexit handlers while exit() runs, and qore_program_private::del() calls
// waitForBgCompileQueue(), which locks bg_queue_mutex.  This singleton is constructed lazily - on
// the first JIT-eligible call, therefore after any module that owns a Program with static storage
// duration has been loaded and registered its own destructor - so a destructible singleton is
// destroyed *first* and is then used by that later teardown.  Locking a std::mutex whose destructor
// has run aborts the process on macOS, where pthread_mutex_lock() returns EINVAL and libc++ turns
// that into an uncaught std::system_error ("mutex lock failed: Invalid argument"), losing the exit
// status the script set; glibc silently tolerates it, so the same defect is invisible on Linux.
// An immortal singleton keeps the JIT usable for the entire life of the process.  Its resources are
// released late by shutdown() after normal qore_cleanup() has destroyed module Programs.  On a
// direct exit(), only the compiler is stopped and the operating system reclaims the execution
// engine after all process callbacks have finished.
//
// The object is created when the library is initialized (see init()), but the stop at process exit is still
// registered on the first use of the JIT, so that it keeps its place in the teardown order.
static QoreJIT* qore_jit_singleton = nullptr;
//! true once the stop at process exit is registered
static std::atomic<bool> qore_jit_atexit_registered{false};

void QoreJIT::init() {
    if (!qore_jit_singleton) {
        qore_jit_singleton = new QoreJIT;
    }
}

QoreJIT& QoreJIT::instance() {
    assert(qore_jit_singleton);
    // a child process created with fork() ends without running atexit() handlers, and the registration would wait
    // forever for the lock of the C library that it takes if another thread of the parent held it when the process was
    // copied (qore#9941)
    if (!qore_jit_atexit_registered.load(std::memory_order_acquire) && !qore_fork_get_generation()
            && !qore_jit_atexit_registered.exchange(true, std::memory_order_acq_rel)) {
        if (atexit(qore_jit_shutdown_at_exit)) {
            printd(0, "QoreJIT::instance(): failed to register the atexit JIT shutdown handler; "
                "the background compile thread will not be stopped before process exit\n");
        }
    }
    return *qore_jit_singleton;
}

bool QoreJIT::isEnabled() const {
    return true;
}

bool QoreJIT::canJit(int64 parse_options, std::string& reason) const {
    if (!qore_parse_options_support_ir(QoreParseOptions(parse_options))) {
        reason = "requires %modern (missing " + qore_describe_missing_ir_parse_options(QoreParseOptions(parse_options))
            + ")";
        return false;
    }
    return true;
}

// The GDB JIT interface's descriptor and rendezvous function, defined and exported by LLVM's JITLoaderGDB
extern "C" {
extern struct jit_descriptor __jit_debug_descriptor;
void __jit_debug_register_code();
}

namespace {
//! Compiles a module of the JIT to an object; a function whose frame is larger than the stack guard allows gets a
//! thunk that checks the stack for its frame (see QoreIRFrameCheck, qore#6414)
class QoreFrameCheckCompiler : public llvm::orc::IRCompileLayer::IRCompiler {
public:
    //! the number of JIT optimization levels (0 - 3)
    static constexpr int NUM_LEVELS = 4;

    //! the target machines by JIT optimization level; levels with the same code generation level share one
    using level_tms_t = std::array<std::shared_ptr<llvm::TargetMachine>, NUM_LEVELS>;

    QoreFrameCheckCompiler(level_tms_t tms)
            : llvm::orc::IRCompileLayer::IRCompiler(llvm::orc::irManglingOptionsFromTargetOptions(
                tms[NUM_LEVELS - 1]->Options)),
            tms(std::move(tms)) {
    }

    llvm::Expected<std::unique_ptr<llvm::MemoryBuffer>> operator()(llvm::Module& m) override {
        // the code generation level follows the module's optimization level (qore#8142)
        llvm::TargetMachine* tm = tms[qore_jit_get_module_opt_level(m)].get();
        llvm::SmallVector<char, 0> obj;
        std::string error;
        bool ok = QoreIRFrameCheck::emit(m, [&](llvm::Module& mod, std::string& err) {
            obj.clear();
            llvm::raw_svector_ostream os(obj);
            llvm::legacy::PassManager pm;
            llvm::MCContext* mc_ctx;
            if (tm->addPassesToEmitMC(pm, mc_ctx, os)) {
                err = "the target machine cannot emit machine code";
                return false;
            }
            pm.run(mod);
            return true;
        }, error);
        if (!ok) {
            return llvm::make_error<llvm::StringError>(error, llvm::inconvertibleErrorCode());
        }
        return std::make_unique<llvm::SmallVectorMemoryBuffer>(std::move(obj),
            m.getModuleIdentifier() + "-jitted-objectbuffer", false);
    }

private:
    level_tms_t tms;
};

//! the code generation level of the JIT's target machine builder: the highest level that the JIT uses
/** CodeGenOptLevel::Default, or None where the LLVM 20 workaround in QoreJIT::initialize() requires it
*/
static llvm::CodeGenOptLevel qore_jit_base_codegen_level = llvm::CodeGenOptLevel::Default;

//! returns the code generation level of a JIT optimization level (qore#8142)
/** Level 0 generates code without optimization (fast instruction selection and register allocation), level 1 with
    less; levels 2 and 3 use the base level.  No level exceeds the base level.
*/
static llvm::CodeGenOptLevel qore_jit_codegen_level(int opt_level) {
    llvm::CodeGenOptLevel level = opt_level <= 0 ? llvm::CodeGenOptLevel::None
        : (opt_level == 1 ? llvm::CodeGenOptLevel::Less : qore_jit_base_codegen_level);
    return static_cast<int>(level) < static_cast<int>(qore_jit_base_codegen_level) ? level
        : qore_jit_base_codegen_level;
}

//! creates the compiler of the JIT's modules (QoreFrameCheckCompiler), with a target machine per code generation level
static llvm::Expected<std::unique_ptr<llvm::orc::IRCompileLayer::IRCompiler>> qore_jit_create_compiler(
        llvm::orc::JITTargetMachineBuilder jtmb) {
    QoreFrameCheckCompiler::level_tms_t tms;
    for (int i = 0; i < QoreFrameCheckCompiler::NUM_LEVELS; ++i) {
        llvm::CodeGenOptLevel cg = qore_jit_codegen_level(i);
        // a level with the code generation level of a lower one shares its target machine
        for (int j = 0; j < i; ++j) {
            if (qore_jit_codegen_level(j) == cg) {
                tms[i] = tms[j];
                break;
            }
        }
        if (tms[i]) {
            continue;
        }
        llvm::orc::JITTargetMachineBuilder level_jtmb = jtmb;
        level_jtmb.setCodeGenOptLevel(cg);
        auto tm = level_jtmb.createTargetMachine();
        if (!tm) {
            return tm.takeError();
        }
        tms[i] = std::shared_ptr<llvm::TargetMachine>(std::move(*tm));
    }
    return std::make_unique<QoreFrameCheckCompiler>(std::move(tms));
}

//! Deregisters the debug objects of removed JIT code from the GDB JIT interface (qore#5772)
/** LLVM's debugger support (ELFDebugObjectPlugin, installed by enableDebuggerSupport()) registers a copy of each
    linked object with the GDB JIT interface (__jit_debug_descriptor), but ORC never deregisters it: when the code is
    removed (ResourceTracker::remove(), or when the engine is released), the plugin frees the copy and the list entry
    stays, pointing at freed memory, which a debugger that attaches later reads; each removed code unit leaked one.
    This plugin, installed after LLVM's, records the entries that each emitted object added (keyed by its
    ResourceKey, following merged resources) and unregisters them through the GDB JIT protocol when the resources are
    removed or the materialization fails, as LLVM's GDBRegistrationListener for RuntimeDyld does: the entry is
    unlinked, reported as JIT_UNREGISTER_FN in the descriptor, the debugger's breakpoint function is called, and the
    entry, which LLVM allocated with new (appendJITDebugDescriptor() in JITLoaderGDB.cpp), is deleted.  The gap in
    LLVM is https://github.com/llvm/llvm-project/issues/242224; this plugin can go once LLVM deregisters the objects.

    LLVM registers an entry while the object is finalized, in the materialization of a lookup; the JIT only looks up
    and removes code with QoreJIT::compile_mutex held, so the registrations, this plugin's callbacks and its changes
    to the list are serialized by that lock.  An entry that LLVM added is identified as one at the head of the list
    that this plugin has not seen yet: LLVM inserts entries at the head.  Another user of the GDB JIT interface in the
    process that registers entries while this JIT links an object (outside compile_mutex) would have its entries
    attributed to that object; the JIT is the only user that Qore starts.
*/
class QoreGdbJitDeregistrationPlugin : public llvm::orc::ObjectLinkingLayer::Plugin {
public:
    QoreGdbJitDeregistrationPlugin() {
        // entries registered before, by other code, are not this JIT's
        for (jit_code_entry* e = __jit_debug_descriptor.first_entry; e; e = e->next_entry) {
            known.insert(e);
        }
    }

    llvm::Error notifyEmitted(llvm::orc::MaterializationResponsibility& MR) override {
        std::vector<jit_code_entry*> added = takeNewEntries();
        if (added.empty()) {
            return llvm::Error::success();
        }
        llvm::Error err = MR.withResourceKeyDo([&](llvm::orc::ResourceKey K) {
            std::lock_guard<std::mutex> lock(m);
            std::vector<jit_code_entry*>& v = entries[K];
            v.insert(v.end(), added.begin(), added.end());
        });
        if (err) {
            // the resources were removed in the meantime: the entries go now
            unregisterEntries(added);
        }
        return err;
    }

    llvm::Error notifyFailed(llvm::orc::MaterializationResponsibility& MR) override {
        // an object that was finalized before the materialization failed was registered; its memory is freed now
        unregisterEntries(takeNewEntries());
        return llvm::Error::success();
    }

    llvm::Error notifyRemovingResources(llvm::orc::JITDylib& JD, llvm::orc::ResourceKey K) override {
        std::vector<jit_code_entry*> removed;
        {
            std::lock_guard<std::mutex> lock(m);
            auto i = entries.find(K);
            if (i == entries.end()) {
                return llvm::Error::success();
            }
            removed.swap(i->second);
            entries.erase(i);
        }
        unregisterEntries(removed);
        return llvm::Error::success();
    }

    void notifyTransferringResources(llvm::orc::JITDylib& JD, llvm::orc::ResourceKey DstKey,
            llvm::orc::ResourceKey SrcKey) override {
        std::lock_guard<std::mutex> lock(m);
        auto i = entries.find(SrcKey);
        if (i == entries.end()) {
            return;
        }
        std::vector<jit_code_entry*>& dst = entries[DstKey];
        dst.insert(dst.end(), i->second.begin(), i->second.end());
        entries.erase(i);
    }

private:
    //! protects the members; the list itself is serialized by QoreJIT::compile_mutex (see above)
    std::mutex m;
    //! the entries seen in the list
    std::unordered_set<jit_code_entry*> known;
    //! the entries that this JIT's objects registered, by their resource key
    std::unordered_map<llvm::orc::ResourceKey, std::vector<jit_code_entry*>> entries;

    //! returns the entries that were added at the head of the list since the last call
    std::vector<jit_code_entry*> takeNewEntries() {
        std::vector<jit_code_entry*> added;
        std::lock_guard<std::mutex> lock(m);
        for (jit_code_entry* e = __jit_debug_descriptor.first_entry; e && !known.count(e); e = e->next_entry) {
            added.push_back(e);
        }
        known.insert(added.begin(), added.end());
        return added;
    }

    //! unregisters the given entries from the GDB JIT interface and frees them
    void unregisterEntries(const std::vector<jit_code_entry*>& removed) {
        if (removed.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lock(m);
        for (jit_code_entry* e : removed) {
            known.erase(e);
            if (e->prev_entry) {
                e->prev_entry->next_entry = e->next_entry;
            } else {
                __jit_debug_descriptor.first_entry = e->next_entry;
            }
            if (e->next_entry) {
                e->next_entry->prev_entry = e->prev_entry;
            }
            __jit_debug_descriptor.relevant_entry = e;
            __jit_debug_descriptor.action_flag = JIT_UNREGISTER_FN;
            // a debugger that is attached removes the entry's symbols at its breakpoint in this function
            __jit_debug_register_code();
            delete e;
        }
        __jit_debug_descriptor.relevant_entry = nullptr;
        __jit_debug_descriptor.action_flag = JIT_NOACTION;
    }
};
}

bool QoreJIT::initialize(std::string& error) {
    qore_llvm_initialize_targets();

#if LLVM_VERSION_MAJOR == 20 && defined(__aarch64__)
    // Workaround: LLVM 20's greedy/basic register allocators crash on certain
    // valid IR patterns on aarch64 (complex control flow with many phi nodes).
    // https://github.com/llvm/llvm-project/issues/181566
    // Use CodeGenOptLevel::None to select the fast register allocator instead.
    // IR-level optimizations are still applied separately via optimizeModule().
    auto jtmb = llvm::orc::JITTargetMachineBuilder::detectHost();
    if (!jtmb) {
        error = llvm::toString(jtmb.takeError());
        return false;
    }
    jtmb->setCodeGenOptLevel(llvm::CodeGenOptLevel::None);
    qore_jit_base_codegen_level = llvm::CodeGenOptLevel::None;
    auto jit_or_err = llvm::orc::LLJITBuilder()
        .setJITTargetMachineBuilder(std::move(*jtmb))
        .setCompileFunctionCreator(qore_jit_create_compiler)
        .create();
#else
    auto jit_or_err = llvm::orc::LLJITBuilder()
        .setCompileFunctionCreator(qore_jit_create_compiler)
        .create();
#endif
    if (!jit_or_err) {
        error = llvm::toString(jit_or_err.takeError());
        return false;
    }
    jit = std::move(*jit_or_err);

    // Phase 5c: Enable GDB/LLDB debugger support for JIT-compiled code
    // This registers JIT-compiled functions with the debugger via the GDB JIT interface,
    // allowing debuggers to see symbols and source locations in JIT-compiled code.
    // Requires GDB 7.0+ or LLDB with jit-loader.gdb plugin enabled.
    // Thread-safe: compile_mutex serializes all JIT compilations.
    // only with QORE_JIT_DEBUG_INFO set (qore#8142)
    if (!qore_jit_emit_debug_info()) {
        // no debugger support: the code has no debug information
    } else if (auto err = llvm::orc::enableDebuggerSupport(*jit)) {
        // Non-fatal: JIT works fine without debugger support
        printd(1, "QoreJIT::init() WARNING: failed to enable debugger support: %s\n",
            llvm::toString(std::move(err)).c_str());
    }
#if LLVM_VERSION_MAJOR <= 23
    // LLVM (checked up to 23.1.6, whose ELFDebugObjectPlugin and JITLoaderGDB.cpp register the objects as 22 does,
    // with no path that deregisters them: qore#8431) never deregisters what its debugger support registers; this
    // plugin does when the code is removed (qore#5772).  A newer LLVM can deregister and delete the entries itself
    // (https://github.com/llvm/llvm-project/issues/242224): the plugin would then unlink and delete them a second
    // time, so it is installed only for the versions checked; ir/jit-code-release fails with a newer version until it
    // is checked again
    else if (auto* oll = llvm::dyn_cast<llvm::orc::ObjectLinkingLayer>(&jit->getObjLinkingLayer())) {
        oll->addPlugin(std::make_unique<QoreGdbJitDeregistrationPlugin>());
    }
#endif

    if (!registerRuntimeSymbols(error)) {
        jit.reset();
        return false;
    }

    return true;
}

bool QoreJIT::registerRuntimeSymbols(std::string& error) {
    if (symbols_registered) {
        return true;
    }

    auto& es = jit->getExecutionSession();
    auto& jd = jit->getMainJITDylib();

    // Build symbol map for all C ABI runtime helpers
    llvm::orc::SymbolMap symbols;
    std::string symbol_error;

    auto addSymbol = [&](const char* name, void* addr) {
        if (!symbol_error.empty()) {
            return;
        }
        if (!name || !*name) {
            symbol_error = "JIT runtime helper registry contains an unnamed symbol";
            return;
        }
        if (!addr) {
            symbol_error = "JIT runtime helper '" + std::string(name) + "' has a null address";
            return;
        }
        auto flags = llvm::JITSymbolFlags::Exported | llvm::JITSymbolFlags::Callable;
        auto [it, inserted] = symbols.insert({es.intern(name), {llvm::orc::ExecutorAddr::fromPtr(addr), flags}});
        if (!inserted) {
            symbol_error = "duplicate JIT runtime helper symbol '" + std::string(name) + "'";
        }
    };

    std::string registry_error;
    if (!qore_jit_validate_runtime_symbols(registry_error)) {
        error = "failed to validate JIT runtime helper registry: " + registry_error;
        return false;
    }

    size_t symbol_count = 0;
    const QoreJITRuntimeSymbolInfo* runtime_symbols = qore_jit_get_runtime_symbols(symbol_count);
    for (size_t i = 0; i < symbol_count; ++i) {
        addSymbol(runtime_symbols[i].name, runtime_symbols[i].address);
    }

    if (!symbol_error.empty()) {
        error = "failed to validate JIT runtime helper registry: " + symbol_error;
        return false;
    }

    auto err = jd.define(llvm::orc::absoluteSymbols(std::move(symbols)));
    if (err) {
        error = "failed to register JIT runtime symbols: " + llvm::toString(std::move(err));
        return false;
    }

    symbols_registered = true;
    return true;
}

bool QoreJIT::initializeLocked(std::string& error) {
    // initialized under compile_mutex rather than with std::call_once(): a child process created with fork() while
    // another thread was initializing the JIT would wait forever for the once flag (musl, macOS), while
    // compile_mutex has a fork handler (see forkChild())
    if (!init_done) {
        init_success = initialize(init_error);
        init_done = true;
    }
    if (!init_success) {
        error = init_error;
        return false;
    }
    return true;
}

bool QoreJIT::compileFunction(const QoreIRFunction& func, std::string& error,
        void* deopt_counter) {
    // Check if already compiled (fast path without compile lock)
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (compiled_functions.find(func.name) != compiled_functions.end()) {
            return true;
        }
    }

    // copied before any LLVM operations; see compileFunctionInternal()
    const std::string func_name = func.name;

    // Serialize the entire compilation pipeline: LLVM's code generation (MCStreamer,
    // DWARF emission, debugger support) is not thread-safe for concurrent compilations.
    std::unique_lock<std::mutex> compile_lock;
    if (!lockForSyncCompile(compile_lock, error)) {
        return false;
    }
    // the code units released while the lock was held are removed before it is released
    CompileLockScope lock_scope(*this, compile_lock);
    if (!initializeLocked(error)) {
        return false;
    }

    bool rc = compileFunctionInternal(func, error, deopt_counter);
    // synchronous compilations (top-level code with JIT execution) are traced like background ones, so that the
    // trace shows all native code
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        if (rc) {
            qore_stderr_printf("[JIT] compiled '%s' synchronously\n", func_name.c_str());
        } else {
            qore_stderr_printf("[JIT] failed to compile '%s' synchronously: %s\n", func_name.c_str(), error.c_str());
        }
    }
    return rc;
}

bool QoreJIT::lockForSyncCompile(std::unique_lock<std::mutex>& lock, std::string& error) {
    lock = std::unique_lock<std::mutex>(compile_mutex, std::try_to_lock);
    if (lock) {
        return true;
    }
    // A detached background compile holds compile_mutex until LLVM returns, which can take without bound, and so does
    // the compile thread abandoned at process exit; once the compiler stops, nothing is worth waiting for.  The caller
    // runs the code in the IR tier instead.  Otherwise the lock is held by a compile that will be published, which is
    // waited for as before.  A compile detached after this check is waited for too: the check is not made under the
    // lock that orders it with the detachment, as the holder of compile_mutex takes bg_queue_mutex.
    if (bg_in_progress_detached.load(std::memory_order_acquire) || bg_thread_abandoned.load(std::memory_order_acquire)
            || !bg_accept_work.load(std::memory_order_acquire)) {
        error = "the JIT is busy with a background compile whose result is discarded, or it is stopped";
        return false;
    }
    // the background thread takes no more work until this compile has the lock (see sync_compile_waiters); the order
    // of the locks is compile_mutex, then bg_queue_mutex, as for the holder of compile_mutex
    {
        std::lock_guard<std::mutex> g(bg_queue_mutex);
        ++sync_compile_waiters;
#ifdef DEBUG
        dbg_sync_compile_waiting_cv.notify_all();
#endif
    }
    // the count is decremented however the wait ends
    struct SyncWaiterHelper {
        QoreJIT& jit;
        ~SyncWaiterHelper() {
            std::lock_guard<std::mutex> g(jit.bg_queue_mutex);
            if (!--jit.sync_compile_waiters) {
                jit.bg_queue_cv.notify_all();
            }
        }
    } waiter_helper{*this};
    lock.lock();
    return true;
}

bool QoreJIT::compileFunctionLocked(const QoreIRFunction& func, std::string& error,
        void* deopt_counter, const std::string* symbol_name) {
    if (!initializeLocked(error)) {
        return false;
    }

    // Check if already compiled (fast path)
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (compiled_functions.find(symbol_name ? *symbol_name : func.name) != compiled_functions.end()) {
            return true;
        }
    }

    return compileFunctionInternal(func, error, deopt_counter, symbol_name);
}

//! Returns false when \a instruction_count exceeds the native-compilation budget
/** Every native compilation funnels through compileFunctionInternal() or
    compileFunctionBatchInternal(), so refusing an oversized function here covers the background
    compile worker, QoreJIT::executeWithFallback(), and deopt-driven recompilation alike.  Callers
    fall back to the IR tier, which already executes the function.
    See QoreJIT::getMaxJITIRInstructions().
*/
//! Returns false when \a handler_cost exceeds the limit of QoreJIT::getMaxJITHandlerCost() (qore#6104)
/** Like jit_check_size_budget(), for a function with many on_block_exit handlers and locals: the code that runs the
    handlers takes a number of instructions in the product of the two, which makes its compilation take minutes
    though the function is small; it stays on the IR tier.
*/
static bool jit_check_handler_budget(const std::string& func_name, size_t handler_cost, std::string& error) {
    const size_t budget = static_cast<size_t>(QoreJIT::getMaxJITHandlerCost());
    if (!budget || handler_cost <= budget) {
        return true;
    }
    error = "function '" + func_name + "' is too expensive for native compilation (about " + std::to_string(handler_cost)
        + " instructions to run its on_block_exit handlers; limit " + std::to_string(budget)
        + "); it remains on the IR tier";
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[JIT] skipped native compilation of '%s' (handler budget exceeded; about %zu instructions; "
            "limit %zu)\n", func_name.c_str(), handler_cost, budget);
    }
    return false;
}

//! The compile cost model of the LLVM budget: the K of each optimization level (qore#8296)
/** The time of the optimization and code generation of a function of I LLVM instructions (as lowered, before any
    optimization) is about a*I + b*I^2 (measured on release builds over generated functions of 50 to 25600
    statements of six kinds, qore#8626; design/jit-compile-cost-budget.md); its cost in units of LLVM instructions is I + I^2/K with K = a/b,
    kept as K*I + I^2 in integers.  The superlinear part (register allocation and the passes over long call chains)
    grows with the size of each function, so the cost of a module is the sum over its functions: a split function or
    a batch costs the sum of its parts.
*/
static uint64_t qore_jit_cost_k(int opt_level) {
    switch (opt_level) {
        case 0: return 930000;
        case 1: return 51000;
        case 2: return 52000;
        default: return 56000;
    }
}

//! A compile cost (qore#8296): K*I + I^2 of each function, summed; in 128 bits, so that every budget up to INT64_MAX
//! instructions keeps its order with the sizes of functions, saturating at the largest value
using qore_jit_cost_t = unsigned __int128;

//! the largest cost, which a saturated sum takes
static constexpr qore_jit_cost_t QORE_JIT_COST_MAX = ~static_cast<qore_jit_cost_t>(0);

//! the largest budget, in LLVM instructions (QORE_JIT_MAX_LLVM_INSTRUCTIONS accepts at most INT64_MAX)
static constexpr uint64_t QORE_JIT_MAX_BUDGET = static_cast<uint64_t>(INT64_MAX);

//! returns \a a + \a b, or QORE_JIT_COST_MAX if the sum overflows
static qore_jit_cost_t qore_jit_cost_add(qore_jit_cost_t a, qore_jit_cost_t b) {
    return a > QORE_JIT_COST_MAX - b ? QORE_JIT_COST_MAX : a + b;
}

//! The cost of a function of \a count LLVM instructions, in units of K*instructions (qore_jit_cost_k(); qore#8296)
/** Exact for every count up to INT64_MAX (k*count < 2^80, count^2 < 2^126); a larger count saturates
*/
static qore_jit_cost_t qore_jit_function_cost(uint64_t count, uint64_t k) {
    const qore_jit_cost_t c = count;
    if (count > QORE_JIT_MAX_BUDGET) {
        return qore_jit_cost_add(c * c, static_cast<qore_jit_cost_t>(k) * c);
    }
    return static_cast<qore_jit_cost_t>(k) * c + c * c;
}

//! The cost of functions of the given sizes, with \a extra instructions added to the largest one (qore#8296)
/** The cost is convex in the size of a function, so the largest function is where \a extra instructions anywhere in
    the functions cost the most.  The sum saturates at QORE_JIT_COST_MAX.
*/
static qore_jit_cost_t qore_jit_sizes_cost(const std::vector<uint64_t>& sizes, uint64_t k, uint64_t extra = 0) {
    qore_jit_cost_t cost = 0;
    size_t largest = sizes.size();
    for (size_t i = 0; i < sizes.size(); ++i) {
        if (largest == sizes.size() || sizes[i] > sizes[largest]) {
            largest = i;
        }
    }
    for (size_t i = 0; i < sizes.size(); ++i) {
        uint64_t count = sizes[i];
        if (i == largest && extra) {
            count = count > UINT64_MAX - extra ? UINT64_MAX : count + extra;
        }
        cost = qore_jit_cost_add(cost, qore_jit_function_cost(count, k));
    }
    if (largest == sizes.size() && extra) {
        cost = qore_jit_function_cost(extra, k);
    }
    return cost;
}

//! The PHI operands of the inline releases at the exits of \a f that its lowering gives
//! (QoreIRToLLVM::ExitPhiInputsAttr, qore#8143), 0 if none
/** A PHI is one instruction, but the compile time of its operands grows with their number: they are the size of
    the PHIs for the JIT's size budget.
*/
static uint64_t qore_jit_exit_phi_inputs(const llvm::Function& f) {
    const llvm::Attribute attr = f.getFnAttribute(QoreIRToLLVM::ExitPhiInputsAttr);
    uint64_t value = 0;
    if (!attr.isStringAttribute() || attr.getValueAsString().getAsInteger(10, value)) {
        return 0;
    }
    return value;
}

//! Total excess exit-cleanup PHI operands across all defined functions in \a module (qore#10101)
static uint64_t qore_jit_module_exit_phi_inputs(const llvm::Module& module) {
    uint64_t total = 0;
    for (const llvm::Function& f : module) {
        if (f.isDeclaration()) {
            continue;
        }
        const uint64_t phi = qore_jit_exit_phi_inputs(f);
        total = phi > std::numeric_limits<uint64_t>::max() - total ? std::numeric_limits<uint64_t>::max() : total + phi;
    }
    return total;
}

//! The size of a lowered function for the budget: its instructions and the PHI operands that its exits add (qore#8143)
/** Saturating: a size that no budget admits
*/
static uint64_t qore_jit_lowered_size(const llvm::Function& f) {
    const uint64_t count = static_cast<uint64_t>(f.getInstructionCount());
    const uint64_t phi_inputs = qore_jit_exit_phi_inputs(f);
    return phi_inputs > std::numeric_limits<uint64_t>::max() - count ? std::numeric_limits<uint64_t>::max()
        : count + phi_inputs;
}

//! The sizes of the defined functions of a module (qore#8296)
/** \a added gives the instructions to add to each function by name, exactly
    (QoreIRToLLVM::SizeReductions::slot_saved, qore#8317), if not null.  The size of a function includes the PHI
    operands of the inline releases at its exits that its lowering gives (qore_jit_exit_phi_inputs(), qore#8143).
    Sets \a coordinator to the size of the largest function (with \a added) that is not a helper of a split function
    (named <function>_outline_<n>), if not null
*/
static std::vector<uint64_t> qore_jit_module_sizes(const llvm::Module& module, size_t* coordinator_ptr = nullptr,
        const std::map<std::string, size_t>* added = nullptr) {
    std::vector<uint64_t> sizes;
    size_t coordinator = 0;
    for (const llvm::Function& f : module) {
        // not a cancellation point: bounded by the size of the module
        if (f.isDeclaration()) {
            continue;
        }
        uint64_t count = qore_jit_lowered_size(f);
        if (added) {
            auto it = added->find(f.getName().str());
            if (it != added->end()) {
                // the instructions that a lowering removed from a function: not more than it made
                const uint64_t n = static_cast<uint64_t>(it->second);
                count = n > std::numeric_limits<uint64_t>::max() - count ? std::numeric_limits<uint64_t>::max()
                    : count + n;
            }
        }
        sizes.push_back(count);
        if (coordinator_ptr) {
            llvm::StringRef name = f.getName();
            size_t pos = name.rfind("_outline_");
            bool helper = pos != llvm::StringRef::npos && pos + 9 < name.size()
                && name.substr(pos + 9).find_first_not_of("0123456789") == llvm::StringRef::npos;
            if (!helper) {
                coordinator = std::max(coordinator, static_cast<size_t>(count));
            }
        }
    }
    if (coordinator_ptr) {
        *coordinator_ptr = coordinator;
    }
    return sizes;
}

//! The cost of the defined functions of a module, with \a extra instructions in its largest function (qore#8296) and
//! the instructions that \a added gives in each function (qore_jit_module_sizes(), qore#8317)
static qore_jit_cost_t qore_jit_module_cost(const llvm::Module& module, uint64_t k, uint64_t extra = 0,
        const std::map<std::string, size_t>* added = nullptr) {
    return qore_jit_sizes_cost(qore_jit_module_sizes(module, nullptr, added), k, extra);
}

//! The effective size of functions of cost \a cost: the smallest size of one function whose cost is at least \a cost
//! (qore#8296)
/** A budget at the effective size lets the functions compile, and one under it does not; for one function, it is its
    size.  Returns false if no budget admits them (their cost is over that of one function of QORE_JIT_MAX_BUDGET
    instructions); \a size is not set then.
*/
static bool qore_jit_effective_size(qore_jit_cost_t cost, uint64_t k, uint64_t& size) {
    if (cost > qore_jit_function_cost(QORE_JIT_MAX_BUDGET, k)) {
        return false;
    }
    // the cost of a function is increasing in its size: the smallest n in [0, QORE_JIT_MAX_BUDGET] with cost(n) >= cost
    uint64_t lo = 0;
    uint64_t hi = QORE_JIT_MAX_BUDGET;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (qore_jit_function_cost(mid, k) >= cost) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    size = lo;
    return true;
}

//! the effective size of a cost as text, for the diagnostics (qore#8296)
static std::string qore_jit_effective_size_text(qore_jit_cost_t cost, uint64_t k) {
    uint64_t size;
    if (!qore_jit_effective_size(cost, k, size)) {
        return "more than " + std::to_string(QORE_JIT_MAX_BUDGET);
    }
    return std::to_string(size);
}

bool qore_jit_budget_check_sizes(const std::vector<uint64_t>& sizes, int opt_level, uint64_t budget,
        uint64_t& effective, bool& in_range) {
    const uint64_t k = qore_jit_cost_k(opt_level);
    const qore_jit_cost_t cost = qore_jit_sizes_cost(sizes, k);
    in_range = qore_jit_effective_size(cost, k, effective);
    return !budget || cost <= qore_jit_function_cost(budget, k);
}

//! Returns false when the parts of a split function that are lowered so far are over its budget (qore#10101)
/** \a sizes has the sizes of the parts counted (qore_jit_lowered_size()), and \a functions is the number of all
    functions of the split.  The cost of a split is the sum of the costs of its functions, so the other parts only add
    to it; the size reported is a lower bound of the size of the whole split
*/
static bool jit_check_split_parts(const std::string& func_name, const std::vector<uint64_t>& sizes, size_t functions,
        int opt_level, uint64_t budget, std::string& error) {
    uint64_t effective = 0;
    bool in_range = false;
    if (qore_jit_budget_check_sizes(sizes, opt_level, budget, effective, in_range)) {
        return true;
    }
    const std::string size = in_range ? "at least " + std::to_string(effective)
        : "more than " + std::to_string(QORE_JIT_MAX_BUDGET);
    error = "function '" + func_name + "' is too large for native compilation (" + size + " LLVM instructions of "
        "compile cost in its split; limit " + std::to_string(budget) + "); it remains on the IR tier";
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[JIT] skipped native compilation of '%s' (LLVM budget exceeded; %s LLVM instructions in "
            "its split; limit %llu) after %zu counted of its %zu functions\n", func_name.c_str(), size.c_str(),
            static_cast<unsigned long long>(budget), sizes.size(), functions);
    }
    printd(2, "QoreJIT: %s\n", error.c_str());
    return false;
}

//! Checks that no part of a split was counted with more than its size in the size reference mode (qore#10101)
/** In debug builds for each split lowered in that mode, and in all builds with QORE_JIT_CHECK_SIZE_REFERENCE, which
    with QORE_JIT_TIMING reports the result

    @param func_name the function that was split
    @param reference the module of the size reference mode
    @param names the parts counted
    @param sizes their sizes as counted
    @param report true to report the result
*/
static void jit_check_part_bounds(const std::string& func_name, const llvm::Module& reference,
        const std::vector<std::string>& names, const std::vector<uint64_t>& sizes, bool report) {
#ifndef DEBUG
    if (!report) {
        return;
    }
#endif
    assert(names.size() == sizes.size());
    size_t over = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        // not a cancellation point: bounded by the number of parts
        const llvm::Function* f = reference.getFunction(names[i]);
        if (!f || sizes[i] > qore_jit_lowered_size(*f)) {
            ++over;
        }
    }
    if (report && !names.empty() && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[JIT] split part check of '%s': %zu parts counted, %zu over their reference size\n",
            func_name.c_str(), names.size(), over);
    }
    assert(!over);
}

//! Returns false when the compile cost of the lowered \a module is over QoreJIT::getMaxJITLLVMInstructions() of its
//! optimization level (qore#7174, qore#6379, qore#8296)
/** Checked before the module is optimized, which with the code generation takes nearly all the time of a
    compilation; the function stays on the IR tier.  The cost of the module is the sum of the costs of its functions
    (qore_jit_sizes_cost()): a function of one LLVM function compiles natively up to the budget's size exactly, and
    the parts of a split function (\a helpers helpers) or the members of a batch are summed, as their times are.
    \a added gives the instructions to add to the functions of \a module by name (see qore_jit_budget_module()), if
    not null.

    \a lower_bound is true if \a module is the code as lowered with reductions of its size that already decide that it
    is over the budget (qore_jit_budget_module()): the code of the size reference mode, which a budget is compared
    with, is at least as large, and the size that the diagnostics report is a lower bound ("at least")
*/
static bool jit_check_llvm_budget(const std::string& func_name, const llvm::Module& module, int opt_level,
        size_t helpers, const std::map<std::string, size_t>* added, bool lower_bound, std::string& error) {
    const bool timing = QORE_ENV_IS_SET("QORE_JIT_TIMING");
    const uint64_t budget = QoreJIT::getMaxJITLLVMInstructions(opt_level);
    if (!budget && !(helpers && timing)) {
        return true;
    }
    size_t coordinator = 0;
    const std::vector<uint64_t> sizes = qore_jit_module_sizes(module, &coordinator, added);
    if (helpers && timing) {
        const uint64_t largest = sizes.empty() ? 0 : *std::max_element(sizes.begin(), sizes.end());
        qore_stderr_printf("[JIT] split '%s' into %zu functions (largest %llu LLVM instructions; coordinator %zu; module "
            "%zu)\n", func_name.c_str(), helpers + 1, static_cast<unsigned long long>(largest), coordinator,
            static_cast<size_t>(module.getInstructionCount()));
    }
    if (!budget) {
        return true;
    }
    // the decision that the tests check (qore_jit_budget_check_sizes(), dbg_jit_budget_check())
    uint64_t effective = 0;
    bool in_range = false;
    if (qore_jit_budget_check_sizes(sizes, opt_level, budget, effective, in_range)) {
        return true;
    }
    // the size of one function of the same cost: the size of the module's function if it has one
    const std::string size = (lower_bound ? "at least " : "")
        + (in_range ? std::to_string(effective) : "more than " + std::to_string(QORE_JIT_MAX_BUDGET));
    error = "function '" + func_name + "' is too large for native compilation (" + size + " LLVM instructions"
        + (helpers ? " of compile cost in its split" : "") + "; limit " + std::to_string(budget)
        + "); it remains on the IR tier";
    if (timing) {
        const uint64_t phi_total = qore_jit_module_exit_phi_inputs(module);
        if (phi_total) {
            qore_stderr_printf("[JIT] skipped native compilation of '%s' (LLVM budget exceeded; %s LLVM instructions%s; "
                "limit %llu) (includes %llu excess exit PHI operands)\n", func_name.c_str(), size.c_str(),
                helpers ? " in its split" : "", static_cast<unsigned long long>(budget),
                static_cast<unsigned long long>(phi_total));
        } else {
            qore_stderr_printf("[JIT] skipped native compilation of '%s' (LLVM budget exceeded; %s LLVM instructions%s; "
                "limit %llu)\n", func_name.c_str(), size.c_str(), helpers ? " in its split" : "",
                static_cast<unsigned long long>(budget));
        }
    }
    printd(2, "QoreJIT: %s\n", error.c_str());
    return false;
}

//! A module lowered in the size reference mode, which a compile checks its LLVM budget on (qore#8186)
/** The context is destroyed after the module, which is declared after it
*/
struct QoreJITReferenceModule {
    std::unique_ptr<llvm::LLVMContext> ctx;
    std::unique_ptr<llvm::Module> module;
};

//! Lowers the code of a compile into a module in the given mode; returns false with \a error set if it fails
/** \a reductions receives the reductions of the size of the code that the lowerings made
    (QoreIRToLLVM::getSizeReductions())
*/
using qore_jit_lower_t = std::function<bool(llvm::LLVMContext& ctx, llvm::Module& module, bool reference,
    QoreIRToLLVM::SizeReductions& reductions, std::string& error)>;

#ifdef DEBUG
//! Counts the instructions in the module or its largest split function to check the step-event savings.
static size_t qore_jit_budget_size(const llvm::Module& module, size_t split_helpers) {
    if (!split_helpers) {
        return static_cast<size_t>(module.getInstructionCount());
    }
    size_t size = 0;
    for (const llvm::Function& f : module) {
        // not a cancellation point: bounded by the size of the module
        if (!f.isDeclaration()) {
            size = std::max(size, static_cast<size_t>(f.getInstructionCount()));
        }
    }
    return size;
}
#endif

//! Returns the module that the LLVM budget of a compile is checked on (qore#8186)
/** The budget (QoreJIT::getMaxJITLLVMInstructions()) bounds the size of the code that the lowering makes before any
    reduction of its size: a lowering that reduces the size of the code that the JIT generates emits the form that it
    replaces in the size reference mode (QoreIRToLLVM::setSizeReferenceMode()) and records the reduction
    (QoreIRToLLVM::getSizeReductions()), so that the reductions make the functions that compile natively cheaper
    without making more functions compile natively.  This is the one place where that size is taken, exactly, from
    the reductions that the lowering of the compile made (\a reductions):
    - none: the lowered \a module is the module of the size reference mode, and is checked;
    - only the loads, stores and releases of slots that QoreIRToLLVM::simplifyLocalSlots() removed, whose number it
      records exactly for each function (QoreIRToLLVM::SizeReductions::slot_saved), from bodies that were not copied
      or removed after the lowering: the lowered \a module is checked with those instructions added to its functions
      (\a added; qore#8317), which gives their sizes in the size reference mode;
    - only step events, catch sites (#6392) and/or exact scalar stores (qore#8143), which bound the instructions (and exit
      PHI inputs) that they save, in a function that is not split and whose bodies were not copied or removed after
      the lowering, with those of the slots or not: the lowered \a module (with \a added) is checked if its size is
      already over the budget without shared catch helpers or if its size plus the most instructions that the
      reductions save is within the budget (the code of the size reference mode is within it as well). Over the budget, the code of the size reference mode
      is over it as well: the step events are made there with all their instructions, and the coercions of the exact
      scalar stores only add theirs, with their exception checks; their cleanup slots are not registered there, and the
      blocks and exit edges of their checks are not counted for the big-fn threshold
      (QoreIRToLLVM::getBigFunctionBlockCount()), the exit frame slots (QoreIRToLLVM::exitEdges()) or the choice of
      the cleanup tables of the locals and iterators at the exits (QoreIRToLLVM::headEdges()), so the temporaries of
      both modes and the forms of their releases and exits are the same. The size check below (in debug builds, and
      with QORE_JIT_CHECK_SIZE_REFERENCE) verifies, for every function of a module lowered again, that the code of the
      size reference mode is at least the lowered code;
    - otherwise (the release of locals or iterators with the cleanup table, whose saving has no bound,
      a split
      function, a batch whose owning fast entries copy reduced bodies or whose templates are removed
      (QoreIRToLLVM::SizeReductions::body_changes), or a size in the bounds of the step events / exact scalar stores
      around the budget), the code is lowered again with
      \a lower in the size reference mode, into a module of its own in a context of its own, and that module is
      checked; nothing of it reaches the compile.

    QORE_JIT_CHECK_SIZE_REFERENCE makes the lowering in the size reference mode for every compile with reductions, and
    with QORE_JIT_TIMING reports whether the sizes of its functions are those that \a added gives (qore#8317).

    \a added is set to the instructions to add to the functions of the module returned (null when none are).

    @return the module to check: \a module or the module of \a ref, or nullptr if the reference lowering failed or
    threw an exception, with \a error set: the function then stays on the IR tier
*/
static const llvm::Module* qore_jit_budget_module(const std::string& func_name, const llvm::Module& module,
        size_t split_helpers, int opt_level, const QoreIRToLLVM::SizeReductions& reductions,
        const llvm::DataLayout& data_layout, const qore_jit_lower_t& lower, QoreJITReferenceModule& ref,
        const std::map<std::string, size_t>*& added, std::string& error) {
    added = nullptr;
    const uint64_t budget = QoreJIT::getMaxJITLLVMInstructions(opt_level);
    if (!budget || !reductions.any()) {
        return &module;
    }
    // the instructions that the slots lost are known exactly for each function of the bodies that the lowerings
    // made, if each of them is in the module (qore#8317)
    bool exact = !reductions.table_exits && !reductions.body_changes;
    for (auto i = reductions.slot_saved.begin(), e = reductions.slot_saved.end(); exact && i != e; ++i) {
        const llvm::Function* f = module.getFunction(i->first);
        exact = f && !f->isDeclaration();
    }
    const std::map<std::string, size_t>* slot_saved = reductions.slot_saved.empty() ? nullptr
        : &reductions.slot_saved;
    const bool check_reference = QORE_ENV_IS_SET("QORE_JIT_CHECK_SIZE_REFERENCE");
    const bool bounded_sites = reductions.exact_scalar_stores || reductions.catch_saved_max;
    if (exact && !reductions.step_events && !bounded_sites && !check_reference) {
        added = slot_saved;
        return &module;
    }
    // the bounds of the step events and exact scalar stores bound the difference to the code of the size reference
    // mode only for the bodies that the lowerings made, in a function that is not split; the budget is a compile cost
    // (qore#8296), which the saved instructions add most to when they are all in the largest function
    const bool bounded = exact && !split_helpers;
    if (bounded && !check_reference) {
        const uint64_t k = qore_jit_cost_k(opt_level);
        const qore_jit_cost_t limit = qore_jit_function_cost(budget, k);
        const uint64_t saved_max = reductions.savedMax();
        // Shared catch helpers exist only in the lowered module. Its cost is an upper bound with the
        // savings added, but without them it can exceed the reference cost for a single catch.
        if ((!reductions.catch_saved_max && qore_jit_module_cost(module, k, 0, slot_saved) > limit)
                || qore_jit_module_cost(module, k, saved_max, slot_saved) <= limit) {
            added = slot_saved;
            return &module;
        }
    }
    std::string ref_error;
    bool ok = false;
    try {
        ref.ctx = std::make_unique<llvm::LLVMContext>();
        ref.module = std::make_unique<llvm::Module>("qore_jit_reference_" + func_name, *ref.ctx);
        ref.module->setDataLayout(data_layout);
        QoreIRToLLVM::SizeReductions ref_reductions;
        ok = lower(*ref.ctx, *ref.module, true, ref_reductions, ref_error);
        // the size reference mode makes no reduction
        assert(!ok || !ref_reductions.any());
    } catch (const std::exception& e) {
        ref_error = e.what();
    }
    if (!ok) {
        ref.module.reset();
        ref.ctx.reset();
        error = "function '" + func_name + "' was not compiled natively: the lowering that its size budget is "
            "measured on failed (" + ref_error + "); it remains on the IR tier";
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[JIT] skipped native compilation of '%s' (the size reference lowering failed: %s)\n",
                func_name.c_str(), ref_error.c_str());
        }
        return nullptr;
    }
#ifdef DEBUG
    // the step events save a number of instructions in the bounds that they record
    if (bounded && !slot_saved && !bounded_sites) {
        const size_t size = qore_jit_budget_size(module, split_helpers);
        const size_t ref_size = qore_jit_budget_size(*ref.module, split_helpers);
        assert(ref_size >= size + reductions.step_saved_min && ref_size <= size + reductions.step_saved_max);
    }
    if (bounded && bounded_sites) {
        const uint64_t k = qore_jit_cost_k(opt_level);
        const uint64_t saved_max = reductions.savedMax();
        assert(qore_jit_module_cost(*ref.module, k) <= qore_jit_module_cost(module, k, saved_max, slot_saved));
    }
#endif
    // each function of the reference module has at least the size of the lowered one with the instructions that its
    // slots lost (qore#8317), plus the instructions saved by step events and exact scalar stores (qore#8143),
    // which are in the bounds that they record
#ifdef DEBUG
    const bool check_sizes = exact;
#else
    const bool check_sizes = exact && check_reference;
#endif
    if (check_sizes) {
        size_t functions = 0;
        size_t mismatches = 0;
        size_t saved_total = 0;
        const bool timing = QORE_ENV_IS_SET("QORE_JIT_TIMING");
        for (const llvm::Function& f : *ref.module) {
            // not a cancellation point: bounded by the size of the module
            if (f.isDeclaration()) {
                continue;
            }
            ++functions;
            const llvm::Function* lf = module.getFunction(f.getName());
            size_t size = lf && !lf->isDeclaration() ? static_cast<size_t>(lf->getInstructionCount()) : 0;
            if (slot_saved) {
                auto it = slot_saved->find(f.getName().str());
                if (it != slot_saved->end()) {
                    size += it->second;
                }
            }
            const size_t ref_size = static_cast<size_t>(f.getInstructionCount());
            if (ref_size < size || (!reductions.step_events && !bounded_sites && ref_size != size)) {
                ++mismatches;
                if (timing) {
                    qore_stderr_printf("[JIT] size reference mismatch in '%s': function '%s' has %zu LLVM instructions "
                        "in the size reference mode, %zu as lowered with the instructions that its slots lost\n",
                        func_name.c_str(), f.getName().str().c_str(), ref_size, size);
                }
            } else {
                saved_total += ref_size - size;
            }
        }
        const size_t min_saved = reductions.step_saved_min;
        const size_t max_saved = reductions.savedMax();
        if (saved_total < min_saved || saved_total > max_saved) {
            ++mismatches;
            if (timing) {
                qore_stderr_printf("[JIT] size reference mismatch in '%s': saved %zu LLVM instructions, "
                    "not %zu to %zu\n", func_name.c_str(), saved_total, min_saved, max_saved);
            }
        }
        assert(!mismatches);
        if (check_reference && timing) {
            qore_stderr_printf("[JIT] size reference check of '%s': %zu functions, %zu mismatches\n", func_name.c_str(),
                functions, mismatches);
        }
    }
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        // the effective sizes (qore_jit_effective_size()), which the budget is compared with (qore#8296); the size as
        // lowered is that before the slot simplification, as a budget that is not lowered again is checked on it
        // (qore#8317)
        const uint64_t k = qore_jit_cost_k(opt_level);
        size_t slot_total = 0;
        for (const auto& [name, count] : reductions.slot_saved) {
            const llvm::Function* f = module.getFunction(name);
            if (f && !f->isDeclaration()) {
                slot_total += count;
            }
        }
        const uint64_t ref_phi_total = qore_jit_module_exit_phi_inputs(*ref.module);
        if (ref_phi_total) {
            qore_stderr_printf("[JIT] size reference lowering of '%s': %s LLVM instructions, %s as lowered "
                "(module: %zu, %zu as lowered) (includes %llu excess exit PHI operands)\n", func_name.c_str(),
                qore_jit_effective_size_text(qore_jit_module_cost(*ref.module, k), k).c_str(),
                qore_jit_effective_size_text(qore_jit_module_cost(module, k, 0, slot_saved), k).c_str(),
                static_cast<size_t>(ref.module->getInstructionCount()),
                static_cast<size_t>(module.getInstructionCount()) + slot_total,
                static_cast<unsigned long long>(ref_phi_total));
        } else {
            qore_stderr_printf("[JIT] size reference lowering of '%s': %s LLVM instructions, %s as lowered "
                "(module: %zu, %zu as lowered)\n", func_name.c_str(),
                qore_jit_effective_size_text(qore_jit_module_cost(*ref.module, k), k).c_str(),
                qore_jit_effective_size_text(qore_jit_module_cost(module, k, 0, slot_saved), k).c_str(),
                static_cast<size_t>(ref.module->getInstructionCount()),
                static_cast<size_t>(module.getInstructionCount()) + slot_total);
        }
    }
    return ref.module.get();
}

static bool jit_check_size_budget(const std::string& func_name, size_t instruction_count,
        std::string& error) {
    const size_t budget = static_cast<size_t>(QoreJIT::getMaxJITIRInstructions());
    if (!budget || instruction_count <= budget) {
        return true;
    }
    error = "function '" + func_name + "' is too large for native compilation ("
        + std::to_string(instruction_count) + " IR instructions; limit " + std::to_string(budget)
        + "); it remains on the IR tier";
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[JIT] skipped native compilation of '%s' (compilation budget exceeded; "
            "%zu IR instructions; limit %zu)\n", func_name.c_str(), instruction_count, budget);
    }
    printd(2, "QoreJIT: %s\n", error.c_str());
    return false;
}

int QoreJIT::adoptDefinedFunction(const std::string& name, const void* owner, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (compiled_functions.find(name) != compiled_functions.end()) {
            // the code that the function runs is in the unit that defines it
            addCodeOwnerLocked(name, owner);
            return 1;
        }
        if (!defined_batch_symbols.count(name)) {
            return 0;
        }
    }
    // the entry was defined by a batch module that did not publish it; compile_mutex is held, so no other thread
    // adds modules to the JIT while it is looked up
    auto sym = jit->lookup(name);
    if (!sym) {
        error = "failed to look up function '" + name + "' defined by a batch module: "
            + llvm::toString(sym.takeError());
        return -1;
    }
    auto fn_ptr = sym->toPtr<uint64_t(ExceptionSink*)>();
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        compiled_functions[name] = fn_ptr;
        addCodeOwnerLocked(name, owner);
    }
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[BG-JIT] reused '%s' compiled in an earlier batch\n", name.c_str());
    }
    return 1;
}

const void* QoreJIT::getCodeOwner(const QoreIRFunction& func) {
    return func.jit_owner ? func.jit_owner : static_cast<const void*>(func.pgm);
}

std::vector<std::string> QoreJIT::getLinkedSymbols(const llvm::Module& module) {
    // the module declares the runtime helpers and the functions of other units that it calls; only the latter are
    // recorded in symbol_units, which addCodeUnitLocked() checks
    std::vector<std::string> linked;
    for (const llvm::Function& f : module.functions()) {
        if (f.isDeclaration() && !f.isIntrinsic()) {
            linked.push_back(f.getName().str());
        }
    }
    return linked;
}

QoreJIT::CodeUnit::CodeUnit() = default;

QoreJIT::CodeUnit::~CodeUnit() = default;

#ifdef DEBUG
namespace {
//! the owner of the next code unit whose record fails (QoreJIT::dbgFailNextCodeUnitRecord())
std::atomic<const void*> dbg_fail_code_unit_owner{nullptr};
}

bool QoreJIT::dbgFailNextCodeUnitRecord(const void* owner) {
    return dbg_fail_code_unit_owner.exchange(owner, std::memory_order_acq_rel) != nullptr;
}
#endif

void QoreJIT::addCodeUnitLocked(llvm::orc::ResourceTrackerSP rt, const std::vector<std::string>& linked,
        std::vector<std::string> symbols, const std::vector<const void*>& owners) noexcept {
    std::unique_ptr<CodeUnit> unit;
    std::lock_guard<std::mutex> lock(cache_mutex);
    try {
        unit.reset(new CodeUnit);
        unit->rt = rt;
        // the units that the code links to are counted with no allocation below: either each of them is referenced
        // by the unit, or none is (issue #6419)
        unit->deps.reserve(linked.size());
        // the mortal derived types that the module's code embeds (issue #6419)
        if (qore_jit_unit_type_refs) {
            unit->type_refs = std::move(*qore_jit_unit_type_refs);
        }
        std::sort(symbols.begin(), symbols.end());
        symbols.erase(std::unique(symbols.begin(), symbols.end()), symbols.end());
        unit->symbols = std::move(symbols);
        // the units that the code links to stay while it does: compile_mutex is held since the module was built, so
        // none of them has been removed
        for (const std::string& name : linked) {
            auto i = symbol_units.find(name);
            if (i == symbol_units.end()) {
                continue;
            }
            CodeUnit* dep = i->second;
            if (std::find(unit->deps.begin(), unit->deps.end(), dep) == unit->deps.end()) {
                unit->deps.push_back(dep);
                ++dep->refs;
            }
        }
#ifdef DEBUG
        {
            const void* fail_owner = dbg_fail_code_unit_owner.load(std::memory_order_acquire);
            if (fail_owner && std::find(owners.begin(), owners.end(), fail_owner) != owners.end()
                    && dbg_fail_code_unit_owner.compare_exchange_strong(fail_owner, nullptr,
                        std::memory_order_acq_rel)) {
                throw std::bad_alloc();
            }
        }
#endif
        for (const void* owner : owners) {
            if (!owner) {
                continue;
            }
            std::vector<CodeUnit*>& units = owner_units[owner];
            if (std::find(units.begin(), units.end(), unit.get()) == units.end()) {
                units.push_back(unit.get());
                ++unit->refs;
            }
        }
        // a unit without an owner (code compiled from AOT IR, which has no Program) stays for the life of the
        // process, as do the units that it links to
        if (!unit->refs) {
            unit->refs = 1;
        }
        code_units.insert(unit.get());
        for (const std::string& name : unit->symbols) {
            symbol_units[name] = unit.get();
        }
    } catch (...) {
        // no memory: nothing refers to the unit, and its code stays in the JIT until the JIT is released, as the code
        // of a unit without an owner does; so do the mortal derived types that the code embeds and the units that it
        // links to, which keep its references, as the code can still call them (issue #6419)
        if (unit) {
            for (auto i = owner_units.begin(); i != owner_units.end();) {
                i->second.erase(std::remove(i->second.begin(), i->second.end(), unit.get()), i->second.end());
                i = i->second.empty() ? owner_units.erase(i) : std::next(i);
            }
            for (auto i = symbol_units.begin(); i != symbol_units.end();) {
                i = i->second == unit.get() ? symbol_units.erase(i) : std::next(i);
            }
            code_units.erase(unit.get());
            // the unit is kept with its tracker and its types, with no allocation
            unit->kept_next = kept_units;
            kept_units = unit.release();
        } else {
            if (rt) {
                // the extra reference keeps the tracker, and so its code, for the life of the process
                rt->Retain();
            }
            // the types that the code embeds, which the compile collected, stay with it for the life of the process
            if (qore_jit_unit_type_refs) {
                QoreTypeRefSet* kept = qore_jit_unit_type_refs->release();
                static_cast<void>(kept);
            }
        }
        printd(0, "QoreJIT: a compiled module was not recorded as a code unit (out of memory); it stays\n");
        return;
    }
    unit.release();
}

void QoreJIT::addCodeOwnerLocked(const std::string& symbol, const void* owner) {
    if (!owner) {
        return;
    }
    auto i = symbol_units.find(symbol);
    if (i == symbol_units.end()) {
        return;
    }
    std::vector<CodeUnit*>& units = owner_units[owner];
    if (std::find(units.begin(), units.end(), i->second) == units.end()) {
        units.push_back(i->second);
        ++i->second->refs;
    }
}

namespace {
//! true while the calling thread holds QoreJIT::compile_mutex (see QoreJIT::holdsCompileLock())
thread_local bool qore_jit_holds_compile_lock = false;
}

bool QoreJIT::holdsCompileLock() {
    return qore_jit_holds_compile_lock;
}

void QoreJIT::setHoldsCompileLock(bool holds) {
    qore_jit_holds_compile_lock = holds;
}

QoreJIT::CompileLockScope::CompileLockScope(QoreJIT& jit, std::unique_lock<std::mutex>& lock) : jit(jit), lock(lock) {
    assert(lock.owns_lock());
    setHoldsCompileLock(true);
}

QoreJIT::CompileLockScope::~CompileLockScope() {
    // the code units released while the lock was held are removed before it is released
    jit.processPendingCodeReleasesLocked();
    setHoldsCompileLock(false);
    if (lock.owns_lock()) {
        lock.unlock();
    }
    jit.processPendingCodeReleasesAfterUnlock();
}

void QoreJIT::processPendingCodeReleasesAfterUnlock() noexcept {
    // a releaser that did not get the lock left its release to the thread holding it; one queued after that thread
    // processed the queue is processed here, unless another thread holds the lock now, which processes it then.  The
    // releases stay queued while the abandoned compile thread runs in LLVM (see processPendingCodeReleasesLocked()),
    // so a pass that takes nothing ends the loop
    while (!bg_thread_abandoned.load(std::memory_order_acquire)) {
        bool pending;
        {
            std::lock_guard<std::mutex> lock(cache_mutex);
            pending = !pending_unit_unrefs.empty();
        }
        if (!pending || !compile_mutex.try_lock()) {
            return;
        }
        setHoldsCompileLock(true);
        bool taken = processPendingCodeReleasesLocked();
        setHoldsCompileLock(false);
        compile_mutex.unlock();
        // nothing was taken (the abandoned compile thread runs in LLVM, or there was no memory): the releases stay
        if (!taken) {
            return;
        }
    }
}

void QoreJIT::releaseCodeOwner(const void* owner) noexcept {
    if (!owner) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        auto i = owner_units.find(owner);
        if (i == owner_units.end()) {
            return;
        }
        // the references are taken from the owner at once, as its address can be reused by a new owner
        try {
            pending_unit_unrefs.insert(pending_unit_unrefs.end(), i->second.begin(), i->second.end());
        } catch (...) {
            // no memory: the owner's units stay (and its entry, which a reused address shares)
            printd(0, "QoreJIT: the code of an owner was not released (out of memory)\n");
            return;
        }
        owner_units.erase(i);
    }
    // never waits: a compile that holds the lock (possibly without bound, when detached) processes the releases when
    // it releases the lock (CompileLockScope, releaseCompileLock()), also when that is the calling thread
    if (holdsCompileLock() || !compile_mutex.try_lock()) {
        return;
    }
    setHoldsCompileLock(true);
    processPendingCodeReleasesLocked();
    setHoldsCompileLock(false);
    compile_mutex.unlock();
    processPendingCodeReleasesAfterUnlock();
}

bool QoreJIT::processPendingCodeReleasesLocked() noexcept {
    // the compile thread abandoned when the compiler stopped can be in LLVM: nothing is removed then; the code units go
    // with the engine (see releaseEngine(), after shutdown() has waited for the thread)
    if (bg_thread_abandoned.load(std::memory_order_acquire)) {
        return false;
    }
    std::vector<CodeUnit*> removed;
    bool taken = false;
    try {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (pending_unit_unrefs.empty()) {
            return false;
        }
        // a unit no longer referenced is removed after the units that link to it, which release it
        std::vector<CodeUnit*> work;
        work.swap(pending_unit_unrefs);
        taken = true;
        while (!work.empty()) {
            CodeUnit* unit = work.back();
            work.pop_back();
            assert(unit->refs);
            if (--unit->refs) {
                continue;
            }
            // taken for removal first: if there is no memory below, it is removed all the same
            removed.push_back(unit);
            // its functions can no longer be looked up, and a later compile defines them again if it needs them
            for (const std::string& name : unit->symbols) {
                compiled_functions.erase(name);
                defined_batch_symbols.erase(name);
                defined_fast_entry_abi.erase(name);
                callref_adapters.erase(name);
                auto i = symbol_units.find(name);
                if (i != symbol_units.end() && i->second == unit) {
                    symbol_units.erase(i);
                }
            }
            code_units.erase(unit);
            work.insert(work.end(), unit->deps.begin(), unit->deps.end());
        }
    } catch (...) {
        // no memory: the units taken from the cache so far are removed below; the references not processed yet were
        // taken from the queue and are dropped, so the units that they refer to stay in the JIT
        printd(0, "QoreJIT: code units were not removed (out of memory)\n");
    }
    for (CodeUnit* unit : removed) {
        if (unusable_after_fork || !jit) {
            // the LLVM objects of a child process created with fork() while the parent was compiling can be
            // inconsistent: the tracker is neither used nor destroyed, as the JIT itself (see shutdown()); the extra
            // reference keeps it
            if (unit->rt) {
                unit->rt->Retain();
            }
        } else if (unit->rt) {
            // removes the module's symbols and frees its code, which no thread runs (see releaseCodeOwner())
            if (llvm::Error err = unit->rt->remove()) {
                printd(0, "QoreJIT: failed to remove a code unit: %s\n", llvm::toString(std::move(err)).c_str());
            }
        }
        delete unit;
    }
    return taken;
}

#ifdef DEBUG
size_t QoreJIT::dbgGetCodeUnitCount() {
    // waits for a compile that holds the lock, which processes the releases when it releases it, unless it can hold it
    // without bound
    {
        std::unique_lock<std::mutex> compile_lock(compile_mutex, std::try_to_lock);
        if (!compile_lock && !bg_in_progress_detached.load(std::memory_order_acquire)
                && !bg_thread_abandoned.load(std::memory_order_acquire)) {
            compile_lock.lock();
        }
        if (compile_lock) {
            // processes the pending releases
            CompileLockScope lock_scope(*this, compile_lock);
        }
    }
    std::lock_guard<std::mutex> lock(cache_mutex);
    return code_units.size();
}

size_t QoreJIT::dbgGetDebuggerEntryCount() {
    // as dbgGetCodeUnitCount(): the removals pending for the compile lock are made first; the list is changed only
    // with the compile lock held (see QoreGdbJitDeregistrationPlugin)
    std::unique_lock<std::mutex> compile_lock(compile_mutex, std::try_to_lock);
    if (!compile_lock && !bg_in_progress_detached.load(std::memory_order_acquire)
            && !bg_thread_abandoned.load(std::memory_order_acquire)) {
        compile_lock.lock();
    }
    if (!compile_lock) {
        // a detached compile holds the lock and can register entries meanwhile: they are not counted (test hook)
        return 0;
    }
    size_t n = 0;
    {
        // processes the pending releases first, and those queued meanwhile after the lock is released
        CompileLockScope lock_scope(*this, compile_lock);
        processPendingCodeReleasesLocked();
        for (jit_code_entry* e = __jit_debug_descriptor.first_entry; e; e = e->next_entry) {
            ++n;
        }
    }
    return n;
}

size_t QoreJIT::dbgGetCompiledFunctionCount() const {
    std::lock_guard<std::mutex> lock(cache_mutex);
    return compiled_functions.size();
}
#endif

namespace {
//! Owns the mortal derived types collected for the JIT code unit of a compile (qore_jit_unit_type_refs points to them
//! while the compile runs): a unit made by the compile takes them; a failed compile releases them when it ends
//! (issue #6419)
/** The thread-local variable is a pointer to the set that this scope owns, not the set itself, so that no
    thread-local object has a destructor that runs when the thread ends, which code run then could use after its
    destruction (qore#8424)
*/
class QoreJITUnitTypeRefsScope {
public:
    QoreJITUnitTypeRefsScope() : prev(qore_jit_unit_type_refs) {
        qore_jit_unit_type_refs = &refs;
    }
    ~QoreJITUnitTypeRefsScope() {
        qore_jit_unit_type_refs = prev;
    }

    QoreJITUnitTypeRefsScope(const QoreJITUnitTypeRefsScope&) = delete;
    QoreJITUnitTypeRefsScope& operator=(const QoreJITUnitTypeRefsScope&) = delete;

private:
    //! the types collected in this scope
    std::unique_ptr<QoreTypeRefSet> refs;
    //! the set of the enclosing scope of the thread
    std::unique_ptr<QoreTypeRefSet>* prev;
};
}

bool QoreJIT::compileFunctionInternal(const QoreIRFunction& source, std::string& error,
        void* deopt_counter, const std::string* symbol_name, bool* over_llvm_budget) {
    QoreJITUnitTypeRefsScope type_refs_scope;
    const QoreIRFunction& func = source.nativeBody();
    // Copy func.name before any LLVM operations.
    // On Linux, LLVM 21's addIRModule()/lookup() can corrupt adjacent heap memory
    // (specifically the std::string::_M_string_length field) when compiling closures
    // or functions with complex IR patterns.  The local copy is made before any LLVM
    // heap activity and remains valid even if the original is corrupted.
    const std::string func_name = symbol_name ? *symbol_name : func.name;
    // taken before the lowering ends: a background compile reads nothing of the Program afterwards
    const void* code_owner = getCodeOwner(func);

    // the units released while no compile held the lock are removed before the JIT is looked up or changed
    processPendingCodeReleasesLocked();

    // Re-check under compile lock: another thread may have compiled this function, or a batch module may have
    // defined it
    {
        int rc = adoptDefinedFunction(func_name, code_owner, error);
        if (rc) {
            return rc > 0;
        }
    }

    // a function split into bounded functions (qore_jit_split_function(), qore#6379) has the budgets for each of them
    const std::vector<std::unique_ptr<QoreIRFunction>>& split_helpers = func.jit_split_helpers;
    // taken before the lowering ends: a teardown can free the IR afterwards (see bgEndLowering())
    const size_t split_helper_count = split_helpers.size();
    if (!jit_check_size_budget(func_name, func.getInstructionCount(), error)
            || !jit_check_handler_budget(func_name, func.getHandlerCostEstimate(), error)) {
        return false;
    }
    for (const auto& helper : split_helpers) {
        if (!jit_check_size_budget(helper->name, helper->getInstructionCount(), error)
                || !jit_check_handler_budget(helper->name, helper->getHandlerCostEstimate(), error)) {
            return false;
        }
    }

    // Create a new LLVM context and module for this compilation
    auto ctx = std::make_unique<llvm::LLVMContext>();
    auto module = std::make_unique<llvm::Module>("qore_jit_" + func_name, *ctx);
    module->setDataLayout(jit->getDataLayout());

    // debug information only with QORE_JIT_DEBUG_INFO set (qore#8142), the same in the size reference mode, so that
    // the reference module differs from the module only by the reductions of its size
    const bool emit_debug_info = qore_jit_emit_debug_info();

    // the optimization level is read from the Program while the lowering phase lasts; the size budget depends on it
    // (qore#8296)
    const int opt_level = getEffectiveJITOptLevel(func.pgm);

    // the parts of a split function are checked while they are lowered (qore#10101): a split whose first parts are
    // over the budget already is refused without the lowering of the other parts and without the one in the size
    // reference mode.  The decision is the one of the whole split: a part is counted with a size that it has in the
    // size reference mode at least
    const uint64_t part_budget = split_helper_count ? getMaxJITLLVMInstructions(opt_level) : 0;
    const bool check_reference = QORE_ENV_IS_SET("QORE_JIT_CHECK_SIZE_REFERENCE");
    // the parts counted and their sizes, by name
    std::vector<std::string> part_names;
    std::vector<uint64_t> part_sizes;

    // the lowering of the function into a module, also in the size reference mode (see qore_jit_budget_module())
    auto lower = [&](llvm::LLVMContext& lctx, llvm::Module& lmodule, bool reference,
            QoreIRToLLVM::SizeReductions& reductions, std::string& lerror) -> bool {
        // the helpers of a split function are lowered first, so that the calls of the coordinator bind to their
        // definitions, and are never inlined: inlined, they would make the function that the split bounds again
        for (const auto& helper : split_helpers) {
            // the lowering is destroyed before the module goes to the JIT, as for the coordinator below
            QoreIRToLLVM lowering(lctx);
            lowering.setSizeReferenceMode(reference);
            lowering.setCountTableAdded(part_budget != 0);
            // debug information only with QORE_JIT_DEBUG_INFO set, as for the coordinator (qore#8142, qore#8323)
            lowering.setEmitDebugInfo(emit_debug_info);
            if (!lowering.lowerFunction(*helper, lmodule, lerror)) {
                return false;
            }
            reductions.add(lowering.getSizeReductions());
            if (llvm::Function* f = lmodule.getFunction(helper->name)) {
                f->addFnAttr(llvm::Attribute::NoInline);
                // the code as lowered can be larger than that of the size reference mode with shared catch helpers
                // (see qore_jit_budget_module()), and a part that has them is not counted here, and by the code that
                // the cleanup tables add, which is not counted; nor are the PHI operands of a part with tables, as the
                // size reference mode can keep calls where the part has inline releases
                const QoreIRToLLVM::SizeReductions& part = lowering.getSizeReductions();
                if (part_budget && !reference && !part.catch_saved_max) {
                    const uint64_t size = part.table_exits ? static_cast<uint64_t>(f->getInstructionCount())
                        : qore_jit_lowered_size(*f);
                    part_names.push_back(helper->name);
                    part_sizes.push_back(size - std::min(size, static_cast<uint64_t>(part.table_added_max)));
                    if (!check_reference && !jit_check_split_parts(func_name, part_sizes, split_helper_count + 1,
                            opt_level, part_budget, lerror)) {
                        return false;
                    }
                }
            }
        }

        // Lower IR to LLVM IR
        // NOTE: the lowering object must be destroyed before we transfer the module/context
        // to the JIT (addIRModule + lookup below), because QoreIRToLLVM holds an IRBuilder
        // with DebugLoc metadata references into the LLVMContext.  After addIRModule() +
        // lookup() trigger materialization, the JIT may free the context; destroying the
        // IRBuilder afterwards would crash in MetadataTracking::untrack().
        QoreIRToLLVM lowering(lctx);
        lowering.setSizeReferenceMode(reference);
        if (deopt_counter) {
            lowering.setDeoptCounter(deopt_counter);
        }
        if (symbol_name) {
            lowering.setSymbolName(*symbol_name);
        }
        // debug information only with QORE_JIT_DEBUG_INFO set (qore#8142)
        lowering.setEmitDebugInfo(emit_debug_info);
        if (!lowering.lowerFunction(func, lmodule, lerror)) {
            return false;
        }
        reductions.add(lowering.getSizeReductions());
        return true;
    };
    QoreIRToLLVM::SizeReductions reductions;
    if (!lower(*ctx, *module, false, reductions, error)) {
        return false;
    }

    // the module that the size budget is checked on, lowered while the lowering phase lasts (qore#8186)
    QoreJITReferenceModule reference;
    const std::map<std::string, size_t>* budget_added = nullptr;
    const llvm::Module* budget_module = qore_jit_budget_module(func_name, *module, split_helper_count, opt_level,
        reductions, jit->getDataLayout(), lower, reference, budget_added, error);
    if (reference.module) {
        jit_check_part_bounds(func_name, *reference.module, part_names, part_sizes, check_reference);
    }

    // From here on, the compile works on the self-contained module only, and a background compile can be detached by
    // the teardown of a Program that it refers to (see bgEndLowering()): nothing below reads func or any other data of
    // a Program.
    bgEndLowering();

    // a function whose lowered code is too large to optimize and compile in a reasonable time stays on the IR tier;
    // the compile cost of a split function is the sum of its functions' (qore#8296); the size is that of the code
    // before the reductions of its size (qore_jit_budget_module(), qore#8186)
    if (!budget_module) {
        return false;
    }
    // the code as lowered with reductions of its size, checked because it already decides the budget, is a lower bound
    // of the code of the size reference mode (qore_jit_budget_module()) when the step events made it smaller; with the
    // instructions that the slots lost (budget_added) and no step events, it has the size of that code exactly
    // (qore#8317)
    if (!jit_check_llvm_budget(func_name, *budget_module, opt_level, split_helper_count, budget_added,
            budget_module == module.get() && reductions.step_events != 0, error)) {
        if (over_llvm_budget && !split_helper_count) {
            *over_llvm_budget = true;
        }
        return false;
    }
    reference.module.reset();
    reference.ctx.reset();

    // Run LLVM optimization passes
    optimizeModule(*module, opt_level, bg_compile_ctx ? &bg_in_progress_detached : nullptr);
    // the float to int conversions of an x86-64 host (issue #6181); the JIT emits code for the process's target
    QoreIRToLLVM::expandFloatToIntForTarget(*module, llvm::Triple(llvm::sys::getProcessTriple()));
    // the cleanup frames as allocas, once the optimizer is done with them (qore#8380)
    if (!QoreIRToLLVM::lowerCleanupFrames(*module, error)) {
        return false;
    }
    // the addresses of the slots of the cleanup frames in the blocks that use them (qore#6299)
    QoreIRToLLVM::sinkFrameSlotAddresses(*module);

    // Dump LLVM IR if requested (after optimization)
    if (QORE_ENV_IS_SET("QORE_DUMP_LLVM_IR")) {
        qore_dump_llvm_ir([&](llvm::raw_ostream& os) {
            os << "=== LLVM IR for " << func_name << " ===\n";
            module->print(os, nullptr);
            os << "=== END LLVM IR ===\n";
        });
    }

    if (bgCheckDetached()) {
        error = "the compile of '" + func_name + "' was detached";
        return false;
    }

    // no cleanup frame is left to lower: a call of qore.frame.new would be an unresolved symbol (qore#8380)
    if (!QoreIRToLLVM::checkCleanupFramesLowered(*module, error)) {
        return false;
    }

    // every module is added with a resource tracker of its own, so that it can be removed from the JIT again, with the
    // symbols it defines and its code: by a detached compile, or when its owners are gone (qore#5772)
    llvm::orc::ResourceTrackerSP rt = jit->getMainJITDylib().createResourceTracker();
    // the functions of other units that the module links to, which must stay while it does
    std::vector<std::string> linked = getLinkedSymbols(*module);

    // Add the module to the JIT
    auto tsm = llvm::orc::ThreadSafeModule(std::move(module), std::move(ctx));
    auto err = jit->addIRModule(rt, std::move(tsm));
    if (err) {
        error = "failed to add module to JIT: " + llvm::toString(std::move(err));
        // the module was not added: a detached compile has nothing to remove
        bgBeginInstall();
        return false;
    }

    if (bgCheckDetached()) {
        bgDiscardModule(rt.get(), func_name);
        error = "the compile of '" + func_name + "' was detached";
        return false;
    }

    // Look up the compiled function (triggers materialization/code generation inline)
    auto sym = jit->lookup(func_name);
    if (!sym) {
        error = "failed to look up compiled function '" + func_name + "': " + llvm::toString(sym.takeError());
        if (!bgBeginInstall()) {
            bgDiscardModule(rt.get(), func_name);
        } else {
            // the module stays in the JIT: its owner removes it
            addCodeUnitLocked(std::move(rt), linked, {}, {code_owner});
        }
        return false;
    }

    auto fn_ptr = sym->toPtr<uint64_t(ExceptionSink*)>();

    if (bg_compile_ctx) {
        dbgBgHold(BgCompileHoldPoint::Commit);
    }
    // the result of a detached compile is discarded: its entry is neither cached nor installed
    if (!bgBeginInstall()) {
        bgDiscardModule(rt.get(), func_name);
        error = "the compile of '" + func_name + "' was detached";
        return false;
    }

    // Cache the compiled function pointer
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        compiled_functions[func_name] = fn_ptr;
    }
    addCodeUnitLocked(std::move(rt), linked, {func_name}, {code_owner});

    return true;
}

bool QoreJIT::compileFunctionBatch(const QoreIRFunction& root_func, std::string& error,
        void* root_deopt_counter,
        const std::vector<BatchCallee>& callees) {
    // Check if already compiled (fast path without compile lock)
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (compiled_functions.find(root_func.name) != compiled_functions.end()) {
            return true;
        }
    }

    // Serialize the entire compilation pipeline
    std::unique_lock<std::mutex> compile_lock;
    if (!lockForSyncCompile(compile_lock, error)) {
        return false;
    }
    // the code units released while the lock was held are removed before it is released
    CompileLockScope lock_scope(*this, compile_lock);
    if (!initializeLocked(error)) {
        return false;
    }

    return compileFunctionBatchInternal(root_func, error, root_deopt_counter, callees);
}

bool QoreJIT::compileFunctionBatchLocked(const QoreIRFunction& root_func, std::string& error,
        void* root_deopt_counter,
        const std::vector<BatchCallee>& callees) {
    if (!initializeLocked(error)) {
        return false;
    }

    // Check if already compiled (fast path)
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (compiled_functions.find(root_func.name) != compiled_functions.end()) {
            return true;
        }
    }

    return compileFunctionBatchInternal(root_func, error, root_deopt_counter, callees);
}

//! Returns true if the batch callee gets a call-reference adapter, the JIT counterpart of the call-reference entry of
//! an AOT function (qore#5725)
/** A plain function or a static method with a single variant (the runtime checks that on every call), whose native
    fast entry takes its arguments in the declared kinds (the entry itself: not a reference parameter fast entry, a
    generic specialization, an entry that reuses its caller's object context or one that takes closure captures), with
    no reference parameter and at most QORE_JIT_CALLREF_MAX_PARAMS parameters: a call through a reference, whose
    caller knows nothing of the callee, can then call the fast entry as a direct call from JIT code does, with the frame
    of the call and the callee's context set up by the runtime (see qore_rt_try_call_jit_callref_entry_t()).  Closures
    and normal methods are not given one: their calls need their captured variables or their object, which the adapter
    does not take.
*/
static bool qore_jit_callref_entry_eligible(const AbstractQoreFunctionVariant* variant, const BatchCalleeInfo& info) {
    if (!info.approach_b_eligible || info.ref_fast_entry || info.generic_specialized_fast_entry
            || info.implicit_self_method || info.guarded_method_entry || info.local_method_takes_args
            || info.receiver_context_fast_entry || !info.capture_locals.empty() || info.fast_name.empty()
            || info.name.empty() || info.num_params > QORE_JIT_CALLREF_MAX_PARAMS
            || info.param_kinds.size() != info.num_params
            || dynamic_cast<const UserClosureVariant*>(variant)) {
        return false;
    }
    const MethodVariantBase* mvb = dynamic_cast<const MethodVariantBase*>(variant);
    if (mvb && !mvb->method()->isStatic()) {
        return false;
    }
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    if (!sig || !uvb->isStaticallyFastCallEligible() || sig->numParams() != info.num_params || sig->hasVarargs()) {
        return false;
    }
    for (unsigned i = 0; i < info.num_params; ++i) {
        if (QoreTypeInfo::isReference(sig->getParamTypeInfo(i))) {
            return false;
        }
    }
    return true;
}

//! Returns the parameters of a call-reference adapter whose object argument a call marks with a real reference of its
//! own (QoreJITCallRefEntry::real_ref_params)
/** As the standard entry wrapper does for the parameters that it moves out of their runtime variables (qore#8304; see
    QoreIRToLLVM's lowering of the wrapper): a boxed parameter that can hold an object and is not of the type object,
    whose fast entry marks its object itself (qore_llvm_get_object_param_mark()); so that the object is held by a real
    reference while the call runs, as in a call of the standard entry, and scans of its recursive set are deferred as
    they are then (design/dgc.md)
*/
static uint16_t qore_jit_callref_real_ref_params(const AbstractQoreFunctionVariant* variant,
        const BatchCalleeInfo& info) {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    assert(sig && sig->numParams() == info.num_params && info.num_params <= QORE_JIT_CALLREF_MAX_PARAMS);
    uint16_t rv = 0;
    for (unsigned i = 0; i < info.num_params; ++i) {
        if (info.param_kinds[i] != BatchCalleeParamKind::Boxed) {
            continue;
        }
        const QoreTypeInfo* ti = sig->getParamTypeInfo(i);
        if (QoreTypeInfo::getBaseType(get_or_nothing_base_type(ti)) != NT_OBJECT
                && (!QoreTypeInfo::hasType(ti) || QoreTypeInfo::parseReturns(ti, NT_OBJECT) != QTI_NOT_EQUAL)) {
            rv |= static_cast<uint16_t>(1u << i);
        }
    }
    return rv;
}

//! Emits the call-reference adapter of a batch callee whose fast entry \a fast_fn the module defines (qore#5725)
/** The adapter (QoreJITCallRefEntry::fn_t: the raw arguments in an array and the exception sink) calls the fast entry
    (never inlined into the adapter: the fast entry checks the stack for its own frame) with the arguments converted to
    the kinds of its parameters, and returns its value as a raw slot.  It has external linkage, so that it survives the
    optimization of the module and can be looked up once the module is materialized.  With \a di_builder (the module's
    debug information is emitted, QORE_JIT_DEBUG_INFO, qore#8142), it has a subprogram of its own, artificial, at the
    location of the fast entry's, as every function that the module defines has one then

    @return the adapter, or nullptr if the fast entry does not have the ABI that the callee's kinds give
*/
static llvm::Function* qore_jit_emit_callref_adapter(llvm::Module& module, const BatchCalleeInfo& info,
        llvm::Function* fast_fn, QoreJITCallRefAdapter& adapter_info, llvm::DIBuilder* di_builder,
        llvm::DICompileUnit* di_cu) {
    llvm::LLVMContext& ctx = module.getContext();
    auto* i64_ty = llvm::Type::getInt64Ty(ctx);
    auto* double_ty = llvm::Type::getDoubleTy(ctx);
    auto* ptr_ty = llvm::PointerType::get(ctx, 0);
    // the fast entry's ABI: the parameters in their kinds, then the exception sink
    llvm::FunctionType* fast_ty = fast_fn->getFunctionType();
    if (fast_ty->getNumParams() != info.num_params + 1) {
        return nullptr;
    }
    llvm::Type* ret_ty = info.return_kind == BatchCalleeReturnKind::NativeFloat ? double_ty
        : (info.return_kind == BatchCalleeReturnKind::NativeBool ? llvm::Type::getInt1Ty(ctx) : i64_ty);
    if (fast_ty->getReturnType() != ret_ty || fast_ty->getParamType(info.num_params) != ptr_ty) {
        return nullptr;
    }
    for (unsigned i = 0; i < info.num_params; ++i) {
        if (fast_ty->getParamType(i) != qore_jit_fast_entry_param_type(info.param_kinds[i], i64_ty, double_ty)) {
            return nullptr;
        }
    }
    auto* adapter_ty = llvm::FunctionType::get(i64_ty, {ptr_ty, ptr_ty}, false);
    llvm::Function* adapter = llvm::Function::Create(adapter_ty, llvm::GlobalValue::ExternalLinkage,
        info.fast_name + "_cref", module);
    // not nounwind: the fast entry can unwind with a QoreJITException, which the runtime's helper catches
    adapter->setUWTableKind(llvm::UWTableKind::Default);
    auto* bb = llvm::BasicBlock::Create(ctx, "entry", adapter);
    llvm::IRBuilder<> b(bb);
    if (di_builder) {
        // the call of the fast entry, which has a subprogram, needs a location in a function with one
        const llvm::DISubprogram* fast_sp = fast_fn->getSubprogram();
        llvm::DIFile* di_file = fast_sp ? fast_sp->getFile() : di_cu->getFile();
        unsigned line = fast_sp ? fast_sp->getLine() : 0;
        llvm::DISubprogram* sp = di_builder->createFunction(di_file, adapter->getName(), adapter->getName(), di_file,
            line, di_builder->createSubroutineType(di_builder->getOrCreateTypeArray({})), line,
            llvm::DINode::FlagPrototyped | llvm::DINode::FlagArtificial, llvm::DISubprogram::SPFlagDefinition);
        adapter->setSubprogram(sp);
        b.SetCurrentDebugLocation(llvm::DILocation::get(ctx, line, 0, sp));
    }
    llvm::Value* raw_args = adapter->getArg(0);
    llvm::Value* xsink = adapter->getArg(1);
    std::vector<llvm::Value*> call_args;
    call_args.reserve(info.num_params + 1);
    for (unsigned i = 0; i < info.num_params; ++i) {
        adapter_info.kinds[i] = static_cast<uint8_t>(info.param_kinds[i]);
        llvm::Value* raw = b.CreateLoad(i64_ty, b.CreateConstInBoundsGEP1_64(i64_ty, raw_args, i));
        switch (info.param_kinds[i]) {
            case BatchCalleeParamKind::NativeFloat:
                raw = b.CreateBitCast(raw, double_ty);
                break;
            case BatchCalleeParamKind::NativeBool:
                raw = b.CreateICmpNE(raw, llvm::ConstantInt::get(i64_ty, 0));
                break;
            default:
                break;
        }
        call_args.push_back(raw);
    }
    call_args.push_back(xsink);
    llvm::CallInst* call = b.CreateCall(fast_fn, call_args);
    call->setCallingConv(fast_fn->getCallingConv());
    // the fast entry checks the stack for its frame: inlined here, its frame would be allocated before that
    call->addFnAttr(llvm::Attribute::NoInline);
    llvm::Value* rv = call;
    switch (info.return_kind) {
        case BatchCalleeReturnKind::NativeFloat:
            rv = b.CreateBitCast(rv, i64_ty);
            break;
        case BatchCalleeReturnKind::NativeBool:
            rv = b.CreateZExt(rv, i64_ty);
            break;
        default:
            break;
    }
    b.CreateRet(rv);
    adapter_info.nparams = static_cast<uint8_t>(info.num_params);
    adapter_info.ret_kind = static_cast<uint8_t>(info.return_kind);
    adapter_info.context_free_body = info.context_free_body;
    return adapter;
}

//! Returns the ABI identity of a fast entry: its parameter, capture and return kinds
/** the LLVM signature of a fast entry is derived from the analysis of the batch that lowers it, so an entry
    defined by an earlier batch can only be called by a later one when both derive the same ABI
*/
static std::string qore_jit_fast_entry_abi_key(const BatchCalleeInfo& info) {
    std::string rv;
    rv.reserve(info.param_kinds.size() + info.capture_kinds.size() + 3);
    for (BatchCalleeParamKind kind : info.param_kinds) {
        rv += static_cast<char>('a' + static_cast<int>(kind));
    }
    rv += '|';
    for (BatchCalleeParamKind kind : info.capture_kinds) {
        rv += static_cast<char>('a' + static_cast<int>(kind));
    }
    rv += '|';
    rv += static_cast<char>('a' + static_cast<int>(info.return_kind));
    // a reference parameter fast entry takes no reference of its own to the arguments of its reference parameters
    if (info.ref_fast_entry) {
        rv += "|r";
    }
    return rv;
}

bool QoreJIT::compileFunctionBatchInternal(const QoreIRFunction& source_root, std::string& error,
        void* root_deopt_counter,
        const std::vector<BatchCallee>& callees,
        QoreIRFunction* rewrite_root, bool* over_llvm_budget) {
    QoreJITUnitTypeRefsScope type_refs_scope;
    const QoreIRFunction& root_func = source_root.nativeBody();
    // Copy root_func.name before any LLVM operations (same heap-corruption workaround
    // as compileFunctionInternal — see comment there for details).
    const std::string root_func_name = root_func.name;
    // the owners of the functions that the module defines, taken before the lowering ends: a background compile reads
    // nothing of a Program afterwards
    std::vector<const void*> code_owners;
    code_owners.reserve(callees.size() + 1);
    code_owners.push_back(getCodeOwner(root_func));
    for (const auto& callee : callees) {
        if (callee.ir_func) {
            code_owners.push_back(getCodeOwner(*callee.ir_func));
        }
    }

    // the units released while no compile held the lock are removed before the JIT is looked up or changed
    processPendingCodeReleasesLocked();

    // Re-check under compile lock: another thread may have compiled the root function, or an earlier batch module
    // may have defined it
    {
        int rc = adoptDefinedFunction(root_func_name, code_owners.front(), error);
        if (rc) {
            return rc > 0;
        }
    }

    {
        // the rewritten root replaces root_func in the module when interprocedural rewrites apply
        size_t batch_instruction_count = rewrite_root
            ? rewrite_root->getInstructionCount()
            : root_func.getInstructionCount();
        for (const auto& callee : callees) {
            if (callee.ir_func) {
                batch_instruction_count += callee.ir_func->getInstructionCount();
            }
        }
        if (!jit_check_size_budget(root_func_name, batch_instruction_count, error)) {
            return false;
        }
        size_t batch_handler_cost = rewrite_root
            ? rewrite_root->getHandlerCostEstimate()
            : root_func.getHandlerCostEstimate();
        for (const auto& callee : callees) {
            if (callee.ir_func) {
                batch_handler_cost += callee.ir_func->getHandlerCostEstimate();
            }
        }
        if (!jit_check_handler_budget(root_func_name, batch_handler_cost, error)) {
            return false;
        }
    }

    // Create a shared LLVM context and module for the batch
    auto ctx = std::make_unique<llvm::LLVMContext>();
    auto module = std::make_unique<llvm::Module>("qore_jit_batch_" + root_func_name, *ctx);
    module->setDataLayout(jit->getDataLayout());

    std::vector<std::pair<const AbstractQoreFunctionVariant*, const QoreIRFunction*>>
        effect_functions;
    effect_functions.reserve(callees.size());
    size_t effect_function_count = 0;
    for (const auto& callee : callees) {
        if (++effect_function_count % 100 == 0
                && qore_check_cancel(nullptr, "JIT batch effect function collection")) {
            error = "cancelled during JIT batch effect function collection";
            return false;
        }
        effect_functions.emplace_back(callee.variant, callee.ir_func);
    }
    std::unordered_map<const AbstractQoreFunctionVariant*, QoreIRFunctionEffectSummary>
        effect_summaries;
    if (!qore_ir_compute_function_effect_summaries(effect_functions, effect_summaries)) {
        error = "cancelled during JIT batch function effect analysis";
        return false;
    }

    // Build the batch callee map: variant → BatchCalleeInfo
    // This tells the lowerer which CallDirect targets are in-module
    // and whether they support direct LLVM arg passing (Approach B)
    std::unordered_map<const AbstractQoreFunctionVariant*, BatchCalleeInfo> batch_callee_map;
    for (const auto& callee : callees) {
        BatchCalleeInfo info;
        info.name = callee.ir_func->name;
        info.pgm = callee.pgm;
        info.approach_b_eligible = callee.approach_b_eligible;
        info.num_params = callee.num_params;
        auto summary = effect_summaries.find(callee.variant);
        info.may_invalidate_external_caches = summary == effect_summaries.end()
            || summary->second.may_invalidate_external_caches;
        info.may_modify_runtime_locals = summary == effect_summaries.end()
            || summary->second.may_modify_runtime_locals;
        if (summary != effect_summaries.end()) {
            info.modified_runtime_locals =
                summary->second.modified_runtime_locals;
        }
        info.never_returns_nothing = summary != effect_summaries.end()
            && summary->second.never_returns_nothing;
        info.return_kind = qore_ir_get_fast_entry_return_kind(
            callee.variant, info.never_returns_nothing);
        info.capture_locals = callee.capture_locals;
        info.capture_kinds.reserve(info.capture_locals.size());
        for (size_t i = 0; i < info.capture_locals.size(); ++i) {
            if (i && !(i % 100)
                    && qore_check_cancel(nullptr,
                        "JIT batch closure capture ABI classification")) {
                error = "cancelled during JIT batch closure capture ABI classification";
                return false;
            }
            info.capture_kinds.push_back(
                qore_ir_get_scalar_local_kind(info.capture_locals[i]));
        }
        {
            const UserVariantBase* uvb = callee.variant->getUserVariantBase();
            const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
            info.param_kinds = qore_ir_get_fast_entry_param_kinds(*callee.ir_func, sig);
            info.param_rejects_nothing = qore_ir_get_fast_entry_param_rejects_nothing(sig);
            info.param_dead_value_checks = qore_ir_get_fast_entry_param_dead_value_checks(sig);
        }
        // a callee eligible for neither has no fast entry
        info.ref_fast_entry = !info.approach_b_eligible && callee.ref_fast_entry;
        if (info.ref_fast_entry) {
            qore_ir_clear_runtime_reference_param_nothing_checks(callee.variant, info);
        }
        if (info.approach_b_eligible || info.ref_fast_entry) {
            info.fast_name = callee.ir_func->name + "_fast";
        }
        batch_callee_map[callee.variant] = std::move(info);
    }
    if (!QORE_ENV_IS_SET("QORE_DISABLE_JIT_INTERPROCEDURAL_SUMMARIES")) {
        if (!qore_ir_resolve_batch_function_summaries(
                effect_functions, batch_callee_map)) {
            error = "cancelled during JIT batch function summary analysis";
            return false;
        }
        // The summaries mark a callee whose value they compute as having a fast entry, which AOT compilation
        // emits for it.  A JIT batch defines one only for a callee that collectBatchCallees() found eligible (the
        // fast entry of a callee of another Program is never used, for example), and a callee without one has no
        // fast entry name: a call to it through a fast entry would call a function that the module does not define.
        size_t eligibility_count = 0;
        for (const auto& callee : callees) {
            if (++eligibility_count % 100 == 0
                    && qore_check_cancel(nullptr, "JIT batch fast entry eligibility")) {
                error = "cancelled during JIT batch fast entry eligibility";
                return false;
            }
            if (callee.approach_b_eligible) {
                continue;
            }
            auto info_it = batch_callee_map.find(callee.variant);
            if (info_it != batch_callee_map.end()) {
                info_it->second.approach_b_eligible = false;
            }
        }
    }
    // a direct call of a callee whose body does not observe the object and class context it runs in does not switch
    // to the callee's context
    if (!QORE_ENV_IS_SET("QORE_DISABLE_JIT_CONTEXT_FREE_CALLS")) {
        qore_ir_resolve_context_free_fast_entries(effect_functions, batch_callee_map);
    }
    if (rewrite_root
            && !QORE_ENV_IS_SET("QORE_DISABLE_JIT_AGGREGATE_RETURN_PROJECTION")) {
        // Only fuse aggregate-return projections for callees in the root function's own Program (qore#8246):
        // a cross-Program callee that has approach_b_eligible for its own same-Program callers must still
        // enter its Program when called from root_func.
        const std::unordered_map<const AbstractQoreFunctionVariant*, BatchCalleeInfo>* root_proj_callees
            = &batch_callee_map;
        std::unordered_map<const AbstractQoreFunctionVariant*, BatchCalleeInfo> filtered_root_callees;
        bool has_cross_pgm_fast = false;
        for (const auto& kv : batch_callee_map) {
            if (kv.second.approach_b_eligible && (!root_func.pgm || kv.second.pgm != root_func.pgm)) {
                has_cross_pgm_fast = true;
                break;
            }
        }
        if (has_cross_pgm_fast) {
            filtered_root_callees = batch_callee_map;
            for (auto& kv : filtered_root_callees) {
                if (!root_func.pgm || kv.second.pgm != root_func.pgm) {
                    kv.second.approach_b_eligible = false;
                }
            }
            root_proj_callees = &filtered_root_callees;
        }
        size_t projections = qore_ir_fuse_batch_aggregate_return_projections(
            *rewrite_root, *root_proj_callees);
        // the projected values can show that a local that a store was taken to give a reference is given none
        if (projections) {
            rewrite_root->refineReferenceLocalsFromFacts();
        }
        size_t late_specializations = 0;
        if (projections
                && !QORE_ENV_IS_SET("QORE_DISABLE_JIT_LATE_SPECIALIZATION")) {
            constexpr size_t max_rounds = 4;
            for (size_t round = 0; round < max_rounds; ++round) {
                size_t changes = 0;
                changes += qore_ir_propagate_exact_boxed_local_facts(
                    *rewrite_root, true);
                changes += qore_ir_specialize_proven_boxed_operations(
                    *rewrite_root);
                changes += qore_ir_specialize_proven_collection_operations(
                    *rewrite_root);
                changes += qore_ir_specialize_proven_native_operations(
                    *rewrite_root);
                late_specializations += changes;
                if (!changes) {
                    break;
                }
            }
        }
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf(
                "[BG-JIT] fused %zu aggregate-return projection group(s)"
                " and applied %zu late specialization(s) in '%s'\n",
                projections, late_specializations,
                root_func_name.c_str());
        }
    }

    // Determine which callees need their bodies compiled vs just forward-declared.
    // Callees already JIT-compiled just need a declaration (LLVM will resolve the
    // existing symbol); callees not yet compiled need full lowering.
    // A callee fast entry defined by an earlier batch module is likewise only declared.
    std::unordered_set<std::string> already_compiled;
    std::unordered_set<std::string> already_defined_fast;
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        for (const auto& callee : callees) {
            if (compiled_functions.find(callee.ir_func->name) != compiled_functions.end()
                    || defined_batch_symbols.count(callee.ir_func->name)) {
                already_compiled.insert(callee.ir_func->name);
            }
            std::string fast_name = callee.ir_func->name + "_fast";
            auto fast_abi = defined_fast_entry_abi.find(fast_name);
            if (fast_abi != defined_fast_entry_abi.end()) {
                auto info_i = batch_callee_map.find(callee.variant);
                // the fast entry's signature comes from the analysis of the batch that defined it; when this
                // batch derives a different ABI for the same function, its callers must use the standard entry,
                // since the symbol cannot be defined a second time
                if (info_i != batch_callee_map.end()
                        && (info_i->second.approach_b_eligible || info_i->second.ref_fast_entry)
                        && fast_abi->second != qore_jit_fast_entry_abi_key(info_i->second)) {
                    info_i->second.approach_b_eligible = false;
                    info_i->second.ref_fast_entry = false;
                } else {
                    already_defined_fast.insert(std::move(fast_name));
                }
            }
        }
    }
    // symbols defined by this module, recorded once the module has been added to the JIT
    std::vector<std::string> new_batch_symbols;
    // the ABI of each fast entry defined by this module, recorded with its symbol
    std::vector<std::pair<std::string, std::string>> new_fast_entry_abis;
    // the call-reference adapters that the module defines (qore#5725; see lower_batch)
    std::vector<std::pair<std::string, QoreJITCallRefAdapter>> new_callref_adapters;

    // Pre-copy all callee names before any LLVM operations.
    // After addIRModule()/lookup(), LLVM 21 on Linux can corrupt adjacent heap memory
    // (specifically std::string::_M_string_length), so we capture callee names now
    // while the ir_func pointers and their name fields are guaranteed intact.
    std::vector<std::string> callee_names;
    callee_names.reserve(callees.size());
    for (const auto& callee : callees) {
        callee_names.push_back(callee.ir_func->name);
    }

    // debug information only with QORE_JIT_DEBUG_INFO set (qore#8142), the same in the size reference mode, so that
    // the reference module differs from the module only by the reductions of its size
    const bool emit_debug_info = qore_jit_emit_debug_info();

    // the lowering of the batch into a module, also in the size reference mode (see qore_jit_budget_module()):
    // returns 1 when the batch was lowered, 0 when it failed, and -1 when a member failed to lower, and the root is
    // compiled alone instead; \a syms and \a abis receive the symbols and the fast entry ABIs that the module defines
    auto lower_batch = [&](llvm::LLVMContext& lctx, llvm::Module& lmodule, bool reference,
            std::vector<std::string>& syms, std::vector<std::pair<std::string, std::string>>& abis,
            QoreIRToLLVM::SizeReductions& reductions, std::string& lerror) -> int {
        // Forward-declare all callee functions in the module so they can be referenced
        // before their bodies are lowered.  All JIT functions share the same signature:
        // uint64_t fname(ExceptionSink* xsink)
        auto* i64_ty = llvm::Type::getInt64Ty(lctx);
        auto* ptr_ty = llvm::PointerType::get(lctx, 0);
        auto* fn_type = llvm::FunctionType::get(i64_ty, {ptr_ty}, false);
        for (const auto& callee : callees) {
            llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage,
                    callee.ir_func->name, lmodule);
        }

        // Forward-declare fast entry functions for Approach B eligible callees:
        // uint64_t callee_fast(arg0, arg1, ..., ptr xsink)
        for (const auto& callee : callees) {
            auto info_it = batch_callee_map.find(callee.variant);
            if (info_it == batch_callee_map.end()
                    || (!info_it->second.approach_b_eligible && !info_it->second.ref_fast_entry)) {
                continue;
            }
            const std::vector<BatchCalleeParamKind>* param_kinds =
                info_it != batch_callee_map.end() ? &info_it->second.param_kinds : nullptr;
            auto* double_ty = llvm::Type::getDoubleTy(lctx);
            std::vector<llvm::Type*> fast_params;
            fast_params.reserve(callee.num_params + callee.capture_locals.size() + 1);
            for (unsigned i = 0; i < callee.num_params; ++i) {
                if (i && !(i % 100)
                        && qore_check_cancel(nullptr, "JIT batch fast-entry declaration parameter setup")) {
                    lerror = "cancelled during JIT batch fast-entry declaration parameter setup";
                    return 0;
                }
                BatchCalleeParamKind kind = param_kinds && i < param_kinds->size()
                    ? (*param_kinds)[i] : BatchCalleeParamKind::Boxed;
                fast_params.push_back(qore_jit_fast_entry_param_type(kind, i64_ty, double_ty));
            }
            for (size_t i = 0; i < info_it->second.capture_kinds.size(); ++i) {
                if (i && !(i % 100)
                        && qore_check_cancel(nullptr,
                            "JIT batch closure capture declaration")) {
                    lerror = "cancelled during JIT batch closure capture declaration";
                    return 0;
                }
                fast_params.push_back(qore_jit_fast_entry_param_type(
                    info_it->second.capture_kinds[i], i64_ty, double_ty));
            }
            fast_params.push_back(ptr_ty);  // xsink
            llvm::Type* fast_return_ty = i64_ty;
            if (info_it->second.return_kind == BatchCalleeReturnKind::NativeFloat) {
                fast_return_ty = double_ty;
            } else if (info_it->second.return_kind == BatchCalleeReturnKind::NativeBool) {
                fast_return_ty = llvm::Type::getInt1Ty(lctx);
            }
            auto* fast_fn_type = llvm::FunctionType::get(fast_return_ty, fast_params, false);
            std::string fast_name = callee.ir_func->name + "_fast";
            llvm::Function* fast_fn = llvm::Function::Create(fast_fn_type,
                    llvm::Function::ExternalLinkage, fast_name, lmodule);
            // Mark as InlineHint for LLVM's inliner
            fast_fn->addFnAttr(llvm::Attribute::InlineHint);
        }

        // Also forward-declare the root function
        llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage,
                root_func.name, lmodule);

        // Create shared debug info for all functions in this batch module, if debug information is emitted
        // (QORE_JIT_DEBUG_INFO, qore#8142); each lowered module has its own, also the size reference module
        llvm::DIBuilder di_builder(lmodule);
        llvm::DICompileUnit* di_cu = nullptr;
        if (emit_debug_info) {
            auto* di_file = di_builder.createFile("<jit-batch>", ".");
            di_cu = di_builder.createCompileUnit(
                llvm::dwarf::DW_LANG_lo_user, di_file, "Qore JIT Batch", false, "", 0);
            if (!lmodule.getModuleFlag("Dwarf Version")) {
                lmodule.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
            }
            if (!lmodule.getModuleFlag("Debug Info Version")) {
                lmodule.addModuleFlag(llvm::Module::Warning, "Debug Info Version",
                        llvm::DEBUG_METADATA_VERSION);
            }
        }

        auto lower_fast_entry = [&](const BatchCallee& callee, const BatchCalleeInfo& callee_info,
                llvm::Function* fast_fn) -> bool {
            const std::string& fast_name = callee_info.fast_name;
            // Build param mapping: LocalVar* → LLVM function arg value
            const UserVariantBase* uvb = callee.variant->getUserVariantBase();
            const UserSignature* sig = uvb->getUserSignature();
            std::unordered_map<const void*, llvm::Value*> param_map;
            std::unordered_map<const void*, BatchCalleeParamKind> param_kind_map;
            for (unsigned i = 0; i < callee.num_params; ++i) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, "JIT fast entry parameter mapping")) {
                    lerror = "cancelled during JIT fast entry parameter mapping";
                    return 0;
                }
                // the argument of a parameter that the caller of a reference parameter fast entry binds on the runtime
                // stack is ignored: the body reads and writes the parameter there (issue #7271)
                if (callee_info.ref_fast_entry && qore_ir_fast_entry_param_is_runtime_reference(sig->lv[i])) {
                    fast_fn->getArg(i)->setName(std::string("ref_arg") + std::to_string(i));
                    continue;
                }
                const void* key = reinterpret_cast<const void*>(sig->lv[i]);
                param_map[key] = fast_fn->getArg(i);
                param_kind_map[key] = i < callee_info.param_kinds.size()
                    ? callee_info.param_kinds[i] : BatchCalleeParamKind::Boxed;
                fast_fn->getArg(i)->setName(std::string("arg") + std::to_string(i));
            }
            for (size_t i = 0; i < callee_info.capture_locals.size(); ++i) {
                if (i && !(i % 100)
                        && qore_check_cancel(nullptr,
                            "JIT batch closure capture mapping")) {
                    lerror = "cancelled during JIT batch closure capture mapping";
                    return 0;
                }
                const void* key = reinterpret_cast<const void*>(
                    callee_info.capture_locals[i]);
                unsigned arg_index = callee.num_params + static_cast<unsigned>(i);
                param_map[key] = fast_fn->getArg(arg_index);
                param_kind_map[key] = callee_info.capture_kinds[i];
                fast_fn->getArg(arg_index)->setName(
                    std::string("capture") + std::to_string(i));
            }

            QoreIRToLLVM fast_lowering(lctx);
            fast_lowering.setSizeReferenceMode(reference);
            if (callee.deopt_counter) {
                fast_lowering.setDeoptCounter(callee.deopt_counter);
            }
            fast_lowering.setBatchCallees(&batch_callee_map);
            fast_lowering.setEmitDebugInfo(emit_debug_info);
            if (emit_debug_info) {
                fast_lowering.setSharedDebugInfo(&di_builder, di_cu);
            }
            fast_lowering.setFastEntryMode(fast_name, &param_map, &param_kind_map,
                nullptr, callee_info.return_kind, sig->getReturnTypeInfo(), sig->getParseLocation());
            if (!fast_lowering.lowerFunction(*callee.ir_func, lmodule, lerror)) {
                return false;
            }
            reductions.add(fast_lowering.getSizeReductions());
            return true;
        };

        // Lower bodies for callees that aren't already compiled
        for (const auto& callee : callees) {
            // the callee's fast entry, if this module defines it
            auto fast_info = batch_callee_map.find(callee.variant);
            const bool lower_fast = fast_info != batch_callee_map.end()
                && (fast_info->second.approach_b_eligible || fast_info->second.ref_fast_entry)
                && !already_defined_fast.count(callee.ir_func->name + "_fast");
            if (!already_compiled.count(callee.ir_func->name)) {
                // Lower standard entry (only if not already compiled)
                QoreIRToLLVM lowering(lctx);
                lowering.setSizeReferenceMode(reference);
                if (callee.deopt_counter) {
                    lowering.setDeoptCounter(callee.deopt_counter);
                }
                // Callees also get the batch map so they can call each other directly
                lowering.setBatchCallees(&batch_callee_map);
                lowering.setEmitDebugInfo(emit_debug_info);
                if (emit_debug_info) {
                    lowering.setSharedDebugInfo(&di_builder, di_cu);
                }
                // the standard entry calls the fast entry that this module defines, which has the only copy of the
                // body (qore#8304), unless their bodies differ (qore_ir_standard_entry_can_wrap_fast_entry())
                // A captured scalar can be NOTHING after a sibling closure removes it. Passing it through
                // the native capture ABI would turn that into 0, 0.0 or False before the body reads it.
                if (lower_fast
                        && std::none_of(callee.capture_locals.begin(), callee.capture_locals.end(),
                            [](const LocalVar* lv) { return lv->everDeleted(); })
                        && qore_ir_standard_entry_can_wrap_fast_entry(*callee.ir_func)) {
                    const BatchCalleeInfo& info = fast_info->second;
                    const UserSignature* sig = callee.variant->getUserVariantBase()->getUserSignature();
                    std::vector<const LocalVar*> params(sig->lv.begin(), sig->lv.begin() + callee.num_params);
                    std::unordered_set<const void*> runtime_reference_params;
                    for (unsigned i = 0; info.ref_fast_entry && i < callee.num_params; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(nullptr, "JIT standard entry wrapper parameters")) {
                            lerror = "cancelled during JIT standard entry wrapper parameters";
                            return 0;
                        }
                        if (qore_ir_fast_entry_param_is_runtime_reference(sig->lv[i])) {
                            runtime_reference_params.insert(sig->lv[i]);
                        }
                    }
                    lowering.setStandardEntryWrapper(lmodule.getFunction(callee.ir_func->name + "_fast"), params,
                        info.param_kinds, info.return_kind, &runtime_reference_params, info.capture_locals,
                        info.capture_kinds);
                }
                const bool lowered = lowering.lowerFunction(*callee.ir_func, lmodule, lerror);
                if (lowered) {
                    reductions.add(lowering.getSizeReductions());
                }
                if (!lowered) {
                    if (qore_check_cancel(nullptr, "JIT batch lowering fallback")) {
                        return 0;
                    }
                    // If a callee fails to lower, fall back to compiling root alone
                    printd(2, "QoreJIT::compileFunctionBatch() callee '%s' lowering failed: %s\n",
                        callee.ir_func->name.c_str(), lerror.c_str());
                    if (!reference && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                        qore_stderr_printf("[BG-JIT] batch member '%s' failed to lower (%s); compiling '%s' alone\n",
                            callee.ir_func->name.c_str(), lerror.c_str(), root_func_name.c_str());
                    }
                    lerror.clear();
                    return -1;
                }
            }

            if (!already_compiled.count(callee.ir_func->name)) {
                syms.push_back(callee.ir_func->name);
            }

            // Lower fast entry for Approach B eligible callees (even if standard entry
            // is already compiled) unless an earlier batch module already defined it
            if (lower_fast) {
                std::string fast_name = callee.ir_func->name + "_fast";
                llvm::Function* fast_fn = lmodule.getFunction(fast_name);
                assert(fast_fn && "fast entry function must be forward-declared");

                if (!lower_fast_entry(callee, fast_info->second, fast_fn)) {
                    if (qore_check_cancel(nullptr, "JIT batch lowering fallback")) {
                        return 0;
                    }
                    // the fast entry was declared before the batch was lowered, and the code of the other members (and
                    // the callee's own standard entry) may call it already: the module is not compiled with an entry
                    // that has no body, and the root is compiled alone instead, as when a callee fails (qore#6313)
                    printd(2, "QoreJIT::compileFunctionBatch() fast entry '%s' lowering failed: %s\n",
                        fast_name.c_str(), lerror.c_str());
                    if (!reference && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                        qore_stderr_printf("[BG-JIT] batch member '%s' failed to lower (%s); compiling '%s' alone\n",
                            fast_name.c_str(), lerror.c_str(), root_func_name.c_str());
                    }
                    lerror.clear();
                    return -1;
                } else {
                    // the ABI is recorded with the symbol only once the entry is actually defined: a later batch that
                    // finds the name skips lowering the body, so recording a failed entry would bind its callers to a
                    // symbol that was never defined
                    abis.emplace_back(fast_name, qore_jit_fast_entry_abi_key(fast_info->second));
                    syms.push_back(std::move(fast_name));
                }
            }
        }

        // Lower the root function last (can call all callees)
        {
            QoreIRToLLVM lowering(lctx);
            lowering.setSizeReferenceMode(reference);
            if (root_deopt_counter) {
                lowering.setDeoptCounter(root_deopt_counter);
            }
            lowering.setBatchCallees(&batch_callee_map);
            lowering.setEmitDebugInfo(emit_debug_info);
            if (emit_debug_info) {
                lowering.setSharedDebugInfo(&di_builder, di_cu);
            }
            if (!lowering.lowerFunction(root_func, lmodule, lerror)) {
                return 0;
            }
            reductions.add(lowering.getSizeReductions());
        }

        // A caller may request an owning entry after an earlier batch compiled the borrowing entry. Lower
        // only the missing bodies needed for those specializations. Calls of the borrowing entry still bind
        // to the earlier module. Lowering a body can request more entries for its own callees.
        std::vector<llvm::Function*> borrowed_templates;
        if (!already_defined_fast.empty()) {
            std::unordered_map<std::string, const BatchCallee*> earlier;
            size_t scanned = 0;
            for (const auto& callee : callees) {
                if (!(++scanned % 100) && qore_check_cancel(nullptr, "JIT owning entry collection")) {
                    lerror = "cancelled during JIT owning entry collection";
                    return 0;
                }
                const auto& info = batch_callee_map.at(callee.variant);
                if (info.approach_b_eligible && already_defined_fast.count(info.fast_name)) {
                    earlier.emplace(info.fast_name, &callee);
                }
            }
            for (llvm::Function& fn : lmodule) {
                if (!(++scanned % 100) && qore_check_cancel(nullptr, "JIT owning entry specialization")) {
                    lerror = "cancelled during JIT owning entry specialization";
                    return 0;
                }
                auto pos = fn.getName().rfind(QORE_OWNED_FAST_ENTRY_INFIX);
                if (!fn.isDeclaration() || pos == llvm::StringRef::npos) {
                    continue;
                }
                auto it = earlier.find(fn.getName().take_front(pos).str());
                if (it == earlier.end()) {
                    continue;
                }
                const BatchCallee& callee = *it->second;
                const auto& info = batch_callee_map.at(callee.variant);
                llvm::Function* fast_fn = lmodule.getFunction(info.fast_name);
                if (!lower_fast_entry(callee, info, fast_fn)) {
                    return 0;
                }
                borrowed_templates.push_back(fast_fn);
                earlier.erase(it);
            }
        }

        // the call-reference adapters of the callees whose fast entries the module defines, which calls through
        // references to them take (qore#5725); the eligibility reads the callees' IR, so it is decided while the
        // lowering lasts.  The size reference module has them too, so that its size is that of the code compiled; only
        // the module's own are kept
        if (!QORE_ENV_IS_SET("QORE_DISABLE_JIT_CALLREF_ENTRIES")) {
            size_t adapter_count = 0;
            for (const auto& callee : callees) {
                if (!(++adapter_count % 100) && qore_check_cancel(nullptr, "JIT call-reference adapters")) {
                    lerror = "cancelled during JIT call-reference adapter generation";
                    return 0;
                }
                auto info_it = batch_callee_map.find(callee.variant);
                if (info_it == batch_callee_map.end() || already_defined_fast.count(info_it->second.fast_name)
                        || !qore_jit_callref_entry_eligible(callee.variant, info_it->second)) {
                    continue;
                }
                llvm::Function* fast_fn = lmodule.getFunction(info_it->second.fast_name);
                if (!fast_fn || fast_fn->isDeclaration()) {
                    continue;
                }
                QoreJITCallRefAdapter adapter_info;
                llvm::Function* adapter = qore_jit_emit_callref_adapter(lmodule, info_it->second, fast_fn,
                    adapter_info, emit_debug_info ? &di_builder : nullptr, di_cu);
                if (!adapter) {
                    continue;
                }
                std::string adapter_name = adapter->getName().str();
                syms.push_back(adapter_name);
                if (!reference) {
                    adapter_info.refuses_given_args = qore_ir_fast_entry_refuses_given_args(true, callee.variant);
                    adapter_info.real_ref_params = qore_jit_callref_real_ref_params(callee.variant, info_it->second);
                    new_callref_adapters.emplace_back(std::move(adapter_name), adapter_info);
                }
            }
        }

        // Finalize shared debug info after all functions are lowered
        di_builder.finalize();
        // the owning fast entries that the materialization defines as copies of fast entries, and the templates
        // removed below, copy or remove bodies after their reductions were recorded (see qore_jit_budget_module())
        for (const llvm::Function& fn : lmodule) {
            // not a cancellation point: bounded by the functions of the module
            if (fn.isDeclaration() && fn.getName().contains(QORE_OWNED_FAST_ENTRY_INFIX)) {
                ++reductions.body_changes;
            }
        }
        reductions.body_changes += borrowed_templates.size();
        if (!QoreIRToLLVM::materializeOwnedFastEntries(lmodule, lerror)) {
            return 0;
        }
        for (size_t i = 0; i < borrowed_templates.size(); ++i) {
            if (i && !(i % 10) && qore_check_cancel(nullptr, "JIT owning entry template cleanup")) {
                lerror = "cancelled during JIT owning entry template cleanup";
                return 0;
            }
            llvm::Function* fast_fn = borrowed_templates[i];
            fast_fn->deleteBody();
            fast_fn->setSubprogram(nullptr);
        }

        return 1;
    };
    QoreIRToLLVM::SizeReductions reductions;
    {
        int rc = lower_batch(*ctx, *module, false, new_batch_symbols, new_fast_entry_abis, reductions, error);
        if (!rc) {
            return false;
        }
        if (rc < 0) {
            error.clear();
            return compileFunctionInternal(root_func, error, root_deopt_counter);
        }
    }

    // the module that the size budget is checked on, lowered while the lowering phase lasts (qore#8186); a member
    // that fails to lower in the size reference mode leaves the batch on the IR tier, as an exception there does
    // the optimization level is read from the Program while the lowering phase lasts; the size budget depends on it
    // (qore#8296)
    const int opt_level = getEffectiveJITOptLevel(root_func.pgm);

    QoreJITReferenceModule reference;
    const std::map<std::string, size_t>* budget_added = nullptr;
    const llvm::Module* budget_module = qore_jit_budget_module(root_func_name, *module, 0, opt_level, reductions,
        jit->getDataLayout(),
        [&](llvm::LLVMContext& lctx, llvm::Module& lmodule, bool ref, QoreIRToLLVM::SizeReductions& ref_reductions,
                std::string& lerror) -> bool {
            std::vector<std::string> syms;
            std::vector<std::pair<std::string, std::string>> abis;
            int rc = lower_batch(lctx, lmodule, ref, syms, abis, ref_reductions, lerror);
            if (rc < 0 && lerror.empty()) {
                lerror = "a member of the batch failed to lower";
            }
            return rc > 0;
        }, reference, budget_added, error);

    // From here on, the compile works on the self-contained module only, and a background compile can be detached by
    // the teardown of a Program that it refers to (see bgEndLowering()): nothing below reads root_func, rewrite_root,
    // the IR of the callees or any other data of a Program; callees is read only for the batch_only flags, which the
    // work owns, and the names were copied above.
    bgEndLowering();

    // a batch whose lowered code is too large to optimize and compile in a reasonable time stays on the IR tier; the
    // size is that of the code before the reductions of its size (qore_jit_budget_module(), qore#8186)
    if (!budget_module) {
        return false;
    }
    // a lower bound as in compileFunctionInternal()
    if (!jit_check_llvm_budget(root_func_name, *budget_module, opt_level, 0, budget_added,
            budget_module == module.get() && reductions.step_events != 0, error)) {
        if (over_llvm_budget) {
            *over_llvm_budget = true;
        }
        return false;
    }
    reference.module.reset();
    reference.ctx.reset();

    // Run LLVM optimization passes
    optimizeModule(*module, opt_level, bg_compile_ctx ? &bg_in_progress_detached : nullptr);
    // the float to int conversions of an x86-64 host (issue #6181); the JIT emits code for the process's target
    QoreIRToLLVM::expandFloatToIntForTarget(*module, llvm::Triple(llvm::sys::getProcessTriple()));
    // the cleanup frames as allocas, once the optimizer is done with them (qore#8380)
    if (!QoreIRToLLVM::lowerCleanupFrames(*module, error)) {
        return false;
    }
    // the addresses of the slots of the cleanup frames in the blocks that use them (qore#6299)
    QoreIRToLLVM::sinkFrameSlotAddresses(*module);

    // Dump LLVM IR if requested (after optimization)
    if (QORE_ENV_IS_SET("QORE_DUMP_LLVM_IR")) {
        qore_dump_llvm_ir([&](llvm::raw_ostream& os) {
            os << "=== LLVM IR (batch) for " << root_func_name << " ===\n";
            module->print(os, nullptr);
            os << "=== END LLVM IR ===\n";
        });
    }

    if (bgCheckDetached()) {
        error = "the compile of '" + root_func_name + "' was detached";
        return false;
    }

    // no cleanup frame is left to lower: a call of qore.frame.new would be an unresolved symbol (qore#8380)
    if (!QoreIRToLLVM::checkCleanupFramesLowered(*module, error)) {
        return false;
    }

    // every module is added with a resource tracker of its own, so that it can be removed from the JIT again, with the
    // symbols it defines and its code: by a detached compile, or when its owners are gone (qore#5772)
    llvm::orc::ResourceTrackerSP rt = jit->getMainJITDylib().createResourceTracker();
    // the functions of earlier units that the module only declares and links to, which must stay while it does
    std::vector<std::string> linked = getLinkedSymbols(*module);

    // Add the module to the JIT
    auto tsm = llvm::orc::ThreadSafeModule(std::move(module), std::move(ctx));
    auto err = jit->addIRModule(rt, std::move(tsm));
    if (err) {
        error = "failed to add batch module to JIT: " + llvm::toString(std::move(err));
        // the module was not added: a detached compile has nothing to remove
        bgBeginInstall();
        return false;
    }

    // records the symbols that the module defines, once it is certain that it stays in the JIT: a later batch only
    // declares them, as they cannot be defined a second time.  They are recorded even if the code cannot be looked up,
    // as the module stays in the JIT then.  compile_mutex is held from the addition of the module to here, and the
    // records are only read under it, so no other compile sees the module before its symbols are recorded.
    // the symbols that the unit defines and records: those of the batch, and the entries cached below
    std::vector<std::string> unit_symbols = new_batch_symbols;
    for (const auto& fast_abi : new_fast_entry_abis) {
        unit_symbols.push_back(fast_abi.first);
    }
    auto record_batch_symbols = [&]() {
        std::lock_guard<std::mutex> lock(cache_mutex);
        for (auto& name : new_batch_symbols) {
            defined_batch_symbols.insert(std::move(name));
        }
        for (auto& fast_abi : new_fast_entry_abis) {
            defined_fast_entry_abi.emplace(std::move(fast_abi.first), std::move(fast_abi.second));
        }
        // only the adapters that were looked up: a module whose code was not looked up has none to publish
        for (const auto& [name, adapter] : new_callref_adapters) {
            if (adapter.fn) {
                callref_adapters[name] = adapter;
            }
        }
    };

    if (bgCheckDetached()) {
        bgDiscardModule(rt.get(), root_func_name);
        error = "the compile of '" + root_func_name + "' was detached";
        return false;
    }

    // Look up the root function (triggers materialization/code generation)
    auto sym = jit->lookup(root_func_name);
    if (!sym) {
        error = "failed to look up compiled function '" + root_func_name + "': "
            + llvm::toString(sym.takeError());
        if (bgBeginInstall()) {
            record_batch_symbols();
            // the module stays in the JIT: its owners remove it
            addCodeUnitLocked(std::move(rt), linked, std::move(unit_symbols), code_owners);
        } else {
            bgDiscardModule(rt.get(), root_func_name);
        }
        return false;
    }
    auto root_fn_ptr = sym->toPtr<uint64_t(ExceptionSink*)>();

    if (bgCheckDetached()) {
        bgDiscardModule(rt.get(), root_func_name);
        error = "the compile of '" + root_func_name + "' was detached";
        return false;
    }

    // Look up all callee functions; they were generated with the root function, as the module is materialized as a
    // whole.  Use pre-copied callee_names (not callee.ir_func->name) as LLVM may have
    // corrupted adjacent heap memory during addIRModule()/lookup() above.
    std::vector<JitFunctionPtr> callee_fn_ptrs(callees.size(), nullptr);
    for (size_t i = 0; i < callees.size(); ++i) {
        if (callees[i].batch_only) {
            continue;
        }
        auto callee_sym = jit->lookup(callee_names[i]);
        if (!callee_sym) {
            // Non-fatal: callees that fail lookup will fall back to runtime dispatch
            printd(2, "QoreJIT::compileFunctionBatch() callee '%s' lookup failed: %s\n",
                callee_names[i].c_str(), llvm::toString(callee_sym.takeError()).c_str());
            continue;
        }
        callee_fn_ptrs[i] = callee_sym->toPtr<uint64_t(ExceptionSink*)>();
    }
    // the call-reference adapters (qore#5725); one that cannot be looked up is not published
    for (auto& [name, adapter] : new_callref_adapters) {
        auto adapter_sym = jit->lookup(name);
        if (!adapter_sym) {
            printd(2, "QoreJIT::compileFunctionBatch() call-reference adapter '%s' lookup failed: %s\n",
                name.c_str(), llvm::toString(adapter_sym.takeError()).c_str());
            continue;
        }
        adapter.fn = adapter_sym->toPtr<void*>();
    }

    if (bg_compile_ctx) {
        dbgBgHold(BgCompileHoldPoint::Commit);
    }
    // the result of a detached compile is discarded: no entry is cached or installed, and no symbol is recorded
    if (!bgBeginInstall()) {
        bgDiscardModule(rt.get(), root_func_name);
        error = "the compile of '" + root_func_name + "' was detached";
        return false;
    }
    record_batch_symbols();

    // Cache the root function and the callees
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        compiled_functions[root_func_name] = root_fn_ptr;
        for (size_t i = 0; i < callees.size(); ++i) {
            if (callee_fn_ptrs[i]) {
                compiled_functions[callee_names[i]] = callee_fn_ptrs[i];
            }
        }
    }
    unit_symbols.push_back(root_func_name);
    for (size_t i = 0; i < callees.size(); ++i) {
        if (callee_fn_ptrs[i]) {
            unit_symbols.push_back(callee_names[i]);
        }
    }
    addCodeUnitLocked(std::move(rt), linked, std::move(unit_symbols), code_owners);

    return true;
}

void QoreJIT::publishCallRefEntry(const UserVariantBase* uvb, JitFunctionPtr fn, const std::string& callee_name) {
    std::unique_ptr<QoreJITCallRefEntry> entry;
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        auto i = callref_adapters.find(callee_name + "_fast_cref");
        if (i == callref_adapters.end()) {
            return;
        }
        const QoreJITCallRefAdapter& adapter = i->second;
        assert(adapter.fn && adapter.nparams <= QORE_JIT_CALLREF_MAX_PARAMS);
        entry.reset(new QoreJITCallRefEntry);
        entry->fn = fn;
        entry->cref_fn = reinterpret_cast<QoreJITCallRefEntry::fn_t>(adapter.fn);
        entry->nparams = adapter.nparams;
        entry->ret_kind = adapter.ret_kind;
        entry->context_free_body = adapter.context_free_body;
        entry->refuses_given_args = adapter.refuses_given_args;
        entry->real_ref_params = adapter.real_ref_params;
        static_assert(sizeof(entry->kinds) == sizeof(adapter.kinds));
        memcpy(entry->kinds, adapter.kinds, sizeof(entry->kinds));
    }
    uvb->publishJITCallRefEntry(std::move(entry));
}

JitFunctionPtr QoreJIT::lookupFunction(const std::string& name) const {
    std::lock_guard<std::mutex> lock(cache_mutex);
    auto it = compiled_functions.find(name);
    if (it == compiled_functions.end()) {
        return nullptr;
    }
    return it->second;
}

bool QoreJIT::executeWithFallback(const QoreIRFunction& func, QoreValue& return_value, ExceptionSink* xsink,
        std::string& error, QoreProgram* pgm, const std::unordered_set<const LocalVar*>* pre_instantiated) {
    assert(pgm && pgm == getProgram());
    // Pre-copy name before compileFunction() — LLVM 21 corrupts adjacent heap on Linux
    const std::string func_name = func.name;
    if (compileFunction(func, error)) {
        JitFunctionPtr fn = lookupFunction(func_name);
        if (fn) {
            // Execute the JIT-compiled function
            // NOTE: Do NOT clear the runtime stack location here.
            // JIT-compiled code calls into normal Qore functions which manage
            // their own stack locations via CodeEvaluationHelper. Clearing
            // the stack breaks exception call stacks.
            uint64_t result_bits;
            try {
                result_bits = fn(xsink);
            } catch (const std::bad_alloc&) {
                // native frames were left without their cleanup: the process ends (qore#7466)
                qore_native_allocation_failure();
            }

            // Reconstruct QoreValue from NaN-boxed bits
            QoreValue result;
            std::memcpy(&result, &result_bits, sizeof(result));
            return_value = result;
            return true;
        }
    }
    // Fallback to IR interpreter
    if (deopt_policy == DeoptPolicy::DisableJit) {
        return false;
    }
    // with the Program of the function, as the callers run it with the IR interpreter (qore#9827)
    return QoreIRInterpreter::execute(func, return_value, xsink, nullptr, nullptr, nullptr,
        pre_instantiated, nullptr, nullptr, pgm);
}

void QoreJIT::setDeoptPolicy(DeoptPolicy policy) {
    deopt_policy = policy;
}

uint64_t QoreJIT::getIRThreshold() {
    return ir_threshold;
}

uint64_t QoreJIT::getJITThreshold() {
    return jit_threshold;
}

// Native compilation of exceptionally large IR functions has a poor cost/benefit ratio in a tiered
// JIT: the IR tier already executes them, while LLVM's cost grows superlinearly with function size.
// Worse, ScalarEvolution can recurse deeply enough on their control flow to overflow the background
// compiler thread's stack on platforms with small thread stacks (musl), and even an unoptimized
// native compile of such a function can stall Program teardown for minutes or exhaust the memory of
// a constrained container.  Such functions therefore stay on the IR tier.
uint64_t QoreJIT::getMaxJITHandlerCost() {
    static constinit QoreLazyValue<uint64_t> cost_setting([]() -> uint64_t {
        constexpr uint64_t default_max = 120000;
        QoreEnvironmentValue env_holder("QORE_JIT_MAX_HANDLER_COST");
        const char* env = env_holder.c_str();
        if (!env || !*env) {
            return default_max;
        }
        // only an unsigned decimal integer, as for QORE_JIT_MAX_IR_INSTRUCTIONS
        const char* start = env;
        while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r' || *start == '\v'
                || *start == '\f') {
            ++start;
        }
        if (*start < '0' || *start > '9') {
            return default_max;
        }
        char* end = nullptr;
        unsigned long long value = strtoull(start, &end, 10);
        if (!end || end == start || *end) {
            return default_max;
        }
        // 0 means "no limit"
        return static_cast<uint64_t>(value);
    });
    return cost_setting.get();
}

uint64_t QoreJIT::getMaxJITIRInstructions() {
    // function-local so the value cannot be read before its initializer runs, and is computed once
    static constinit QoreLazyValue<uint64_t> budget_setting([]() -> uint64_t {
        constexpr uint64_t default_max = 10000;
        QoreEnvironmentValue env_holder("QORE_JIT_MAX_IR_INSTRUCTIONS");
        const char* env = env_holder.c_str();
        if (!env || !*env) {
            return default_max;
        }
        // An unparsable, negative, or trailing-garbage value must not silently select a limit:
        // strtoull() skips leading whitespace and wraps a negative value to a huge limit, which
        // would disable this guard instead of ignoring the malformed setting.  Testing only the
        // first byte for '-' would therefore still admit " -1".  Accept nothing but an unsigned
        // decimal integer, after optional leading whitespace; a signed value (even "+1") is
        // treated as malformed and ignored.
        const char* start = env;
        while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r'
                || *start == '\v' || *start == '\f') {
            ++start;
        }
        if (*start < '0' || *start > '9') {
            return default_max;
        }
        char* end = nullptr;
        unsigned long long value = strtoull(start, &end, 10);
        if (!end || end == start || *end) {
            return default_max;
        }
        // 0 means "no limit"
        return static_cast<uint64_t>(value);
    });
    const uint64_t budget = budget_setting.get();
    return budget;
}

uint64_t QoreJIT::getDefaultMaxJITLLVMInstructions(int opt_level) {
    // the size of one function that compiles in about 3 s of CPU on a release build at each level (qore#8296): the
    // smaller of the sizes of the slowest kind of function on x86-64 and on aarch64, measured on the code of the size
    // reference mode with the cleanup frame of the exits in its final form (qore#8382, qore#8380; qore#8626); see
    // design/jit-compile-cost-budget.md
    switch (opt_level) {
        case 0: return 780000;
        case 1: return 103000;
        case 2: return 115000;
        default: return 112000;
    }
}

uint64_t QoreJIT::getMaxJITLLVMInstructions(int opt_level) {
    // function-local so the value cannot be read before its initializer runs, and is computed once; -1 for the
    // defaults of the optimization levels
    static constinit QoreLazyValue<int64_t> budget_setting([]() -> int64_t {
        QoreEnvironmentValue env_holder("QORE_JIT_MAX_LLVM_INSTRUCTIONS");
        const char* env = env_holder.c_str();
        if (!env || !*env) {
            // no size limit was asked for with the IR budget: none for the lowered size either
            return QoreJIT::getMaxJITIRInstructions() ? -1 : 0;
        }
        // only an unsigned decimal integer, as for QORE_JIT_MAX_IR_INSTRUCTIONS
        const char* start = env;
        while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r' || *start == '\v'
                || *start == '\f') {
            ++start;
        }
        if (*start < '0' || *start > '9') {
            return -1;
        }
        char* end = nullptr;
        unsigned long long value = strtoull(start, &end, 10);
        if (!end || end == start || *end || value > static_cast<unsigned long long>(INT64_MAX)) {
            return -1;
        }
        // 0 means "no limit"
        return static_cast<int64_t>(value);
    });
    const int64_t setting = budget_setting.get();
    return setting < 0 ? getDefaultMaxJITLLVMInstructions(opt_level) : static_cast<uint64_t>(setting);
}

//! Returns the value of the environment variable \a name, an unsigned decimal integer, or \a default_value
/** As for QORE_JIT_MAX_IR_INSTRUCTIONS: optional leading whitespace, then only decimal digits; a malformed value is
    ignored
*/
static uint64_t jit_env_unsigned(const char* name, uint64_t default_value) {
    QoreEnvironmentValue env_holder(name);
    const char* env = env_holder.c_str();
    if (!env || !*env) {
        return default_value;
    }
    const char* start = env;
    while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r' || *start == '\v' || *start == '\f') {
        ++start;
    }
    if (*start < '0' || *start > '9') {
        return default_value;
    }
    char* end = nullptr;
    unsigned long long value = strtoull(start, &end, 10);
    if (!end || end == start || *end) {
        return default_value;
    }
    return static_cast<uint64_t>(value);
}

uint64_t QoreJIT::getSplitMinIRInstructions() {
    static constinit QoreLazyValue<uint64_t> setting([]() -> uint64_t {
        // by default, the functions over the IR budget, which stay on the IR tier without the split; none without a
        // budget, as every function is compiled whole then; 0 disables the split
        const uint64_t budget = getMaxJITIRInstructions();
        return jit_env_unsigned("QORE_JIT_SPLIT_MIN_INSTS", budget ? budget + 1 : 0);
    });
    return setting.get();
}

uint64_t QoreJIT::getSplitTargetIRInstructions() {
    static constinit QoreLazyValue<uint64_t> setting([]() -> uint64_t {
        uint64_t target = jit_env_unsigned("QORE_JIT_SPLIT_TARGET_INSTS", 1500);
        return target ? target : 1500;
    });
    return setting.get();
}

uint64_t QoreJIT::getMaxSplitIRInstructions() {
    static constinit QoreLazyValue<uint64_t> setting([]() -> uint64_t {
        // 0 means no limit
        return jit_env_unsigned("QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS", 200000);
    });
    return setting.get();
}

void QoreJIT::setIRThreshold(uint64_t t) {
    ir_threshold = t;
}

void QoreJIT::setJITThreshold(uint64_t t) {
    jit_threshold = t;
}

bool QoreJIT::startBackgroundThread() {
    // Serialize worker creation with shutdown's accept-work transition and join
    // decision so a late enqueue cannot restart the worker after shutdown.
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    if (!bg_accept_work.load(std::memory_order_acquire)) {
        return false;
    }
    if (!bg_thread_running.exchange(true, std::memory_order_acq_rel)) {
        bg_thread_done.store(false, std::memory_order_relaxed);
        if (bg_compile_thread.start([this]() { bgCompileThreadLoop(); })) {
            // no thread could be created (ex: the process has reached its thread limit): the code keeps running in
            // the tier it is in, and a later promotion tries again
            bg_thread_running.store(false, std::memory_order_release);
            return false;
        }
    }
    return true;
}

int QoreLlvmCompileThread::start(std::function<void()> f) {
    assert(!started);
    fn = std::move(f);
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc) {
        return rc;
    }
    rc = pthread_attr_setstacksize(&attr, QORE_LLVM_COMPILE_STACK_SIZE);
    if (!rc) {
        // the thread can be started by a signal handler, whose thread has signals unblocked that this one must not get
        rc = q_create_native_worker(&tid, run, this, &attr);
    }
    pthread_attr_destroy(&attr);
    if (!rc) {
        started = true;
    }
    return rc;
}

void QoreLlvmCompileThread::join() {
    assert(started);
    pthread_join(tid, nullptr);
    started = false;
}

void* QoreLlvmCompileThread::run(void* arg) {
    static_cast<QoreLlvmCompileThread*>(arg)->fn();
    return nullptr;
}

void QoreJIT::releaseBgCompileWorkRefs(BgCompileWork& work) {
    for (auto* v : work.variant_refs) {
        v->deref();
    }
    work.variant_refs.clear();
    // the work no longer reads its IR (issue #6419)
    work.type_epoch_hold.release();
}

void QoreJIT::finishBgCompileWork(BgCompileWork& work) {
    // the references of a detached item were taken (and released) by the waiter that detached it
    releaseBgCompileWorkRefs(work);

    // a test stops the compile thread here (qore#7831)
    dbgBgHold(BgCompileHoldPoint::Finish);
    {
        // Clear the in-progress claim under bg_queue_mutex so a per-Program waiter
        // blocked on bg_in_progress is released as soon as this compile finishes,
        // even when other Programs' work remains in the queue.
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        // the claim is cleared here, and the work stays active until the compile lock is released (see
        // releaseBgActiveWork()), so the claim is never set while the work is no longer active: a waiter of
        // waitForBgCompileQueue() that saw no active work while the claim of a detached compile was still set
        // returned while this thread held the compile lock with bg_in_progress_detached set, which made the debug
        // counts that it allows (dbgGetDebuggerEntryCount(), dbgGetCodeUnitCount()) skip the work of the compile lock
        // (qore#7831)
        bg_in_progress = nullptr;
        bg_in_progress_pgms.clear();
        bg_in_progress_phase = BgCompilePhase::Lowering;
        bg_in_progress_detached.store(false, std::memory_order_relaxed);
    }
    // Always notify: the per-Program waiters (in-progress no longer references their Program) re-evaluate their
    // predicates here.  The work is still active: the compile thread holds the compile lock until the end of its
    // iteration, and releaseBgActiveWork() ends the work then, so that a waiter for an idle compiler (which does
    // not return while work is active) finds the compile lock free (qore#8653)
    bg_queue_empty_cv.notify_all();
    // a test stops the compile thread here, with the compile lock held and the work active (qore#8653)
    dbgBgHold(BgCompileHoldPoint::Done);
}

void QoreJIT::releaseBgActiveWork() {
    // under bg_queue_mutex, as cancelQueuedBgCompileWork() notifies: a waiter of waitForBgCompileQueue() that read
    // the active work before the decrement holds the lock until it waits, so the notification cannot come between
    // its check and its wait (qore#7831)
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    bg_active_work.fetch_sub(1, std::memory_order_acq_rel);
    bg_queue_empty_cv.notify_all();
}

void QoreJIT::cancelQueuedBgCompileWork(BgCompileWork& work) {
    // Reset the root compile state so the function can be re-submitted later if its Program outlives the reason
    // for the cancellation (a referenced callee belonging to a Program being deleted, for example)
    if (work.uvb) {
        const_cast<UserVariantBase*>(work.uvb)->jit_compile_state.store(0, std::memory_order_release);
    }
    releaseBgCompileWorkRefs(work);
    int remaining = bg_active_work.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining == 0) {
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        bg_queue_empty_cv.notify_all();
    }
}

void QoreJIT::bgEndLowering() {
    if (!bg_compile_ctx) {
        return;
    }
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    assert(bg_in_progress && bg_in_progress_phase == BgCompilePhase::Lowering);
    bg_in_progress_phase = BgCompilePhase::Llvm;
    // a Program teardown waiting for the lowering of its code detaches the compile now
    bg_queue_empty_cv.notify_all();
#ifdef DEBUG
    dbgBgHoldLocked(lock, BgCompileHoldPoint::Llvm);
#endif
}

bool QoreJIT::bgBeginInstall() {
    if (!bg_compile_ctx || bg_compile_ctx->installing) {
        return true;
    }
    if (bg_compile_ctx->discarded) {
        return false;
    }
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    assert(bg_in_progress);
    // the decision is made under bg_queue_mutex, under which a waiter detaches the compile: either the waiter
    // detaches it before (and the result is discarded), or it finds the compile installing and waits until the
    // result is published, as installing reads the variants
    if (bg_in_progress_phase == BgCompilePhase::Detached) {
        bg_compile_ctx->discarded = true;
        return false;
    }
    bg_in_progress_phase = BgCompilePhase::Installing;
    bg_compile_ctx->installing = true;
    return true;
}

bool QoreJIT::bgCheckDetached() {
    if (!bg_compile_ctx) {
        return false;
    }
    if (!bg_compile_ctx->discarded && bg_in_progress_detached.load(std::memory_order_acquire)) {
        // the detachment is final: the phase stays BgCompilePhase::Detached until the item is finished
        bg_compile_ctx->discarded = true;
    }
    return bg_compile_ctx->discarded;
}

void QoreJIT::bgDiscardModule(llvm::orc::ResourceTracker* rt, const std::string& func_name) {
    assert(bg_compile_ctx && bg_compile_ctx->discarded);
    if (!rt) {
        return;
    }
    // the module of a compile abandoned when the compiler stopped is left in place: it is removed with the engine (see
    // releaseEngine(), after shutdown() has waited for this thread), or left to the operating system in a process that
    // ends without qore_cleanup(); the tracker, when it is released, only moves the module to the default tracker of
    // its JITDylib.
    if (bg_thread_abandoned.load(std::memory_order_acquire)) {
        return;
    }
    // removes the symbols that the module defines and frees its code, which never ran: no entry point of it was
    // installed or cached, and none of its symbols was recorded, so no other code refers to it, and the functions can
    // be compiled again under the same names
    if (auto err = rt->remove()) {
        // the module stays in the JIT, unused; a later compile that defines one of its symbols fails, and that
        // function stays in the IR tier
        std::string msg = llvm::toString(std::move(err));
        printd(1, "QoreJIT::bgDiscardModule() failed to remove the module of '%s' from the JIT: %s\n",
            func_name.c_str(), msg.c_str());
    }
}

bool QoreJIT::detachInProgressLocked(BgDetachedRefs& refs) noexcept {
    assert(bg_in_progress && bg_in_progress_phase == BgCompilePhase::Llvm);
    // allocate first, so that nothing has changed if there is no memory
    try {
        refs.pgms = bg_in_progress_pgms;
        bg_detach_releases.reserve(bg_detach_releases.size() + refs.pgms.size());
    } catch (...) {
        refs.pgms.clear();
        return false;
    }
    // The compile thread does not read these members in the LLVM phase, and it reads them again only after it has
    // seen the detachment under bg_queue_mutex or through bg_in_progress_detached (acquire), which is set below
    refs.uvb = bg_in_progress->uvb;
    refs.variant_refs = std::move(bg_in_progress->variant_refs);
    bg_in_progress->variant_refs.clear();
    refs.owned_ir_func = std::move(bg_in_progress->owned_ir_func);
    bg_detach_releases.insert(bg_detach_releases.end(), refs.pgms.begin(), refs.pgms.end());
    bg_in_progress_phase = BgCompilePhase::Detached;
    bg_in_progress_detached.store(true, std::memory_order_release);
    // the references are released by releaseDetachedRefs(), or by the destructor of refs
    refs.jit = this;
    return true;
}

void QoreJIT::releaseDetachedRefs(BgDetachedRefs& refs) noexcept {
    if (!refs.jit) {
        // not detached, or released already
        return;
    }
    refs.jit = nullptr;
    // the root function can be submitted again, as when queued work is cancelled: its Program can outlive the one
    // whose teardown detached the compile.  The variant is alive: the references are released below
    if (refs.uvb) {
        const_cast<UserVariantBase*>(refs.uvb)->jit_compile_state.store(0, std::memory_order_release);
    }
    for (auto* v : refs.variant_refs) {
        v->deref();
    }
    refs.variant_refs.clear();
    refs.owned_ir_func.reset();
    endRelease(refs.pgms);
    refs.pgms.clear();
}

void QoreJIT::endRelease(const std::vector<const QoreProgram*>& pgms) noexcept {
    {
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        for (const QoreProgram* p : pgms) {
            auto i = std::find(bg_detach_releases.begin(), bg_detach_releases.end(), p);
            assert(i != bg_detach_releases.end());
            if (i != bg_detach_releases.end()) {
                bg_detach_releases.erase(i);
            }
        }
    }
    // the teardowns of the other Programs of the items wait for the release
    bg_queue_empty_cv.notify_all();
}

#ifdef DEBUG
bool QoreJIT::lockForSyncCompileForTest() {
    std::unique_lock<std::mutex> lock;
    std::string error;
    if (!lockForSyncCompile(lock, error)) {
        return false;
    }
    // released with releaseCompileLock()
    lock.release();
    setHoldsCompileLock(true);
    return true;
}

int QoreJIT::syncCompileWaitersForTest() {
    std::lock_guard<std::mutex> g(bg_queue_mutex);
    return sync_compile_waiters;
}

bool QoreJIT::dbgWaitSyncCompileWaiting(int64_t timeout_ms) {
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    return dbg_sync_compile_waiting_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this]() {
        return sync_compile_waiters > 0;
    });
}
#endif

void QoreJIT::dbgBgHold(BgCompileHoldPoint point) {
#ifdef DEBUG
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    dbgBgHoldLocked(lock, point);
#else
    (void)point;
#endif
}

#ifdef DEBUG
void QoreJIT::dbgBgHoldLocked(std::unique_lock<std::mutex>& lock, BgCompileHoldPoint point) {
    const unsigned bit = 1u << static_cast<unsigned>(point);
    if (!(dbg_bg_hold_armed & bit)) {
        return;
    }
    const std::string& func = dbg_bg_hold_func[static_cast<unsigned>(point)];
    if (!func.empty() && func != dbg_bg_in_progress_func) {
        return;
    }
    dbg_bg_hold_armed &= ~bit;
    dbg_bg_held = static_cast<int>(point);
    // the hold's Program is the held compile's from now on: the teardown of that Program orphans the compile
    dbg_bg_held_pgm = dbg_bg_hold_pgm[static_cast<unsigned>(point)];
    dbg_bg_hold_pgm[static_cast<unsigned>(point)] = nullptr;
    dbg_bg_held_orphaned = false;
    dbg_bg_hold_release = false;
    bg_queue_empty_cv.notify_all();
    // a thread held at process exit stays here, and the process ends without it (see exitQuickly()), unless
    // qore_cleanup() lets it go (see dbgReleaseBgCompileHolds()); a teardown that would wait for it lets it go if the
    // Program that armed the hold is gone (see dbgReleaseOrphanedBgCompileHold())
    bg_queue_empty_cv.wait(lock, [this]() { return dbg_bg_hold_release; });
    dbg_bg_hold_release = false;
    dbg_bg_held = -1;
    dbg_bg_held_pgm = nullptr;
    dbg_bg_held_orphaned = false;
    ++dbg_bg_hold_exits;
    bg_queue_empty_cv.notify_all();
}

bool QoreJIT::dbgHoldBgCompile(BgCompileHoldPoint point, const std::string& func, const QoreProgram* owner) {
    const unsigned bit = 1u << static_cast<unsigned>(point);
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    if (dbg_bg_hold_armed & bit) {
        return false;
    }
    dbg_bg_hold_func[static_cast<unsigned>(point)] = func;
    dbg_bg_hold_pgm[static_cast<unsigned>(point)] = owner;
    dbg_bg_hold_armed |= bit;
    return true;
}

bool QoreJIT::dbgCancelBgCompileHolds() {
    return dbgReleaseBgCompileHolds();
}

void QoreJIT::dbgTeardownBgCompileHolds(const QoreProgram* pgm) {
    for (unsigned i = 0; i < static_cast<unsigned>(BgCompileHoldPoint::Count); ++i) {
        if (dbg_bg_hold_pgm[i] == pgm) {
            // a hold that never fired: nothing of the Program can let a compile held there go any more (qore#8597)
            dbg_bg_hold_armed &= ~(1u << i);
            dbg_bg_hold_pgm[i] = nullptr;
        }
    }
    if (dbg_bg_held >= 0 && dbg_bg_held_pgm == pgm) {
        // the compile stays held, as a test can still let it go; the next wait for it lets it go
        dbg_bg_held_pgm = nullptr;
        dbg_bg_held_orphaned = true;
        // a wait that started while the Program lived lets it go now (dbgReleaseOrphanedBgCompileHold()): it is
        // woken, as the held compile notifies nothing until it is let go
        bg_queue_empty_cv.notify_all();
    }
}

void QoreJIT::dbgReleaseOrphanedBgCompileHold(bool stopping) {
    if (dbg_bg_held < 0 || dbg_bg_hold_release || (!stopping && !dbg_bg_held_orphaned)) {
        return;
    }
    dbg_bg_hold_release = true;
    bg_queue_empty_cv.notify_all();
}

void QoreJIT::dbgForceBgCompileEpochHold(const std::string& func) {
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    dbg_bg_force_epoch_hold = func;
}

bool QoreJIT::dbgWaitBgCompileHeld(BgCompileHoldPoint point, int64_t timeout_ms) {
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    return bg_queue_empty_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, point]() {
        return dbg_bg_held == static_cast<int>(point);
    });
}

bool QoreJIT::dbgReleaseBgCompileHolds() {
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    bool rv = dbg_bg_hold_armed != 0;
    dbg_bg_hold_armed = 0;
    for (const QoreProgram*& owner : dbg_bg_hold_pgm) {
        owner = nullptr;
    }
    if (dbg_bg_held >= 0 && !dbg_bg_hold_release) {
        dbg_bg_hold_release = true;
        rv = true;
    }
    bg_queue_empty_cv.notify_all();
    return rv;
}

bool QoreJIT::dbgBgCompileHeld() {
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    return dbg_bg_held >= 0;
}

bool QoreJIT::dbgBgCompileIdle() {
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    // the predicate of waitForBgCompileQueue()
    return bg_compile_queue.empty() && bg_active_work.load(std::memory_order_acquire) == 0;
}

int QoreJIT::dbgContinueBgCompile(int64_t timeout_ms) {
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    if (dbg_bg_held < 0) {
        return -1;
    }
    // the exits are counted, as the thread can be held again at the next armed point before this thread runs
    const unsigned exits = dbg_bg_hold_exits;
    dbg_bg_hold_release = true;
    bg_queue_empty_cv.notify_all();
    return bg_queue_empty_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, exits]() {
        return dbg_bg_hold_exits != exits;
    }) ? 1 : 0;
}

bool QoreJIT::dbgWaitBgCompileTeardownWaiting(int64_t timeout_ms) {
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    if (!bg_queue_empty_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this]() {
            return dbg_bg_teardown_waits > 0;
        })) {
        return false;
    }
    dbg_bg_teardown_waits = 0;
    return true;
}
#endif

void QoreJIT::bgCompileThreadLoop() {
#ifdef QORE_HAVE_GET_STACK_SIZE
    // This worker runs LLVM's optimizer, which needs QORE_LLVM_COMPILE_STACK_SIZE of stack; a
    // worker started with the platform default crashes inside ScalarEvolution on musl.  Platforms
    // report the usable size net of the guard page and TLS block, so check a lower bound well
    // above any platform default rather than the exact request; the point is to fail here on a
    // regression instead of as a SIGSEGV in LLVM frames with no qore frame beneath them.
    assert(QorePThreadAttr::getCurrentThreadStackSize() >= QORE_LLVM_COMPILE_STACK_SIZE / 2);
#endif
#ifdef QORE_HAVE_THREAD_NAME
    // a name of its own, so that the thread can be told apart from the threads that run Qore code (a test that
    // measures the CPU time that a server uses leaves out the compiles of the JIT, which tiered execution runs at
    // any time: see examples/test/TestCpuTime.qm)
    q_set_thread_name("qore-jit-bg");
#endif
    // Background worker thread loop — compiles functions while main thread executes IR
    while (bg_thread_running.load(std::memory_order_acquire)) {
        BgCompileWork work;
        {
            std::unique_lock<std::mutex> lock(bg_queue_mutex);
            // Wait for work or shutdown signal; a synchronous compile, which a thread waits for, takes compile_mutex
            // before more work of the queue is compiled (see sync_compile_waiters)
            bg_queue_cv.wait(lock, [this]() {
                return (!bg_compile_queue.empty() && !sync_compile_waiters)
                    || !bg_thread_running.load(std::memory_order_acquire);
            });
            if (bg_compile_queue.empty() || !bg_thread_running.load(std::memory_order_acquire)) {
                // Check if all work is truly complete (queue empty AND no in-progress compilations)
                if (bg_compile_queue.empty() && bg_active_work.load(std::memory_order_acquire) == 0) {
                    bg_queue_empty_cv.notify_all();
                }
                continue;  // Shutdown signal or spurious wakeup, check loop condition
            }
        }

        // Acquire compile lock (blocking is OK here — this is a dedicated background thread).  It is taken before the
        // work is claimed: a synchronous compile on another thread can hold it through a long LLVM run, and a claimed
        // work item would make the teardown of its Programs wait for that run although nothing of them was read yet.
        // Unclaimed work is still in the queue, where a teardown cancels it.
        // The work that this iteration claims stays active until the compile lock is released, so that a thread that
        // waits for an idle compiler (dbg_wait_bg_compile_idle(), waitForBgCompileQueue()) finds the lock free: it
        // is declared before the lock, so it is destroyed after it (qore#8653).  A local class has the access of the
        // member function.
        struct ActiveWorkRelease {
            QoreJIT& jit;
            bool claimed = false;
            ~ActiveWorkRelease() {
                if (claimed) {
                    jit.releaseBgActiveWork();
                }
            }
        } active_work_release{*this};
        std::unique_lock<std::mutex> compile_lock(compile_mutex);
        // the code units released while this thread holds the lock are removed before it releases it
        CompileLockScope lock_scope(*this, compile_lock);
        {
            std::unique_lock<std::mutex> lock(bg_queue_mutex);
            // once the compiler stops, the queued work is left to stopBackgroundCompiler(), which cancels it: it
            // decides whether to join this thread from the work in progress when it stops the compiler, so this
            // thread must not claim more work afterwards.  The queue can also have been emptied by a teardown while
            // this thread waited for compile_mutex.
            if (bg_compile_queue.empty() || !bg_thread_running.load(std::memory_order_acquire)) {
                if (bg_compile_queue.empty() && bg_active_work.load(std::memory_order_acquire) == 0) {
                    bg_queue_empty_cv.notify_all();
                }
                continue;
            }
            work = std::move(bg_compile_queue.front());
            bg_compile_queue.pop();
            active_work_release.claimed = true;
            // Publish the in-progress work under bg_queue_mutex (before releasing
            // it to compile) so waitForBgCompileQueue(QoreProgram*) sees the claim
            // atomically with the pop and cannot race past an in-flight compile of
            // its Program.  Cleared in finishBgCompileWork() on every exit path.
            bg_in_progress = &work;
            bg_in_progress_pgms = work.pgms;
            bg_in_progress_phase = BgCompilePhase::Lowering;
            bg_in_progress_detached.store(false, std::memory_order_relaxed);
#ifdef DEBUG
            // for the holds of tests, which can stop the compile of one function only
            try {
                const std::string& name = work.ir_func->name;
                dbg_bg_in_progress_func.assign(name, 0, name.find('@'));
            } catch (...) {
                dbg_bg_in_progress_func.clear();
            }
#endif
        }

        // Tiered execution can reach a hot function before any synchronous JIT
        // compilation has initialized LLVM.  Initialize it here so that the
        // first background promotion can make progress; otherwise enqueueing
        // rejects the work and resets the variant's compile state, causing every
        // subsequent call above the threshold to repeat batch discovery and IR
        // lowering indefinitely.
        {
            std::string init_err;
            if (!initializeLocked(init_err)) {
                if (work.uvb) {
                    UserVariantBase* mutable_uvb = const_cast<UserVariantBase*>(work.uvb);
                    mutable_uvb->jit_compile_failed.store(true, std::memory_order_release);
                    mutable_uvb->jit_compile_state.store(2, std::memory_order_release);
                }
                finishBgCompileWork(work);
                continue;
            }
        }

        dbgBgHold(BgCompileHoldPoint::Lowering);

        // Pre-copy function names before any LLVM operations.
        // LLVM 21's addIRModule()/lookup() corrupts adjacent heap memory
        // (std::string::_M_string_length) on Linux, making any post-compilation
        // access to ir_func->name crash with a multi-terabyte strlen.
        // The copies are also what is left to report a detached compile with: its IR can be freed by then.
        const std::string saved_func_name = work.ir_func->name;
        std::vector<std::string> saved_callee_names;
        if (work.has_callees) {
            saved_callee_names.reserve(work.callees.size());
            for (const auto& callee : work.callees) {
                saved_callee_names.push_back(callee.ir_func->name);
            }
        }

        std::string error;
        bool success;

        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] compiling '%s' on background thread\n", saved_func_name.c_str());
        }

        // The compile lowers the IR first, reading the data of the Programs (BgCompilePhase::Lowering), and then works
        // on the self-contained LLVM module (BgCompilePhase::Llvm), when the teardown of a Program that the work refers
        // to detaches it instead of waiting; see waitForBgCompileQueue(QoreProgram*)
        BgCompileContext ctx;
        // the compile failed because the lowered code of the whole function was over QORE_JIT_MAX_LLVM_INSTRUCTIONS
        // (qore#7994)
        bool over_llvm_budget = false;
        {
            // sets the context while the compile runs, on every exit path
            struct ContextHelper {
                BgCompileContext*& ptr;
                ContextHelper(BgCompileContext*& ptr, BgCompileContext& ctx) : ptr(ptr) {
                    ptr = &ctx;
                }
                ~ContextHelper() {
                    ptr = nullptr;
                }
            } ctx_helper(bg_compile_ctx, ctx);
            if (work.has_callees) {
                // Batch compile: root function + callees
                success = compileFunctionBatchInternal(*work.ir_func, error,
                    work.deopt_ptr, work.callees, work.owned_ir_func.get(), &over_llvm_budget);
            } else {
                // a large function is split into bounded functions first (qore#6379), in its private IR, while the
                // compile still lowers (BgCompilePhase::Lowering); one that cannot be split is compiled whole, within
                // the budgets that apply to it then
                bool split_failed = false;
                if (work.split) {
                    std::string why;
                    try {
                        if (!qore_jit_split_function(*work.owned_ir_func, why) && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                            qore_stderr_printf("[BG-JIT] did not split '%s': %s\n", saved_func_name.c_str(),
                                why.c_str());
                        }
                    } catch (const std::exception& e) {
                        // the private copy can be half transformed: it is not compiled, and the function stays on the
                        // IR tier
                        split_failed = true;
                        error = std::string("the split of the function failed: ") + e.what();
                    }
                }
                // Single-function compilation
                success = !split_failed && compileFunctionInternal(*work.ir_func, error, work.deopt_ptr, nullptr,
                    work.split ? nullptr : &over_llvm_budget);
            }
            // a compile that ended before it published or discarded its result (a failure, or a function compiled
            // already) publishes the outcome unless it was detached
            if (!ctx.installing && !ctx.discarded) {
                bgBeginInstall();
            }
        }

        if (ctx.discarded) {
            // The work was detached by the teardown of a Program that it refers to, which took its references to the
            // variants and its private IR: nothing but the members of the work that it owns is read from here on.
            // Its module was removed from the JIT, and no entry point was installed or cached.
#ifdef DEBUG
            ++dbg_bg_compile_discarded;
#endif
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] discarded the compile of '%s': a Program that it refers to was deleted\n",
                    saved_func_name.c_str());
            }
            finishBgCompileWork(work);
            continue;
        }
        // BgCompilePhase::Installing: a Program teardown waits until the work is finished
        dbgBgHold(BgCompileHoldPoint::Install);

        if (!success) {
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] failed to compile '%s': %s\n", saved_func_name.c_str(), error.c_str());
            }
            if (work.uvb) {
                UserVariantBase* mutable_uvb = const_cast<UserVariantBase*>(work.uvb);
                // the whole function over the LLVM budget: split at its next promotion attempt, once (qore#7994)
                if (over_llvm_budget && !work.split
                        && mutable_uvb->retryJITCompilationSplit(work.ir_func->nativeBody().getInstructionCount())) {
                    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                        qore_stderr_printf("[BG-JIT] '%s' is over the LLVM budget whole: it is split at its next "
                            "promotion\n", saved_func_name.c_str());
                    }
                } else {
                    mutable_uvb->jit_compile_failed.store(true, std::memory_order_release);
                    mutable_uvb->jit_compile_state.store(2, std::memory_order_release);
                }
            }
            finishBgCompileWork(work);
            continue;
        }

        // Defensive check: only process if uvb is still valid (if jit_compile_state != 1, compilation was cancelled/failed)
        const UserVariantBase* root_uvb = work.uvb;
        if (!root_uvb) {
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] work item uvb is null, skipping\n");
            }
            finishBgCompileWork(work);
            continue;
        }

        // Verify the work item is still pending by checking compile state
        int state = const_cast<UserVariantBase*>(root_uvb)->jit_compile_state.load(std::memory_order_acquire);
        if (state != 1) {
            // Compilation was cancelled, failed, or already completed
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] compilation state is %d (not pending), skipping '%s'\n", state, saved_func_name.c_str());
            }
            finishBgCompileWork(work);
            continue;
        }

        // Lookup the compiled function
        JitFunctionPtr fn = lookupFunction(saved_func_name);
        if (!fn) {
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] lookup failed for '%s'\n", saved_func_name.c_str());
            }
            // Mark as failed
            UserVariantBase* mutable_uvb = const_cast<UserVariantBase*>(root_uvb);
            mutable_uvb->jit_compile_failed.store(true, std::memory_order_release);
            mutable_uvb->jit_compile_state.store(2, std::memory_order_release);
            finishBgCompileWork(work);
            continue;
        }

        // Register the compiled function for the root uvb
        // Cast away const to set cached_jit_fn and tier
        UserVariantBase* mutable_uvb = const_cast<UserVariantBase*>(root_uvb);
        // Hand the private batch-compilation IR to the variant before the code is
        // published.  The compiled function embeds raw pointers into these
        // instructions (LValuePath step vectors, for example), so dropping the IR
        // with the work item would leave the installed code dereferencing freed
        // memory.  Earlier generations are kept too: code compiled from them may
        // still be running on another thread.  compile_mutex is held here, so the
        // append is serialised against any other background compile.
        if (work.owned_ir_func) {
            mutable_uvb->jit_owned_ir.push_back(std::move(work.owned_ir_func));
        }
        // Atomic store with release ordering ensures visibility before tier update
        mutable_uvb->cached_jit_fn.store(fn, std::memory_order_release);
        mutable_uvb->jit_compile_state.store(2, std::memory_order_relaxed);
        mutable_uvb->current_tier.store(UserVariantBase::TIER_JIT, std::memory_order_release);
        // the call-reference entry of the root, if a batch that compiled it as a callee defined its adapter
        // (qore#5725): that batch's unit stays while the root's code does, as the root is one of its owners
        publishCallRefEntry(root_uvb, fn, saved_func_name);

        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] compiled '%s' and promoted to JIT tier\n", saved_func_name.c_str());
        }

        // Register compiled function pointers for batch-compiled callees
        if (work.has_callees) {
            for (size_t i = 0; i < work.callees.size(); ++i) {
                const auto& callee = work.callees[i];
                if (callee.batch_only) {
                    continue;
                }
                JitFunctionPtr callee_fn = lookupFunction(saved_callee_names[i]);
                if (callee_fn && callee.variant) {
                    const UserVariantBase* callee_uvb = callee.variant->getUserVariantBase();
                    if (callee_uvb) {
                        UserVariantBase* mutable_callee = const_cast<UserVariantBase*>(callee_uvb);
                        mutable_callee->registerPrecompiledFunction(callee_fn);
                        // the callee's call-reference entry, if a batch module defined its adapter (qore#5725)
                        publishCallRefEntry(callee_uvb, callee_fn, saved_callee_names[i]);
                        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                            qore_stderr_printf("[BG-JIT] batch-promoted callee '%s' to JIT tier\n",
                                    saved_callee_names[i].c_str());
                        }
                    }
                }
            }
        }

        finishBgCompileWork(work);
    }
    // the thread touches nothing of the JIT or LLVM from here on; see exitQuickly()
    bg_thread_done.store(true, std::memory_order_release);
}

void QoreJIT::enqueueBgCompile(const AbstractQoreFunctionVariant* variant, const QoreIRFunction* ir_func,
        void* deopt_counter, const std::vector<BatchCallee>* callees,
        std::shared_ptr<QoreIRFunction> owned_ir_func, const std::function<void()>& queued, bool split) {
    // NOTE: callers (evalTiered) already guard with CAS 0→1 on jit_compile_state
    // so we do NOT re-check here — the state is already 1 when we're called.
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;

    // qore_cleanup() has no future execution to optimize.  Reject late work before
    // it can restart the background thread after shutdown has begun.
    if (!bg_accept_work.load(std::memory_order_acquire)
            || qore_shutdown.load(std::memory_order_acquire)
            || qore_exiting.load(std::memory_order_acquire)) {
        if (uvb) {
            const_cast<UserVariantBase*>(uvb)->jit_compile_state.store(0, std::memory_order_release);
        }
        return;
    }

    if (!uvb) {
        return;
    }

    // Ensure background thread is running.  Shutdown may have started after the
    // global exit checks above, so this is also an acceptance check.
    if (!startBackgroundThread()) {
        const_cast<UserVariantBase*>(uvb)->jit_compile_state.store(0, std::memory_order_release);
        return;
    }

    // Increment active work counter before adding to queue
    bg_active_work.fetch_add(1, std::memory_order_relaxed);

    BgCompileWork work;
    work.uvb = uvb;
    work.owned_ir_func = std::move(owned_ir_func);
    work.ir_func = work.owned_ir_func
        ? work.owned_ir_func.get() : ir_func;
    work.deopt_ptr = deopt_counter;
    // only a function compiled alone from its private IR is split
    assert(!split || (work.owned_ir_func && !callees));
    work.split = split && work.owned_ir_func && !callees;
    work.variant_refs.reserve(1 + (callees ? callees->size() : 0));
    work.variant_refs.push_back(const_cast<AbstractQoreFunctionVariant*>(variant)->ref());
    // the work is only accepted while the Programs whose code it lowers exist and do not wait for their background
    // compiles to delete their data (see qore_program_private::bg_compile_closed): the code of a Program can be called
    // by a Program sharing one of its classes in another thread while the Program is deleted.  The Programs are
    // identified by their IDs as well, as a deleted Program's address can be reused.  An IR function without a
    // Program (IR built by AOT code) belongs to the Program of its variant; work with code whose Program is unknown
    // is refused, as it could not be drained when that Program is deleted.
    std::vector<std::pair<const QoreProgram*, qore_program_id_t>> work_pgms;
    bool pgms_known = true;
    auto add_pgm = [&work, &work_pgms, &pgms_known](const QoreIRFunction* f, const AbstractQoreFunctionVariant* v) {
        const QoreProgram* p;
        qore_program_id_t id;
        if (f && f->pgm) {
            p = f->pgm;
            id = f->pgm_id;
        } else {
            // the ID is taken with the Program, as the Program is not used before it is found in the registry
            const UserVariantBase* vb = v ? v->getUserVariantBase() : nullptr;
            if (!vb || !vb->pgm || !vb->pgm_id) {
                pgms_known = false;
                return;
            }
            p = vb->pgm;
            id = vb->pgm_id;
        }
        if (std::find(work.pgms.begin(), work.pgms.end(), p) == work.pgms.end()) {
            work.pgms.push_back(p);
        }
        if (std::find(work_pgms.begin(), work_pgms.end(), std::make_pair(p, id)) == work_pgms.end()) {
            work_pgms.emplace_back(p, id);
        }
    };
    add_pgm(work.ir_func, variant);
    if (callees) {
        work.callees = *callees;
        work.has_callees = true;
        for (const auto& callee : work.callees) {
            add_pgm(callee.ir_func, callee.variant);
            if (callee.variant) {
                work.variant_refs.push_back(const_cast<AbstractQoreFunctionVariant*>(callee.variant)->ref());
            }
        }
    } else {
        work.has_callees = false;
    }

    // set if the work is refused because the compiler stops: the function can be submitted again then
    bool shutting_down = false;
    // set if all the Programs of the work are registered (none is deleted)
    [[maybe_unused]] bool registered = false;
    bool accepted = pgms_known
        && qore_program_private::runWithRegisteredPrograms(work_pgms, [&]() -> bool {
        registered = true;
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        if (!bg_accept_work.load(std::memory_order_relaxed)) {
            shutting_down = true;
            return false;
        }
        for (const auto& p : work_pgms) {
            const qore_program_private* wpp = qore_program_private::get(*const_cast<QoreProgram*>(p.first));
            // a Program rolled back refuses work until its rollback has ended: the work can be submitted again then
            if (wpp->bg_compile_closed || wpp->bg_compile_rollback) {
#ifdef DEBUG
                ++dbg_bg_compile_refused_closed;
#endif
                return false;
            }
        }
        // a specialization's IR names the types of its type arguments, which can be declarations of another Program
        // that is deleted while the work waits or is compiled; a Program's own code names its own declarations, and
        // the deletion of the Program waits for or cancels its work (issue #6419)
        bool specialized = work.ir_func && work.ir_func->hasTypeSpecialization();
        for (size_t i = 0, e = work.callees.size(); !specialized && i < e; ++i) {
            specialized = work.callees[i].ir_func && work.callees[i].ir_func->hasTypeSpecialization();
        }
#ifdef DEBUG
        // a test's hold, as the compile of a specialization makes
        if (!dbg_bg_force_epoch_hold.empty() && work.ir_func
                && !work.ir_func->name.compare(0, work.ir_func->name.find('@'), dbg_bg_force_epoch_hold)) {
            dbg_bg_force_epoch_hold.clear();
            specialized = true;
        }
#endif
        if (specialized) {
            work.type_epoch_hold.arm();
        }
        bg_compile_queue.push(std::move(work));
        return true;
    });
    if (!accepted) {
#ifdef DEBUG
        if (pgms_known && !registered) {
            // a Program of the work is deleted already
            ++dbg_bg_compile_refused_closed;
        }
#endif
        // work with code whose Program is unknown or deleted is refused for good, as is work for a function whose own
        // Program is deleted or being deleted: the function stays in its tier (state 2), as submitting it again on
        // every call would be refused in the same way (the callees of a function are collected from its IR, which
        // still calls the function of the deleted Program, so each call would lower its batch again for nothing).  A
        // function whose callee's Program is being deleted can be submitted again, as can one refused because the
        // compiler stops.
        bool final = !pgms_known || (!registered && !shutting_down);
        if (!final && !shutting_down) {
            std::vector<std::pair<const QoreProgram*, qore_program_id_t>> root_pgm(work_pgms.begin(),
                work_pgms.begin() + 1);
            final = !qore_program_private::runWithRegisteredPrograms(root_pgm, [&]() -> bool {
                std::lock_guard<std::mutex> lock(bg_queue_mutex);
                return !qore_program_private::get(*const_cast<QoreProgram*>(root_pgm[0].first))->bg_compile_closed;
            });
        }
        const_cast<UserVariantBase*>(uvb)->jit_compile_state.store(final ? 2 : 0, std::memory_order_release);
        releaseBgCompileWorkRefs(work);
        int remaining = bg_active_work.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) {
            // notified under bg_queue_mutex, as cancelQueuedBgCompileWork() does: a waiter of waitForBgCompileQueue()
            // that read the active work before the decrement holds the lock until it waits, so the notification
            // cannot come between its check and its wait (qore#7831)
            std::lock_guard<std::mutex> lock(bg_queue_mutex);
            bg_queue_empty_cv.notify_all();
        }
        return;
    }
    bg_queue_cv.notify_one();

    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[BG-JIT] enqueued compilation of '%s'\n", ir_func->name.c_str());
    }

    // the teardown of the work's Programs drains or detaches it from now on
    if (queued) {
        queued();
    }

    // The work stays on the dedicated compiler thread even in synchronous mode: it owns the LLVM
    // state, and moving compilation to this thread would change which locks are held across it.
    // Only the enqueueing thread's progress is tied to the result.
    if (syncBgCompile()) {
        waitForBgCompileQueue();
    }
}

bool QoreJIT::syncBgCompile() {
    static constinit QoreLazyValue<bool> sync_setting([]() -> bool {
        QoreEnvironmentValue env_holder("QORE_JIT_SYNC_COMPILE");
        const char* env = env_holder.c_str();
        return env && *env && strcmp(env, "0") != 0;
    });
    const bool sync = sync_setting.get();
    return sync;
}

void QoreJIT::waitForBgCompileQueue() {
    // Wait for all pending AND in-progress compilations to complete.
    // Both queue must be empty AND all active work must be done.
    std::unique_lock<std::mutex> lock(bg_queue_mutex);
    while (!bg_compile_queue.empty() || bg_active_work.load(std::memory_order_acquire) != 0) {
#ifdef DEBUG
        // a compile held by a hold whose Program is gone would be waited for for ever (qore#8597)
        dbgReleaseOrphanedBgCompileHold(false);
#endif
        bg_queue_empty_cv.wait(lock);
    }
}

bool QoreJIT::workReferencesPgm(const BgCompileWork& work, const QoreProgram* pgm) {
    // every Program whose code the work lowers is in work.pgms, as work is accepted only when each one is known
    // (see enqueueBgCompile())
    return std::find(work.pgms.begin(), work.pgms.end(), pgm) != work.pgms.end();
}

void QoreJIT::waitForBgCompileQueue(QoreProgram* pgm) {
    drainBgCompileForProgram(pgm, true);
}

void QoreJIT::drainBgCompileForRollback(QoreProgram* pgm) {
    drainBgCompileForProgram(pgm, false);
}

void QoreJIT::endBgCompileRollback(QoreProgram* pgm) noexcept {
    std::lock_guard<std::mutex> lock(bg_queue_mutex);
    qore_program_private::get(*pgm)->bg_compile_rollback = false;
}

void QoreJIT::drainBgCompileForProgram(QoreProgram* pgm, bool closing) {
    if (!pgm) {
        return;
    }
    // Cancel still-queued compiles that reference this Program's IR (the Program
    // is being destroyed; compiling its IR would be pointless and would read
    // soon-to-be-freed program data), and wait for an in-progress compile that
    // references it only while that compile reads Program data.  Compiles belonging
    // to other Programs stay queued and running, so Program teardown is not
    // serialized behind the whole global queue.
    std::vector<BgCompileWork> cancelled;
    // the Programs of the cancelled items, listed in bg_detach_releases while their references are released
    std::vector<const QoreProgram*> cancelled_pgms;
    {
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        if (closing) {
            // no work referring to the Program is accepted from now on (see enqueueBgCompile())
            qore_program_private::get(*pgm)->bg_compile_closed = true;
#ifdef DEBUG
            // the debug holds that the Program armed cannot be let go by it any more (qore#8597)
            dbgTeardownBgCompileHolds(pgm);
#endif
        } else {
            // no work referring to the Program is accepted until the rollback has ended (endBgCompileRollback())
            qore_program_private::get(*pgm)->bg_compile_rollback = true;
        }
        if (!bg_compile_queue.empty()) {
            std::queue<BgCompileWork> kept;
            while (!bg_compile_queue.empty()) {
                BgCompileWork w = std::move(bg_compile_queue.front());
                bg_compile_queue.pop();
                if (workReferencesPgm(w, pgm)) {
                    cancelled_pgms.insert(cancelled_pgms.end(), w.pgms.begin(), w.pgms.end());
                    cancelled.push_back(std::move(w));
                } else {
                    kept.push(std::move(w));
                }
            }
            bg_compile_queue = std::move(kept);
        }
        // the release below can destroy variants of the other Programs of the cancelled items: their teardowns wait
        // for it (see bg_detach_releases)
        bg_detach_releases.insert(bg_detach_releases.end(), cancelled_pgms.begin(), cancelled_pgms.end());
    }
    // Release refs (which may destroy the now-orphaned variants) outside the lock; nothing is waited for here
    if (!cancelled.empty()) {
        for (auto& w : cancelled) {
            cancelQueuedBgCompileWork(w);
        }
        endRelease(cancelled_pgms);
    }

    BgDetachedRefs detached;
    {
        std::unique_lock<std::mutex> lock(bg_queue_mutex);
        // The bg thread changes the phase of the in-progress compile and clears bg_in_progress under bg_queue_mutex
        // and notifies, and it does not hold bg_queue_mutex while compiling, so this cannot deadlock.
#ifdef DEBUG
        bool noted_wait = false;
#endif
        while (true) {
            // the copy taken at the claim is used: the item itself can have been released already
            bool in_progress = bg_in_progress
                && std::find(bg_in_progress_pgms.begin(), bg_in_progress_pgms.end(), pgm)
                    != bg_in_progress_pgms.end();
            // the references of an item detached or cancelled by the teardown of another Program can be released
            // right now, which can destroy this Program's variants: they are released while this Program exists
            bool releasing = std::find(bg_detach_releases.begin(), bg_detach_releases.end(), pgm)
                != bg_detach_releases.end();
            if (!releasing) {
                // a compile detached by another teardown reads nothing of this Program any more
                if (!in_progress || bg_in_progress_phase == BgCompilePhase::Detached) {
                    break;
                }
                // a compile in the LLVM phase reads no Program data, and can take without bound: it is detached, and
                // its result is discarded when that phase ends
                if (bg_in_progress_phase == BgCompilePhase::Llvm && detachInProgressLocked(detached)) {
                    break;
                }
            }
            // the compile is lowering the IR (BgCompilePhase::Lowering) or publishing its result
            // (BgCompilePhase::Installing), or another teardown releases the references of an item
#ifdef DEBUG
            if (!noted_wait) {
                // notified once per call, as each waiter that notifies would wake the others again
                noted_wait = true;
                ++dbg_bg_teardown_waits;
                bg_queue_empty_cv.notify_all();
            }
            // a compile held by a hold whose Program is gone would be waited for for ever (qore#8597)
            dbgReleaseOrphanedBgCompileHold(false);
#endif
            bg_queue_empty_cv.wait(lock);
        }
    }
    if (detached.jit) {
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] detached an in-progress compile from a Program being deleted\n");
        }
        // released here, while this Program exists, as the compile thread released them before it finished
        releaseDetachedRefs(detached);
    }
}

void QoreJIT::stopBackgroundCompiler() {
    // Ensure background thread is stopped BEFORE Programs or functions are destroyed.
    bool was_running;
    // true if the compile thread runs a detached compile in LLVM, and is not joined
    bool abandon = false;
    BgDetachedRefs detached;
    {
        // Serialize the shutdown transition with worker startup and queue insertion.
        std::unique_lock<std::mutex> lock(bg_queue_mutex);
        bg_accept_work.store(false, std::memory_order_release);
        was_running = bg_thread_running.exchange(false, std::memory_order_acq_rel);
        // The compile in progress is awaited while it reads Program data, as a Program teardown waits for it (see
        // waitForBgCompileQueue(QoreProgram*)).  One in the LLVM phase, which can take without bound, is detached
        // instead, and its thread is not joined: the process can exit while LLVM runs.  The thread claims no more
        // work once bg_thread_running is false, so a thread that is not abandoned here ends after the compile that
        // this waits for.
        while (bg_in_progress) {
            if (bg_in_progress_phase == BgCompilePhase::Detached) {
                abandon = true;
                break;
            }
            if (bg_in_progress_phase == BgCompilePhase::Llvm && detachInProgressLocked(detached)) {
                abandon = true;
                break;
            }
#ifdef DEBUG
            // no Qore thread runs any more to let a held compile go: it would be waited for for ever (qore#8597)
            dbgReleaseOrphanedBgCompileHold(true);
#endif
            bg_queue_empty_cv.wait(lock);
        }
#ifdef DEBUG
        // a compile held at the end of its iteration (BgCompileHoldPoint::Done) is no compile in progress any more, so
        // the loop above does not see it: it is let go here, as the thread is joined below (qore#8653)
        dbgReleaseOrphanedBgCompileHold(true);
#endif
        if (abandon) {
            bg_thread_abandoned.store(true, std::memory_order_release);
        }
    }
    if (was_running) {
        // Signal the thread to wake up and exit
        bg_queue_cv.notify_one();
        // The thread of an abandoned compile is in LLVM, which cannot be interrupted, for a compile whose result is
        // discarded.  It is not joined here, so that the teardown of qore_cleanup() goes on while LLVM finishes: the
        // detached compile skips the optional passes and ends before its code generation (see bgCheckDetached()), and
        // the thread finishes the work without touching the JIT (see bgDiscardModule()) and ends.  shutdown(), at the
        // end of qore_cleanup(), joins it before it releases the JIT (issue #6296).  A process that ends without
        // qore_cleanup() must not destroy LLVM's static objects while it runs: it ends with _exit() if it still runs at
        // the end (see exitQuickly()), or the atexit() handler of the library joins it (see
        // joinAbandonedCompileThread()).
        if (!abandon && bg_compile_thread.joinable()) {
            // Join the background thread (it should exit quickly since bg_thread_running is false)
            bg_compile_thread.join();
        }
    }
    if (detached.jit) {
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] detached an in-progress compile at shutdown\n");
        }
        releaseDetachedRefs(detached);
    }

    // Pending tier promotions have no value once global shutdown begins.  Do not
    // move LLVM compilation from the dedicated worker to this thread: doing so can
    // race process-wide LLVM teardown and has caused instruction-selection failures
    // during direct process exit.  Cancel queued work and release its owning
    // references instead.
    size_t cancelled_count = 0;
    while (true) {
        BgCompileWork work;
        {
            std::lock_guard<std::mutex> lock(bg_queue_mutex);
            if (bg_compile_queue.empty()) {
                break;
            }
            work = std::move(bg_compile_queue.front());
            bg_compile_queue.pop();
        }

        cancelQueuedBgCompileWork(work);
        ++cancelled_count;
    }
    if (cancelled_count && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[BG-JIT] cancelled %zu pending compilation%s at shutdown\n",
            cancelled_count, cancelled_count == 1 ? "" : "s");
    }
}

bool qore_jit_exit_quickly() {
    return QoreJIT::exitQuickly();
}

bool QoreJIT::exitQuickly() {
    // the singleton is created when the library is initialized; nothing is compiled without it
    QoreJIT* jit = qore_jit_singleton;
    if (!jit || !jit->bg_thread_abandoned.load(std::memory_order_acquire)) {
        return false;
    }
    if (!jit->bg_thread_done.load(std::memory_order_acquire)) {
        // the abandoned compile still runs in LLVM (in a process that did not call qore_cleanup(), whose shutdown()
        // waits for it): exit() would destroy LLVM's static objects under it
        return true;
    }
    // the thread has left its loop and only ends now; once it is joined, exit() can run as usual
    jit->joinAbandonedCompileThread();
    return false;
}

void QoreJIT::joinAbandonedCompileThread() {
    // called by the exiting thread only, after stopBackgroundCompiler(), which no longer starts or joins the thread
    if (bg_thread_abandoned.load(std::memory_order_acquire) && bg_compile_thread.joinable()) {
#ifdef DEBUG
        dbgExitIfAbandonedCompileHeld();
#endif
        bg_compile_thread.join();
    }
}

#ifdef DEBUG
void QoreJIT::dbgExitIfAbandonedCompileHeld() noexcept {
    int held_at;
    try {
        std::lock_guard<std::mutex> lock(bg_queue_mutex);
        // a thread that was let go (dbgReleaseBgCompileHolds(), dbgContinueBgCompile()) leaves the hold point
        held_at = dbg_bg_hold_release ? -1 : dbg_bg_held;
    } catch (...) {
        // the state cannot be read: the join is made as without the test hook
        return;
    }
    if (held_at < 0) {
        return;
    }
    // the names of the hold points, as dbg_hold_bg_compile() takes them
    static const char* const hold_point_names[] = {"lowering", "llvm", "commit", "install", "finish", "done"};
    static_assert(sizeof(hold_point_names) / sizeof(hold_point_names[0])
        == static_cast<size_t>(BgCompileHoldPoint::Count), "a hold point has no name");
    const char* point = static_cast<size_t>(held_at) < sizeof(hold_point_names) / sizeof(hold_point_names[0])
        ? hold_point_names[held_at] : "unknown";
    // the compile stays held, so the join would never return and the process would hang without a sign of why: a
    // process that ends with exit() without qore_cleanup(), whose shutdown() lets a held compile go (issue #6296)
    qore_stderr_printf("QORE-DEBUG: exit() with an abandoned compile held at debug hold point \"%s\": call "
        "qore_cleanup() before the process exits\n", point);
    qore_flush_streams_at_exit();
    _exit(QORE_JIT_DBG_HELD_AT_EXIT_STATUS);
}
#endif

void QoreJIT::shutdown() {
    stopBackgroundCompiler();

    // A detached compile can still be running in LLVM on the abandoned compile thread, which holds compile_mutex and
    // uses the LLJIT's ExecutionSession, which cannot be destroyed under it: it is waited for first
    bool waited = finishDetachedCompile();
    releaseEngine();
    if (waited && QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[BG-JIT] released the JIT in shutdown() after the abandoned compile ended\n");
    }
}

bool QoreJIT::finishDetachedCompile() {
    if (!bg_thread_abandoned.load(std::memory_order_acquire)) {
        return false;
    }
    // The compile skips the optional passes and ends before its code generation (see stopBackgroundCompiler()), so it
    // is waited for: when qore_cleanup() returns, no compile is in LLVM, and the process can exit, also by returning
    // from main(), without exit() destroying LLVM's static objects under a compile (issue #6296).
#ifdef DEBUG
    // stopping the compiler is a point where a compile ends: a compile held by a test is let go
    dbgReleaseBgCompileHolds();
#endif
    joinAbandonedCompileThread();
    if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
        qore_stderr_printf("[BG-JIT] waited for the abandoned compile in qore_cleanup()\n");
    }
    return true;
}

void QoreJIT::releaseEngine() {
    // Release LLVM only after every function that can hold a published entry point is gone.
    // Acquiring compile_mutex also documents and enforces serialization with compilation even if
    // shutdown() is called independently of the normal two-phase qore_cleanup() path.
    std::lock_guard<std::mutex> compile_lock(compile_mutex);
    {
        // the code units go with the JIT: their trackers are released before the ExecutionSession that they belong to
        // is destroyed, and are kept as the JIT is when its LLVM objects can be inconsistent
        std::lock_guard<std::mutex> lock(cache_mutex);
        for (CodeUnit* unit : code_units) {
            if (unusable_after_fork && unit->rt) {
                unit->rt->Retain();
            }
            delete unit;
        }
        while (kept_units) {
            CodeUnit* unit = kept_units;
            kept_units = unit->kept_next;
            if (unusable_after_fork && unit->rt) {
                unit->rt->Retain();
            }
            delete unit;
        }
        symbol_units.clear();
        owner_units.clear();
        pending_unit_unrefs.clear();
        code_units.clear();
    }
    if (unusable_after_fork) {
        // in a child process created with fork() while another thread of the parent was compiling, the LLVM
        // objects can be inconsistent, so they are not destroyed; the process is exiting
        (void)jit.release();
    } else {
        jit.reset();
    }
    symbols_registered = false;
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        compiled_functions.clear();
        defined_batch_symbols.clear();
        defined_fast_entry_abi.clear();
    }
    init_success = false;
}

void QoreJIT::forkChild(bool compile_lock_acquired) noexcept {
    // runs in the child process in its only thread, with no lock held; cache_mutex, bg_queue_mutex and its
    // conditions are already initialized again
    if (!compile_lock_acquired) {
        // another thread of the parent was compiling or initializing LLVM: the LLVM objects that it was changing can
        // be inconsistent, so nothing is compiled in the child, and the code runs in the IR tier; compiled code and
        // the caches stay valid, since they are only changed under cache_mutex
        unusable_after_fork = true;
        init_done = true;
        init_success = false;
        try {
            init_error = "the JIT is not available in a child process created with fork() while another thread was "
                "compiling";
        } catch (...) {
            // the error message stays empty; the JIT is still disabled
        }
    }
    // the background compile thread does not exist in the child; it is started again with the next background
    // compilation.  The work it had taken from the queue is lost with it: the function stays in the tier it is in.
    bg_thread_running.store(false, std::memory_order_relaxed);
    bg_compile_thread.abandonAfterFork();
    // the epoch hold of the work that the thread was compiling is released: the work is never finished in the child,
    // so the hold would keep everything retired since its epoch from being freed there (qore#7549); the work is in the
    // copy of the thread's stack, and the hold's registry was handled before (its fork handler has a higher rank)
    if (bg_in_progress) {
        bg_in_progress->type_epoch_hold.abandonAfterFork();
    }
    bg_in_progress = nullptr;
    bg_in_progress_pgms.clear();
    bg_in_progress_phase = BgCompilePhase::Lowering;
    bg_in_progress_detached.store(false, std::memory_order_relaxed);
    // a thread that released the references of a detached compile does not exist in the child either
    bg_detach_releases.clear();
    // and neither does a thread that waited for compile_mutex for a synchronous compile
    sync_compile_waiters = 0;
    bg_thread_abandoned.store(false, std::memory_order_relaxed);
    bg_thread_done.store(false, std::memory_order_relaxed);
    // it pointed at the stack of the compile thread, which does not exist in the child
    bg_compile_ctx = nullptr;
#ifdef DEBUG
    dbg_bg_hold_armed = 0;
    dbg_bg_held = -1;
    dbg_bg_hold_release = false;
    dbg_bg_teardown_waits = 0;
    dbg_bg_force_epoch_hold.clear();
    for (const QoreProgram*& owner : dbg_bg_hold_pgm) {
        owner = nullptr;
    }
    dbg_bg_held_pgm = nullptr;
    dbg_bg_held_orphaned = false;
#endif
    // only the queued work is pending in the child
    bg_active_work.store(static_cast<int>(bg_compile_queue.size()), std::memory_order_relaxed);
}

bool QoreJIT::tryAcquireCompileLock() {
    if (!compile_mutex.try_lock()) {
        return false;
    }
    setHoldsCompileLock(true);
    return true;
}

void QoreJIT::releaseCompileLock() {
    // the code units released while the lock was held are removed before it is released
    processPendingCodeReleasesLocked();
    setHoldsCompileLock(false);
    compile_mutex.unlock();
    processPendingCodeReleasesAfterUnlock();
}
