/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Checks that the native stream readers return every byte value (0 - 255) from peek and keep bytes 0x80 - 0xff in
 * null-terminated string reads, and refuse a number of bytes read that is not possible; run by stream-peek-bytes.qtest
 */
#include <qore/Qore.h>
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/BinaryInputStream.h"
#include "qore/intern/StringInputStream.h"
#include "qore/intern/BufferedStreamReader.h"
#include "qore/intern/SharedTransform.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

extern QoreClass* QC_TRANSFORM;

// the library does not export the base class's own versions of these, which a transform defined here inherits
size_t Transform::outputBufferSize() {
    return 4096;
}

size_t Transform::inputBufferSize() {
    return 4096;
}

static void require(bool valid, const std::string& message) {
    if (!valid) {
        throw std::runtime_error(message);
    }
}

//! returns a binary with every byte value from 0 to 255
static BinaryNode* make_all_bytes() {
    BinaryNode* b = new BinaryNode;
    for (int i = 0; i < 256; ++i) {
        unsigned char c = static_cast<unsigned char>(i);
        b->append(&c, 1);
    }
    return b;
}

//! creates a reader of the given data: an unbuffered StreamReader if bufsize is 0, otherwise a BufferedStreamReader
static StreamReader* make_reader(InputStream* is, int64 bufsize, ExceptionSink* xsink) {
    if (!bufsize) {
        return new StreamReader(xsink, is, QCS_ISO_8859_1);
    }
    return new BufferedStreamReader(xsink, is, QCS_ISO_8859_1, bufsize);
}

//! checks peek on each byte of a stream with every byte value through the given reader
static void check_reader_peek(int64 bufsize) {
    std::string label = bufsize ? "BufferedStreamReader (buffer " + std::to_string(bufsize) + ")" : "StreamReader";
    ExceptionSink xsink;
    SimpleRefHolder<BinaryNode> data(make_all_bytes());
    ReferenceHolder<StreamReader> reader(make_reader(new BinaryInputStream(*data), bufsize, &xsink), &xsink);
    require(!xsink, label + ": constructor");
    for (int i = 0; i < 256; ++i) {
        int64 p = reader->peekCheck(&xsink);
        require(!xsink, label + ": peek raised an exception at byte " + std::to_string(i));
        require(p == i, label + ": peek returned " + std::to_string(p) + " for byte " + std::to_string(i));
        // peek does not consume the byte
        require(reader->peekCheck(&xsink) == i && !xsink, label + ": second peek at byte " + std::to_string(i));
        int64 v = reader->readu1(&xsink);
        require(!xsink && v == i, label + ": read returned " + std::to_string(v) + " for byte "
            + std::to_string(i));
    }
    // only the end of the stream is reported as the end of the stream
    require(reader->peekCheck(&xsink) == -1, label + ": peek at the end of the stream");
    require(xsink.isException(), label + ": no exception at the end of the stream");
    QoreValue err = xsink.getExceptionErr();
    require(err.getType() == NT_STRING
        && !strcmp(err.get<const QoreStringNode>()->c_str(), "END-OF-STREAM-ERROR"),
        label + ": wrong exception at the end of the stream");
    xsink.clear();
}

//! checks that null-terminated string reads keep bytes 0x80 - 0xff (line reads are checked by the Qore test)
static void check_reader_strings(int64 bufsize) {
    std::string label = bufsize ? "BufferedStreamReader (buffer " + std::to_string(bufsize) + ")" : "StreamReader";
    ExceptionSink xsink;
    // "\x80\xfe" + null + "\xfd\xff" + null
    const char text[] = "\x80\xfe\0\xfd\xff";
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(text, sizeof(text), QCS_ISO_8859_1));
    ReferenceHolder<StreamReader> reader(make_reader(new StringInputStream(*str), bufsize, &xsink), &xsink);
    require(!xsink, label + ": constructor");

    SimpleRefHolder<QoreStringNode> s(reader->readNullTerminatedString(&xsink));
    require(!xsink && s && s->size() == 2 && !memcmp(s->c_str(), "\x80\xfe", 2),
        label + ": null-terminated string with bytes 0x80 - 0xff");
    s = reader->readNullTerminatedString(&xsink);
    require(!xsink && s && s->size() == 2 && !memcmp(s->c_str(), "\xfd\xff", 2),
        label + ": second null-terminated string with bytes 0x80 - 0xff");
}

