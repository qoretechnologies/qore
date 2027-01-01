/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ml_sparse.cpp

    Qore ml module - sparse matrix conversion utilities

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

#include "ml_sparse.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <vector>

//! Converts the row or column of a triplet to an index of a dimension of the given size
/** An index is an integer in the range of the dimension; a float value is one when it is finite and integral.

    @return 0 if OK, -1 if an \c ML-SPARSE-ERROR exception was raised
*/
static int sparseTripletIndex(QoreValue v, int size, size_t i, const char* what, int& out, ExceptionSink* xsink) {
    int64 idx;
    qore_type_t t = v.getType();
    if (t == NT_FLOAT || t == NT_NUMBER) {
        double d = v.getAsFloat();
        if (!std::isfinite(d) || d != std::trunc(d) || d < 0 || d >= size) {
            xsink->raiseException("ML-SPARSE-ERROR",
                "triplet element %zu has a %s index that is not an integer in the range 0..%d", i, what, size - 1);
            return -1;
        }
        idx = static_cast<int64>(d);
    } else {
        idx = v.getAsBigInt();
    }
    if (idx < 0 || idx >= size) {
        xsink->raiseException("ML-SPARSE-ERROR",
            "triplet element %zu has a %s index of " QLLD " that is outside the range 0..%d", i, what, (int64)idx,
            size - 1);
        return -1;
    }
    out = static_cast<int>(idx);
    return 0;
}

SparseMatrixXd denseToSparse(const MatrixXd& dense, double threshold) {
    std::vector<Eigen::Triplet<double>> triplets;

    for (Eigen::Index i = 0; i < dense.rows(); ++i) {
        for (Eigen::Index j = 0; j < dense.cols(); ++j) {
            double v = dense(i, j);
            if (std::abs(v) > threshold) {
                triplets.emplace_back(static_cast<int>(i), static_cast<int>(j), v);
            }
        }
    }

    SparseMatrixXd sparse(dense.rows(), dense.cols());
    sparse.setFromTriplets(triplets.begin(), triplets.end());
    sparse.makeCompressed();
    return sparse;
}

MatrixXd sparseToDense(const SparseMatrixXd& sparse) {
    return MatrixXd(sparse);
}

SparseMatrixXd qoreTripletListToSparse(int rows, int cols,
    const QoreListNode* triplets, ExceptionSink* xsink) {
    if (rows <= 0 || cols <= 0) {
        xsink->raiseException("ML-SPARSE-ERROR",
            "rows (%d) and cols (%d) must be positive", rows, cols);
        return SparseMatrixXd(0, 0);
    }

    std::vector<Eigen::Triplet<double>> eigen_triplets;
    if (triplets) {
        eigen_triplets.reserve(triplets->size());

        for (size_t i = 0; i < triplets->size(); ++i) {
            if (i % 1000 == 0 && qore_check_cancel(xsink, "SparseMatrix from triplets")) {
                return SparseMatrixXd(0, 0);
            }
            QoreValue entry = triplets->retrieveEntry(i);
            if (entry.getType() != NT_HASH) {
                xsink->raiseException("ML-SPARSE-ERROR",
                    "triplet element %zu is not a hash", i);
                return SparseMatrixXd(0, 0);
            }
            const QoreHashNode* h = entry.get<const QoreHashNode>();

            QoreValue rv = h->getKeyValue("row");
            QoreValue cv = h->getKeyValue("col");
            QoreValue vv = h->getKeyValue("value");

            if (rv.isNullOrNothing() || cv.isNullOrNothing() || vv.isNullOrNothing()) {
                xsink->raiseException("ML-SPARSE-ERROR",
                    "triplet element %zu missing required key 'row', 'col', or 'value'", i);
                return SparseMatrixXd(0, 0);
            }

            // each index must be in the range of its dimension, before it is narrowed to the index type
            int r, c;
            if (sparseTripletIndex(rv, rows, i, "row", r, xsink)
                || sparseTripletIndex(cv, cols, i, "column", c, xsink)) {
                return SparseMatrixXd(0, 0);
            }
            double v = vv.getAsFloat();

            eigen_triplets.emplace_back(r, c, v);
        }
    }

    // the dimensions are given by the caller, so the index arrays of the matrix are not bounded by the data: the
    // matrix has one index for each of its rows or columns, and as many again while it is filled
    if (mlCheckMemory(mlBytes(static_cast<size_t>(rows) + static_cast<size_t>(cols),
            2 * sizeof(SparseMatrixXd::StorageIndex)), "SparseMatrix", xsink)) {
        return SparseMatrixXd(0, 0);
    }
    try {
        SparseMatrixXd sparse(rows, cols);
        sparse.setFromTriplets(eigen_triplets.begin(), eigen_triplets.end());
        sparse.makeCompressed();
        return sparse;
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-SPARSE-ERROR", "not enough memory for a sparse matrix of %d rows and %d columns",
            rows, cols);
        return SparseMatrixXd(0, 0);
    }
}

