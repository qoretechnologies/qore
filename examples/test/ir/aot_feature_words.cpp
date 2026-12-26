/* -*- mode: c++; indent-tabs-mode: nil -*- */
// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: LGPL-2.1-or-later

// qore#8615: the header of AOT metadata has a second word of required features (QoreAOTBinaryHeader::feature_flags2,
// QORE_AOT_FEATURE_WORD2_VERSION), as all 64 bits of the first are used.  The writer writes it at bytes 60-67 of a
// 68-byte header, with the bits that the serializers set on the writer, and the reader reads it back; an image that
// requires a feature of either word that the reader does not know is refused (qore_aot_check_features()), and one
// whose features it knows is accepted.  An image of the previous format version is refused by its version, also one
// shorter than the header of this version.

#include <qore/Qore.h>
#include <qore/intern/QoreIR.h>
#include <qore/intern/QoreAOTBinary.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static unsigned count = 0;
static bool ok = true;

static void expect(bool cond, const char* what) {
    ++count;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        ok = false;
    }
}

static void expect_error(const std::string& error, const char* text, const char* what) {
    ++count;
    if (error.find(text) == std::string::npos) {
        fprintf(stderr, "FAIL: %s: '%s' not in '%s'\n", what, text, error.c_str());
        ok = false;
    }
}

static uint64_t u64(const std::vector<uint8_t>& b, size_t pos) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(b[pos + i]) << (i * 8);
    }
    return v;
}