//! checks peek on the input streams directly
static void check_stream_peek() {
    ExceptionSink xsink;
    SimpleRefHolder<BinaryNode> data(make_all_bytes());
    ReferenceHolder<InputStream> bis(new BinaryInputStream(*data), &xsink);
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(static_cast<const char*>(data->getPtr()), data->size(),
        QCS_ISO_8859_1));
    ReferenceHolder<InputStream> sis(new StringInputStream(*str), &xsink);
    for (InputStream* is : {*bis, *sis}) {
        std::string label = is->getName();
        for (int i = 0; i < 256; ++i) {
            int64 p = is->peek(&xsink);
            require(!xsink && p == i, label + ": peek returned " + std::to_string(p) + " for byte "
                + std::to_string(i));
            unsigned char c;
            require(is->read(&c, 1, &xsink) == 1 && !xsink && c == i, label + ": read at byte "
                + std::to_string(i));
        }
        require(is->peek(&xsink) == -1 && !xsink, label + ": peek at the end of the stream");
    }
}

//! gives some bytes, and then says that it read a number of bytes that it cannot have read
class CountInputStream : public InputStream {
public:
    DLLLOCAL CountInputStream(const std::string& good, bool negative, int64 count) : good(good), negative(negative),
            count(count) {
    }

    DLLLOCAL const char* getName() override {
        return "CountInputStream";
    }

    DLLLOCAL int64 read(void* ptr, int64 limit, ExceptionSink* xsink) override {
        if (pos < good.size()) {
            *static_cast<char*>(ptr) = good[pos++];
            return 1;
        }
        return negative ? -count : limit + count;
    }

    DLLLOCAL int64 peek(ExceptionSink* xsink) override {
        return 'a';
    }

private:
    std::string good;
    size_t pos = 0;
    bool negative;
    int64 count;
};

//! uses the stream in each way; the readers are called by Qore code, as they are not a part of the library's API
static const char* count_program = R"(
%modern
string sub check(string cls, string method, InputStream is) {
    try {
        if (cls == "TransformInputStream") {
            TransformInputStream t(is, get_compressor(COMPRESSION_ALG_GZIP));
            while (t.read(100)) {
            }
        } else {
            StreamReader r = cls == "BufferedStreamReader"
                ? new BufferedStreamReader(is, "UTF-8", 3)
                : new StreamReader(is, cls == "StreamReader UTF-16LE" ? "UTF-16LE" : "UTF-8");
            call_object_method(r, method);
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}
)";

//! checks that a stream that gives a number of bytes above the limit or below 0 is refused
static void check_counts() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_DEFAULT, xsink);
    pgm->parse(count_program, "counts", &xsink);
    require(!xsink, "the program for the counts");
    const std::pair<const char*, const char*> calls[] = {
        {"StreamReader", "readBinary"}, {"StreamReader", "readLine"}, {"StreamReader", "readString"},
        {"StreamReader", "readi8"}, {"BufferedStreamReader", "readBinary"}, {"BufferedStreamReader", "readLine"},
        {"BufferedStreamReader", "readString"}, {"BufferedStreamReader", "readi8"}, {"TransformInputStream", ""},
        {"StreamReader UTF-16LE", "readLine"},
    };
    // the bytes that are read before
    const std::vector<std::string> text = {std::string(), "aaaaa"};
    // after a carriage return in UTF-16, the reader looks for a line feed
    const std::vector<std::string> line = {std::string(), std::string("a\0\r\0", 4), std::string("a\0\r\0\n", 5)};
    for (const auto& call : calls) {
        for (const std::string& good : std::string(call.first) == "StreamReader UTF-16LE" ? line : text) {
            for (bool negative : {false, true}) {
                for (int64 count : {static_cast<int64>(1), static_cast<int64>(4), static_cast<int64>(1) << 40}) {
                    std::string label = std::string(call.first) + " " + call.second + " " + std::to_string(good.size())
                        + (negative ? " -" : " +") + std::to_string(count);
                    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
                    args->push(new QoreStringNode(call.first), &xsink);
                    args->push(new QoreStringNode(call.second), &xsink);
                    args->push(new QoreObject(QC_INPUTSTREAM, *pgm, new CountInputStream(good, negative, count)),
                        &xsink);
                    ValueHolder rv(pgm->callFunction("check", *args, &xsink), &xsink);
                    require(!xsink && rv->getType() == NT_STRING, label + ": the call failed");
                    std::string err = rv->get<const QoreStringNode>()->c_str();
                    require(err == "INPUT-STREAM-ERROR", label + ": " + err);
                }
            }
        }
    }
}

