/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreIRToLLVMOwnedEntries.cpp

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

// The AOT fast entries that take their arguments over (issue #6105): the decisions of the calls and the copies of the
// entries, in a unit of its own outside the single compilation unit of libqore (which is at GCC's inline growth
// limit, qore#6494), compiled with hidden visibility: the copy of a function (llvm::CloneFunction()) instantiates LLVM
// templates (llvm::ValueMap) that would otherwise be exported from libqore, which changes the dynamic symbol lookups
// of every process that loads it

#include "qore/intern/QoreJITIncludes.h"
#include "qore/intern/QoreIRToLLVM.h"
#include "qore/intern/QoreIRFrameCheck.h"
#include "qore/intern/QoreValueEncoding.h"

#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Utils/Cloning.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

// documented in QoreIRToLLVM.h
bool QoreIRToLLVM::materializeOwnedFastEntries(llvm::Module& module, std::string& error) {
    std::vector<llvm::Function*> decls;
    for (llvm::Function& f : module) {
        // not a cancellation point: this only collects pointers, bounded by the module's size
        if (f.isDeclaration() && f.getName().contains(QORE_OWNED_FAST_ENTRY_INFIX)) {
            decls.push_back(&f);
        }
    }
    for (llvm::Function* decl : decls) {
        llvm::StringRef name = decl->getName();
        size_t pos = name.rfind(QORE_OWNED_FAST_ENTRY_INFIX);
        llvm::StringRef mask = name.substr(pos + strlen(QORE_OWNED_FAST_ENTRY_INFIX));
        llvm::Function* fast_fn = module.getFunction(name.substr(0, pos));
        if (!fast_fn || fast_fn->isDeclaration() || fast_fn->getFunctionType() != decl->getFunctionType()
                || mask.size() > fast_fn->arg_size()) {
            error = "internal error: the fast entry of '" + name.str() + "' is not defined in the module";
            return false;
        }
        llvm::ValueToValueMapTy vmap;
        llvm::Function* owned = llvm::CloneFunction(fast_fn, vmap);
        // the references that the prologue takes to the arguments that the callers hand over
        std::vector<bool> taken(mask.size(), false);
        std::vector<llvm::Instruction*> erase;
        for (llvm::BasicBlock& bb : *owned) {
            for (llvm::Instruction& inst : bb) {
                if (!inst.getMetadata(QORE_FAST_ENTRY_ARG_REF_MD)) {
                    continue;
                }
                auto* call = llvm::cast<llvm::CallInst>(&inst);
                auto* arg = llvm::dyn_cast<llvm::Argument>(call->getArgOperand(0));
                assert(arg);
                if (arg && arg->getArgNo() < mask.size() && mask[arg->getArgNo()] == '1') {
                    assert(!taken[arg->getArgNo()]);
                    taken[arg->getArgNo()] = true;
                    erase.push_back(call);
                }
            }
        }
        // an argument that the call hands over and to which the prologue takes no reference (a parameter that the
        // body does not use, or that it borrows) is released by the call when it returns, as the call releases the
        // argument of the fast entry
        std::string taken_mask(mask.size(), '0');
        std::vector<unsigned> release_after;
        for (size_t i = 0; i < mask.size(); ++i) {
            if (taken[i]) {
                taken_mask[i] = '1';
            } else if (mask[i] == '1') {
                release_after.push_back(static_cast<unsigned>(i));
            }
        }
        if (!release_after.empty()) {
            llvm::FunctionCallee decref = module.getOrInsertFunction("qore_rt_decref",
                llvm::FunctionType::get(llvm::Type::getVoidTy(module.getContext()),
                    {llvm::Type::getInt64Ty(module.getContext()), llvm::PointerType::getUnqual(module.getContext())},
                    false));
            std::vector<llvm::CallInst*> calls;
            for (llvm::User* user : decl->users()) {
                auto* call = llvm::dyn_cast<llvm::CallInst>(user);
                if (!call || call->getCalledOperand() != decl) {
                    owned->eraseFromParent();
                    error = "internal error: '" + name.str() + "' is used other than by a call";
                    return false;
                }
                calls.push_back(call);
            }
            for (llvm::CallInst* call : calls) {
                llvm::IRBuilder<> b(call->getNextNode());
                // the ExceptionSink is the last argument of a fast entry
                llvm::Value* xsink = call->getArgOperand(call->arg_size() - 1);
                for (unsigned i : release_after) {
                    b.CreateCall(decref, {call->getArgOperand(i), xsink});
                }
            }
        }
        for (llvm::Instruction* inst : erase) {
            inst->eraseFromParent();
        }
        // Two-body generic T/*T dispatch (qore#10312): if this owned fast entry dispatches a reference call
        // before the prologue, pass ownership of the `taken` arguments into the slow path so temporaries are
        // released once and at the write (matching ast):
        // - AOT: clone `<fast_name>.ref_slow` with the same `taken` mask and redirect the call to it.
        // - JIT: pass the `taken` bitmask in `owned_mask` (arg 3) of `qore_rt_exec_ir_generic_ref_fast()`.
        if (std::find(taken.begin(), taken.end(), true) != taken.end()) {
            const std::string slow_name = fast_fn->getName().str() + ".ref_slow";
            uint64_t owned_bitmask = 0;
            // JIT refuses > 64 params in QoreIRToLLVM.cpp; this guard is only needed for AOT (qcc),
            // which uses taken_mask instead of owned_mask.
            for (size_t i = 0; i < taken.size() && i < 64; ++i) {
                if (taken[i]) {
                    owned_bitmask |= (1ULL << i);
                }
            }
            for (llvm::BasicBlock& bb : *owned) {
                for (llvm::Instruction& inst : bb) {
                    auto* call = llvm::dyn_cast<llvm::CallInst>(&inst);
                    if (!call) {
                        continue;
                    }
                    llvm::Function* callee = call->getCalledFunction();
                    if (!callee) {
                        continue;
                    }
                    if (callee->getName() == "qore_rt_exec_ir_generic_ref_fast" && call->arg_size() == 5) {
                        call->setArgOperand(3, llvm::ConstantInt::get(
                            llvm::Type::getInt64Ty(module.getContext()), owned_bitmask));
                    } else if (callee->getName() == slow_name && !callee->isDeclaration()) {
                        const std::string owned_slow_name = slow_name + QORE_OWNED_FAST_ENTRY_INFIX + taken_mask;
                        llvm::Function* owned_slow = module.getFunction(owned_slow_name);
                        if (!owned_slow) {
                            llvm::ValueToValueMapTy slow_vmap;
                            owned_slow = llvm::CloneFunction(callee, slow_vmap);
                            std::vector<llvm::Instruction*> slow_erase;
                            for (llvm::BasicBlock& sbb : *owned_slow) {
                                for (llvm::Instruction& sinst : sbb) {
                                    if (!sinst.getMetadata(QORE_FAST_ENTRY_ARG_REF_MD)) {
                                        continue;
                                    }
                                    auto* scall = llvm::cast<llvm::CallInst>(&sinst);
                                    auto* sarg = llvm::dyn_cast<llvm::Argument>(scall->getArgOperand(0));
                                    if (sarg && sarg->getArgNo() < taken.size() && taken[sarg->getArgNo()]) {
                                        slow_erase.push_back(scall);
                                    }
                                }
                            }
                            assert(slow_erase.size() == static_cast<size_t>(std::count(taken.begin(), taken.end(), true)));
                            for (llvm::Instruction* sinst : slow_erase) {
                                sinst->eraseFromParent();
                            }
                            std::vector<llvm::ReturnInst*> slow_early_exits;
                            for (llvm::BasicBlock& sbb : *owned_slow) {
                                auto* sret = llvm::dyn_cast_or_null<llvm::ReturnInst>(qoreGetTerminator(sbb));
                                if (sret && sret->getMetadata(QORE_FAST_ENTRY_EARLY_EXIT_MD)) {
                                    slow_early_exits.push_back(sret);
                                }
                            }
                            if (!slow_early_exits.empty()) {
                                llvm::FunctionCallee decref = module.getOrInsertFunction("qore_rt_decref",
                                    llvm::FunctionType::get(llvm::Type::getVoidTy(module.getContext()),
                                        {llvm::Type::getInt64Ty(module.getContext()),
                                         llvm::PointerType::getUnqual(module.getContext())}, false));
                                llvm::Value* sxsink = owned_slow->getArg(owned_slow->arg_size() - 1);
                                for (llvm::ReturnInst* sret : slow_early_exits) {
                                    llvm::IRBuilder<> sb(sret);
                                    for (size_t i = 0; i < taken.size(); ++i) {
                                        if (taken[i]) {
                                            sb.CreateCall(decref, {owned_slow->getArg(static_cast<unsigned>(i)), sxsink});
                                        }
                                    }
                                }
                            }
                            owned_slow->setName(owned_slow_name);
                            owned_slow->setLinkage(llvm::Function::InternalLinkage);
                            owned_slow->addFnAttr(llvm::Attribute::NoInline);
                            owned_slow->addFnAttr(llvm::Attribute::Cold);
                            for (size_t i = 0; i < taken_mask.size(); ++i) {
                                if (taken_mask[i] == '1') {
                                    owned_slow->addParamAttr(static_cast<unsigned>(i),
                                        llvm::Attribute::get(owned_slow->getContext(), QORE_OWNED_FAST_ENTRY_ARG_ATTR));
                                }
                            }
#ifdef DEBUG
                            assert(!llvm::verifyFunction(*owned_slow, &llvm::errs()));
#endif
                        }
                        call->setCalledFunction(owned_slow);
                    }
                }
            }
        }
        // the returns before the prologue acquires the parameters (the stack check and the debugger entry): the copy
        // owns the arguments whose references it takes over from its start, and releases them there
        {
            std::vector<llvm::ReturnInst*> early_exits;
            for (llvm::BasicBlock& bb : *owned) {
                auto* ret = llvm::dyn_cast_or_null<llvm::ReturnInst>(qoreGetTerminator(bb));
                if (ret && ret->getMetadata(QORE_FAST_ENTRY_EARLY_EXIT_MD)) {
                    early_exits.push_back(ret);
                }
            }
            if (!early_exits.empty() && std::find(taken.begin(), taken.end(), true) != taken.end()) {
                llvm::FunctionCallee decref = module.getOrInsertFunction("qore_rt_decref",
                    llvm::FunctionType::get(llvm::Type::getVoidTy(module.getContext()),
                        {llvm::Type::getInt64Ty(module.getContext()),
                         llvm::PointerType::getUnqual(module.getContext())}, false));
                // the ExceptionSink is the last argument of a fast entry
                llvm::Value* xsink = owned->getArg(owned->arg_size() - 1);
                for (llvm::ReturnInst* ret : early_exits) {
                    llvm::IRBuilder<> b(ret);
                    for (size_t i = 0; i < taken.size(); ++i) {
                        if (taken[i]) {
                            b.CreateCall(decref, {owned->getArg(static_cast<unsigned>(i)), xsink});
                        }
                    }
                }
            }
        }
        std::string owned_name = name.str();
        decl->replaceAllUsesWith(owned);
        decl->eraseFromParent();
        owned->setName(owned_name);
        owned->setLinkage(llvm::Function::InternalLinkage);
        // the arguments that the copy owns, which the thunk of a large frame releases if it does not call the code
        // (QoreIRFrameCheck); each is marked itself, as the optimization can remove arguments before it (qore#7072)
        for (size_t i = 0; i < taken_mask.size(); ++i) {
            if (taken_mask[i] == '1') {
                owned->addParamAttr(static_cast<unsigned>(i),
                    llvm::Attribute::get(owned->getContext(), QORE_OWNED_FAST_ENTRY_ARG_ATTR));
            }
        }
#ifdef DEBUG
        // the module was verified before the copies were made
        assert(!llvm::verifyFunction(*owned, &llvm::errs()));
#endif
    }
    return true;
}

