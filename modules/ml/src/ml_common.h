/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ml_common.h

    Qore ml module - shared Eigen typedefs and utilities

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

#ifndef _QORE_MODULE_ML_COMMON_H
#define _QORE_MODULE_ML_COMMON_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <Eigen/Dense>

#include <random>
#include <vector>
#include <string>
#include <cmath>
#include <mutex>

// Eigen type aliases
using MatrixXd = Eigen::MatrixXd;
using VectorXd = Eigen::VectorXd;
using RowVectorXd = Eigen::RowVectorXd;

//! the bytes of @p count elements of @p size bytes each, or SIZE_MAX if there is no such size
DLLLOCAL inline size_t mlBytes(size_t count, size_t size) {
    return size && count > SIZE_MAX / size ? SIZE_MAX : count * size;
}

//! the bytes of @p count dense matrices of doubles, or SIZE_MAX if there is no such size
DLLLOCAL inline size_t mlMatrixBytes(int64_t rows, int64_t cols, size_t count = 1) {
    assert(rows >= 0 && cols >= 0);
    return mlBytes(mlBytes(mlBytes(static_cast<size_t>(rows), static_cast<size_t>(cols)), sizeof(double)), count);
}

//! the sum of two sizes, or SIZE_MAX if there is no such size
DLLLOCAL inline size_t mlAddBytes(size_t a, size_t b) {
    return a > SIZE_MAX - b ? SIZE_MAX : a + b;
}

//! checks memory that arguments determine against the memory limit of the sandbox, before it is allocated (qore#10369)
/** For sizes that are more than a small multiple of the size of the data given.  Without a sandbox with a memory limit
    every size is allowed.

    @return 0 if the memory may be allocated, -1 if not (a \c SANDBOX-MEMORY-LIMIT exception was raised)
*/
DLLLOCAL inline int mlCheckMemory(size_t bytes, const char* what, ExceptionSink* xsink) {
    return q_sb_check_alloc(bytes, xsink, what);
}

//! Sizes a matrix for the given number of rows and columns of input data, whose size is checked first
DLLLOCAL int mlAllocMatrix(MatrixXd& matrix, size_t n_rows, size_t n_cols, ExceptionSink* xsink);

//! Returns a matrix as a list of rows, whose size is checked first, or nullptr if an exception was raised
DLLLOCAL QoreListNode* mlMatrixToList(const MatrixXd& matrix, const char* what, ExceptionSink* xsink);

#ifdef DEBUG
//! debug builds: holds the calling thread at the named point if a test armed it (qore#7893)
/** The test arms one point with \c ml_dbg_state_hold_arm(); the first thread that reaches it is held there, with the
    locks that it holds, until a thread waits for the lock of a model or of a validator (mlDbgNoteLockWait()) or the
    test releases it with \c ml_dbg_state_hold_release().  The points are:
    - \c "fit-field-names": in a fit on records, after the new model state is committed and before the field names
      are replaced (LinearRegression, RandomForest, KMeans)
    - \c "cv-split-rng": in CrossValidator::split(), after the first number drawn from the validator's generator
    - \c "record-mapped": in a prediction, transformation or update on records, after the records are mapped with
      the field names of the fit and before the model is used (qore#7895)
    - \c "fit-transform": in LabelEncoder's and TextFeatures' fitTransform(), between the fit and the transform
    - \c "pipeline-step": in an MLPipeline fit, transformation, prediction or serialization, after a transformer
      step is fit or applied, or a step is serialized (qore#7896)
    - \c "pipeline-first-step-lock": in an MLPipeline call, after the first of its steps' locks is taken, in the
      order of the models' addresses

    The locks of the models' state and of CrossValidator's generator are MLStateLock locks, so any call that waits
    for the held thread's lock releases it.
*/
DLLLOCAL void mlDbgHoldPoint(const char* point);

//! debug builds: notes a thread that waits for the lock of the state of a model or of a validator
/** releases a thread held at a hold point, which lets a test see that a reader waits for the lock of a fit
*/
DLLLOCAL void mlDbgNoteLockWait();

//! debug builds: arms a hold point; an earlier hold must have been released
DLLLOCAL void mlDbgHoldArm(const std::string& point);

//! debug builds: waits until a thread is held at the armed point; false if the hold was released first
DLLLOCAL bool mlDbgHoldWait();

//! debug builds: releases a held thread and disarms the hold point
/** @return a hash with \c held: a thread was held, and \c contended: a thread waited for the lock of a model or of a
    validator while it was held
*/
DLLLOCAL QoreHashNode* mlDbgHoldRelease();

#define ML_DBG_HOLD_POINT(p) mlDbgHoldPoint(p)
#else
#define ML_DBG_HOLD_POINT(p)
#endif

