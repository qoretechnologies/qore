/* indent-tabs-mode: nil -*- */
/*
    CompressionTransforms.cpp

    Qore Programming Language

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#include <bzlib.h>
#include <cerrno>
#include <zlib.h>

// Brotli, Zstd, and LZ4 are required since Qore 3.0
#include <brotli/encode.h>
#include <brotli/decode.h>
#include <zstd.h>
#include <lz4frame.h>

#include "qore/Qore.h"
#include "qore/intern/CompressionTransforms.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/SharedTransform.h"
#include "qore/intern/ql_compression.h"

#include <memory>
#include <new>
#include <string>

class CompressionErrorHelper {

public:
    static void mapZlibError(int rc, ExceptionSink *xsink) {
        QoreStringNode* desc = new QoreStringNode();
        switch (rc) {
            case Z_ERRNO:
                q_strerror(*desc, errno);
                break;
            case Z_STREAM_ERROR:
                desc->concat("inconsistent stream state");
                break;
            case Z_DATA_ERROR:
                desc->set("unable to process input data; data corrupted");
                break;
            case Z_MEM_ERROR:
                desc->set("insufficient memory to complete operation");
                break;
            case Z_BUF_ERROR:
                desc->set("qore buffer-handling error (report as bug to qore developers)");
                break;
            case Z_VERSION_ERROR:
                desc->set("version mismatch on zlib shared library, check library requirements");
                break;
            default:
                desc->sprintf("error code %d encountered", rc);
                break;
        }
        xsink->raiseException("ZLIB-ERROR", desc);
    }

    static void mapBzip2Error(int rc, ExceptionSink *xsink) {
        QoreStringNode* desc = new QoreStringNode();
        switch (rc) {
            case BZ_DATA_ERROR:
                desc->set("unable to process input data; data corrupted");
                break;
            case BZ_DATA_ERROR_MAGIC:
                desc->set("unable to process input data; data header corrupted");
                break;
            case BZ_MEM_ERROR:
                desc->set("insufficient memory to complete operation");
                break;
            case BZ_SEQUENCE_ERROR:
                desc->set("sequence error (report as bug to qore developers)");
                break;
            case BZ_PARAM_ERROR:
                desc->set("parameter error (report as bug to qore developers)");
                break;
            case BZ_CONFIG_ERROR:
                desc->set("version mismatch on zlib shared library, check library requirements");
                break;
            default:
                desc->sprintf("error code %d encountered", rc);
                break;
        }
        xsink->raiseException("BZIP2-ERROR", desc);
    }
};

class ZlibDeflateTransform : public SharedTransform {

public:
    ZlibDeflateTransform(int64 level, ExceptionSink *xsink, bool gzipFormat) : state(STATE_NOT_INIT) {
        strm.zalloc = Z_NULL;
        strm.zfree = Z_NULL;
        strm.opaque = Z_NULL;

        if (level == CompressionTransforms::LEVEL_DEFAULT) {
            level = Z_DEFAULT_COMPRESSION;
        } else if (!(level >= 0 && level <= 9)) {
            xsink->raiseException("ZLIB-LEVEL-ERROR", "level must be between 0 - 9 or -1 (value passed: " QLLD ")",
                level);
            return;
        }

        int rc = deflateInit2(&strm, level, Z_DEFLATED, 15 + (gzipFormat ? 16 : 0), 8, Z_DEFAULT_STRATEGY);
        if (rc != Z_OK) {
            CompressionErrorHelper::mapZlibError(rc, xsink);
            return;
        }
        state = STATE_OK;
    }

    ~ZlibDeflateTransform() {
        if (state != STATE_NOT_INIT) {
            deflateEnd(&strm);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) {
        // empty input writes nothing; the output is flushed at the end of the stream
        if (src && !srcLen) {
            return std::make_pair(0, 0);
        }
        if (state != STATE_OK) {
            xsink->raiseException("ZLIB-ERROR", "invalid zlib stream state");
            return std::make_pair(0, 0);
        }
        strm.next_in = static_cast<Bytef *>(const_cast<void *>(src));
        strm.avail_in = srcLen;
        strm.next_out = static_cast<Bytef *>(dst);
        strm.avail_out = dstLen;
        int rc = deflate(&strm, src ? Z_NO_FLUSH : Z_FINISH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            CompressionErrorHelper::mapZlibError(rc, xsink);
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        return std::make_pair(srcLen - strm.avail_in, dstLen - strm.avail_out);
    }

private:
    enum State {
        STATE_OK, STATE_ERROR, STATE_NOT_INIT
    };

private:
    z_stream strm;
    State state;
};

class ZlibInflateTransform : public SharedTransform {

public:
    ZlibInflateTransform(ExceptionSink *xsink, bool gzipFormat) : mem(xsink), state(STATE_NOT_INIT) {
        strm.zalloc = QoreDecoderMemory::allocZlib;
        strm.zfree = QoreDecoderMemory::release;
        strm.opaque = &mem;

        int rc = inflateInit2(&strm, 15 + (gzipFormat ? 16 : 0));
        if (rc != Z_OK) {
            if (!mem.refused()) {
                CompressionErrorHelper::mapZlibError(rc, xsink);
            }
            return;
        }
        state = STATE_OK;
    }

    ~ZlibInflateTransform() {
        if (state != STATE_NOT_INIT) {
            inflateEnd(&strm);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) {
        if (state == STATE_END) {
            if (src && srcLen) {
                xsink->raiseException("ZLIB-ERROR", "Unexpected extra bytes at the end of the compressed data stream");
                state = STATE_ERROR;
            }
            return std::make_pair(0, 0);
        }
        if (state != STATE_OK) {
            xsink->raiseException("ZLIB-ERROR", "invalid zlib stream state");
            return std::make_pair(0, 0);
        }
        strm.next_in = static_cast<Bytef *>(const_cast<void *>(src));
        strm.avail_in = srcLen;
        strm.next_out = static_cast<Bytef *>(dst);
        strm.avail_out = dstLen;
        mem.setSink(xsink);
        int rc = inflate(&strm, Z_NO_FLUSH);
        if (mem.refused()) {
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        if (rc == Z_STREAM_END) {
            if (strm.avail_in != 0) {
                xsink->raiseException("ZLIB-ERROR", "Unexpected extra bytes at the end of the compressed data stream");
                state = STATE_ERROR;
                return std::make_pair(0, 0);
            }
            state = STATE_END;
        } else if ((rc == Z_OK || rc == Z_BUF_ERROR) && (!src && dstLen - strm.avail_out == 0)) {
            xsink->raiseException("ZLIB-ERROR", "Unexpected end of compressed data stream");
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        } else if (rc != Z_OK && (rc != Z_BUF_ERROR || !src)) {
            // Z_BUF_ERROR means that no progress was possible, as when empty input is given to drain the output
            CompressionErrorHelper::mapZlibError(rc, xsink);
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        return std::make_pair(srcLen - strm.avail_in, dstLen - strm.avail_out);
    }

private:
    enum State {
        STATE_OK, STATE_ERROR, STATE_END, STATE_NOT_INIT
    };

private:
    QoreDecoderMemory mem;
    z_stream strm;
    State state;
};

class Bzip2CompressTransform : public SharedTransform {

public:
        Bzip2CompressTransform(int64 level, ExceptionSink *xsink) : state(STATE_NOT_INIT) {
        strm.bzalloc = Z_NULL;
        strm.bzfree = Z_NULL;
        strm.opaque = Z_NULL;

        if (level == CompressionTransforms::LEVEL_DEFAULT) {
            level = 3;
        } else if (!(level >= 0 && level <= 9)) {
            xsink->raiseException("BZIP2-LEVEL-ERROR", "level must be between 0 - 9 or -1 (value passed: " QLLD ")",
                level);
            return;
        }

        int rc = BZ2_bzCompressInit(&strm, level, 0, 30);
        if (rc != BZ_OK) {
            CompressionErrorHelper::mapBzip2Error(rc, xsink);
            return;
        }
        state = STATE_OK;
    }

    ~Bzip2CompressTransform() {
        if (state != STATE_NOT_INIT) {
            BZ2_bzCompressEnd(&strm);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) {
        // empty input writes nothing; the output is flushed at the end of the stream
        if (src && !srcLen) {
            return std::make_pair(0, 0);
        }
        if (state == STATE_END) {
            if (src) {
                xsink->raiseException("BZIP2-ERROR", "cannot write to a finished bzip2 compression stream");
            }
            return std::make_pair(0, 0);
        }
        if (state != STATE_OK) {
            xsink->raiseException("BZIP2-ERROR", "invalid bzip2 stream state");
            return std::make_pair(0, 0);
        }
        strm.next_in = static_cast<char *>(const_cast<void *>(src));
        strm.avail_in = srcLen;
        strm.next_out = static_cast<char *>(dst);
        strm.avail_out = dstLen;
        int rc = BZ2_bzCompress(&strm, src ? BZ_RUN : BZ_FINISH);
        if (rc != BZ_RUN_OK && rc != BZ_FINISH_OK && rc != BZ_STREAM_END) {
            CompressionErrorHelper::mapBzip2Error(rc, xsink);
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        if (rc == BZ_STREAM_END) {
            state = STATE_END;
        }
        return std::make_pair(srcLen - strm.avail_in, dstLen - strm.avail_out);
    }

private:
    enum State {
        STATE_OK, STATE_ERROR, STATE_END, STATE_NOT_INIT
    };

private:
    bz_stream strm;
    State state;
};

class Bzip2DecompressTransform : public SharedTransform {

public:
        Bzip2DecompressTransform(ExceptionSink *xsink) : mem(xsink), state(STATE_NOT_INIT) {
        strm.bzalloc = QoreDecoderMemory::allocBzip2;
        strm.bzfree = QoreDecoderMemory::release;
        strm.opaque = &mem;

        int rc = BZ2_bzDecompressInit(&strm, 0, 0);
        if (rc != BZ_OK) {
            if (!mem.refused()) {
                CompressionErrorHelper::mapBzip2Error(rc, xsink);
            }
            return;
        }
        state = STATE_OK;
    }

    ~Bzip2DecompressTransform() {
        if (state != STATE_NOT_INIT) {
            BZ2_bzDecompressEnd(&strm);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) {
        if (state == STATE_END) {
            if (src && srcLen) {
                xsink->raiseException("BZIP2-ERROR", "Unexpected extra bytes at the end of the compressed data stream");
                state = STATE_ERROR;
            }
            return std::make_pair(0, 0);
        }
        if (state != STATE_OK) {
            xsink->raiseException("BZIP2-ERROR", "invalid bzip2 stream state");
            return std::make_pair(0, 0);
        }
        strm.next_in = static_cast<char *>(const_cast<void *>(src));
        strm.avail_in = srcLen;
        strm.next_out = static_cast<char *>(dst);
        strm.avail_out = dstLen;
        mem.setSink(xsink);
        int rc = BZ2_bzDecompress(&strm);
        if (mem.refused()) {
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        if (rc == BZ_STREAM_END) {
            if (strm.avail_in != 0) {
                xsink->raiseException("BZIP2-ERROR", "Unexpected extra bytes at the end of the compressed data stream");
                state = STATE_ERROR;
                return std::make_pair(0, 0);
            }
            state = STATE_END;
        } else if (rc == BZ_OK && (!src && dstLen - strm.avail_out == 0)) {
            xsink->raiseException("BZIP2-ERROR", "Unexpected end of compressed data stream");
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        } else if (rc != BZ_OK) {
            CompressionErrorHelper::mapBzip2Error(rc, xsink);
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        return std::make_pair(srcLen - strm.avail_in, dstLen - strm.avail_out);
    }

private:
    enum State {
        STATE_OK, STATE_ERROR, STATE_END, STATE_NOT_INIT
    };

private:
    QoreDecoderMemory mem;
    bz_stream strm;
    State state;
};

class BrotliCompressTransform : public SharedTransform {

public:
    BrotliCompressTransform(int64 quality, ExceptionSink *xsink) : state(nullptr) {
        // Brotli quality: 0 (fastest) to 11 (best compression), default 11
        if (quality == CompressionTransforms::LEVEL_DEFAULT) {
            quality = 11;  // BROTLI_DEFAULT_QUALITY
        } else if (quality < 0 || quality > 11) {
            xsink->raiseException("BROTLI-LEVEL-ERROR",
                "quality must be between 0 - 11 or -1 (value passed: " QLLD ")", quality);
            return;
        }

        state = BrotliEncoderCreateInstance(nullptr, nullptr, nullptr);
        if (!state) {
            xsink->raiseException("BROTLI-ERROR", "failed to create Brotli encoder instance");
            return;
        }

        BrotliEncoderSetParameter(state, BROTLI_PARAM_QUALITY, quality);
    }

    ~BrotliCompressTransform() {
        if (state) {
            BrotliEncoderDestroyInstance(state);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        // empty input writes nothing; the output is flushed at the end of the stream
        if (src && !srcLen) {
            return std::make_pair(0, 0);
        }
        if (!state) {
            xsink->raiseException("BROTLI-ERROR", "invalid Brotli encoder state");
            return std::make_pair(0, 0);
        }

        const uint8_t* next_in = static_cast<const uint8_t*>(src);
        size_t avail_in = src ? srcLen : 0;
        uint8_t* next_out = static_cast<uint8_t*>(dst);
        size_t avail_out = dstLen;

        BrotliEncoderOperation op = src ? BROTLI_OPERATION_PROCESS : BROTLI_OPERATION_FINISH;

        if (!BrotliEncoderCompressStream(state, op, &avail_in, &next_in, &avail_out, &next_out, nullptr)) {
            xsink->raiseException("BROTLI-ERROR", "Brotli compression failed");
            return std::make_pair(0, 0);
        }

        return std::make_pair(srcLen - avail_in, dstLen - avail_out);
    }

private:
    BrotliEncoderState* state;
};

class BrotliDecompressTransform : public SharedTransform {

public:
    BrotliDecompressTransform(ExceptionSink *xsink) : mem(xsink), state(nullptr), finished(false) {
        state = BrotliDecoderCreateInstance(QoreDecoderMemory::alloc, QoreDecoderMemory::release, &mem);
        if (!state) {
            if (!mem.refused()) {
                xsink->raiseException("BROTLI-ERROR", "failed to create Brotli decoder instance");
            }
            return;
        }
    }

    ~BrotliDecompressTransform() {
        if (state) {
            BrotliDecoderDestroyInstance(state);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        if (!state || failed) {
            xsink->raiseException("BROTLI-ERROR", "invalid Brotli decoder state");
            return std::make_pair(0, 0);
        }
        // only the returns without an exception reset this
        failed = true;

        if (finished) {
            if (src && srcLen) {
                xsink->raiseException("BROTLI-ERROR", "Unexpected extra bytes at the end of compressed data stream");
            } else {
                failed = false;
            }
            return std::make_pair(0, 0);
        }

        const uint8_t* next_in = static_cast<const uint8_t*>(src);
        size_t avail_in = src ? srcLen : 0;
        uint8_t* next_out = static_cast<uint8_t*>(dst);
        size_t avail_out = dstLen;

        mem.setSink(xsink);
        BrotliDecoderResult result = BrotliDecoderDecompressStream(state, &avail_in, &next_in, &avail_out, &next_out, nullptr);
        if (mem.refused()) {
            return std::make_pair(0, 0);
        }

        if (result == BROTLI_DECODER_RESULT_ERROR) {
            BrotliDecoderErrorCode error = BrotliDecoderGetErrorCode(state);
            xsink->raiseException("BROTLI-ERROR", "Brotli decompression failed: %s",
                BrotliDecoderErrorString(error));
            return std::make_pair(0, 0);
        }

        if (result == BROTLI_DECODER_RESULT_SUCCESS) {
            if (avail_in != 0) {
                xsink->raiseException("BROTLI-ERROR", "Unexpected extra bytes at the end of compressed data stream");
                return std::make_pair(0, 0);
            }
            finished = true;
        } else if (result == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && !src) {
            xsink->raiseException("BROTLI-ERROR", "Unexpected end of compressed data stream");
            return std::make_pair(0, 0);
        }

        failed = false;
        return std::make_pair(srcLen - avail_in, dstLen - avail_out);
    }

private:
    QoreDecoderMemory mem;
    BrotliDecoderState* state;
    bool finished;
    // set after an exception: the stream cannot go on
    bool failed = false;
};

class ZstdCompressTransform : public SharedTransform {

public:
    ZstdCompressTransform(int64 level, ExceptionSink *xsink) : cstream(nullptr) {
        // Zstd compression levels: 1 (fastest) to ZSTD_maxCLevel() (best), default is 3
        if (level == CompressionTransforms::LEVEL_DEFAULT) {
            level = 3;  // ZSTD_CLEVEL_DEFAULT
        } else if (level < 1 || level > ZSTD_maxCLevel()) {
            xsink->raiseException("ZSTD-LEVEL-ERROR",
                "level must be between 1 - %d or -1 (value passed: " QLLD ")",
                ZSTD_maxCLevel(), level);
            return;
        }

        cstream = ZSTD_createCStream();
        if (!cstream) {
            xsink->raiseException("ZSTD-ERROR", "failed to create Zstd compression stream");
            return;
        }

        size_t result = ZSTD_initCStream(cstream, level);
        if (ZSTD_isError(result)) {
            xsink->raiseException("ZSTD-ERROR", "failed to initialize Zstd compression: %s",
                ZSTD_getErrorName(result));
            ZSTD_freeCStream(cstream);
            cstream = nullptr;
            return;
        }
    }

    ~ZstdCompressTransform() {
        if (cstream) {
            ZSTD_freeCStream(cstream);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        // empty input writes nothing; the output is flushed at the end of the stream
        if (src && !srcLen) {
            return std::make_pair(0, 0);
        }
        if (!cstream) {
            xsink->raiseException("ZSTD-ERROR", "invalid Zstd compression stream state");
            return std::make_pair(0, 0);
        }
        if (finished) {
            if (src) {
                xsink->raiseException("ZSTD-ERROR", "cannot write to a finished Zstd compression stream");
            }
            return std::make_pair(0, 0);
        }

        ZSTD_inBuffer input = { src, static_cast<size_t>(src ? srcLen : 0), 0 };
        ZSTD_outBuffer output = { dst, static_cast<size_t>(dstLen), 0 };

        size_t result;
        if (src) {
            result = ZSTD_compressStream(cstream, &output, &input);
        } else {
            result = ZSTD_endStream(cstream, &output);
        }

        if (ZSTD_isError(result)) {
            xsink->raiseException("ZSTD-ERROR", "Zstd compression failed: %s",
                ZSTD_getErrorName(result));
            return std::make_pair(0, 0);
        }

        // A successful endStream() also resets the native stream for another frame. Remember
        // completion so the caller's next EOF read does not start an endless series of empty frames.
        if (!src && !result) {
            finished = true;
        }

        return std::make_pair(input.pos, output.pos);
    }

private:
    ZSTD_CStream* cstream;
    bool finished = false;
};

class ZstdDecompressTransform : public SharedTransform {

public:
    ZstdDecompressTransform(ExceptionSink *xsink) : dstream(nullptr), finished(false) {
        dstream = ZSTD_createDStream();
        if (!dstream) {
            xsink->raiseException("ZSTD-ERROR", "failed to create Zstd decompression stream");
            return;
        }

        size_t result = ZSTD_initDStream(dstream);
        if (ZSTD_isError(result)) {
            xsink->raiseException("ZSTD-ERROR", "failed to initialize Zstd decompression: %s",
                ZSTD_getErrorName(result));
            ZSTD_freeDStream(dstream);
            dstream = nullptr;
            return;
        }
    }

    ~ZstdDecompressTransform() {
        if (dstream) {
            ZSTD_freeDStream(dstream);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        if (!dstream || failed) {
            xsink->raiseException("ZSTD-ERROR", "invalid Zstd decompression stream state");
            return std::make_pair(0, 0);
        }
        // only the returns without an exception reset this
        failed = true;

        if (finished) {
            if (src && srcLen) {
                xsink->raiseException("ZSTD-ERROR", "Unexpected extra bytes at the end of compressed data stream");
            } else {
                failed = false;
            }
            return std::make_pair(0, 0);
        }

        // empty non-EOF input is a no-op when at a frame boundary
        if (src && !srcLen && !started && !header_size) {
            failed = false;
            return std::make_pair(0, 0);
        }

        // clean EOF at a frame boundary after at least one complete frame
        if (!src && has_frame && !started && !header_size) {
            finished = true;
            failed = false;
            return std::make_pair(0, 0);
        }

        ZSTD_inBuffer input = { src, static_cast<size_t>(src ? srcLen : 0), 0 };
        ZSTD_outBuffer output = { dst, static_cast<size_t>(dstLen), 0 };

        int frames = 0;
        while (true) {
            if (++frames % 1024 == 0 && qore_check_cancel(xsink, "decompressing Zstd data")) {
                return std::make_pair(0, 0);
            }
            // the bytes of the header that have been collected and not yet given to the decoder
            size_t pending = 0;
            if (!started) {
                if (src) {
                    pending = collectHeader(input);
                    if (!started) {
                        failed = false;
                        return std::make_pair(input.pos, output.pos);
                    }
                } else {
                    // the data ends in the header (or before any frame at all)
                    pending = header_size;
                    started = true;
                }
                mem.prepare(dstream);
            }
            // the limit can also be set after the first input
            if (format != QoreZstdDecoderMemory::Format::Current && checkFormat(xsink)) {
                return std::make_pair(0, 0);
            }

            size_t result = 1;
            if (pending) {
                ZSTD_inBuffer header_input = { header, pending, 0 };
                result = ZSTD_decompressStream(dstream, &output, &header_input);
                assert(ZSTD_isError(result) || header_input.pos == header_input.size);
            }
            // 0: a frame that is skipped and has no data ends with its header
            if (result && !ZSTD_isError(result) && (!pending || input.pos < input.size)) {
                result = ZSTD_decompressStream(dstream, &output, &input);
            }
            mem.sync(dstream);

            if (ZSTD_isError(result)) {
                if (mem.checkError(result, xsink)) {
                    return std::make_pair(0, 0);
                }
                xsink->raiseException("ZSTD-ERROR", "Zstd decompression failed: %s",
                    ZSTD_getErrorName(result));
                return std::make_pair(0, 0);
            }

            // result == 0 means the current frame is completely decoded and flushed; another frame may follow
            // (RFC 8878)
            if (result == 0) {
                has_frame = true;
                started = false;
                header_size = 0;
                format = QoreZstdDecoderMemory::Format::Current;
                // continue decoding subsequent frames in this call while input and output space remain
                if (src && input.pos < input.size && output.pos < output.size) {
                    continue;
                }
            } else if (!src && output.pos == 0) {
                xsink->raiseException("ZSTD-ERROR", "Unexpected end of compressed data stream");
                return std::make_pair(0, 0);
            }
            break;
        }

        failed = false;
        return std::make_pair(input.pos, output.pos);
    }

private:
    QoreZstdDecoderMemory mem;
    ZSTD_DStream* dstream;
    // the start of the data until the header is complete
    unsigned char header[QoreZstdDecoderMemory::MaxHeaderSize];
    size_t header_size = 0;
    QoreZstdDecoderMemory::Format format = QoreZstdDecoderMemory::Format::Current;
    // set when the header is complete, or when the data does not start as a frame of the present format
    bool started = false;
    // set once at least one frame has been completely decoded
    bool has_frame = false;
    // set after an exception: when the decoder has refused a header, it looks for an old format at the start of each
    // later input, and a header that was collected cannot be given again, so the stream cannot go on
    bool failed = false;

    // Collects the header of the frame, as the window has to be limited just before the decoder gets the whole header
    /* The decoder allocates the window when the header is complete, but takes its limit only before the first byte.

        Sets started when the decoder can get the data; the bytes in the buffer have to be given to it first.

        @return the number of bytes in the buffer; 0 if the decoder can get all data from the input
    */
    size_t collectHeader(ZSTD_inBuffer& input) {
        const unsigned char* p = static_cast<const unsigned char*>(input.src);
        if (!header_size) {
            const unsigned char* cur = p + input.pos;
            size_t avail = input.size - input.pos;
            format = QoreZstdDecoderMemory::getFormat(cur, avail);
            size_t size = QoreZstdDecoderMemory::getHeaderSize(cur, avail);
            if (format != QoreZstdDecoderMemory::Format::Current || (size && size <= avail)) {
                started = true;
                return 0;
            }
        }
        while (input.pos < input.size) {
            assert(header_size < sizeof(header));
            header[header_size++] = p[input.pos++];
            format = QoreZstdDecoderMemory::getFormat(header, header_size);
            if (format != QoreZstdDecoderMemory::Format::Current
                || header_size == QoreZstdDecoderMemory::getHeaderSize(header, header_size)) {
                started = true;
                break;
            }
        }
        return header_size;
    }

    // Refuses data that the decoder would read, or could take for an old format, if a memory limit applies
    int checkFormat(ExceptionSink* xsink) const {
        if (format == QoreZstdDecoderMemory::Format::Unknown && qore_sb_available() != SIZE_MAX) {
            // the library looks for an old format at the start of each input while it has no header
            xsink->raiseException("ZSTD-ERROR", "Zstd decompression failed: Unknown frame descriptor");
            return -1;
        }
        return QoreZstdDecoderMemory::checkFormat(format, xsink);
    }

    bool finished;
};

