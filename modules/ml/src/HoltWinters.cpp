/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HoltWinters.cpp

    Qore ml module - HoltWinters class implementation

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

#include "QC_HoltWinters.h"
#include "ml_serialization.h"

#include <new>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclHoltWintersResult;

void QoreHoltWinters::fit(const VectorXd& series, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    int64_t n64 = static_cast<int64_t>(series.size());
    if (n64 < 2 * static_cast<int64_t>(period)) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "not enough data: received " QLLD " values but at least " QLLD " are needed "
            "(2 x seasonal cycle length of %d); increase the data size or "
            "reduce the seasonal cycle length", (int64)n64, (int64)(2 * static_cast<int64_t>(period)), period);
        return;
    }
    // the step counter is an int, and a restored state keeps the period at most a third of its range
    if (n64 > INT32_MAX || period > INT32_MAX / 3) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "the series has " QLLD " values and a seasonal cycle length of %d; at most %d values and a seasonal "
            "cycle length of at most %d are supported", (int64)n64, period, INT32_MAX, INT32_MAX / 3);
        return;
    }
    int n = static_cast<int>(n64);

    // a fit that fails or is cancelled leaves the model as it was before the fit: its state is kept here and
    // restored unless the fit succeeds; the seasonal factors are copied, as a fit can keep some of them
    struct PreviousState {
        QoreHoltWinters& m;
        std::vector<double> seasonal;
        double level;
        double trend;
        int t;
        bool fitted;
        bool keep = false;

        PreviousState(QoreHoltWinters& m) : m(m), seasonal(m.seasonal), level(m.level), trend(m.trend), t(m.t),
                fitted(m.fitted) {
        }

        ~PreviousState() {
            if (!keep) {
                m.seasonal.swap(seasonal);
                m.level = level;
                m.trend = trend;
                m.t = t;
                m.fitted = fitted;
            }
        }
    } previous(*this);

    bool additive = (seasonal_type == "additive");

    // Initialize level as mean of first period
    double init_level = 0.0;
    for (int i = 0; i < period; ++i) {
        init_level += series(i);
    }
    init_level /= period;

    // Initialize trend from first two periods
    double init_trend = 0.0;
    for (int i = 0; i < period; ++i) {
        init_trend += (series(i + period) - series(i));
    }
    init_trend /= (static_cast<double>(period) * period);

    // Initialize seasonal factors
    seasonal.resize(period);
    if (additive) {
        // Average deviations from level across first few cycles
        int n_cycles = n / period;
        if (n_cycles > 2) {
            n_cycles = 2;  // use first 2 cycles
        }
        std::vector<double> avg(period, 0.0);
        for (int c = 0; c < n_cycles; ++c) {
            for (int j = 0; j < period; ++j) {
                // Detrend: value - (level + trend * position)
                double expected = init_level + init_trend * (c * period + j);
                avg[j] += (series(c * period + j) - expected);
            }
        }
        double sum = 0.0;
        for (int j = 0; j < period; ++j) {
            avg[j] /= n_cycles;
            sum += avg[j];
        }
        // Normalize to sum to zero
        double correction = sum / period;
        for (int j = 0; j < period; ++j) {
            seasonal[j] = avg[j] - correction;
        }
    } else {
        // Multiplicative: ratio of value to detrended level
        int n_cycles = n / period;
        if (n_cycles > 2) {
            n_cycles = 2;
        }
        std::vector<double> avg(period, 0.0);
        for (int c = 0; c < n_cycles; ++c) {
            for (int j = 0; j < period; ++j) {
                double expected = init_level + init_trend * (c * period + j);
                if (expected != 0.0) {
                    avg[j] += series(c * period + j) / expected;
                } else {
                    avg[j] += 1.0;
                }
            }
        }
        double sum = 0.0;
        for (int j = 0; j < period; ++j) {
            avg[j] /= n_cycles;
            sum += avg[j];
        }
        // Normalize so average = 1
        double correction = sum / period;
        if (correction != 0.0) {
            for (int j = 0; j < period; ++j) {
                seasonal[j] = avg[j] / correction;
            }
        }
    }

    level = init_level;
    trend = init_trend;
    t = 0;

    // Run through the historical series to warm up the model
    for (int i = 0; i < n; ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "HoltWinters fit")) {
            return;
        }

        double value = series(i);
        int season_idx = i % period;
        double prev_level = level;
        double prev_trend = trend;

        if (additive) {
            level = alpha * (value - seasonal[season_idx])
                  + (1.0 - alpha) * (prev_level + phi * prev_trend);
            trend = beta * (level - prev_level)
                  + (1.0 - beta) * phi * prev_trend;
            seasonal[season_idx] = gamma * (value - level)
                                 + (1.0 - gamma) * seasonal[season_idx];
        } else {
            if (seasonal[season_idx] != 0.0) {
                level = alpha * (value / seasonal[season_idx])
                      + (1.0 - alpha) * (prev_level + phi * prev_trend);
            } else {
                level = (1.0 - alpha) * (prev_level + phi * prev_trend);
            }
            trend = beta * (level - prev_level)
                  + (1.0 - beta) * phi * prev_trend;
            if (level != 0.0) {
                seasonal[season_idx] = gamma * (value / level)
                                     + (1.0 - gamma) * seasonal[season_idx];
            }
        }
    }

    t = n;
    fitted = true;
    previous.keep = true;
}