QoreListNode* sparseToQoreTripletList(const SparseMatrixXd& sparse,
    ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);

    int check_counter = 0;
    for (int k = 0; k < sparse.outerSize(); ++k) {
        for (SparseMatrixXd::InnerIterator it(sparse, k); it; ++it) {
            if (++check_counter % 1000 == 0 && qore_check_cancel(xsink, "SparseMatrix toTriplets")) {
                return nullptr;
            }
            ReferenceHolder<QoreHashNode> entry(new QoreHashNode(autoTypeInfo), xsink);
            entry->setKeyValue("row", static_cast<int64>(it.row()), xsink);
            entry->setKeyValue("col", static_cast<int64>(it.col()), xsink);
            entry->setKeyValue("value", it.value(), xsink);
            rv->push(entry.release(), xsink);
        }
    }

    return rv.release();
}

//! the bytes of the values of a sparse matrix, each with its index
static size_t sparseValueBytes(size_t values) {
    return mlBytes(values, sizeof(double) + sizeof(SparseMatrixXd::StorageIndex));
}

size_t sparseColumnBytes(const SparseMatrixXd& X) {
    return mlBytes(static_cast<size_t>(X.cols()), 128);
}

size_t sparseNormalBytes(const SparseMatrixXd& X, bool dense) {
    size_t values = 0;
    for (Eigen::Index i = 0; i < X.outerSize(); ++i) {
        size_t n = static_cast<size_t>(X.innerVector(i).nonZeros());
        values = mlAddBytes(values, mlBytes(n, n));
    }
    const size_t cols = static_cast<size_t>(X.cols());
    const size_t product = sparseValueBytes(std::min(values, mlBytes(cols, cols)));
    // the product exists three times while it is made.  The dense equations are the matrix, what is taken from it, and
    // the copy of the solver, beside one product; the order of the columns for a sparse solver needs five at most
    const size_t bytes = dense
        ? std::max(mlBytes(product, 3), mlAddBytes(product, mlMatrixBytes(X.cols(), X.cols(), 3)))
        : mlBytes(product, 5);
    return mlAddBytes(bytes, sparseColumnBytes(X));
}

int sparseCheckFactor(const Eigen::SparseMatrix<double>& A, const char* what, ExceptionSink* xsink) {
    if (!q_sb_has_memory_limit()) {
        return 0;
    }
    using Matrix = Eigen::SparseMatrix<double>;
    using Index = Matrix::StorageIndex;
    const Index n = static_cast<Index>(A.cols());

    // the order of the columns, and the upper part in this order, as in SimplicialCholeskyBase::ordering()
    Eigen::PermutationMatrix<Eigen::Dynamic, Eigen::Dynamic, Index> inverse;
    {
        Matrix full = A.selfadjointView<Eigen::Lower>();
        Eigen::AMDOrdering<Index> order;
        order(full, inverse);
    }
    Eigen::PermutationMatrix<Eigen::Dynamic, Eigen::Dynamic, Index> order;
    if (inverse.size() > 0) {
        order = inverse.inverse();
    }
    Matrix upper(n, n);
    upper.selfadjointView<Eigen::Upper>() = A.selfadjointView<Eigen::Lower>().twistedBy(order);

    // the elimination tree, as in SimplicialCholeskyBase::analyzePattern_preordered(), which allocates the factor at
    // its end; the values are only counted here
    std::vector<Index> parent(n, -1), tag(n);
    size_t values = mlAddBytes(mlBytes(static_cast<size_t>(A.nonZeros()), 2), static_cast<size_t>(upper.nonZeros()));
    for (Index k = 0; k < n; ++k) {
        tag[k] = k;
        for (Matrix::InnerIterator it(upper, k); it; ++it) {
            for (Index i = static_cast<Index>(it.index()); i < k && tag[i] != k; i = parent[i]) {
                if (parent[i] == -1) {
                    parent[i] = k;
                }
                ++values;
                tag[i] = k;
            }
        }
    }
    return mlCheckMemory(sparseValueBytes(values), what, xsink);
}