//! Allocates a buffer; returns nullptr if MEMORY-ALLOCATION-ERROR was raised
static std::unique_ptr<char[]> alloc_buffer(size_t size, const char* context, ExceptionSink* xsink) {
    std::unique_ptr<char[]> rv;
#ifdef DEBUG
    if (!qore_dbg_allocation_fails(size))
#endif
    {
        rv.reset(new (std::nothrow) char[size]);
    }
    if (!rv) {
        qore_raise_allocation_failure(xsink, context);
    }
    return rv;
}

//! Compresses data in the LZ4 frame format
/** The LZ4 library needs an output buffer with room for all that it can hold back, so its output goes to a buffer of
    this object first, from which it is written to the destination buffers of the calls of apply() as they have room.
    Output is left in the buffer only when the destination buffer is full.
*/
class Lz4CompressTransform : public SharedTransform {

public:
    Lz4CompressTransform(int64 acceleration, ExceptionSink *xsink) {
        // LZ4 acceleration: 1 (default, best compression) to 65537 (fastest), as for lz4()
        if (acceleration == CompressionTransforms::LEVEL_DEFAULT) {
            acceleration = 1;  // LZ4_ACCELERATION_DEFAULT
        } else if (acceleration < 1 || acceleration > 65537) {
            xsink->raiseException("LZ4-LEVEL-ERROR",
                "acceleration must be between 1 - 65537 or -1 (value passed: " QLLD ")", acceleration);
            return;
        }

        // the frame API takes the acceleration as a level: 0 = an acceleration of 1, -1 = 2, etc
        prefs.compressionLevel = 1 - static_cast<int>(acceleration);
        // the checksum of the data is verified at the end of the frame
        prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;

        // room for the header, for the output of a part of the input with all data held back before, or for the end
        buf_size = QORE_MAX(LZ4F_compressBound(PART_SIZE, &prefs), static_cast<size_t>(LZ4F_HEADER_SIZE_MAX));
        buf = alloc_buffer(buf_size, "the buffer of an LZ4 stream", xsink);
        if (!buf) {
            return;
        }

        LZ4F_errorCode_t rc = LZ4F_createCompressionContext(&ctx, LZ4F_VERSION);
        if (LZ4F_isError(rc)) {
            ctx = nullptr;
            xsink->raiseException("LZ4-ERROR", "failed to create the LZ4 compression context: %s",
                LZ4F_getErrorName(rc));
            return;
        }
        state = STATE_BEGIN;
    }

