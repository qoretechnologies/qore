/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <qore/Qore.h>
#include <qore/QoreAOT.h>
#include <qore/QoreStringNode.h>
#include <qore/QoreString.h>
#include <qore/intern/LocalVar.h>
#include <qore/intern/QoreIR.h>
#include <qore/intern/QoreIRBuilder.h>
#include <qore/intern/QoreIRVerifier.h>
#include <qore/intern/QoreAOTBinary.h>

#include <cstdio>

struct OpcodeCase {
    uint16_t opcode;
    const char* error;
};

// Construct real serialized IR, deliberately claiming an Expr or Invoke group for an unsupported
// opcode. Neither the instruction group nor the nested invoke opcode is trusted by the decoder.
static bool check(QoreProgram* pgm, const OpcodeCase& test, bool nested) {
    QoreIRFunction fn("payload", "payload");
    auto block = std::make_unique<QoreIRBasicBlock>("entry");
    QoreIROpcode opcode = static_cast<QoreIROpcode>(test.opcode);
    if (nested) {
        auto inst = std::make_unique<QoreIRInvokeInstruction>(QoreValue(), nullptr, nullptr);
        inst->invoke_opcode = opcode;
        inst->result = fn.createValue();
        block->instructions.push_back(std::move(inst));
    } else {
        auto inst = std::make_unique<QoreIRExprInstruction>(opcode, QoreValue());
        inst->result = fn.createValue();
        block->instructions.push_back(std::move(inst));
    }
    // the instruction is in a function that can run (qore#6468)
    block->instructions.push_back(std::make_unique<QoreIRReturnInstruction>());
    fn.blocks.push_back(std::move(block));
    QoreAOTBinaryWriter writer;
    uint32_t section = writer.beginSection(QoreAOTSectionType::TOPLEVEL);
    if (!serializeIRFunction(writer, fn, [](QoreAOTBinaryWriter& w, const QoreValue&) {
        w.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NOTHING));
        return true;
    })) {
        fprintf(stderr, "cannot serialize test payload\n");
        return false;
    }
    writer.endSection(section);
    QoreAOTBinaryHeader header{};
    header.magic = QORE_AOT_BINARY_MAGIC;
    header.version = QORE_AOT_BINARY_VERSION;
    std::vector<uint8_t> data;
    if (!writer.finalize(header, data)) {
        fprintf(stderr, "cannot finalize test payload\n");
        return false;
    }
    QoreAOTBinaryReader reader;
    std::string error;
    if (!reader.open(data.data(), data.size(), error)) {
        fprintf(stderr, "cannot open test payload: %s\n", error.c_str());
        return false;
    }
    const auto* sh = reader.findSection(QoreAOTSectionType::TOPLEVEL);
    if (!sh) {
        fprintf(stderr, "test payload has no IR section\n");
        return false;
    }
    const uint8_t* ptr = reader.getSectionData(*sh);
    const uint8_t* end = ptr + sh->size;
    auto ir = deserializeIRFunction(reader, ptr, end, pgm,
        [](const QoreAOTBinaryReader&, const uint8_t*& p, const uint8_t* end, std::string& error) {
            if (p == end || *p++ != static_cast<uint8_t>(AOTExprKind::CONST_NOTHING)) {
                error = "invalid test expression";
            }
            return QoreValue();
        }, nullptr, error);
    // The function reader prefixes errors with the failing block/instruction and group context.
    bool ok = test.error ? !ir && error.ends_with(test.error) : ir && error.empty() && ptr == end;
    if (!ok) {
        fprintf(stderr, "%s opcode %u: accepted=%d, error='%s', expected='%s'\n",
            nested ? "Invoke" : "Expr", test.opcode, bool(ir), error.c_str(), test.error ? test.error : "");
    }
    return ok;
}

// The verifier rejects the reserved CallIndirect opcode, alone and as an invoked opcode: no lowering emits it, and
// neither the IR interpreter nor the LLVM lowering executes it.  The same function with Call is the control.
static bool checkVerifier(QoreIROpcode opcode, bool nested) {
    ExceptionSink xsink;
    ValueHolder expr(new QoreStringNode("call"), &xsink);
    QoreIRFunction fn("verify", "verify");
    QoreIRBuilder builder(&fn);
    QoreIRBasicBlock* entry = fn.createBlock("entry");
    QoreIRBasicBlock* normal = fn.createBlock("normal");
    QoreIRBasicBlock* exception = fn.createBlock("exception");
    builder.setBlock(entry);
    QoreIRValue arg = builder.createConstInt(1)->result;
    if (nested) {
        builder.createInvoke(*expr, {arg}, normal, exception)->invoke_opcode = opcode;
    } else {
        builder.createExprOp(opcode, *expr, {arg});
        builder.createBranch(normal);
    }
    builder.setBlock(normal);
    builder.createReturnNothing();
    builder.setBlock(exception);
    builder.createReturnNothing();

    std::string error;
    bool verified = QoreIRVerifier::verify(fn, error);
    bool ok = opcode == QoreIROpcode::CallIndirect
        ? !verified && error == "reserved opcode CallIndirect (297) in block 'entry'"
        : verified && error.empty();
    if (!ok) {
        fprintf(stderr, "verifier, %s opcode %d: accepted=%d, error='%s'\n", nested ? "Invoke" : "Expr",
            static_cast<int>(opcode), verified, error.c_str());
    }
    return ok && !xsink;
}

