/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Checks that the native stream readers return every byte value (0 - 255) from peek and keep bytes 0x80 - 0xff in
 * null-terminated string reads, that a number of bytes read that is not possible is refused, and that a stream that is
 * closed is refused where it is written; run by stream-peek-bytes.qtest
 */
#include <qore/Qore.h>
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/BinaryInputStream.h"
#include "qore/intern/BinaryOutputStream.h"
#include "qore/intern/FileInputStream.h"
#include "qore/intern/FileOutputStream.h"
#include "qore/intern/StringInputStream.h"
#include "qore/intern/StringOutputStream.h"
#include "qore/intern/BufferedStreamReader.h"
#include "qore/intern/SharedTransform.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern QoreClass* QC_TRANSFORM;

//! the number of the next allocation of this thread that fails, also in the library; 0: none
static thread_local int fail_allocation = 0;

void* operator new(size_t size) {
    if (fail_allocation && !--fail_allocation) {
        throw std::bad_alloc();
    }
    if (void* rv = malloc(size ? size : 1)) {
        return rv;
    }
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept {
    free(ptr);
}

void operator delete(void* ptr, size_t) noexcept {
    free(ptr);
}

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

//! returns the template for a temporary name in the directory of this run, so that the test runner sees what is left
static std::string tempTemplate() {
    const char* dir = getenv("TMPDIR");
    return std::string(dir && *dir ? dir : "/tmp") + "/qore-stream-peek-XXXXXX";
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
    DLLLOCAL CountInputStream(const std::string& good, bool negative, int64 count, int fd = -1) : good(good),
            negative(negative), count(count), fd(fd) {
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

    //! a stream without a descriptor is taken as one in memory
    DLLLOCAL bool isIoThreadSafe() const override {
        return true;
    }

    DLLLOCAL bool supportsNonBlockingIo() const override {
        return fd >= 0;
    }

    DLLLOCAL int getPollableDescriptor() const override {
        return fd;
    }

private:
    std::string good;
    size_t pos = 0;
    bool negative;
    int64 count;
    //! a descriptor that can be read, for the readers that wait for one; it is not read
    int fd;
};

//! uses the stream in each way; the readers are called by Qore code, as they are not a part of the library's API
static const char* count_program = R"(
%modern
#! the outer limit of every wait
const Limit = 30s;

#! runs an operation to its end
nothing sub run(AbstractPollOperation op) {
    int end = clock_get_monotonic_us() + Limit.durationMicroseconds();
    while (*hash<SocketPollInfo> info = op.continuePoll()) {
        if (clock_get_monotonic_us() > end) {
            op.abort();
            throw "TEST-TIMEOUT", op.getState();
        }
        Socket::poll((info,), 1s);
    }
}

binary sub frame(int type, int flags, int stream_id, binary payload) {
    return parse_hex_string(sprintf("%06x%02x%02x%08x", payload.size(), type, flags, stream_id)) + payload;
}

#! returns a server's socket on which a client has asked for a response on stream 1 with HTTP/2
Socket sub http2(Socket client, Socket server) {
    binary block = binary();
    foreach hash<auto> h in ({":method": "GET", ":scheme": "http", ":path": "/", ":authority": "localhost"}
            .pairIterator()) {
        block += <00> + parse_hex_string(sprintf("%02x", h.key.size())) + binary(h.key)
            + parse_hex_string(sprintf("%02x", h.value.size())) + binary(h.value);
    }
    client.send(binary("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") + frame(4, 0, 0, binary()) + frame(1, 5, 1, block));
    run(server.startPollReadHttp2Request());
    return server;
}

#! reads frames until the one that resets stream 1, or the end of its data
string sub readReset(Socket client, Socket server) {
    # the server's session writes when it is read
    AbstractPollOperation op = server.startPollReadHttp2Request();
    on_exit op.abort();
    int end = clock_get_monotonic_us() + Limit.durationMicroseconds();
    while (clock_get_monotonic_us() < end) {
        op.continuePoll();
        if (!client.isDataAvailable(10ms)) {
            continue;
        }
        binary head = client.recvBinary(9, Limit);
        int size = (head[0] << 16) + (head[1] << 8) + head[2];
        if (size) {
            client.recvBinary(size, Limit);
        }
        if (head[3] == 3) {
            return "INPUT-STREAM-ERROR";
        }
        if (!head[3] && (head[4] & 1)) {
            return "the response has its end";
        }
    }
    return "TEST-TIMEOUT";
}

#! continues the operations until the condition is met
nothing sub pump(list<AbstractPollOperation> ops, code<bool()> done) {
    int end = clock_get_monotonic_us() + Limit.durationMicroseconds();
    while (!done()) {
        if (clock_get_monotonic_us() > end) {
            throw "TEST-TIMEOUT", foldl $1 + ", " + $2, (map $1.getState(), ops);
        }
        list<hash<SocketPollInfo>> infos = ();
        foreach AbstractPollOperation op in (ops) {
            if (!op.goalReached() && (*hash<SocketPollInfo> info = op.continuePoll())) {
                infos += info;
            }
        }
        if (infos) {
            Socket::poll(infos, 10ms);
        }
    }
}

#! sends the stream as the body of a response with HTTP/3: with an operation of its own, or by the session
string sub http3(string method, InputStream is) {
    Socket server();
    server.bindINET("127.0.0.1", "0", False, AF_INET, SOCK_DGRAM);
    server.setCertificate(new SSLCertificate(ENV.QORE_STREAM_PEEK_CERT));
    server.setPrivateKey(new SSLPrivateKey(ENV.QORE_STREAM_PEEK_KEY));
    Socket client();
    client.bindINET("127.0.0.1", "0", False, AF_INET, SOCK_DGRAM);
    client.setSslVerifyMode(SSL_VERIFY_NONE);
    AbstractPollOperation sop = server.startPollQuicAccept();
    AbstractPollOperation cop = client.startPollQuicConnect("127.0.0.1", server.getSocketInfo().port);
    bool sent = False;
    pump((sop, cop), bool sub () {
        if (!sent && cop.getState() == "reading") {
            client.submitQuicRequest("GET", "/");
            sent = True;
        }
        return sop.goalReached();
    });
    hash<auto> req = sop.getOutput();
    if (method == "startPollQuicSendStreamingResponse") {
        sop = server.startPollQuicSendStreamingResponse(req.session_id, req.stream_id, 200, NOTHING, is);
        pump((sop, cop), bool sub () { return sop.goalReached(); });
        return "the response has its end";
    }
    server.submitQuicStreamingResponseWithStream(req.session_id, req.stream_id, 200, NOTHING, is);
    sop = server.startPollQuicAccept();
    pump((sop, cop), bool sub () { return cop.goalReached(); });
    *string err = cop.getOutput().err;
    return err == "QUIC-STREAM-RESET" ? "INPUT-STREAM-ERROR" : err ?? "the response has its end";
}

string sub check(string cls, string method, InputStream is) {
    try {
        if (cls == "Serializable") {
            auto x = Serializable::deserialize(is);
        } else if (cls == "Socket") {
            Socket s();
            s.bindINET("127.0.0.1", "0");
            s.listen();
            Socket c();
            c.connect("127.0.0.1:" + s.getSocketInfo().port, 30s);
            Socket a = s.accept(30s);
            if (method == "sendFromInputStream") {
                c.sendFromInputStream(is, -1, 30s);
            } else if (method == "startPollSendHttpResponseWithStream") {
                run(a.startPollSendHttpResponseWithStream(200, "OK", "1.1", NOTHING, is, 100000));
            } else if (method == "startPollSendHttp2StreamingResponse") {
                run(http2(c, a).startPollSendHttp2StreamingResponse(1, 200, NOTHING, is));
            } else if (method == "submitHttp2StreamingResponseWithStream") {
                http2(c, a).submitHttp2StreamingResponseWithStream(1, 200, {}, is);
                return readReset(c, a);
            } else {
                c.sendHTTPChunkedBodyFromInputStream(is, 4096, 30s);
            }
        } else if (cls == "HTTP/3 with a descriptor") {
            return http3(method, is);
        } else if (cls == "HTTPClient") {
            Socket s();
            s.bindINET("127.0.0.1", "0");
            s.listen();
            HTTPClient h({"url": "http://127.0.0.1:" + s.getSocketInfo().port, "timeout": Limit});
            h.sendChunked(output_stream: new BinaryOutputStream(), input_stream: is, method: "POST", path: "/");
        } else if (cls == "TransformInputStream") {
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

static void require_closed(ExceptionSink& xsink, const std::string& label,
    const char* expected = "OUTPUT-STREAM-CLOSED-ERROR");

//! checks that a stream that gives a number of bytes above the limit or below 0 is refused
static void check_counts() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_DEFAULT, xsink);
    pgm->parse(count_program, "counts", &xsink);
    require(!xsink, "the program for the counts");
    require(getenv("QORE_STREAM_PEEK_CERT") && getenv("QORE_STREAM_PEEK_KEY"),
        "the certificate and the key for HTTP/3, which stream-peek-bytes.qtest gives");
    const std::pair<const char*, const char*> calls[] = {
        {"StreamReader", "readBinary"}, {"StreamReader", "readLine"}, {"StreamReader", "readString"},
        {"StreamReader", "readi8"}, {"BufferedStreamReader", "readBinary"}, {"BufferedStreamReader", "readLine"},
        {"BufferedStreamReader", "readString"}, {"BufferedStreamReader", "readi8"}, {"TransformInputStream", ""},
        {"StreamReader UTF-16LE", "readLine"}, {"Socket", "sendFromInputStream"},
        {"Socket", "sendHTTPChunkedBodyFromInputStream"}, {"Socket with a descriptor", "sendFromInputStream"},
        {"Socket with a descriptor", "sendHTTPChunkedBodyFromInputStream"}, {"Serializable", ""},
        {"Socket", "startPollSendHttpResponseWithStream"},
        {"Socket with a descriptor", "startPollSendHttpResponseWithStream"},
        {"Socket", "startPollSendHttp2StreamingResponse"},
        {"Socket with a descriptor", "startPollSendHttp2StreamingResponse"},
        {"Socket with a descriptor", "submitHttp2StreamingResponseWithStream"},
        {"HTTP/3 with a descriptor", "startPollQuicSendStreamingResponse"},
        {"HTTP/3 with a descriptor", "submitQuicStreamingResponseWithStream"}, {"HTTPClient", "sendChunked"},
    };
    // a descriptor that can always be read
    int fds[2];
    require(!pipe(fds) && ::write(fds[1], "x", 1) == 1, "a pipe");
    // the bytes that are read before
    const std::vector<std::string> text = {std::string(), "aaaaa"};
    // the first byte of serialized data is a part of its mark
    const std::vector<std::string> none = {std::string()};
    // after a carriage return in UTF-16, the reader looks for a line feed
    const std::vector<std::string> line = {std::string(), std::string("a\0\r\0", 4), std::string("a\0\r\0\n", 5)};
    for (const auto& call : calls) {
        std::string cls = call.first;
        bool descriptor = cls.find(" with a descriptor") != std::string::npos;
        if (cls == "Socket with a descriptor") {
            cls = "Socket";
        }
        for (const std::string& good : cls == "StreamReader UTF-16LE" ? line : cls == "Serializable" ? none : text) {
            for (bool negative : {false, true}) {
                for (int64 count : {static_cast<int64>(1), static_cast<int64>(4), static_cast<int64>(1) << 40}) {
                    std::string label = std::string(call.first) + " " + call.second + " " + std::to_string(good.size())
                        + (negative ? " -" : " +") + std::to_string(count);
                    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
                    args->push(new QoreStringNode(cls), &xsink);
                    args->push(new QoreStringNode(call.second), &xsink);
                    args->push(new QoreObject(QC_INPUTSTREAM, *pgm,
                        new CountInputStream(good, negative, count, descriptor ? fds[0] : -1)), &xsink);
                    ValueHolder rv(pgm->callFunction("check", *args, &xsink), &xsink);
                    require(!xsink && rv->getType() == NT_STRING, label + ": the call failed");
                    std::string err = rv->get<const QoreStringNode>()->c_str();
                    require(err == "INPUT-STREAM-ERROR", label + ": " + err);
                }
            }
        }
    }
    ::close(fds[0]);
    ::close(fds[1]);

    // a stream that raised an exception has read nothing, whatever it returns
    {
        ReferenceHolder<InputStream> is(new CountInputStream(std::string(), false, 0), &xsink);
        require(is->checkCount(10, 10, &xsink) == 10 && !is->checkCount(0, 10, &xsink) && !xsink,
            "the numbers of bytes up to the limit");
        xsink.raiseException("TEST-ERROR", "a failed read");
        require(is->checkCount(5, 10, &xsink) == -1 && is->checkCount(11, 10, &xsink) == -1, "a failed read");
        require_closed(xsink, "a failed read", "TEST-ERROR");
    }

    // the methods that the streams of the library have for Qore code
    for (const char* method : {"read", "readNonBlock", "readWithTimeout"}) {
        for (bool negative : {false, true}) {
            for (int64 count : {static_cast<int64>(1), static_cast<int64>(4), static_cast<int64>(1) << 40}) {
                std::string name = method;
                std::string label = name + (negative ? " -" : " +") + std::to_string(count);
                ReferenceHolder<InputStream> is(new CountInputStream("a", negative, count), &xsink);
                // the first call gives the byte, the second one the count
                for (int i = 0; i < 2 && !xsink; ++i) {
                    SimpleRefHolder<BinaryNode> b(name == "read" ? is->readHelper(100, &xsink)
                        : name == "readNonBlock" ? is->readNonBlockHelper(100, &xsink)
                        : is->readWithTimeoutHelper(100, 30000, &xsink));
                    require(i || (!xsink && b && b->size() == 1), label + ": the first call");
                }
                require(xsink, label + ": no exception");
                QoreStringDataHelper err(xsink.getExceptionErr());
                std::string code = err.c_str();
                xsink.clear();
                require(code == "INPUT-STREAM-ERROR", label + ": " + code);
            }
        }
    }
}

//! checks that the exception was raised, and clears it
static void require_closed(ExceptionSink& xsink, const std::string& label, const char* expected) {
    require(xsink, label + ": no exception");
    QoreStringDataHelper err(xsink.getExceptionErr());
    std::string code = err.c_str();
    xsink.clear();
    require(code == expected, label + ": " + code);
}

//! creates the streams that are closed in the test
static const char* closed_program = R"(
%modern
OutputStream sub create(string cls, string path) {
    switch (cls) {
        case "BinaryOutputStream": return new BinaryOutputStream();
        case "StringOutputStream": return new StringOutputStream();
        case "FileOutputStream": return new FileOutputStream(path);
        case "TransformOutputStream":
            return new TransformOutputStream(new BinaryOutputStream(), get_compressor(COMPRESSION_ALG_ZLIB));
        case "EncodingConversionOutputStream":
            return new EncodingConversionOutputStream(new BinaryOutputStream(), "utf-8", "iso-8859-1");
    }
    throw "TEST-ERROR", cls;
}
)";

//! checks that streams that are closed refuse the calls of code that does not check them before
static void check_closed() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_DEFAULT, xsink);
    pgm->parse(closed_program, "closed", &xsink);
    require(!xsink, "cannot parse the program for the closed streams");
    std::string path = tempTemplate();
    int fd = mkstemp(&path[0]);
    require(fd >= 0, "a temporary file");
    ::close(fd);
    for (const char* cls : {"BinaryOutputStream", "StringOutputStream", "FileOutputStream", "TransformOutputStream",
            "EncodingConversionOutputStream"}) {
        std::string label = cls;
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
        args->push(new QoreStringNode(cls), &xsink);
        args->push(new QoreStringNode(path), &xsink);
        ValueHolder rv(pgm->callFunction("create", *args, &xsink), &xsink);
        require(!xsink && rv->getType() == NT_OBJECT, label + ": the constructor");
        ReferenceHolder<OutputStream> os(static_cast<OutputStream*>(
            rv->get<const QoreObject>()->getReferencedPrivateData(QC_OUTPUTSTREAM->getID(), &xsink)), &xsink);
        require(!xsink && *os, label + ": the stream");
        os->write("abc", 3, &xsink);
        os->close(&xsink);
        require(!xsink, label + ": the calls before");
        require(os->isClosed(), label + ": not closed");
        os->write("abc", 3, &xsink);
        require_closed(xsink, label + "::write()");
        os->writeNonBlock("abc", 3, &xsink);
        // a file has always given its own exception here
        require_closed(xsink, label + "::writeNonBlock()",
            label == "FileOutputStream" ? "FILE-WRITE-ERROR" : "OUTPUT-STREAM-CLOSED-ERROR");
        os->close(&xsink);
        require_closed(xsink, label + "::close()");
    }
    ::unlink(path.c_str());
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

//! gives the mark of a stream; nothing is made of this class
template <class Stream>
struct MarkOf : public Stream {
    static QoreInUseMark& get(Stream& s) {
        return s.*(&MarkOf::mark);
    }
};

//! removes files and their directory at the end of a test
struct remove_files {
    std::vector<std::string> paths;
    std::string dir;

    ~remove_files() {
        for (auto& i : paths) {
            ::unlink(i.c_str());
        }
        ::rmdir(dir.c_str());
    }
};

//! checks that each of the calls is refused while another one runs, and gives its result afterwards
static void check_held(const char* name, QoreInUseMark& mark, const std::vector<std::pair<const char*,
        std::function<bool(ExceptionSink&)>>>& calls) {
    ExceptionSink xsink;
    for (auto& i : calls) {
        std::string label = std::string(name) + "::" + i.first + "()";
        {
            QoreInUseHelper running(mark, "TEST-ERROR", "test", &xsink);
            require(static_cast<bool>(running), label + ": the mark is not free");
            i.second(xsink);
            require_closed(xsink, label, "STREAM-IN-USE-ERROR");
        }
        require(i.second(xsink) && !xsink, label + ": wrong result after the call has ended");
    }
}

static std::string to_string(const BinaryNode* data) {
    return std::string(static_cast<const char*>(data->getPtr()), data->size());
}

static std::string to_string(const QoreStringNode* data) {
    return std::string(data->c_str(), data->size());
}

//! checks that a stream keeps its data and can be used if there is no memory for the new buffer of getData()
/** Each allocation of the call fails once: the first one, then the second one, until the call succeeds.
*/
template <class Stream>
static void check_data_kept() {
    ExceptionSink xsink;
    SimpleRefHolder<Stream> s(new Stream);
    const std::string label = std::string(s->getName()) + "::getData() without memory: ";
    std::string expected;
    for (int failed = 0; ; ++failed) {
        s->write("ab", 2, &xsink);
        require(!xsink, label + "write()");
        expected += "ab";
        fail_allocation = failed + 1;
        try {
            auto* data = s->getData(&xsink);
            fail_allocation = 0;
            const bool same = !xsink && data && to_string(data) == expected;
            if (data) {
                data->deref();
            }
            require(same, label + "the data");
            require(failed > 0, label + "no allocation failed");
            break;
        } catch (const std::bad_alloc&) {
            require(!xsink && !s->isClosed(), label + "the stream is open");
        }
    }
    // the data was taken
    s->write("c", 1, &xsink);
    auto* rest = s->getData(&xsink);
    const bool same = !xsink && rest && to_string(rest) == "c";
    if (rest) {
        rest->deref();
    }
    require(same, label + "the data after it");
}

//! checks the marks of the streams in memory
static void check_memory_streams() {
    check_data_kept<BinaryOutputStream>();
    check_data_kept<StringOutputStream>();
    char c[2];
    {
        SimpleRefHolder<BinaryOutputStream> s(new BinaryOutputStream);
        check_held("BinaryOutputStream", MarkOf<BinaryOutputStream>::get(**s), {
            {"write", [&](ExceptionSink& x) { s->write("ab", 2, &x); return true; }},
            {"getData", [&](ExceptionSink& x) {
                SimpleRefHolder<BinaryNode> b(s->getData(&x));
                return b && b->size() == 2 && !memcmp(b->getPtr(), "ab", 2);
            }},
            {"close", [&](ExceptionSink& x) { s->close(&x); return s->isClosed(); }},
        });
        ExceptionSink xsink;
        require(!s->getData(&xsink), "BinaryOutputStream: data after close()");
        require_closed(xsink, "BinaryOutputStream::getData()", "OUTPUT-STREAM-CLOSED-ERROR");
    }
    {
        SimpleRefHolder<StringOutputStream> s(new StringOutputStream);
        check_held("StringOutputStream", MarkOf<StringOutputStream>::get(**s), {
            {"write", [&](ExceptionSink& x) { s->write("ab", 2, &x); return true; }},
            {"hasData", [&](ExceptionSink& x) { return s->hasData(&x); }},
            {"getData", [&](ExceptionSink& x) {
                SimpleRefHolder<QoreStringNode> str(s->getData(&x));
                return str && !strcmp(str->c_str(), "ab");
            }},
            {"close", [&](ExceptionSink& x) { s->close(&x); return s->isClosed(); }},
        });
        ExceptionSink xsink;
        require(!s->getData(&xsink), "StringOutputStream: data after close()");
        require_closed(xsink, "StringOutputStream::getData()", "OUTPUT-STREAM-CLOSED-ERROR");
    }
    SimpleRefHolder<QoreStringNode> text(new QoreStringNode("ab"));
    // a refused call does not change the position
    {
        SimpleRefHolder<BinaryInputStream> s(new BinaryInputStream(*text));
        check_held("BinaryInputStream", MarkOf<BinaryInputStream>::get(**s), {
            {"peek", [&](ExceptionSink& x) { return s->peek(&x) == 'a'; }},
            {"read", [&](ExceptionSink& x) { return s->read(c, 2, &x) == 2 && !memcmp(c, "ab", 2); }},
        });
    }
    {
        SimpleRefHolder<StringInputStream> s(new StringInputStream(*text));
        check_held("StringInputStream", MarkOf<StringInputStream>::get(**s), {
            {"peek", [&](ExceptionSink& x) { return s->peek(&x) == 'a'; }},
            {"read", [&](ExceptionSink& x) { return s->read(c, 2, &x) == 2 && !memcmp(c, "ab", 2); }},
        });
    }
}

//! creates the streams of files
static const char* file_program = R"(
%modern
InputStream sub create_input(string path) {
    return new FileInputStream(path);
}
OutputStream sub create_output(string path) {
    return new FileOutputStream(path);
}
OutputStream sub standard_output(string name) {
    return name == "stdout_stream" ? stdout_stream : stderr_stream;
}
)";

