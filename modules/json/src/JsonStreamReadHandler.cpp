/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    JsonStreamReadHandler.cpp

    Qore Programming Language - JSON Module

    Copyright (C) 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include "JsonStreamReadHandler.h"

#include <cassert>

JsonStreamReadHandler::JsonStreamReadHandler(QoreObject* s, const QoreEncoding* enc)
    : stream(s), encoding(enc ? enc : QCS_UTF8), has_error(false) {
    stream->ref();
}

JsonStreamReadHandler::~JsonStreamReadHandler() {
    // an error of the stream that was not raised is not reported
    stream_xsink.clear();
    ExceptionSink xsink;
    stream->deref(&xsink);
}

int JsonStreamReadHandler::init(const char* where, ExceptionSink* xsink) {
    if (encoding == QCS_UTF8) {
        return 0;
    }
    conv = q_get_encoding_conversion_transform(encoding, QCS_UTF8, "JsonSaxParser", where, "JSON text", xsink);
    return *xsink ? -1 : 0;
}

void JsonStreamReadHandler::raiseReadError(ExceptionSink* xsink) {
    if (!conv_error) {
        xsink->raiseException("JSON-SAX-PARSE-ERROR", "stream read error: %s", error_message.c_str());
    }
    if (stream_xsink) {
        xsink->assimilate(stream_xsink);
    }
}

int JsonStreamReadHandler::readRaw(std::string& raw, size_t size) {
    raw.clear();
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
    args->push((int64)size, &xsink);

    ValueHolder rv(stream->evalMethod("read", *args, &xsink), &xsink);
    if (xsink) {
        has_error = true;
        error_message = "stream read error";
        QoreValue err = xsink.getExceptionErr();
        if (!err.isNothing()) {
            QoreStringValueHelper errstr(err);
            error_message = errstr->c_str();
        }
        // kept to be raised with the parser's error (see raiseReadError())
        stream_xsink.clear();
        stream_xsink.assimilate(xsink);
        return -1;
    }

    if (rv->isNothing()) {
        return 0;
    }
    if (rv->getType() != NT_BINARY) {
        has_error = true;
        error_message = "stream read returned non-binary value";
        return -1;
    }
    const BinaryNode* chunk = rv->get<const BinaryNode>();
    raw.assign((const char*)chunk->getPtr(), chunk->size());
    return 0;
}

bool JsonStreamReadHandler::readConverted(std::string& out, size_t size) {
    assert(conv);
    assert(size);
    // the transform writes into the buffer
    out.resize(size);
    ExceptionSink xsink;
    while (true) {
        // at the end of the stream, the transform is given no input until it gives no more output: it then reports a
        // character or shift sequence cut off by the end of the input
        const char* src = (eof && pending_input.empty()) ? nullptr : pending_input.data();
        std::pair<int64, int64> r = conv->apply(src, pending_input.size(), &out[0], size, &xsink);
        if (xsink) {
            out.clear();
            has_error = true;
            conv_error = true;
            error_message = "encoding conversion error";
            // raised as it is (see raiseReadError())
            stream_xsink.clear();
            stream_xsink.assimilate(xsink);
            return false;
        }
        if (r.first) {
            pending_input.erase(0, r.first);
        }
        if (r.second) {
            out.resize(r.second);
            return true;
        }
        if (!src) {
            // the end of the text
            out.clear();
            return true;
        }
        if (r.first) {
            // the transform has taken input and gives no output yet
            continue;
        }
        // the transform takes input as long as its buffer has room for it, and it converts all of the input in its
        // buffer but a character cut off at its end, so it has taken all of the input, and needs more
        assert(pending_input.empty());
        std::string raw;
        if (readRaw(raw, size)) {
            out.clear();
            return false;
        }
        if (raw.empty()) {
            eof = true;
        } else {
            pending_input.append(raw);
        }
    }
}

bool JsonStreamReadHandler::read(std::string& out, size_t size) {
    out.clear();
    if (has_error) {
        return false;
    }

    // First, return any pending data
    if (!pending_data.empty()) {
        size_t to_copy = std::min(size, pending_data.size());
        out.assign(pending_data.data(), to_copy);
        pending_data.erase(0, to_copy);
        return true;
    }

    // text in another encoding is converted as it is read; the conversion is opened by init()
    assert(encoding == QCS_UTF8 || conv);
    if (conv) {
        return readConverted(out, size);
    }

    // UTF-8 text is returned as it is read; empty at the end of the stream
    std::string raw;
    if (readRaw(raw, size)) {
        return false;
    }
    if (raw.size() <= size) {
        out.swap(raw);
    } else {
        out.assign(raw.data(), size);
        pending_data.assign(raw.data() + size, raw.size() - size);
    }
    return true;
}