//! Returns true if the fast entry of \a info takes a reference of its own to its argument \a i when it is entered
/** The rule of the prologue of a fast entry (QoreIRToLLVM::preCreateLocalAllocas(), the reference marked with
    QORE_FAST_ENTRY_ARG_REF_MD): a boxed parameter that is not borrowed (BatchCalleeInfo::param_noescape, the borrowed
    parameters of the AOT fast entries in QoreAOT.cpp), or that is borrowed but strips the complex type of its
    argument (a parameter of the type `any`) or is an object parameter; a borrowed parameter of a plain container type
    takes none (its copy, if the argument has a complex type, is made by qore_rt_strip_plain_borrowed_param() and owned
    by the entry); a parameter of a native ABI kind takes no reference.  materializeOwnedFastEntries() checks that the
    copy of the entry has the reference of each argument that a call hands over to it (issue #6105)
*/
static bool qore_aot_fast_entry_param_takes_ref(const BatchCalleeInfo& info, const UserSignature* sig, unsigned i) {
    if (i >= info.num_params || (i < info.param_kinds.size() && info.param_kinds[i] != BatchCalleeParamKind::Boxed)) {
        return false;
    }
    if (i < info.param_noescape.size() && info.param_noescape[i]) {
        // an object parameter is never borrowed: the entry marks its object with a real reference that it releases
        // with the value (qore#8327)
        return sig && i < sig->numParams()
            && (q_type_strips_complex_type(sig->lv[i]->getTypeInfoForLValue())
                || QoreTypeInfo::getBaseType(get_or_nothing_base_type(sig->lv[i]->getTypeInfo())) == NT_OBJECT);
    }
    return true;
}