//! returns the stream that a function of the program creates; the caller owns the reference
template <class Stream>
static Stream* create_file_stream(QoreProgramHelper& pgm, const char* func, qore_classid_t cid,
        const std::string& path) {
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
    args->push(new QoreStringNode(path), &xsink);
    ValueHolder rv(pgm->callFunction(func, *args, &xsink), &xsink);
    require(!xsink && rv->getType() == NT_OBJECT, std::string(func) + "()");
    Stream* s = static_cast<Stream*>(rv->get<const QoreObject>()->getReferencedPrivateData(cid, &xsink));
    require(!xsink && s, std::string(func) + "(): the stream");
    return s;
}

//! checks that the calls of a standard stream are not refused while another one runs
/** The descriptor of the stream is one of a file for the length of the test and is given back in every case
*/
static void check_standard_stream(QoreProgramHelper& pgm, const std::string& name, int std_fd,
        const std::string& path) {
    struct output_file {
        std::string path;
        int std_fd;
        int saved = -1;

        ~output_file() {
            if (saved >= 0) {
                dup2(saved, std_fd);
                ::close(saved);
            }
            unlink(path.c_str());
        }
    } out{path, std_fd};
    std::fflush(stdout);
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
    require(fd >= 0, name + ": the file");
    out.saved = dup(std_fd);
    int rc = dup2(fd, std_fd);
    ::close(fd);
    require(out.saved >= 0 && rc == std_fd, name + ": the descriptor");

    ExceptionSink xsink;
    ReferenceHolder<OutputStream> s(create_file_stream<OutputStream>(pgm, "standard_output",
        QC_OUTPUTSTREAM->getID(), name), &xsink);
    {
        QoreInUseHelper running(MarkOf<FileOutputStream>::get(static_cast<FileOutputStream&>(**s)), "TEST-ERROR",
            "test", &xsink);
        require(static_cast<bool>(running), name + ": the mark is not free");
        s->write("ab", 2, &xsink);
        require(!xsink, name + "::write() was refused");
        require(s->writeNonBlock("cd", 2, &xsink) == 2 && !xsink, name + "::writeNonBlock() was refused");
        require(s->writeWithTimeout("ef", 2, 30000, &xsink) == 2 && !xsink,
            name + "::writeWithTimeout() was refused");
        // the stream does not own its descriptor: it is not closed
        s->close(&xsink);
        require_closed(xsink, name + "::close()", "FILE-CLOSE-ERROR");
        require(!s->isClosed() && fcntl(std_fd, F_GETFD) >= 0, name + "::close() has closed the descriptor");
    }
    char data[8];
    require(::pread(std_fd, data, sizeof(data), 0) == 6 && !memcmp(data, "abcdef", 6), name + ": wrong data");
}

