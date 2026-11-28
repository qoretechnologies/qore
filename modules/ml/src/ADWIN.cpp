/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ADWIN.cpp

    ADWIN (Adaptive Windowing) drift detector implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_ADWIN.h"
#include "ml_serialization.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

QoreADWIN::QoreADWIN(double delta) : delta(delta) {
}

bool QoreADWIN::add(double value) {
    std::lock_guard<std::mutex> lk(mtx);

    // Add as a new bucket with count=1
    buckets.push_back(Bucket{value, 0.0, 1});
    window_sum += value;
    window_count += 1;
    ++total;

    // Update running variance (Welford's incremental)
    if (window_count > 1) {
        double old_mean = (window_sum - value) / (window_count - 1);
        double new_mean = window_sum / window_count;
        window_var += (value - old_mean) * (value - new_mean);
    }

    // Compress: merge adjacent equal-count buckets (logarithmic compression)
    // Keep at most 2 buckets of each size level
    int max_buckets_per_level = 2;
    for (int i = (int)buckets.size() - 1; i > 0; --i) {
        if (buckets[i].count == buckets[i - 1].count) {
            // Count consecutive buckets of the same count
            int same_count = 0;
            for (int j = i; j >= 0 && buckets[j].count == buckets[i].count; --j) {
                ++same_count;
            }
            if (same_count > max_buckets_per_level) {
                // Merge the two oldest buckets of this level
                int merge_idx = i - same_count + 1;
                if (merge_idx + 1 < (int)buckets.size()) {
                    Bucket& a = buckets[merge_idx];
                    Bucket& b = buckets[merge_idx + 1];
                    int64_t n_a = a.count;
                    int64_t n_b = b.count;
                    double mean_a = a.total / n_a;
                    double mean_b = b.total / n_b;
                    int64_t n_new = n_a + n_b;
                    double total_new = a.total + b.total;
                    // Combined variance: var(A+B) = var(A) + var(B) + nA*nB/(nA+nB) * (meanA-meanB)^2
                    double var_new = a.variance + b.variance
                        + (double)n_a * n_b / n_new * (mean_a - mean_b) * (mean_a - mean_b);
                    a.total = total_new;
                    a.variance = var_new;
                    a.count = n_new;
                    buckets.erase(buckets.begin() + merge_idx + 1);
                    // Continue checking at the same level
                    i = merge_idx;
                }
            }
        }
    }

    // Try to detect drift by checking cuts
    drift = false;
    shrinkWindow();

    return drift;
}

void QoreADWIN::shrinkWindow() {
    // Try removing the oldest bucket and check if means differ significantly
    while (buckets.size() > 1) {
        // Compute stats for the oldest bucket (window 0) vs rest (window 1)
        const Bucket& oldest = buckets.front();
        int64_t n0 = oldest.count;
        double sum0 = oldest.total;
        double var0 = oldest.variance;
        double mean0 = sum0 / n0;

        int64_t n1 = window_count - n0;
        double sum1 = window_sum - sum0;
        double var1 = window_var - var0
            - (double)n0 * n1 / window_count * (mean0 - sum1 / n1) * (mean0 - sum1 / n1);
        if (var1 < 0) { var1 = 0; }
        double mean1 = sum1 / n1;

        if (n1 < 1) {
            break;
        }

        if (testCut(n0, mean0, var0, n1, mean1, var1)) {
            // Drift detected — remove oldest bucket
            window_sum -= oldest.total;
            window_count -= oldest.count;
            // Recompute window_var from remaining buckets
            window_var = 0;
            double running_sum = 0;
            int64_t running_count = 0;
            for (size_t i = 1; i < buckets.size(); ++i) {
                double bucket_mean = buckets[i].total / buckets[i].count;
                if (running_count > 0) {
                    double old_mean = running_sum / running_count;
                    int64_t new_count = running_count + buckets[i].count;
                    window_var += buckets[i].variance
                        + (double)running_count * buckets[i].count / new_count
                        * (old_mean - bucket_mean) * (old_mean - bucket_mean);
                } else {
                    window_var = buckets[i].variance;
                }
                running_sum += buckets[i].total;
                running_count += buckets[i].count;
            }

            buckets.pop_front();
            drift = true;
        } else {
            break;
        }
    }
}