// documented in QoreIRToLLVM.h
bool QoreIRToLLVM::callCanTakeOverToFastEntry(const QoreIRInstruction* inst, int arg_start,
        const AbstractQoreFunctionVariant* variant, const BatchCalleeInfo& info) const {
    static constinit QoreEnvFlag disable_env("QORE_DISABLE_AOT_OWNED_FAST_ENTRY");
    if (info.cross_module || info.preloaded_fast_entry || (!info.approach_b_eligible && !info.guarded_method_entry)
            || arg_start < 0 || disable_env.get()
            || (!info.local_method_takes_args && !qore_ir_fast_entry_refuses_given_args(true, variant))) {
        return false;
    }
    const UserVariantBase* uvb = variant->getUserVariantBase();
    const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    bool takes_over = false;
    for (size_t i = static_cast<size_t>(arg_start); i < inst->operands.size(); ++i) {
        uint32_t value_id = inst->operands[i].id;
        if (givesCleanupSlot(value_id)) {
            if (qore_aot_fast_entry_param_takes_ref(info, sig, static_cast<unsigned>(i - arg_start))) {
                takes_over = true;
            }
            continue;
        }
        // the slot of a read through a reference is given only if it holds the value, which is known at run time
        if (givenReferenceReadSlot(inst, value_id)) {
            return false;
        }
    }
    return takes_over;
}

