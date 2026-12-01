/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ml_nearest.h

    Qore ml module - deterministic selection of nearest neighbors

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

#ifndef _QORE_MODULE_ML_NEAREST_H
#define _QORE_MODULE_ML_NEAREST_H

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

//! Selects the k nearest of n points by their distances, deterministically (qore#7845)
/** Points at the same distance are taken and ordered in the order of their index, as std::partial_sort is not
    stable, and a NaN distance is infinite, the farthest, so that the distances are ordered: the same distances give
    the same neighbors in the same order with every standard library.  (KNN applies the same rule in its own
    neighbor search with qore#7824.)

    @param d the distance of each point; a NaN distance is replaced by +inf
    @param n the number of points
    @param k the number of neighbors to select; at most n, or n - 1 with @p exclude
    @param indices returns the indices of the neighbors, nearest first
    @param exclude the index of a point that is not a candidate (the query point itself), or -1; its distance is set
    to +inf
*/
inline void ml_select_nearest(double* d, int n, int k, std::vector<int>& indices, int exclude = -1) {
    int n_nan = 0;
    for (int i = 0; i < n; ++i) {
        n_nan += (d[i] != d[i]);
    }
    if (n_nan) {
        for (int i = 0; i < n; ++i) {
            if (std::isnan(d[i])) {
                d[i] = std::numeric_limits<double>::infinity();
            }
        }
    }

    indices.resize(n);
    std::iota(indices.begin(), indices.end(), 0);
    int candidates = n;
    if (exclude >= 0) {
        d[exclude] = std::numeric_limits<double>::infinity();
        indices.erase(indices.begin() + exclude);
        --candidates;
    }
    int actual_k = std::min(k, candidates);
    std::partial_sort(indices.begin(), indices.begin() + actual_k, indices.end(),
        [d](int a, int b) { return d[a] < d[b]; });
    if (actual_k > 0) {
        double dk = d[indices[actual_k - 1]];
        // the neighbors at the distance of the k-th neighbor are the last of the k, as they are sorted by distance
        int first_dk = actual_k;
        while (first_dk > 0 && d[indices[first_dk - 1]] == dk) {
            --first_dk;
        }
        int n_dk = static_cast<int>(std::count(d, d + n, dk));
        if (exclude >= 0 && d[exclude] == dk) {
            --n_dk;
        }
        if (n_dk > actual_k - first_dk) {
            // not every point at that distance is among the k: take the first of them
            int slot = first_dk;
            for (int i = 0; i < n && slot < actual_k; ++i) {
                if (i != exclude && d[i] == dk) {
                    indices[slot++] = i;
                }
            }
        }
        // order the neighbors at the same distance by their index: an insertion sort of the k sorted distances,
        // which moves neighbors only within a run of equal distances, or a sort for a large k
        if (actual_k <= 64) {
            for (int i = 1; i < actual_k; ++i) {
                int idx = indices[i];
                int j = i;
                while (j > 0 && d[indices[j - 1]] == d[idx] && indices[j - 1] > idx) {
                    indices[j] = indices[j - 1];
                    --j;
                }
                indices[j] = idx;
            }
        } else {
            std::sort(indices.begin(), indices.begin() + actual_k, [d](int a, int b) {
                return d[a] < d[b] || (d[a] == d[b] && a < b);
            });
        }
    }
    indices.resize(actual_k);
}

#endif // _QORE_MODULE_ML_NEAREST_H
