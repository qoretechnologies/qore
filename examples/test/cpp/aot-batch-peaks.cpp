// SPDX-License-Identifier: MIT
// The sampler takes this reading under its own mutex. Repeated reads within a phase give the same answer.
#include <qore/intern/QoreAOTBatchPeaks.h>
#include <atomic>
#include <cstring>

static std::atomic<unsigned> stage{0};

static QoreAOTBatchSample reading() noexcept {
    switch (stage.load()) {
        case 0: return {70, 0, 100, 4, 800};
        case 1: return {10, 5, 120, 2, 810};
        case 2: return {20, 3, 110, 3, 820};
        case 3: return {30, 1, 150, 8, 900};
        default: return {90, 2};
    }
}

int main(int argc, char** argv) {
    using Peaks = QoreAOTBatchPeaks;
    FILE* file = argc == 2 ? std::fopen(argv[1], "w+") : nullptr;
    if (!file) {
        return 1;
    }
    // Unwinding through an active sampler must join it.
    try {
        Peaks peaks(reading, file);
        throw 1;
    } catch (int) {
    }
    if (std::ftell(file) <= 0) {
        return 1;
    }
    std::rewind(file);
    Peaks peaks(reading);
    peaks.enter(Peaks::Parse);
    stage = 1;
    peaks.enter(Peaks::Aggregate);
    stage = 2;
    peaks.enter(Peaks::Prepare);
    stage = 3;
    peaks.enter(Peaks::Codegen);
    peaks.enter(Peaks::Join);
    stage = 4;
    peaks.report(file);
    peaks.finish();
    std::rewind(file);
    char buf[2048];
    buf[std::fread(buf, 1, sizeof(buf) - 1, file)] = 0;
    std::fclose(file);
    for (const char* expected : {
            "parse RssAnon=70 RssFile=5 cgroup-anon=120 cgroup-file=4",
            "aggregate RssAnon=20 RssFile=5",
            "prepare RssAnon=30 RssFile=3",
            "codegen RssAnon=90 RssFile=2 cgroup-anon=150 cgroup-file=8",
            "join RssAnon=90 RssFile=2",
            "process VmHWM=900"}) {
        if (!std::strstr(buf, expected)) {
            std::fprintf(stderr, "missing %s in %s", expected, buf);
            return 1;
        }
    }
}
