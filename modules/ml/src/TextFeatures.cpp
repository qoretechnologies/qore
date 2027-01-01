/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TextFeatures.cpp

    TextFeatures implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_TextFeatures.h"
#include "ml_serialization.h"
#include "ml_tokenizer_bridge.h"

#include <algorithm>
#include <unordered_map>

#include "qore/intern/qore_keyed_hash.h"

QoreTextFeatures::QoreTextFeatures(const std::string& mode, int max_features, int min_df,
    const std::string& tokenizer_mode, void* tokenizer_handle)
    : mode(mode), tokenizer_mode(tokenizer_mode), tokenizer_handle(tokenizer_handle),
      max_features(max_features), min_df(min_df) {
}

QoreTextFeatures::~QoreTextFeatures() {
    if (tokenizer_handle) {
        ml_tokenizer_destroy(tokenizer_handle);
        tokenizer_handle = nullptr;
    }
}

std::vector<std::string> QoreTextFeatures::tokenizeWhitespace(const std::string& text) {
    std::vector<std::string> tokens;
    std::string token;
    for (char c : text) {
        if (qore_isalnum(c)) {
            token += qore_tolower(c);
        } else if (!token.empty()) {
            tokens.push_back(token);
            token.clear();
        }
    }
    if (!token.empty()) {
        tokens.push_back(token);
    }
    return tokens;
}

std::vector<std::string> QoreTextFeatures::tokenize(const std::string& text) const {
    if (tokenizer_mode == "subword" && tokenizer_handle) {
        int32_t count = 0;
        char** tok_result = ml_tokenizer_tokenize(tokenizer_handle,
            text.c_str(), text.size(), &count);
        if (tok_result && count > 0) {
            std::vector<std::string> tokens;
            tokens.reserve(count);
            for (int32_t i = 0; i < count; ++i) {
                tokens.push_back(tok_result[i]);
            }
            ml_tokenizer_free_tokens(tok_result, count);
            return tokens;
        }
    }
    return tokenizeWhitespace(text);
}

void QoreTextFeatures::fit(const QoreListNode* documents, ExceptionSink* xsink) {
    StateLock lk(*this);
    fitLocked(lk, documents, xsink);
}

void QoreTextFeatures::fitLocked(const StateLock& lk, const QoreListNode* documents, ExceptionSink* xsink) {
    assert(&lk.model == this);

    if (!documents || documents->empty()) {
        xsink->raiseException("ML-TEXT-FEATURES-ERROR", "cannot fit on empty document list");
        return;
    }

    int64_t num_docs = documents->size();

    // Count document frequency for each term: the number of documents with the term, and the last document that
    // counted it, so that a document counts each of its terms once with one search per token
    struct df_entry {
        int count = 0;
        int64_t last_doc = -1;
    };
    qore_keyed_string_map<df_entry> df_counts;
    QORE_KEYED_HASH_SITE("ml-1", df_counts);

    for (int64_t i = 0; i < num_docs; ++i) {
        QoreValue v = documents->retrieveEntry(i);
        if (v.isNullOrNothing()) {
            xsink->raiseException("ML-TEXT-FEATURES-ERROR",
                "document at index " QLLD " is NOTHING/NULL", (int64)i);
            return;
        }
        if (v.getType() != NT_STRING) {
            xsink->raiseException("ML-TEXT-FEATURES-ERROR",
                "document at index " QLLD " is not a string (type: %s)", (int64)i,
                v.getTypeName());
            return;
        }
        QoreStringValueHelper str(v);
        std::vector<std::string> tokens = tokenize(mlStdString(**str));

        // Count unique terms in this document
        for (const auto& tok : tokens) {
            df_entry& e = df_counts[tok];
            if (e.last_doc != i) {
                e.last_doc = i;
                ++e.count;
            }
        }
    }

    // Filter by min_df
    std::vector<std::pair<std::string, int>> filtered;
    for (const auto& entry : df_counts) {
        if (entry.second.count >= min_df) {
            filtered.emplace_back(entry.first, entry.second.count);
        }
    }

    // Sort by document frequency descending, then alphabetically for determinism
    std::sort(filtered.begin(), filtered.end(),
        [](const std::pair<std::string, int>& a, const std::pair<std::string, int>& b) {
            if (a.second != b.second) {
                return a.second > b.second;
            }
            return a.first < b.first;
        });

    // Apply max_features limit
    if (max_features > 0 && (int)filtered.size() > max_features) {
        filtered.resize(max_features);
    }

    // Build vocabulary map sorted alphabetically for deterministic output
    std::vector<std::string> terms;
    terms.reserve(filtered.size());
    for (const auto& entry : filtered) {
        terms.push_back(entry.first);
    }
    std::sort(terms.begin(), terms.end());

    // the new state is built aside and swapped in at the end
    std::map<std::string, int> new_vocabulary;
    std::vector<std::string> new_field_names;
    new_field_names.reserve(terms.size());
    for (int i = 0; i < (int)terms.size(); ++i) {
        new_vocabulary.emplace_hint(new_vocabulary.end(), terms[i], i);
        new_field_names.push_back(std::move(terms[i]));
    }

    int new_n_docs = (int)num_docs;
    int new_n_features = (int)new_vocabulary.size();

    // Compute IDF values if in tfidf mode
    std::vector<double> new_idf_values;
    if (mode == "tfidf") {
        new_idf_values.resize(new_n_features);
        for (const auto& entry : new_vocabulary) {
            // sklearn convention: idf = log((1 + n_docs) / (1 + df)) + 1
            int df = df_counts[entry.first].count;
            new_idf_values[entry.second] = std::log((1.0 + new_n_docs) / (1.0 + df)) + 1.0;
        }
    }

    vocabulary.swap(new_vocabulary);
    field_names.swap(new_field_names);
    idf_values.swap(new_idf_values);
    n_docs = new_n_docs;
    n_features = new_n_features;

    fitted = true;
}