    ~Lz4CompressTransform() {
        if (ctx) {
            LZ4F_freeCompressionContext(ctx);
        }
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        if (state == STATE_ERROR) {
            xsink->raiseException("LZ4-ERROR", "invalid LZ4 compression stream state");
            return std::make_pair(0, 0);
        }
        if (state == STATE_END && src && srcLen) {
            xsink->raiseException("LZ4-ERROR", "cannot write to a finished LZ4 compression stream");
            return std::make_pair(0, 0);
        }

        const char* in = static_cast<const char*>(src);
        char* out = static_cast<char*>(dst);
        int64 rc = 0;
        int64 wc = drain(out, dstLen);
        // more output is made only when all output made before has been written to the destination buffer; empty input
        // only writes the output left in the buffer
        while (pos == len && (src ? rc < srcLen : state != STATE_END)) {
            size_t result;
            if (state == STATE_BEGIN) {
                result = LZ4F_compressBegin(ctx, buf.get(), buf_size, &prefs);
            } else if (src) {
                size_t part = QORE_MIN(static_cast<size_t>(srcLen - rc), PART_SIZE);
                result = LZ4F_compressUpdate(ctx, buf.get(), buf_size, in + rc, part, nullptr);
                rc += part;
            } else {
                result = LZ4F_compressEnd(ctx, buf.get(), buf_size, nullptr);
            }
            if (LZ4F_isError(result)) {
                state = STATE_ERROR;
                xsink->raiseException("LZ4-ERROR", "LZ4 compression failed: %s", LZ4F_getErrorName(result));
                return std::make_pair(0, 0);
            }
            if (state == STATE_BEGIN) {
                state = STATE_DATA;
            } else if (!src) {
                state = STATE_END;
            }
            pos = 0;
            len = result;
            wc += drain(out + wc, dstLen - wc);
        }
        return std::make_pair(rc, wc);
    }

private:
    enum State {
        //! nothing has been written; the header of the frame is next
        STATE_BEGIN,
        //! data can be written
        STATE_DATA,
        //! the end of the frame has been made
        STATE_END,
        STATE_ERROR
    };