//! A scoped lock of the state of a model or of a validator (qore#7893)
/** A fit commits the state of a model under the model's lock, and every reader of that state takes the same lock,
    so that no reader sees a container while it is replaced or a state that is partly from one fit and partly from
    another.  In debug builds a reader that must wait for the lock is noted (mlDbgNoteLockWait()), for the tests.
*/
class MLStateLock {
public:
    DLLLOCAL explicit MLStateLock(std::mutex& m) : m(m) {
#ifdef DEBUG
        if (!m.try_lock()) {
            mlDbgNoteLockWait();
            m.lock();
        }
#else
        m.lock();
#endif
    }

    DLLLOCAL ~MLStateLock() {
        m.unlock();
    }

    MLStateLock(const MLStateLock&) = delete;
    MLStateLock& operator=(const MLStateLock&) = delete;

private:
    std::mutex& m;
};

//! Returns the bytes of a Qore string as a std::string, including any NUL characters
/** A Qore string has a length and can contain NUL characters, so copying it through \c c_str() alone would cut it
    at the first NUL character; class labels, documents, names and option values are copied with this function.
*/
static inline std::string mlStdString(const QoreString& str) {
    return std::string(str.c_str(), str.size());
}

//! Returns the value of a field of a record hash, or no value if the record has no such field
/** A hash key cannot contain a NUL character, so a field name with a NUL character names no field of any record;
    looking it up with QoreHashNode::getKeyValue(const char*) would cut the name at the NUL character and return the
    value of another field.
*/
static inline QoreValue mlRecordField(const QoreHashNode* record, const std::string& name) {
    if (name.find('\0') != std::string::npos) {
        return QoreValue();
    }
    return record->getKeyValue(name.c_str());
}

//! Checks that each field name can be a key of a hash returned to the caller
/** @param field_names the field names
    @param xsink a \c HASH-KEY-ERROR exception is raised here for the first field name with a NUL character

    @return 0 if each field name can be a key, -1 if an exception was raised
*/
DLLLOCAL int mlCheckFieldKeys(const std::vector<std::string>& field_names, ExceptionSink* xsink);

//! Convert a Qore list of hashes to an Eigen matrix (rows = samples, columns = numeric fields)
/** The field names are returned in the field_names output parameter.
    Only numeric fields (int, float) are included.

    @param data the list of hashes
    @param field_names output: the field names used as columns
    @param xsink exception sink
    @return the Eigen matrix, or empty matrix on error
*/
DLLLOCAL MatrixXd qoreListOfHashesToMatrix(const QoreListNode* data,
    std::vector<std::string>& field_names, ExceptionSink* xsink);

//! Convert a Qore list of lists (matrix) to an Eigen matrix
/** @param data the list of lists (each inner list is a row)
    @param xsink exception sink
    @return the Eigen matrix
*/
DLLLOCAL MatrixXd qoreListOfListsToMatrix(const QoreListNode* data, ExceptionSink* xsink);

//! Convert a Qore list of floats to an Eigen vector
DLLLOCAL VectorXd qoreListToVector(const QoreListNode* data, ExceptionSink* xsink);

//! Convert an Eigen vector to a Qore list of floats
DLLLOCAL QoreListNode* eigenVectorToQoreList(const VectorXd& vec);

//! Convert each Eigen matrix column to a dense buffer<float64>
DLLLOCAL QoreListNode* eigenMatrixColumnsToFloatBuffers(const MatrixXd& matrix, ExceptionSink* xsink,
    const char* context);

//! Create a dense buffer<float64> filled with one value
DLLLOCAL QoreBufferNode* qoreFloat64BufferFilled(size_t length, double value, ExceptionSink* xsink,
    const char* context);

//! Convert an Eigen row from a matrix to a Qore hash using given field names
/** @throw HASH-KEY-ERROR if a field name has a NUL character
*/
DLLLOCAL QoreHashNode* eigenRowToQoreHash(const MatrixXd& matrix, Eigen::Index row,
    const std::vector<std::string>& field_names, ExceptionSink* xsink);

//! Convert a single Qore hash to an Eigen row vector using given field names
/** A missing field and a field name with a NUL character, which names no field, give a NaN value.
*/
DLLLOCAL RowVectorXd qoreHashToRowVector(const QoreHashNode* hash,
    const std::vector<std::string>& field_names, ExceptionSink* xsink);

//! Convert a single Qore list (row) to an Eigen row vector
DLLLOCAL RowVectorXd qoreListToRowVector(const QoreListNode* list, ExceptionSink* xsink);

#endif // _QORE_MODULE_ML_COMMON_H