//! checks the marks of the streams of files
/** The streams are called as InputStream and OutputStream, as their methods use internal functions of the library
*/
static void check_file_streams() {
    ExceptionSink xsink;
    QoreProgramHelper pgm(PO_DEFAULT, xsink);
    pgm->parse(file_program, "files", &xsink);
    require(!xsink, "cannot parse the program for the streams of files");
    std::string dir = tempTemplate();
    require(mkdtemp(&dir[0]), "a temporary directory");
    std::string fifo = dir + "/fifo", path = dir + "/file";
    remove_files cleanup{{fifo, path}, dir};
    char c[2];
    {
        // a FIFO: the stream keeps the byte that peek() has read
        require(!mkfifo(fifo.c_str(), 0600), "mkfifo()");
        int fd = ::open(fifo.c_str(), O_RDWR);
        require(fd >= 0 && ::write(fd, "abc", 3) == 3, "write() to the FIFO");
        ReferenceHolder<InputStream> s(create_file_stream<InputStream>(pgm, "create_input", QC_INPUTSTREAM->getID(),
            fifo), &xsink);
        check_held("FileInputStream", MarkOf<FileInputStream>::get(static_cast<FileInputStream&>(**s)), {
            {"peek", [&](ExceptionSink& x) { return s->peek(&x) == 'a'; }},
            {"readWithTimeout", [&](ExceptionSink& x) {
                return s->readWithTimeout(c, 1, 30000, &x) == 1 && *c == 'a';
            }},
            {"readNonBlock", [&](ExceptionSink& x) { return s->readNonBlock(c, 1, &x) == 1 && *c == 'b'; }},
            {"read", [&](ExceptionSink& x) { return s->read(c, 1, &x) == 1 && *c == 'c'; }},
        });
        ::close(fd);
    }
    {
        ReferenceHolder<OutputStream> s(create_file_stream<OutputStream>(pgm, "create_output",
            QC_OUTPUTSTREAM->getID(), path), &xsink);
        check_held("FileOutputStream", MarkOf<FileOutputStream>::get(static_cast<FileOutputStream&>(**s)), {
            {"write", [&](ExceptionSink& x) { s->write("ab", 2, &x); return true; }},
            {"writeNonBlock", [&](ExceptionSink& x) { return s->writeNonBlock("cd", 2, &x) == 2; }},
            {"writeWithTimeout", [&](ExceptionSink& x) { return s->writeWithTimeout("ef", 2, 30000, &x) == 2; }},
            {"close", [&](ExceptionSink& x) { s->close(&x); return s->isClosed(); }},
        });
    }
    check_standard_stream(pgm, "stdout_stream", 1, dir + "/stdout");
    check_standard_stream(pgm, "stderr_stream", 2, dir + "/stderr");
    // a refused call writes nothing
    char data[8];
    int fd = ::open(path.c_str(), O_RDONLY);
    require(fd >= 0, "the file");
    ssize_t size = ::read(fd, data, sizeof(data));
    ::close(fd);
    require(size == 6 && !memcmp(data, "abcdef", 6), "FileOutputStream: wrong data in the file");
}

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int status = 0;
    try {
        check_stream_peek();
        check_counts();
        check_memory_streams();
        check_file_streams();
        check_transforms();
        check_closed();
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