//! gives its input as it is; waits in its first call until it is let go
class WaitingTransform : public SharedTransform {
public:
    DLLLOCAL std::pair<int64, int64> apply(const void* src, int64 srcLen, void* dst, int64 dstLen,
            ExceptionSink* xsink) override {
        std::unique_lock<std::mutex> lock(m);
        if (!calls++) {
            cond.notify_all();
            cond.wait(lock, [this] { return released; });
        }
        int64 size = std::min(srcLen, dstLen);
        if (size) {
            memcpy(dst, src, size);
        }
        return {size, size};
    }

    //! returns when the first call runs
    DLLLOCAL void waitForCall() {
        std::unique_lock<std::mutex> lock(m);
        require(cond.wait_for(lock, std::chrono::minutes(5), [this] { return calls > 0; }),
            "the transform is not called");
    }

    DLLLOCAL void release() {
        std::lock_guard<std::mutex> lock(m);
        released = true;
        cond.notify_all();
    }

    DLLLOCAL int getCalls() {
        std::lock_guard<std::mutex> lock(m);
        return calls;
    }

private:
    std::mutex m;
    std::condition_variable cond;
    int calls = 0;
    bool released = false;
};

//! a class of a binary module, which knows nothing of the mark
class PlainTransform : public Transform {
public:
    DLLLOCAL std::pair<int64, int64> apply(const void* src, int64 srcLen, void* dst, int64 dstLen,
            ExceptionSink* xsink) override {
        int64 size = std::min(srcLen, dstLen);
        if (size) {
            memcpy(dst, src, size);
        }
        return {size, size};
    }
};

static const char* transform_program = R"(
%modern
our Queue results();
string sub use(string cls, Transform t) {
    try {
        if (cls == "in") {
            TransformInputStream s(new BinaryInputStream(<0102>), t);
            return s.read(10).toHex();
        }
        BinaryOutputStream os();
        TransformOutputStream s(os, t);
        s.write(<0102>);
        return os.getData().toHex();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
sub start(string cls, Transform t) {
    background sub () { results.push(use(cls, t)); }();
}
string sub finish() {
    return results.get();
}
)";

//! calls a function of the program and returns its string
static std::string call_program(QoreProgram* pgm, const char* name, const char* cls, QoreObject* transform) {
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
    if (cls) {
        args->push(new QoreStringNode(cls), &xsink);
        args->push(transform->refSelf(), &xsink);
    }
    ValueHolder rv(pgm->callFunction(name, *args, &xsink), &xsink);
    require(!xsink, std::string("the call of ") + name);
    return rv->getType() == NT_STRING ? rv->get<const QoreStringNode>()->c_str() : "";
}

//! checks that a transform refuses a call that comes in the middle of another one, in another thread
static void check_transforms() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_DEFAULT, xsink);
    pgm->parse(transform_program, "transforms", &xsink);
    require(!xsink, "the program for the transforms");
    // creates the queue
    pgm->run(&xsink);
    require(!xsink, "the start of the program for the transforms");
    for (const char* first : {"in", "out"}) {
        for (const char* second : {"in", "out"}) {
            std::string label = std::string(first) + " and " + second;
            // the object owns the transform
            WaitingTransform* t = new WaitingTransform;
            ReferenceHolder<QoreObject> obj(new QoreObject(QC_TRANSFORM, *pgm, t), &xsink);
            call_program(*pgm, "start", first, *obj);
            t->waitForCall();
            std::string err = call_program(*pgm, "use", second, *obj);
            int calls = t->getCalls();
            t->release();
            std::string rv = call_program(*pgm, "finish", nullptr, nullptr);
            require(err == "STREAM-IN-USE-ERROR", label + ": " + err);
            require(calls == 1, label + ": the transform was called");
            require(rv == "0102", label + ": the first call gave " + rv);
            require(call_program(*pgm, "use", second, *obj) == "0102", label + ": a later call");
        }
    }
    for (const char* cls : {"in", "out"}) {
        ReferenceHolder<QoreObject> obj(new QoreObject(QC_TRANSFORM, *pgm, new PlainTransform), &xsink);
        require(call_program(*pgm, "use", cls, *obj) == "0102", std::string("a transform of a module: ") + cls);
    }
}

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int status = 0;
    try {
        check_stream_peek();
        check_counts();
        check_transforms();
        for (int64 bufsize : {0, 1, 3, 4096}) {
            check_reader_peek(bufsize);
            check_reader_strings(bufsize);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        status = 1;
    }
    qore_cleanup();
    if (!status) {
        std::printf("PASS: stream peek\n");
    }
    return status;
}