QoreListNode* QoreTextFeatures::transform(const QoreListNode* documents,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return transformLocked(lk, documents, xsink);
}

QoreListNode* QoreTextFeatures::transformLocked(const StateLock& lk, const QoreListNode* documents,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-TEXT-FEATURES-ERROR",
            "transformer has not been fitted; call fit() before transform()");
        return nullptr;
    }

    if (!documents || documents->empty()) {
        xsink->raiseException("ML-TEXT-FEATURES-ERROR", "cannot transform empty document list");
        return nullptr;
    }

    int64_t num_docs = documents->size();
    // the result has a value for each word of the vocabulary in each document
    if (mlCheckMemory(mlBytes(mlBytes(num_docs, n_features), sizeof(QoreValue)), "TextFeatures result", xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);

    for (int64_t i = 0; i < num_docs; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "TextFeatures transform")) {
            return nullptr;
        }
        QoreValue v = documents->retrieveEntry(i);
        if (v.isNullOrNothing()) {
            xsink->raiseException("ML-TEXT-FEATURES-ERROR",
                "document at index " QLLD " is NOTHING/NULL", (int64)i);
            return nullptr;
        }
        if (v.getType() != NT_STRING) {
            xsink->raiseException("ML-TEXT-FEATURES-ERROR",
                "document at index " QLLD " is not a string (type: %s)", (int64)i,
                v.getTypeName());
            return nullptr;
        }
        QoreStringValueHelper str(v);
        std::vector<std::string> tokens = tokenize(mlStdString(**str));

        // Count term frequencies
        qore_keyed_string_map<int> tf_counts;
        QORE_KEYED_HASH_SITE("ml-2", tf_counts);
        for (const auto& tok : tokens) {
            tf_counts[tok]++;
        }

        // Build feature vector
        std::vector<double> vec(n_features, 0.0);

        if (mode == "count") {
            for (const auto& entry : tf_counts) {
                auto it = vocabulary.find(entry.first);
                if (it != vocabulary.end()) {
                    vec[it->second] = (double)entry.second;
                }
            }
        } else {
            // tfidf mode: tf * idf where tf = count / total_tokens
            double total_tokens = (double)tokens.size();
            if (total_tokens > 0.0) {
                for (const auto& entry : tf_counts) {
                    auto it = vocabulary.find(entry.first);
                    if (it != vocabulary.end()) {
                        double tf = (double)entry.second / total_tokens;
                        vec[it->second] = tf * idf_values[it->second];
                    }
                }
            }
        }

        // Convert vector to QoreListNode
        ReferenceHolder<QoreListNode> row(new QoreListNode(floatTypeInfo), xsink);
        for (int j = 0; j < n_features; ++j) {
            if (row->push(vec[j], xsink)) {
                return nullptr;
            }
        }
        if (result->push(row.release(), xsink)) {
            return nullptr;
        }
    }

    return result.release();
}