// documented in QoreIRToLLVM.h
QoreIRToLLVM::FastEntryTakeOver QoreIRToLLVM::fastEntryTakeOverSlots(const AbstractQoreFunctionVariant* variant,
        const BatchCalleeInfo& info, const std::vector<llvm::Value*>& given_slots) const {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    const UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    FastEntryTakeOver rv;
    rv.slots.assign(info.num_params, nullptr);
    for (size_t i = 0; i < given_slots.size(); ++i) {
        if (!given_slots[i]) {
            continue;
        }
        if (i < info.num_params && qore_aot_fast_entry_param_takes_ref(info, sig, static_cast<unsigned>(i))) {
            rv.slots[i] = given_slots[i];
        } else {
            rv.releases_given = true;
        }
    }
    return rv;
}

bool QoreIRToLLVM::FastEntryTakeOver::hasOwnedSlot() const {
    return std::any_of(slots.begin(), slots.end(), [](llvm::Value* slot) { return slot != nullptr; });
}

// documented in QoreIRToLLVM.h
llvm::Function* QoreIRToLLVM::ownedFastEntry(llvm::Function* fast_fn, const FastEntryTakeOver& take_over,
        llvm::Module& module, bool& releases_given) const {
    if (!take_over.hasOwnedSlot()) {
        return nullptr;
    }
    releases_given = take_over.releases_given;
    std::string name = fast_fn->getName().str() + QORE_OWNED_FAST_ENTRY_INFIX;
    name.reserve(name.size() + take_over.slots.size());
    for (llvm::Value* slot : take_over.slots) {
        name += slot ? '1' : '0';
    }
    if (llvm::Function* fn = module.getFunction(name)) {
        assert(fn->getFunctionType() == fast_fn->getFunctionType());
        return fn;
    }
    // a declaration until materializeOwnedFastEntries() defines it as a copy of the fast entry
    llvm::Function* fn = llvm::Function::Create(fast_fn->getFunctionType(), llvm::Function::ExternalLinkage, name,
        module);
    fn->setCallingConv(fast_fn->getCallingConv());
    return fn;
}

// documented in QoreIRToLLVM.h
llvm::CallInst* QoreIRToLLVM::emitOwnedFastEntryCall(llvm::Function* owned_fn, const FastEntryTakeOver& take_over,
        llvm::ArrayRef<llvm::Value*> call_args) {
    // the entry takes over the references of the temporaries whose slots are cleared here: it releases them when the
    // parameters are written or when it returns, and the caller's landing pad finds the slots empty if it raises an
    // exception
    for (llvm::Value* slot : take_over.slots) {
        if (slot) {
            builder->CreateStore(llvm::ConstantInt::get(i64_type, VAL_NOTHING), slot);
        }
    }
    return builder->CreateCall(owned_fn, call_args);
}

// documented in QoreIRToLLVM.h
void QoreIRToLLVM::emitFastEntryEarlyExitReleases(llvm::Module& module, llvm::BasicBlock* stack_overflow_bb) {
    (void)module;
    for (llvm::BasicBlock* bb : {stack_overflow_bb, debug_fast_entry_end}) {
        llvm::Instruction* exit = bb ? qoreGetTerminator(bb) : nullptr;
        if (!exit) {
            continue;
        }
        assert(llvm::isa<llvm::ReturnInst>(exit));
        exit->setMetadata(QORE_FAST_ENTRY_EARLY_EXIT_MD, llvm::MDNode::get(ctx, {}));
    }
}