QoreHashNode* QoreHoltWinters::update(double value, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "model has not been fitted: call fit() before update()");
        return nullptr;
    }

    // the new state is computed aside and replaces the model's state after the result has been built
    bool additive = (seasonal_type == "additive");
    int season_idx = t % period;
    double prev_level = level;
    double prev_trend = trend;
    double new_level;
    double new_trend;
    double new_seasonal = seasonal[season_idx];

    if (additive) {
        new_level = alpha * (value - seasonal[season_idx])
              + (1.0 - alpha) * (prev_level + phi * prev_trend);
        new_trend = beta * (new_level - prev_level)
              + (1.0 - beta) * phi * prev_trend;
        new_seasonal = gamma * (value - new_level)
                             + (1.0 - gamma) * seasonal[season_idx];
    } else {
        if (seasonal[season_idx] != 0.0) {
            new_level = alpha * (value / seasonal[season_idx])
                  + (1.0 - alpha) * (prev_level + phi * prev_trend);
        } else {
            new_level = (1.0 - alpha) * (prev_level + phi * prev_trend);
        }
        new_trend = beta * (new_level - prev_level)
              + (1.0 - beta) * phi * prev_trend;
        if (new_level != 0.0) {
            new_seasonal = gamma * (value / new_level)
                                 + (1.0 - gamma) * seasonal[season_idx];
        }
    }

    // only t % period is used: a step counter that would pass INT32_MAX moves back by whole periods, staying at
    // least two periods, as fit() leaves it (the period is at most a third of the range)
    int64_t next_t = static_cast<int64_t>(t) + 1;
    if (next_t > INT32_MAX) {
        next_t = 2 * static_cast<int64_t>(period) + next_t % period;
    }
    int new_t = static_cast<int>(next_t);

    // Compute one-step-ahead forecast; the next season differs from the one updated, as the period is at least 2
    double fc;
    int next_season = new_t % period;
    if (additive) {
        fc = new_level + phi * new_trend + seasonal[next_season];
    } else {
        fc = (new_level + phi * new_trend) * seasonal[next_season];
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclHoltWintersResult, xsink), xsink);
    rv->setKeyValue("forecast", fc, xsink);
    rv->setKeyValue("level", new_level, xsink);
    rv->setKeyValue("trend", new_trend, xsink);
    rv->setKeyValue("seasonal", new_seasonal, xsink);
    if (*xsink) {
        return nullptr;
    }

    level = new_level;
    trend = new_trend;
    seasonal[season_idx] = new_seasonal;
    t = new_t;
    return rv.release();
}