    //! the size of the parts that the input is given to the LZ4 library in
    static constexpr size_t PART_SIZE = 64 * 1024;

    LZ4F_cctx* ctx = nullptr;
    LZ4F_preferences_t prefs = {};
    //! the output of the LZ4 library
    std::unique_ptr<char[]> buf;
    //! the size of \a buf
    size_t buf_size = 0;
    //! the offset of the first byte in \a buf not written yet
    size_t pos = 0;
    //! the end of the output in \a buf
    size_t len = 0;
    State state = STATE_ERROR;

    //! Writes as much of the output in the buffer as fits to \a dst; returns the number of bytes written
    int64 drain(char* dst, int64 dst_len) {
        size_t n = QORE_MIN(len - pos, static_cast<size_t>(dst_len));
        if (n) {
            memcpy(dst, buf.get() + pos, n);
            pos += n;
        }
        return static_cast<int64>(n);
    }
};

//! Decompresses data in the LZ4 frame format
class Lz4DecompressTransform : public SharedTransform {

public:
    Lz4DecompressTransform(ExceptionSink *xsink) {
        LZ4F_errorCode_t rc = LZ4F_createDecompressionContext(&ctx, LZ4F_VERSION);
        if (LZ4F_isError(rc)) {
            ctx = nullptr;
            xsink->raiseException("LZ4-ERROR", "failed to create the LZ4 decompression context: %s",
                LZ4F_getErrorName(rc));
            return;
        }
        state = STATE_OK;
    }