bool QoreADWIN::testCut(int64_t n0, double mean0, double var0,
    int64_t n1, double mean1, double var1) const {
    // ADWIN cut test: |mean0 - mean1| >= epsilon_cut
    // epsilon_cut = sqrt((2/m) * variance * ln(2/delta')) + (2/(3m)) * ln(2/delta')
    // where m = 1/(1/n0 + 1/n1), delta' = delta / ln(n)
    int64_t n = n0 + n1;
    if (n < 2) {
        return false;
    }

    double m = 1.0 / (1.0 / n0 + 1.0 / n1);
    double delta_prime = delta / std::log((double)n);
    if (delta_prime <= 0 || delta_prime >= 1.0) {
        return false;
    }

    double variance = (var0 + var1) / n;
    if (variance < 0) { variance = 0; }

    double ln_term = std::log(2.0 / delta_prime);
    double epsilon = std::sqrt(2.0 * variance * ln_term / m)
        + 2.0 * ln_term / (3.0 * m);

    return std::abs(mean0 - mean1) >= epsilon;
}

double QoreADWIN::getMean() const {
    std::lock_guard<std::mutex> lk(mtx);
    if (window_count == 0) {
        return 0.0;
    }
    return window_sum / window_count;
}

int64_t QoreADWIN::getWidth() const {
    std::lock_guard<std::mutex> lk(mtx);
    return window_count;
}

void QoreADWIN::reset() {
    std::lock_guard<std::mutex> lk(mtx);
    buckets.clear();
    window_sum = 0;
    window_var = 0;
    window_count = 0;
    drift = false;
    total = 0;
}

// --- Serialization ---

std::vector<uint8_t> QoreADWIN::serializeState() const {
    std::lock_guard<std::mutex> lk(mtx);
    std::vector<uint8_t> buf;
    MLSerialization::writeScalar(buf, delta);
    MLSerialization::writeBool(buf, drift);
    // the counts are 64-bit (qore#7852)
    MLSerialization::writeInt64(buf, total);
    MLSerialization::writeScalar(buf, window_sum);
    MLSerialization::writeScalar(buf, window_var);
    MLSerialization::writeInt64(buf, window_count);
    MLSerialization::writeInt64(buf, (int64_t)buckets.size());
    for (const auto& b : buckets) {
        MLSerialization::writeScalar(buf, b.total);
        MLSerialization::writeScalar(buf, b.variance);
        MLSerialization::writeInt64(buf, b.count);
    }
    return buf;
}

QoreADWIN* QoreADWIN::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    using namespace MLSerialization;
    const uint8_t* ptr = data;
    size_t remaining = len;

    double d = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool dr = readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int64_t tot = readInt64(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double ws = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double wv = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int64_t wc = readInt64(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int64_t nb = readInt64(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and add() establish (qore#7852): delta is in
    // (0, 1), the sums are finite, the window holds at most every observation, and each bucket (24 bytes in the
    // state) holds at least one observation, the buckets together the whole window
    if (!(d > 0 && d < 1.0)) {
        stateError(xsink, "ADWIN", "delta is %g but must be greater than 0 and less than 1", d);
        return nullptr;
    }
    if (checkFinite(ws, "ADWIN", "the window sum", xsink)
        || checkFinite(wv, "ADWIN", "the window variance", xsink)
        || checkRange(tot, 0, INT64_MAX, "ADWIN", "the number of observations", xsink)
        || checkRange(wc, 0, tot, "ADWIN", "the window size", xsink)
        || checkRange(nb, 0, std::min<int64_t>(wc, remaining / 24), "ADWIN", "the number of buckets", xsink)) {
        return nullptr;
    }
    std::deque<Bucket> bkts;
    int64_t counted = 0;
    for (int64_t i = 0; i < nb; ++i) {
        double bt = readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        double bv = readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        int64_t bc = readInt64(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        if (checkFinite(bt, "ADWIN", "a bucket sum", xsink)
            || checkFinite(bv, "ADWIN", "a bucket variance", xsink)
            || checkRange(bc, 1, wc - counted, "ADWIN", "a bucket size", xsink)) {
            return nullptr;
        }
        counted += bc;
        bkts.push_back(Bucket{bt, bv, bc});
    }
    if (checkEnd(remaining, "ADWIN", xsink)
        || checkSize(counted, wc, "ADWIN", "the number of observations in the buckets", xsink)) {
        return nullptr;
    }

    auto* adwin = new QoreADWIN(d);
    adwin->drift = dr;
    adwin->total = tot;
    adwin->window_sum = ws;
    adwin->window_var = wv;
    adwin->window_count = wc;
    adwin->buckets = std::move(bkts);
    return adwin;
}