QoreListNode* QoreHoltWinters::forecast(int steps, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "model has not been fitted: call fit() before forecast()");
        return nullptr;
    }
    if (steps < 1) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "steps must be >= 1; got %d", steps);
        return nullptr;
    }

    bool additive = (seasonal_type == "additive");

    try {
        if (mlCheckMemory(mlBytes(steps, sizeof(QoreValue)), "HoltWinters forecast", xsink)) {
            return nullptr;
        }
        ReferenceHolder<QoreListNode> rv(new QoreListNode(floatTypeInfo), xsink);

        // the damped trend factor phi^1 + phi^2 + ... + phi^h is accumulated across the steps
        double phi_sum = 0.0;
        double phi_power = phi;
        for (int64_t h = 1; h <= steps; ++h) {
            if (!(h % 100000) && qore_check_cancel(xsink, "HoltWinters forecast")) {
                return nullptr;
            }
            int season_idx = static_cast<int>((static_cast<int64_t>(t) + h - 1) % period);
            double damped_trend;
            if (damped) {
                phi_sum += phi_power;
                phi_power *= phi;
                damped_trend = phi_sum * trend;
            } else {
                damped_trend = h * trend;
            }

            double fc;
            if (additive) {
                fc = level + damped_trend + seasonal[season_idx];
            } else {
                fc = (level + damped_trend) * seasonal[season_idx];
            }

            if (rv->push(fc, xsink)) {
                return nullptr;
            }
        }

        return rv.release();
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR", "a forecast of %d steps does not fit in the available memory",
            steps);
        return nullptr;
    }
}

QoreValue QoreHoltWinters::getLevel(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "model has not been fitted: call fit() first");
        return QoreValue();
    }
    return level;
}

QoreValue QoreHoltWinters::getTrend(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "model has not been fitted: call fit() first");
        return QoreValue();
    }
    return trend;
}

QoreListNode* QoreHoltWinters::getSeasonal(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-HOLTWINTERS-ERROR",
            "model has not been fitted: call fit() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(floatTypeInfo), xsink);
    for (size_t i = 0; i < seasonal.size(); ++i) {
        rv->push(seasonal[i], xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreHoltWinters::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, period);
    MLSerialization::writeScalar(buf, alpha);
    MLSerialization::writeScalar(buf, beta);
    MLSerialization::writeScalar(buf, gamma);
    MLSerialization::writeString(buf, seasonal_type);
    MLSerialization::writeBool(buf, damped);
    MLSerialization::writeScalar(buf, phi);
    // Model state
    MLSerialization::writeScalar(buf, level);
    MLSerialization::writeScalar(buf, trend);
    MLSerialization::writeDoubleVector(buf, seasonal);
    MLSerialization::writeInt32(buf, t);
    return buf;
}

QoreHoltWinters* QoreHoltWinters::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t period = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double alpha = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double beta = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double gamma = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string seasonal_type = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool damped = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double phi = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    double hw_level = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double hw_trend = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> seasonal = MLSerialization::readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t t = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844): fit() needs two
    // seasonal cycles of data, supports a period of at most a third of the int range and leaves the step counter at
    // the number of values it was given
    using namespace MLSerialization;
    if (checkEnd(remaining, "HoltWinters", xsink)
        || checkRange(period, 2, INT32_MAX / 3, "HoltWinters", "period", xsink)
        || checkOneOf(seasonal_type, {"additive", "multiplicative"}, "HoltWinters", "seasonal_type", xsink)
        || checkSize(seasonal.size(), period, "HoltWinters", "the number of seasonal factors", xsink)
        || checkRange(t, 2 * period, INT32_MAX, "HoltWinters", "the step counter", xsink)) {
        return nullptr;
    }
    // the constructor refuses phi <= 0 or phi >= 1 with damping, and sets it to 1 without damping
    if (damped ? (phi <= 0.0 || phi >= 1.0) : phi != 1.0) {
        stateError(xsink, "HoltWinters", "phi is %g but must be %s", phi, damped ? "in (0, 1) when damped" : "1 when "
            "not damped");
        return nullptr;
    }

    std::unique_ptr<QoreHoltWinters> obj(new QoreHoltWinters(
        period, alpha, beta, gamma, seasonal_type, damped, phi));
    obj->level = hw_level;
    obj->trend = hw_trend;
    obj->seasonal = std::move(seasonal);
    obj->t = t;
    obj->fitted = true;
    return obj.release();
}