// An image whose IR has the opcodes of a loop's implicit-argument context (448-451, qore#7917) has format version 57
// (the AOT6 batch) or a later one: this reader opens it, refuses it as a v56 (AOT5) image, and its header fails the
// checks of an AOT5 reader (the version 56 only, opcodes up to 447), which therefore refuses it rather than meeting
// opcodes it does not know
static bool checkImplicitLoopVersion(unsigned& count) {
    QoreIRFunction fn("loop", "loop");
    QoreIRBuilder b(&fn);
    b.setBlock(fn.createBlock("entry"));
    QoreIRValue v = b.createConstInt(1)->result;
    QoreIRValue index = b.createConstInt(0)->result;
    QoreIRValue ctx = b.createPushImplicitLoopContext()->result;
    b.createSetImplicitLoopElement(ctx, v, index);
    b.createClearImplicitLoopElement(ctx);
    b.createPopImplicitLoopContext(ctx);
    b.createReturnNothing();
    QoreAOTBinaryWriter writer;
    uint32_t section = writer.beginSection(QoreAOTSectionType::TOPLEVEL);
    if (!serializeIRFunction(writer, fn, [](QoreAOTBinaryWriter& w, const QoreValue&) {
        w.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NOTHING));
        return true;
    })) {
        fprintf(stderr, "cannot serialize the implicit loop payload\n");
        return false;
    }
    writer.endSection(section);
    bool ok = true;
    // the header that qcc writes (QoreAOT.cpp): this runtime's version and maximum opcode
    QoreAOTBinaryHeader header{};
    header.magic = QORE_AOT_BINARY_MAGIC;
    header.version = QORE_AOT_BINARY_VERSION;
    header.max_opcode_id = QORE_IR_MAX_OPCODE;
    std::vector<uint8_t> data;
    std::string error;
    {
        QoreAOTBinaryReader reader;
        if (!writer.finalize(header, data) || !reader.open(data.data(), data.size(), error)) {
            fprintf(stderr, "the v%u implicit loop image is not opened: %s\n", (unsigned)header.version,
                error.c_str());
            ok = false;
        }
        ++count;
    }
    // the AOT5 checks: its reader accepts version 56 only, and opcodes up to 447 (HandlerAbandonReturn)
    constexpr uint16_t aot5_max_opcode = static_cast<uint16_t>(QoreIROpcode::HandlerAbandonReturn);
    bool aot5_accepts = header.version == QORE_AOT_BATCH_AOT5_VERSION && header.max_opcode_id <= aot5_max_opcode;
    if (aot5_accepts || header.version < QORE_AOT_BATCH_AOT6_VERSION || header.max_opcode_id < 451) {
        fprintf(stderr, "an AOT5 reader would accept the image: version %u, max opcode %u\n",
            (unsigned)header.version, (unsigned)header.max_opcode_id);
        ok = false;
    }
    ++count;
    // the same image written as a v56 image: refused, to be rebuilt
    {
        QoreAOTBinaryWriter writer56;
        uint32_t section56 = writer56.beginSection(QoreAOTSectionType::TOPLEVEL);
        if (!serializeIRFunction(writer56, fn, [](QoreAOTBinaryWriter& w, const QoreValue&) {
            w.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NOTHING));
            return true;
        })) {
            fprintf(stderr, "cannot serialize the v56 implicit loop payload\n");
            return false;
        }
        writer56.endSection(section56);
        QoreAOTBinaryHeader header56 = header;
        header56.version = QORE_AOT_BATCH_AOT5_VERSION;
        std::vector<uint8_t> data56;
        QoreAOTBinaryReader reader;
        error.clear();
        if (!writer56.finalize(header56, data56) || reader.open(data56.data(), data56.size(), error)
                || error.find("unsupported binary format version 56") == std::string::npos) {
            fprintf(stderr, "the v56 implicit loop image is not refused: '%s'\n", error.c_str());
            ok = false;
        }
        ++count;
    }
    return ok;
}

int main() {
    // The signal thread must stay disabled for valgrind, just as for qore -b.
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    QoreProgram* pgm = qore_create_program(PO_NEW_STYLE);
    // Literal numeric IDs ensure that the removed opcode stays reserved in old serialized inputs.
    const OpcodeCase cases[] = {
        {295, nullptr},
        {297, "unsupported AOT IR opcode CallIndirect (297)"},
        {141, "unsupported AOT IR opcode Summarize (141)"},
        {360, "unsupported AOT IR opcode CallAOTHelper (360)"},
        {65535, "unsupported AOT IR opcode <unknown> (65535)"},
    };
    unsigned count = 0;
    bool ok = true;
    for (const auto& test : cases) {
        for (bool nested : {false, true}) {
            ok = check(pgm, test, nested) && ok;
            ++count;
        }
    }
    for (QoreIROpcode opcode : {QoreIROpcode::CallIndirect, QoreIROpcode::Call}) {
        for (bool nested : {false, true}) {
            ok = checkVerifier(opcode, nested) && ok;
            ++count;
        }
    }
    ok = checkImplicitLoopVersion(count) && ok;
    qore_destroy_program(pgm);
    qore_cleanup();
    if (ok) {
        printf("PASS: %u AOT IR opcode validation checks\n", count);
    }
    return ok ? 0 : 1;
}
