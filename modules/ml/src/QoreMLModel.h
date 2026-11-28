/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMLModel.h

    Qore ml module - abstract base for serializable ML models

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
*/

#ifndef _QORE_MODULE_ML_QOREMLMODEL_H
#define _QORE_MODULE_ML_QOREMLMODEL_H

#include <qore/Qore.h>

#include "ml_common.h"

#include <string>
#include <vector>
#include <cstdint>
#include <mutex>

//! Abstract C++ base for all serializable ML model private classes.
/** Provides the methods that the generic ml_serialize / ml_deserialize / ml_save_model / ml_load_model functions
    dispatch on.

    Concrete model classes (QoreKMeans, QoreLinearRegression, ...) inherit from this in place of AbstractPrivateData
    and override the abstract methods.

    The state of a model is guarded by its lock (mtx): a fit or an update commits its new state with the lock held,
    and every reader of that state takes it, so that no reader sees a container while it is replaced or a state of
    which a part is from one fit and a part from another (qore#7893).  The public readers of this class take the lock
    and call the protected *Locked() methods, which the models override and which are called with the lock held.

    getFieldNamesLocked() and getTargetFieldLocked() are non-pure so models without a hash-record API (e.g.
    QoreHoltWinters) do not need to override them - the defaults return no names.
*/
class QoreMLModel : public AbstractPrivateData {
public:
    //! Returns true if the model has been fitted and is ready for prediction/transformation
    DLLLOCAL bool isFitted() const {
        MLStateLock lk(mtx);
        return isFittedLocked();
    }

    //! Returns the algorithm name used as the serialization tag (e.g. "KMeans", "Ridge")
    virtual std::string getAlgorithmName() const = 0;

    //! Serializes the fitted model state to a binary blob
    DLLLOCAL std::vector<uint8_t> serializeState() const {
        MLStateLock lk(mtx);
        return serializeStateLocked();
    }

    //! Returns the field names used as columns for hash-record input; empty if none
    DLLLOCAL std::vector<std::string> getFieldNames() const {
        MLStateLock lk(mtx);
        return getFieldNamesLocked();
    }

    //! Returns the target field of a model fitted on records; empty if none
    DLLLOCAL std::string getTargetField() const {
        MLStateLock lk(mtx);
        return getTargetFieldLocked();
    }

    //! Returns the field names and the target field of the same fit
    DLLLOCAL void getFieldState(std::vector<std::string>& names, std::string& target) const {
        MLStateLock lk(mtx);
        names = getFieldNamesLocked();
        target = getTargetFieldLocked();
    }

    //! Returns the serialized state and the field names of the same fit, for serializing the model
    /** @return false if the model has not been fitted, in which case \a state and \a names are not changed
    */
    DLLLOCAL bool getFittedState(std::vector<uint8_t>& state, std::vector<std::string>& names) const {
        MLStateLock lk(mtx);
        if (!isFittedLocked()) {
            return false;
        }
        std::vector<uint8_t> new_state = serializeStateLocked();
        std::vector<std::string> new_names = getFieldNamesLocked();
        state.swap(new_state);
        names.swap(new_names);
        return true;
    }

protected:
    //! The lock of the model's state; held by the fits and updates when they commit it and by its readers
    mutable std::mutex mtx;

    //! Returns true if the model has been fitted; called with the lock held
    virtual bool isFittedLocked() const = 0;

    //! Serializes the fitted model state to a binary blob; called with the lock held
    virtual std::vector<uint8_t> serializeStateLocked() const = 0;

    //! Returns the field names used as columns for hash-record input; called with the lock held
    virtual std::vector<std::string> getFieldNamesLocked() const {
        return {};
    }

    //! Returns the target field of a model fitted on records; called with the lock held
    virtual std::string getTargetFieldLocked() const {
        return {};
    }
};

#endif // _QORE_MODULE_ML_QOREMLMODEL_H