    ~Lz4DecompressTransform() {
        if (ctx) {
            LZ4F_freeDecompressionContext(ctx);
        }
        sb.release();
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen, ExceptionSink *xsink) override {
        if (state == STATE_END) {
            if (src && srcLen) {
                state = STATE_ERROR;
                xsink->raiseException("LZ4-ERROR", "Unexpected extra bytes at the end of compressed data stream");
            }
            return std::make_pair(0, 0);
        }
        if (state != STATE_OK) {
            xsink->raiseException("LZ4-ERROR", "invalid LZ4 decompression stream state");
            return std::make_pair(0, 0);
        }

        if (src && start_size < sizeof(start) && checkHeader(static_cast<const unsigned char*>(src), srcLen, xsink)) {
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        // charged before the decoder allocates it; the limit can also be set after the first input
        sb.sync(buffer_size);

        size_t in_len = src ? static_cast<size_t>(srcLen) : 0;
        size_t out_len = static_cast<size_t>(dstLen);
        // the lengths are set to the number of bytes read and written
        size_t result = LZ4F_decompress(ctx, dst, &out_len, src ? src : "", &in_len, nullptr);
        if (LZ4F_isError(result)) {
            state = STATE_ERROR;
            xsink->raiseException("LZ4-ERROR", "LZ4 decompression failed: %s", LZ4F_getErrorName(result));
            return std::make_pair(0, 0);
        }

        // result == 0 means that the frame is completely decoded
        if (!result) {
            if (src && static_cast<int64>(in_len) < srcLen) {
                state = STATE_ERROR;
                xsink->raiseException("LZ4-ERROR", "Unexpected extra bytes at the end of compressed data stream");
                return std::make_pair(0, 0);
            }
            state = STATE_END;
        } else if (!src && !out_len) {
            state = STATE_ERROR;
            xsink->raiseException("LZ4-ERROR", "Unexpected end of compressed data stream");
            return std::make_pair(0, 0);
        }

        return std::make_pair(static_cast<int64>(in_len), static_cast<int64>(out_len));
    }

private:
    enum State {
        STATE_OK, STATE_ERROR, STATE_END
    };

    LZ4F_dctx* ctx = nullptr;
    State state = STATE_ERROR;
    //! the charge for the buffers of the decoder
    QoreSandboxChargeRecord sb;
    //! the size of the buffers that the header of the frame declares; 0 if it is not known yet
    size_t buffer_size = 0;
    //! the start of the frame: the magic number and the two bytes that declare the size of its blocks
    unsigned char start[6];
    size_t start_size = 0;

    //! Checks the buffers that the decoder allocates when it has the header against the sandbox memory limit
    /** The LZ4 library has no allocation functions in its stable API and does not tell what it allocates, but the size
        follows from the header, which is read here before the decoder gets its bytes.

        @return 0 for OK, -1 if an exception was raised
    */
    int checkHeader(const unsigned char* src, int64 len, ExceptionSink* xsink) {
        size_t n = QORE_MIN(sizeof(start) - start_size, static_cast<size_t>(len));
        memcpy(start + start_size, src, n);
        start_size += n;
        static constexpr unsigned char magic[] = { 0x04, 0x22, 0x4d, 0x18 };
        // other data is refused or skipped by the decoder, for which it has no buffers
        if (start_size < sizeof(start) || memcmp(start, magic, sizeof(magic))) {
            return 0;
        }
        // blocks have at most 64 KB, 256 KB, 1 MB, or 4 MB; the decoder refuses other values
        const int block_size_id = (start[5] >> 4) & 7;
        if (block_size_id < 4) {
            return 0;
        }
        const size_t block_size = static_cast<size_t>(64 * 1024) << (2 * (block_size_id - 4));
        const bool independent_blocks = start[4] & 0x20;
        // one buffer for the input with a checksum, and one for the output, with the last 64 KB of data before it and
        // as much room again if blocks refer to them
        buffer_size = block_size + 4 + block_size + (independent_blocks ? 0 : 128 * 1024);
        if (qore_sb_check_alloc(buffer_size, xsink, "LZ4 decompression")) {
            buffer_size = 0;
            return -1;
        }
        return 0;
    }
};

Transform *CompressionTransforms::getCompressor(const QoreStringNode *alg, int64 level, ExceptionSink *xsink) {
    // the name is compared as a C string, which would be cut at a NUL character
    if (q_check_no_nul(alg->c_str(), alg->size(), "compression algorithm name", "compression algorithm names",
            "COMPRESS-ERROR", xsink)) {
        return nullptr;
    }
    if (*alg == ALG_ZLIB) {
        return new ZlibDeflateTransform(level, xsink, false);
    } else if (*alg == ALG_GZIP) {
        return new ZlibDeflateTransform(level, xsink, true);
    } else if (*alg == ALG_BZIP2) {
        return new Bzip2CompressTransform(level, xsink);
    } else if (*alg == ALG_BROTLI) {
        return new BrotliCompressTransform(level, xsink);
    } else if (*alg == ALG_ZSTD) {
        return new ZstdCompressTransform(level, xsink);
    } else if (*alg == ALG_LZ4) {
        return new Lz4CompressTransform(level, xsink);
    }
    xsink->raiseException("COMPRESS-ERROR", "Unknown compression algorithm: %s", alg->getBuffer());
    return nullptr;
}

static Transform *get_unlimited_decompressor(const QoreStringNode *alg, ExceptionSink *xsink) {
    // the name is compared as a C string, which would be cut at a NUL character
    if (q_check_no_nul(alg->c_str(), alg->size(), "compression algorithm name", "compression algorithm names",
            "COMPRESS-ERROR", xsink)) {
        return nullptr;
    }
    if (*alg == CompressionTransforms::ALG_ZLIB) {
        return new ZlibInflateTransform(xsink, false);
    } else if (*alg == CompressionTransforms::ALG_GZIP) {
        return new ZlibInflateTransform(xsink, true);
    } else if (*alg == CompressionTransforms::ALG_BZIP2) {
        return new Bzip2DecompressTransform(xsink);
    } else if (*alg == CompressionTransforms::ALG_BROTLI) {
        return new BrotliDecompressTransform(xsink);
    } else if (*alg == CompressionTransforms::ALG_ZSTD) {
        return new ZstdDecompressTransform(xsink);
    } else if (*alg == CompressionTransforms::ALG_LZ4) {
        return new Lz4DecompressTransform(xsink);
    }
    xsink->raiseException("COMPRESS-ERROR", "Unknown compression algorithm: %s", alg->getBuffer());
    return nullptr;
}

//! Limits the total output of a decompression transform
/** The output of each call is bounded by the destination buffer of the caller, so no more than the maximum size plus
    one destination buffer is ever decompressed; output beyond the maximum is discarded with an exception.
*/
class LimitedDecompressionTransform : public SharedTransform {
public:
    DLLLOCAL LimitedDecompressionTransform(Transform *t, const char *alg, size_t max_size) : t(t), alg(alg),
            max_size(max_size) {
    }

