/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_LabelEncoder.h

    LabelEncoder class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_MODULE_ML_QC_LABELENCODER_H
#define _QORE_MODULE_ML_QC_LABELENCODER_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLTransformer.h"

#include <mutex>
#include <unordered_map>

#include "qore/intern/qore_keyed_hash.h"

DLLEXPORT extern qore_classid_t CID_LABELENCODER;
DLLLOCAL extern QoreClass* QC_LABELENCODER;

DLLLOCAL void preinitLabelEncoderClass();
DLLLOCAL QoreClass* initLabelEncoderClass(QoreNamespace& ns);

//! Label encoder: maps string/integer categories to consecutive integers 0..n-1
/** fit() learns the mapping from unique values.
    transform() applies the mapping.
    inverseTransform() converts back to original values.
*/
class QoreLabelEncoder : public QoreMLModel {
public:
    DLLLOCAL QoreLabelEncoder();

    //! Learn categories from a Qore list of values
    DLLLOCAL void fit(const QoreListNode* values, ExceptionSink* xsink);

    //! fit() with the model's lock held, for a call that maps a record under the same lock
    DLLLOCAL void fitLocked(const StateLock& lk, const QoreListNode* values, ExceptionSink* xsink);

    //! Transform values to integer labels
    DLLLOCAL QoreListNode* transform(const QoreListNode* values, ExceptionSink* xsink) const;

    //! transform() with the model's lock held, for a call that maps a record under the same lock
    DLLLOCAL QoreListNode* transformLocked(const StateLock& lk, const QoreListNode* values, ExceptionSink* xsink) const;

    //! Inverse transform: integer labels back to original values
    DLLLOCAL QoreListNode* inverseTransform(const QoreListNode* labels,
        ExceptionSink* xsink) const;

    //! Fit and transform in one step
    DLLLOCAL QoreListNode* fitTransform(const QoreListNode* values, ExceptionSink* xsink);

    DLLLOCAL std::string getAlgorithmName() const override { return "LabelEncoder"; }

    //! Get the learned classes (in order of their integer encoding)
    DLLLOCAL QoreListNode* getClasses(ExceptionSink* xsink) const;

    DLLLOCAL static QoreLabelEncoder* deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink);

protected:
    DLLLOCAL bool isFittedLocked() const override {
        return fitted;
    }

    DLLLOCAL std::vector<uint8_t> serializeStateLocked(ExceptionSink* xsink) const override;

    DLLLOCAL std::vector<std::string> getFieldNamesLocked() const override {
        return field_names;
    }

private:
    bool fitted = false;
    std::vector<std::string> classes;  //!< sorted unique values (index = label)
    //! with the keyed hash of the process (qore#7750)
    qore_keyed_string_map<int> class_to_label;
    std::vector<std::string> field_names;
};

#endif