QoreListNode* QoreTextFeatures::fitTransform(const QoreListNode* documents,
        ExceptionSink* xsink) {
    // the transform uses the fit of the same call, under one lock (qore#7895)
    StateLock lk(*this);
    fitLocked(lk, documents, xsink);
    if (*xsink) {
        return nullptr;
    }
    ML_DBG_HOLD_POINT("fit-transform");
    return transformLocked(lk, documents, xsink);
}

QoreListNode* QoreTextFeatures::getVocabulary(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-TEXT-FEATURES-ERROR",
            "transformer has not been fitted; call fit() before getVocabulary()");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> names(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& name : field_names) {
        names->push(new QoreStringNode(name), xsink);
    }
    return names.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreTextFeatures::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeString(buf, mode);
    MLSerialization::writeString(buf, tokenizer_mode);
    MLSerialization::writeInt32(buf, max_features);
    MLSerialization::writeInt32(buf, min_df);
    MLSerialization::writeInt32(buf, n_docs);
    MLSerialization::writeInt32(buf, n_features);

    // Write vocabulary as parallel string/int vectors
    MLSerialization::writeInt32(buf, (int32_t)vocabulary.size());
    for (const auto& entry : vocabulary) {
        MLSerialization::writeString(buf, entry.first);
        MLSerialization::writeInt32(buf, entry.second);
    }

    // Write IDF values
    MLSerialization::writeDoubleVector(buf, idf_values);

    // Write field names
    MLSerialization::writeStringVector(buf, field_names);

    return buf;
}

QoreTextFeatures* QoreTextFeatures::deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    std::string mode = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string tok_mode = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int max_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int min_df = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_docs = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // Read vocabulary
    int vocab_size = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkOneOf(mode, {"tfidf", "count"}, "TextFeatures", "mode", xsink)
        || checkOneOf(tok_mode, {"whitespace", "subword"}, "TextFeatures", "tokenizer_mode", xsink)
        || checkRange(max_features, 0, INT32_MAX, "TextFeatures", "max_features", xsink)
        || checkRange(min_df, 1, INT32_MAX, "TextFeatures", "min_df", xsink)
        || checkRange(n_docs, 1, INT32_MAX, "TextFeatures", "the number of documents", xsink)
        // each term is written as a 32-bit length, its bytes and a 32-bit index
        || checkRange(vocab_size, 0, remaining / (2 * sizeof(int32_t)), "TextFeatures", "the vocabulary size",
            xsink)
        || checkSize(n_features, vocab_size, "TextFeatures", "the number of features", xsink)
        || (max_features && checkRange(vocab_size, 0, max_features, "TextFeatures", "the vocabulary size", xsink))) {
        return nullptr;
    }

    // fit() numbers the terms in their sorted order, in which they are written
    std::map<std::string, int> vocab;
    for (int i = 0; i < vocab_size; ++i) {
        std::string word = MLSerialization::readString(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        int idx = MLSerialization::readInt32(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        if (i && word <= vocab.rbegin()->first) {
            stateError(xsink, "TextFeatures", "the vocabulary terms must be in sorted order without duplicates");
            return nullptr;
        }
        if (checkSize(idx, i, "TextFeatures", "the index of a vocabulary term", xsink)) {
            return nullptr;
        }
        vocab.emplace_hint(vocab.end(), std::move(word), idx);
    }

    // Read IDF values
    std::vector<double> idf = MLSerialization::readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // Read field names
    std::vector<std::string> fnames = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    if (checkEnd(remaining, "TextFeatures", xsink)
        // the IDF values are computed for each term in tfidf mode only
        || checkSize(idf.size(), mode == "tfidf" ? vocab_size : 0, "TextFeatures", "the number of IDF values",
            xsink)
        || checkFinite(idf, "TextFeatures", "the IDF values", xsink)) {
        return nullptr;
    }

    auto* tf = new QoreTextFeatures(mode, max_features, min_df, tok_mode);
    tf->n_docs = n_docs;
    tf->n_features = n_features;
    tf->vocabulary = std::move(vocab);
    tf->idf_values = std::move(idf);
    tf->field_names = std::move(fnames);
    tf->fitted = true;
    return tf;
}
