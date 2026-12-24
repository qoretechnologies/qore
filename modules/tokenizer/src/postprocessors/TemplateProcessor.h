/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TemplateProcessor.h

    Template-based post-processor and BertProcessing/RobertaProcessing

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_TOKENIZER_TEMPLATE_PROCESSOR_H
#define _QORE_TOKENIZER_TEMPLATE_PROCESSOR_H

#include "postprocessors/AbstractPostProcessor.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

namespace QoreTokenizer {

//! A piece in a template: either a Sequence reference or a SpecialToken
struct TemplatePiece {
    enum Type {
        SEQUENCE,       //!< Reference to input sequence A or B
        SPECIAL_TOKEN   //!< Reference to a special token
    };

    Type type;

    //! For SEQUENCE: "A" or "B"; for SPECIAL_TOKEN: the token key (e.g., "[CLS]")
    std::string id;

    //! type_id to assign to tokens from this piece
    int type_id = 0;
};

//! Special token info: its IDs and token strings
struct SpecialTokenInfo {
    std::vector<int> ids;
    std::vector<std::string> tokens;
};

//! Template-based post-processor
/** Supports arbitrary templates for single and pair sequences with
    configurable special tokens.
*/
class TemplateProcessor : public AbstractPostProcessor {
public:
    //! Constructor: reads config
    /** @param config the Qore hash with single, pair, and special_tokens
        @param xsink exception sink
    */
    TemplateProcessor(const QoreHashNode* config, ExceptionSink* xsink);

    EncodingResult process(
        const std::vector<int>& ids_a,
        const std::vector<int>& ids_b,
        const std::vector<std::string>& tokens_a,
        const std::vector<std::string>& tokens_b,
        bool add_special) const override;

    EncodingResult processWithOffsets(
        const std::vector<int>& ids_a,
        const std::vector<int>& ids_b,
        const std::vector<std::string>& tokens_a,
        const std::vector<std::string>& tokens_b,
        const std::vector<std::pair<size_t, size_t>>& offsets_a,
        const std::vector<std::pair<size_t, size_t>>& offsets_b,
        const std::vector<int>& word_ids_a,
        const std::vector<int>& word_ids_b,
        bool add_special) const override;

    int numAddedTokens(bool has_pair) const override;

protected:
    //! Constructor for subclasses that set up templates directly
    TemplateProcessor() = default;

    //! template for single sequence
    std::vector<TemplatePiece> single_template;

    //! template for pair of sequences
    std::vector<TemplatePiece> pair_template;

    //! special token definitions: key -> {ids, tokens}
    std::unordered_map<std::string, SpecialTokenInfo> special_tokens;

private:
    //! Parses a template from the config list
    static std::vector<TemplatePiece> parseTemplate(const QoreListNode* tmpl_list,
        ExceptionSink* xsink);
};

//! BERT post-processor: [CLS] A [SEP] / [CLS] A [SEP] B [SEP]
class BertProcessor : public TemplateProcessor {
public:
    //! Constructor: reads config for [CLS] and [SEP] tokens
    /** @param config the Qore hash with sep and cls token definitions
        @param xsink exception sink
    */
    BertProcessor(const QoreHashNode* config, ExceptionSink* xsink);
};

//! RoBERTa post-processor: <s> A </s> / <s> A </s></s> B </s>
class RobertaProcessor : public TemplateProcessor {
public:
    //! Constructor: reads config for <s> and </s> tokens
    /** @param config the Qore hash with sep and cls token definitions
        @param xsink exception sink
    */
    RobertaProcessor(const QoreHashNode* config, ExceptionSink* xsink);
};

//! Byte-level post-processor: no-op passthrough
class ByteLevelPostProcessor : public AbstractPostProcessor {
public:
    EncodingResult process(
        const std::vector<int>& ids_a,
        const std::vector<int>& ids_b,
        const std::vector<std::string>& tokens_a,
        const std::vector<std::string>& tokens_b,
        bool add_special) const override;

    int numAddedTokens(bool /* has_pair */) const override { return 0; }

    bool isPassthrough() const override { return true; }
};

//! Sequence post-processor: applies multiple post-processors in order
/** Passthrough processors (ByteLevel) change nothing.  The first processor that is not a passthrough gets the input
    (one or two sequences); each later one gets the previous result as a single sequence A, with no sequence B, so it
    adds its single template's special tokens; the tokens of the previous result keep their type IDs and special
    tokens mask, and the tokens that it adds are special and get its template's type IDs.  numAddedTokens() counts
    accordingly: the first processor's count for the input plus the later processors' single counts.  HF tokenizers
    (0.23.3) defines no result for more than one template processor in a Sequence: it counts the pair template of
    each, adds more on single input, and fails on pair input.
*/
class SequencePostProcessor : public AbstractPostProcessor {
public:
    //! Constructor: reads config
    /** @param config the Qore hash with processors list
        @param xsink exception sink
        @param parent the \c Sequence component around this one or nullptr
    */
    SequencePostProcessor(const QoreHashNode* config, ExceptionSink* xsink, SequenceScope* parent);

    EncodingResult process(
        const std::vector<int>& ids_a,
        const std::vector<int>& ids_b,
        const std::vector<std::string>& tokens_a,
        const std::vector<std::string>& tokens_b,
        bool add_special) const override;

    EncodingResult processWithOffsets(
        const std::vector<int>& ids_a,
        const std::vector<int>& ids_b,
        const std::vector<std::string>& tokens_a,
        const std::vector<std::string>& tokens_b,
        const std::vector<std::pair<size_t, size_t>>& offsets_a,
        const std::vector<std::pair<size_t, size_t>>& offsets_b,
        const std::vector<int>& word_ids_a,
        const std::vector<int>& word_ids_b,
        bool add_special) const override;

    int numAddedTokens(bool has_pair) const override;

private:
    std::vector<std::unique_ptr<AbstractPostProcessor>> processors;
};

} // namespace QoreTokenizer

#endif // _QORE_TOKENIZER_TEMPLATE_PROCESSOR_H