//! writes an image with the given feature words; the writer adds \a writer_word2 to the second word
static std::vector<uint8_t> make_image(uint64_t word1, uint64_t word2, uint64_t writer_word2 = 0) {
    QoreAOTBinaryWriter w;
    w.feature_flags = word1;
    w.feature_flags2 = writer_word2;
    uint32_t sec = w.beginSection(QoreAOTSectionType::TYPEDEFS);
    w.writeU32(0);
    w.endSection(sec);
    QoreAOTBinaryHeader hdr{};
    hdr.magic = QORE_AOT_BINARY_MAGIC;
    hdr.version = QORE_AOT_BINARY_VERSION;
    hdr.max_opcode_id = QORE_IR_MAX_OPCODE;
    hdr.qore_version_major = QORE_VERSION_MAJOR;
    hdr.qore_version_minor = QORE_VERSION_MINOR;
    hdr.qore_version_patch = QORE_VERSION_PATCH;
    hdr.label_offset = w.addSourcePath("feature-words-test");
    hdr.feature_flags = word1;
    hdr.feature_flags2 = word2;
    std::vector<uint8_t> image;
    expect(w.finalize(hdr, image), "the image is written");
    return image;
}

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);

    static_assert(QORE_AOT_HEADER_SIZE == 68, "the header has the second feature word at bytes 60-67");
    static_assert(QORE_AOT_BINARY_MIN_VERSION >= QORE_AOT_FEATURE_WORD2_VERSION,
        "the reader requires the second feature word");

    // the second word is written at bytes 60-67 and read back, with the bits that the writer set
    {
        const uint64_t word1 = QORE_AOT_FEAT_TYPED_VALUE_CONTAINERS;
        const uint64_t word2 = 0x8000000000000001ULL;
        std::vector<uint8_t> image = make_image(word1, word2, 0x0000000000000100ULL);
        expect(image.size() > QORE_AOT_HEADER_SIZE, "the image has a 68-byte header");
        expect(u64(image, 52) == word1, "the first word is at bytes 52-59");
        expect(u64(image, 60) == (word2 | 0x100), "the second word, with the writer's bits, is at bytes 60-67");
        QoreAOTBinaryReader r;
        std::string error;
        expect(r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the image is read");
        expect(r.getHeader().feature_flags == word1, "the first word is read back");
        expect(r.getHeader().feature_flags2 == (word2 | 0x100), "the second word is read back");
        expect(r.getHeader().version == QORE_AOT_BINARY_VERSION, "the version is read back");
    }

    // a reader that does not know a bit of the second word refuses the image; one that knows it accepts it
    {
        const uint64_t bit = 1ULL << 5;
        std::vector<uint8_t> image = make_image(0, bit);
        QoreAOTBinaryReader r;
        std::string error;
        expect(r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the image with a word-2 bit opens");
        error.clear();
        expect(!qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~0ULL, 0),
            "a reader without the word-2 feature refuses the image");
        expect_error(error, "of the second feature word 0x0000000000000020", "the refusal names the word and bit");
        expect_error(error, "feature-words-test", "the refusal names the image");
        error.clear();
        expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~0ULL, bit),
            "a reader with the word-2 feature accepts the image");
        expect(error.empty(), "no error when the image is accepted");
        // this runtime does not know this bit
        error.clear();
        expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error)
            == ((QORE_AOT_SUPPORTED_FEATURES2 & bit) != 0), "this runtime checks the word-2 bit against its known bits");
    }

    // likewise for the first word, and for both words at once
    {
        const uint64_t bit = 1ULL << 63;
        std::vector<uint8_t> image = make_image(bit, 1);
        QoreAOTBinaryReader r;
        std::string error;
        expect(r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the image with both words opens");
        error.clear();
        expect(!qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~bit, 1),
            "a reader without the word-1 feature refuses the image");
        expect_error(error, "requires unsupported feature flags 0x8000000000000000 (", "the refusal names the bit");
        error.clear();
        expect(!qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~bit, 0),
            "a reader without features of both words refuses the image");
        expect_error(error, "0x8000000000000000 and of the second feature word 0x0000000000000001",
            "the refusal names the bits of both words");
        error.clear();
        expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~0ULL, 1),
            "a reader with the features of both words accepts the image");
    }

    // an image without features of the second word is accepted by this runtime
    {
        std::vector<uint8_t> image = make_image(QORE_AOT_FEAT_TYPED_VALUE_CONTAINERS, 0);
        QoreAOTBinaryReader r;
        std::string error;
        expect(r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the image without word-2 opens");
        expect(r.getHeader().feature_flags2 == 0, "its second word is 0");
        expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error), "this runtime accepts it");
    }

    // the byte of the operation of an lvalue path sets the feature of its given operands only with one of their bits
    // (qore#9944)
    {
        typedef QoreIRLValuePathInstruction inst_t;
        const uint8_t op = static_cast<uint8_t>(LVTernaryOp::Extract);
        for (uint8_t given : {uint8_t(0), inst_t::TernaryLengthGiven, inst_t::TernarySubstitutionGiven,
                inst_t::TernaryGivenMask}) {
            QoreAOTBinaryWriter w;
            w.writeLVPathTernaryByte(op | given);
            const uint64_t word2 = given ? QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN : 0;
            expect(w.feature_flags2 == word2, "the writer sets the feature only for a given operand");
            inst_t inst(QoreIROpcode::LValuePathTernary);
            inst.setTernaryByte(op | given);
            expect(inst.ternary_op == LVTernaryOp::Extract, "the operation is read back");
            expect(inst.ternary_length == ((given & inst_t::TernaryLengthGiven) != 0), "the length bit is read back");
            expect(inst.ternary_substitution == ((given & inst_t::TernarySubstitutionGiven) != 0),
                "the substitution bit is read back");
            expect(inst.getTernaryByte() == (op | given), "the byte is written as read");
            std::vector<uint8_t> image = make_image(0, 0, w.feature_flags2);
            QoreAOTBinaryReader r;
            std::string error;
            expect(r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the image opens");
            error.clear();
            expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error), "this runtime accepts the image");
            error.clear();
            expect(qore_aot_check_features(r.getHeader(), r.getLabel(), error, ~0ULL,
                ~QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN) == !given,
                "a reader without the feature refuses only an image with a given operand");
        }
    }

    // an image of the last version without the second word (v57, the previous version in the checks here) is refused
    // by its version, also one shorter than the header of this version
    {
        std::vector<uint8_t> image = make_image(0, 0);
        size_t len = 0;
        expect(qore_aot_encoded_metadata_length(image.data(), image.size(), len) && len > QORE_AOT_HEADER_SIZE
            && len <= image.size(), "the length of an image of this version is found");
        const uint16_t old_version = QORE_AOT_FEATURE_WORD2_VERSION - 1;
        image[4] = static_cast<uint8_t>(old_version & 0xff);
        image[5] = static_cast<uint8_t>(old_version >> 8);
        QoreAOTBinaryReader r;
        std::string error;
        expect(!r.open(image.data(), static_cast<uint32_t>(image.size()), error), "the previous version is refused");
        expect_error(error, "unsupported binary format version", "the refusal names the version");
        expect_error(error, "rebuild the artifact", "the refusal says to rebuild");
        // the length of an image of the previous version, which has another header, is not read with this layout
        len = 0;
        expect(!qore_aot_encoded_metadata_length(image.data(), image.size(), len),
            "the length of an image of the previous version is not found");
        expect(len == 0, "no length is set for an image of the previous version");
        // nor that of an image of a version below the oldest supported one
        const uint16_t oldest = QORE_AOT_BINARY_MIN_VERSION - 1;
        std::vector<uint8_t> oldest_image = image;
        oldest_image[4] = static_cast<uint8_t>(oldest & 0xff);
        oldest_image[5] = static_cast<uint8_t>(oldest >> 8);
        expect(!qore_aot_encoded_metadata_length(oldest_image.data(), oldest_image.size(), len),
            "the length of an image below the oldest supported version is not found");
        QoreAOTBinaryReader r_oldest;
        error.clear();
        expect(!r_oldest.open(oldest_image.data(), static_cast<uint32_t>(oldest_image.size()), error),
            "an image of the version below the oldest supported one is refused");
        const std::string oldest_error = "unsupported binary format version " + std::to_string(oldest) + " ";
        expect_error(error, oldest_error.c_str(), "the refusal names the version below the oldest supported one");
        expect_error(error, "rebuild the artifact", "the refusal of the version below the oldest one says to rebuild");
        // a v57 image could be 65 bytes long: header, empty section directory and string pool
        std::vector<uint8_t> short_image(image.begin(), image.begin() + 65);
        QoreAOTBinaryReader r2;
        error.clear();
        expect(!r2.open(short_image.data(), static_cast<uint32_t>(short_image.size()), error),
            "a short image of the previous version is refused");
        expect_error(error, "unsupported binary format version", "it is refused by its version, not as truncated");
        // an image of this version shorter than its header is refused as truncated
        image[4] = static_cast<uint8_t>(QORE_AOT_BINARY_VERSION & 0xff);
        image[5] = static_cast<uint8_t>(QORE_AOT_BINARY_VERSION >> 8);
        std::vector<uint8_t> truncated(image.begin(), image.begin() + QORE_AOT_HEADER_SIZE - 1);
        QoreAOTBinaryReader r3;
        error.clear();
        expect(!r3.open(truncated.data(), static_cast<uint32_t>(truncated.size()), error),
            "an image of this version shorter than its header is refused");
        expect_error(error, "binary too small for header", "it is refused as truncated");
        // an image shorter than the magic and the version is refused with the size that it is checked against
        QoreAOTBinaryReader r4;
        error.clear();
        expect(!r4.open(image.data(), QORE_AOT_HEADER_VERSION_PREFIX_SIZE - 1, error),
            "an image shorter than the magic and the version is refused");
        expect_error(error, "binary too small for header (5 < 6)", "the refusal names the size of the prefix");
    }

    qore_cleanup();
    if (!ok) {
        return 1;
    }
    printf("PASS: %u AOT feature word checks\n", count);
    return 0;
}