    std::pair<int64, int64> apply(const void *src, int64 srcLen, void *dst, int64 dstLen,
            ExceptionSink *xsink) override {
        if (exceeded) {
            qore_raise_decompression_limit_exceeded(alg.c_str(), max_size, xsink);
            return std::make_pair(0, 0);
        }
        std::pair<int64, int64> rv = t->apply(src, srcLen, dst, dstLen, xsink);
        if (*xsink) {
            return rv;
        }
        assert(rv.second >= 0);
        total += rv.second;
        if (total > max_size) {
            exceeded = true;
            qore_raise_decompression_limit_exceeded(alg.c_str(), max_size, xsink);
            return std::make_pair(0, 0);
        }
        return rv;
    }

    DLLLOCAL size_t outputBufferSize() override {
        return t->outputBufferSize();
    }

    DLLLOCAL size_t inputBufferSize() override {
        return t->inputBufferSize();
    }

private:
    SimpleRefHolder<Transform> t;
    std::string alg;
    size_t max_size;
    size_t total = 0;
    bool exceeded = false;
};

const char* CompressionTransforms::getContentCodingAlgorithm(const char* content_coding) {
    if (!content_coding || !*content_coding || !qore_ascii_strcasecmp(content_coding, "identity")) {
        return nullptr;
    }
    if (!qore_ascii_strcasecmp(content_coding, "deflate") || !qore_ascii_strcasecmp(content_coding, "x-deflate")) {
        return ALG_ZLIB;
    }
    if (!qore_ascii_strcasecmp(content_coding, "x-gzip")) {
        return ALG_GZIP;
    }
    if (!qore_ascii_strcasecmp(content_coding, "x-bzip2")) {
        return ALG_BZIP2;
    }
    return content_coding;
}

StreamDecoder::StreamDecoder(const char* alg, ExceptionSink* xsink) : alg(alg) {
    SimpleRefHolder<QoreStringNode> alg_str(new QoreStringNode(alg));
    transform = CompressionTransforms::getDecompressor(*alg_str, 0, xsink);
    if (*xsink) {
        return;
    }
    buf_size = transform->outputBufferSize();
    if (!buf_size) {
        buf_size = 4096;
    }
    buf = alloc_buffer(buf_size, "the buffer of a compressed stream", xsink);
}

int StreamDecoder::next(ExceptionSink* xsink) {
    while (true) {
        if (pos < len) {
            return static_cast<unsigned char>(buf[pos++]);
        }
        // a full output buffer means that the transform can hold more output for the input it has consumed, which
        // is drained with empty input
        if (input.empty() && len < buf_size) {
            return -1;
        }
        std::pair<int64, int64> rv = transform->apply(input.data(), input.size(), buf.get(), buf_size, xsink);
        if (*xsink) {
            return -2;
        }
        if (rv.first) {
            input.erase(0, rv.first);
        }
        pos = 0;
        len = static_cast<size_t>(rv.second);
        // the transform needs more input to produce output
        if (!rv.first && !rv.second) {
            return -1;
        }
    }
}

Transform *CompressionTransforms::getDecompressor(const QoreStringNode *alg, size_t max_size, ExceptionSink *xsink) {
    SimpleRefHolder<Transform> t(get_unlimited_decompressor(alg, xsink));
    if (!t || *xsink) {
        return nullptr;
    }
    if (!max_size) {
        return t.release();
    }
    return new LimitedDecompressionTransform(t.release(), alg->c_str(), max_size);
}
