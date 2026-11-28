/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    LabelEncoder.cpp

    LabelEncoder implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_LabelEncoder.h"
#include "ml_serialization.h"

#include <algorithm>
#include <memory>
#include <set>

QoreLabelEncoder::QoreLabelEncoder() {
    QORE_KEYED_HASH_SITE("ml-4", class_to_label);
}

void QoreLabelEncoder::fit(const QoreListNode* values, ExceptionSink* xsink) {
    StateLock lk(*this);
    fitLocked(lk, values, xsink);
}

void QoreLabelEncoder::fitLocked(const StateLock& lk, const QoreListNode* values, ExceptionSink* xsink) {
    assert(&lk.model == this);

    if (!values || values->empty()) {
        xsink->raiseException("ML-LABEL-ENCODER-ERROR", "cannot fit on empty data");
        return;
    }

    // Collect unique values as strings
    std::set<std::string> unique;
    for (size_t i = 0; i < values->size(); ++i) {
        QoreValue v = values->retrieveEntry(i);
        if (v.isNullOrNothing()) {
            continue;
        }
        QoreStringValueHelper str(v);
        unique.insert(mlStdString(**str));
    }

    // the new classes and their labels are built aside and replace the previous ones only when complete
    std::vector<std::string> new_classes(unique.begin(), unique.end());
    qore_keyed_string_map<int> new_labels;
    QORE_KEYED_HASH_SITE("ml-4", new_labels);
    for (int i = 0; i < (int)new_classes.size(); ++i) {
        new_labels[new_classes[i]] = i;
    }

    classes.swap(new_classes);
    class_to_label.swap(new_labels);
    fitted = true;
}

QoreListNode* QoreLabelEncoder::transform(const QoreListNode* values,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return transformLocked(lk, values, xsink);
}

QoreListNode* QoreLabelEncoder::transformLocked(const StateLock& lk, const QoreListNode* values,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-LABEL-ENCODER-ERROR", "encoder has not been fitted");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> result(new QoreListNode(bigIntTypeInfo), xsink);
    for (size_t i = 0; i < values->size(); ++i) {
        QoreValue v = values->retrieveEntry(i);
        if (v.isNullOrNothing()) {
            result->push(-1, xsink);  // -1 for unknown/null
            continue;
        }
        QoreStringValueHelper str(v);
        auto it = class_to_label.find(mlStdString(**str));
        if (it != class_to_label.end()) {
            result->push(it->second, xsink);
        } else {
            result->push(-1, xsink);  // unseen category
        }
    }
    return result.release();
}

QoreListNode* QoreLabelEncoder::inverseTransform(const QoreListNode* labels,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-LABEL-ENCODER-ERROR", "encoder has not been fitted");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < labels->size(); ++i) {
        // a label is compared in 64 bits, so that one out of the range of the classes is invalid
        int64 label = labels->retrieveEntry(i).getAsBigInt();
        if (label >= 0 && label < (int64)classes.size()) {
            result->push(new QoreStringNode(classes[label]), xsink);
        } else {
            result->push(QoreValue(), xsink);  // NOTHING for invalid labels
        }
    }
    return result.release();
}

QoreListNode* QoreLabelEncoder::fitTransform(const QoreListNode* values,
        ExceptionSink* xsink) {
    // the transform uses the fit of the same call, under one lock (qore#7895)
    StateLock lk(*this);
    fitLocked(lk, values, xsink);
    if (*xsink) {
        return nullptr;
    }
    ML_DBG_HOLD_POINT("fit-transform");
    return transformLocked(lk, values, xsink);
}

QoreListNode* QoreLabelEncoder::getClasses(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-LABEL-ENCODER-ERROR", "encoder has not been fitted");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> result(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& c : classes) {
        result->push(new QoreStringNode(c), xsink);
    }
    return result.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreLabelEncoder::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeStringVector(buf, classes);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreLabelEncoder* QoreLabelEncoder::deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    auto cls = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    auto fnames = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that fit() establishes (qore#7844): the classes are sorted and
    // distinct, so that each has one label, and fit() sets no field names
    using namespace MLSerialization;
    if (checkEnd(remaining, "LabelEncoder", xsink)
        || checkRange((int64_t)cls.size(), 0, INT32_MAX, "LabelEncoder", "the number of classes", xsink)
        || checkSize(fnames.size(), 0, "LabelEncoder", "the number of field names", xsink)) {
        return nullptr;
    }
    for (size_t i = 1; i < cls.size(); ++i) {
        if (!(cls[i - 1] < cls[i])) {
            stateError(xsink, "LabelEncoder", "the classes are not sorted and distinct at class %d", (int)i);
            return nullptr;
        }
    }

    std::unique_ptr<QoreLabelEncoder> enc(new QoreLabelEncoder());
    enc->classes = std::move(cls);
    for (int i = 0; i < (int)enc->classes.size(); ++i) {
        enc->class_to_label[enc->classes[i]] = i;
    }
    enc->field_names = std::move(fnames);
    enc->fitted = true;
    return enc.release();
}
