/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAOTBatchPeaks.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QOREAOTBATCHPEAKS_H
#define _QORE_INTERN_QOREAOTBATCHPEAKS_H

#include <qore/common.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <system_error>

struct DLLLOCAL QoreAOTBatchSample {
    static constexpr uint64_t missing = UINT64_MAX;
    uint64_t anon = missing, file = missing, group_anon = missing, group_file = missing, hwm = missing;
};

DLLLOCAL QoreAOTBatchSample qore_aot_batch_sample() noexcept;

// Only the coordinator changes phase, and only the sampler and coordinator take this lock.
// Take one reading at a boundary and include it on both sides, even for very short phases.
class DLLLOCAL QoreAOTBatchPeaks {
public:
    enum Phase { Setup, Parse, Aggregate, Prepare, Codegen, Join, Count };
    using Reader = QoreAOTBatchSample (*)() noexcept;
    static constexpr int interval_ms = 20;

    explicit QoreAOTBatchPeaks(Reader read, FILE* output = nullptr) : read(read), output(output) {
        sample(Setup);
        try {
            sampler = std::thread([this] {
                std::unique_lock<std::mutex> lock(m);
                while (!wake.wait_for(lock, std::chrono::milliseconds(interval_ms), [this] { return done; })) {
                    sample(current);
                }
            });
        } catch (const std::system_error&) {
            // Diagnostics must not prevent a compile if another thread cannot be started.
            periodic = false;
        }
    }

    ~QoreAOTBatchPeaks() {
        if (output && !done) {
            report(output);
        } else {
            finish();
        }
    }

    void enter(Phase phase) {
        std::lock_guard<std::mutex> lock(m);
        sample(phase);
        current = phase;
    }

    void finish() {
        {
            std::lock_guard<std::mutex> lock(m);
            if (done) {
                return;
            }
            sample(current);
            done = true;
        }
        wake.notify_one();
        if (sampler.joinable()) {
            sampler.join();
        }
    }

    void report(FILE* out) {
        finish();
        static constexpr const char* names[] = {"setup", "parse", "aggregate", "prepare", "codegen", "join"};
        fprintf(out, "AOT-BATCH-PEAKS: sampled peak (lower bound, boundaries");
        if (periodic) {
            fprintf(out, " and every %d ms", interval_ms);
        }
        fprintf(out, "), KiB\n");
        for (int i = 0; i < Count; ++i) {
            const auto& p = peaks[i];
            fprintf(out, "AOT-BATCH-PEAKS: %s", names[i]);
            print(out, "RssAnon", p.anon);
            print(out, "RssFile", p.file);
            print(out, "cgroup-anon", p.group_anon);
            print(out, "cgroup-file", p.group_file);
            fputc('\n', out);
        }
        fprintf(out, "AOT-BATCH-PEAKS: process");
        print(out, "VmHWM", hwm);
        fputc('\n', out);
    }

private:
    static void print(FILE* out, const char* name, uint64_t value) {
        if (value == QoreAOTBatchSample::missing) {
            fprintf(out, " %s=not available", name);
        } else {
            fprintf(out, " %s=%llu", name, static_cast<unsigned long long>(value));
        }
    }

    static void update(uint64_t& peak, uint64_t value) {
        if (peak == QoreAOTBatchSample::missing || (value != QoreAOTBatchSample::missing && value > peak)) {
            peak = value;
        }
    }

    void sample(Phase next) {
        auto s = read();
        update(hwm, s.hwm);
        auto record = [&](Phase phase) {
            auto& p = peaks[phase];
            update(p.anon, s.anon);
            update(p.file, s.file);
            update(p.group_anon, s.group_anon);
            update(p.group_file, s.group_file);
        };
        record(current);
        if (next != current) {
            record(next);
        }
        // The coordinator can join while the last workers are still emitting objects.
        if (current == Join) {
            record(Codegen);
        }
    }

    Reader read;
    FILE* output;
    Phase current = Setup;
    QoreAOTBatchSample peaks[Count];
    uint64_t hwm = QoreAOTBatchSample::missing;
    std::mutex m;
    std::condition_variable wake;
    bool done = false;
    bool periodic = true;
    std::thread sampler;
};

#endif
