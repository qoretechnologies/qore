/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    StreamReader.h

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

#ifndef _QORE_STREAMREADER_H
#define _QORE_STREAMREADER_H

#include <cstdint>

#include "qore/qore_bitopts.h"
#include "qore/InputStream.h"
#include "qore/intern/QoreMarkerBoundary.h"
#include "qore/intern/CheckedStreamRead.h"
#include "qore/intern/QoreInUseMark.h"
#include "qore/intern/StringReaderHelper.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/UnicodeByteOrder.h"

#include <string>

DLLLOCAL extern qore_classid_t CID_STREAMREADER;
DLLLOCAL extern QoreClass* QC_STREAMREADER;

//! Private data for the Qore::StreamReader class.
class StreamReader : public AbstractPrivateData {
public:
    DLLLOCAL StreamReader(ExceptionSink* xsink, InputStream* is, const QoreEncoding* encoding = QCS_DEFAULT,
            qore_encoding_errors_t encoding_errors = qore_encoding_errors_t::RAISE) :
            in(is, xsink), enc(encoding), encoding_errors(encoding_errors) {
    }

    virtual DLLLOCAL ~StreamReader() {
    }

    DLLLOCAL const QoreEncoding* getEncoding() const {
        return enc;
    }

    //! A call of the reader by Qore code, or by an object that has the reader together with Qore code
    /** The read() method of a stream written in Qore can call the reader again, and so can another thread: the data
        that the reader has would then change in the middle of a call, so such a call raises \c STREAM-IN-USE-ERROR
    */
    class CallHelper : public QoreInUseHelper {
    public:
        DLLLOCAL CallHelper(StreamReader& reader, ExceptionSink* xsink)
                : QoreInUseHelper(reader.mark, "STREAM-IN-USE-ERROR", reader.getName(), xsink) {
        }
    };

    //! returns the number of bytes consumed by the reads of the reader, less the bytes given back to it
    DLLLOCAL uint64_t getConsumed() const {
        return consumed;
    }

    //! Returns the end-of-line marker that ended the last line read, in UTF-8
    /** @return the marker, whether or not it was trimmed from the line; an empty string if the last line ended at the
        end of the stream or no line was read
    */
    DLLLOCAL const std::string& getLineTerminator() const {
        return line_terminator;
    }

    DLLLOCAL InputStream* getInputStream() {
        return *in;
    }

    DLLLOCAL const InputStream* getInputStream() const {
        return *in;
    }

    //! returns what text read that is not valid in the encoding gives (the encoding_errors option)
    DLLLOCAL qore_encoding_errors_t getEncodingErrors() const {
        return encoding_errors;
    }

    //! sets what text read that is not valid in the encoding gives (the encoding_errors option)
    DLLLOCAL void setEncodingErrors(qore_encoding_errors_t mode) {
        encoding_errors = mode;
    }

    DLLLOCAL void setEncoding(const QoreEncoding* n_enc) {
        enc = n_enc;
        // text in the new encoding starts in the initial shift state
        decoder.reset();
        // text in the new encoding is checked at the next read of text
        byte_order_checked = false;
        // and it can start with a byte order mark
        text_started = false;
        check_enc = nullptr;
        std::string().swap(sample);
    }

    //! Read binary data from the stream.
    /** @param limit max amount of data to read; if equal to -1, all data will be read, if equal to 0, no data will be
        read
        @param xsink exception sink

        @return Qore binary read from the stream
    */
    DLLLOCAL BinaryNode* readBinary(int64 limit, ExceptionSink* xsink) {
        if (limit == 0)
            return 0;
        SimpleRefHolder<BinaryNode> b(new BinaryNode());
        char buffer[STREAMREADER_BUFFER_SIZE];
        if (limit == -1) {
            while (true) {
                int rc = readData(xsink, buffer, STREAMREADER_BUFFER_SIZE, false);
                if (*xsink)
                    return 0;
                if (rc == 0)
                    break;
                b->append(buffer, rc);
            }
        } else {
            while (limit > 0) {
                int rc = readData(xsink, buffer, QORE_MIN(limit, STREAMREADER_BUFFER_SIZE), false);
                if (*xsink)
                    return 0;
                if (rc == 0)
                    break;
                b->append(buffer, rc);
                limit -= rc;
            }
        }

        return b->empty() ? 0 : b.release();
    }

    //! Read string data from the stream.
    /** @param size max amount of data to read as a number of characters; if equal to -1, all data will be read, if
        equal to 0, no data will be read
        @param xsink exception sink

        @return Qore string read from the stream
    */
    DLLLOCAL QoreStringNode* readString(int64 size, ExceptionSink* xsink) {
        if (checkByteOrderBefore(xsink)) {
            return nullptr;
        }
        // characters of text in a stateful encoding are read in the shift state left by the text read before them
        if (useDecoder(size > 0)) {
            return decoder.readChars(enc, size, getReadFunc(), encoding_errors,
                {getName(), "readString", "text read", 0}, xsink);
        }
        TextStartHelper tsh(*this);
        const QoreEncoding* text_enc = enc;
        // the bytes read after the characters returned are given back to the reader for the next read
        std::string leftover;
        QoreStringNode* str = q_read_string(xsink, size, enc, getReadFunc(), encoding_errors, getName(),
            "readString", &text_enc, !text_started, &leftover, check_enc);
        if (!leftover.empty()) {
            unreadData(leftover.data(), leftover.size());
        }
        // the byte order of a byte order mark read in a generic encoding (ex: "UTF-16") applies to the rest of the
        // stream, as in readLineEol(), also if the string is tagged ISO-8859-1 because it is not valid in it, or if
        // an exception was raised for it
        if (text_enc != enc) {
            enc = text_enc;
        } else if (str) {
            // without a byte order mark, text in a generic Unicode encoding (ex: "UTF-16") is read in its explicit
            // big-endian encoding (ex: "UTF-16BE"), as a line is (qore#8686)
            const QoreEncoding* start_enc = enc;
            setFragmentEncoding();
            if (str->getEncoding() == start_enc) {
                str->setEncoding(enc);
            }
        }
        return checkByteOrderAfter(str, xsink);
    }

    //! Read one line
    /** @param eol end-of-line symbol, if missing and the character encoding is ASCII-compatible, then \c "\n",
        \c "\r", or \c "\r\n" are supported), otherwise if missing, and the character encoding is not
        ASCII-compatible, then \c "\n" is assumed
        @param trim whether to trim the EOL symbols
        @param xsink exception sink
        @param cls the name of the class for an \c INVALID-ENCODING exception; the name of the reader if nullptr
        @param meth the name of the method for an \c INVALID-ENCODING exception
        @param line the line number for an \c INVALID-ENCODING exception, or 0

        @return Qore string read from the stream
    */
    DLLLOCAL QoreStringNode* readLine(const QoreStringNode* eol, bool trim, ExceptionSink* xsink,
            const char* cls = nullptr, const char* meth = "readLine", int64 line = 0) {
        if (checkByteOrderBefore(xsink)) {
            return nullptr;
        }
        TextStartHelper tsh(*this);
        line_ctx = {cls ? cls : getName(), meth, "line read", line};
        // text read with the decoder is checked by it
        bool decoded = useDecoder(false);
        if (!eol && !enc->isAsciiCompat()) {
            // "\r\n", "\n" and "\r" end a line, in the code units of the encoding
            if (!qore_encoding_private::isStateful(enc)) {
                return checkText(checkByteOrderAfter(readLineWideIntern(trim, xsink), xsink), decoded, cls, meth,
                    "line read", line, xsink);
            }
            QoreString nl("\n");
            return checkText(checkByteOrderAfter(readLineEolIntern(&nl, trim, xsink), xsink), decoded, cls, meth,
                "line read", line, xsink);
        }

        return checkText(checkLineStart(eol ? readLineEolIntern(eol, trim, xsink) : readLineIntern(trim, xsink),
            xsink), decoded, cls, meth, "line read", line, xsink);
    }

    //! Reads one line ending with the given end-of-line marker
    DLLLOCAL QoreStringNode* readLineEol(const QoreString* eol, bool trim, ExceptionSink* xsink) {
        if (checkByteOrderBefore(xsink)) {
            return nullptr;
        }
        TextStartHelper tsh(*this);
        line_ctx = {getName(), "readLine", "line read", 0};
        bool decoded = useDecoder(false);
        return checkText(checkLineStart(readLineEolIntern(eol, trim, xsink), xsink), decoded, nullptr,
            "readLine", "line read", 0, xsink);
    }

    DLLLOCAL QoreStringNode* readNullTerminatedString(ExceptionSink* xsink) {
        if (checkByteOrderBefore(xsink)) {
            return nullptr;
        }
        // a byte order mark is not resolved in a string ending with a null byte
        TextStartHelper tsh(*this, false);
        return checkText(checkByteOrderAfter(readNullTerminatedStringIntern(xsink), xsink), false, nullptr,
            "readNullTerminatedString", "text read", 0, xsink);
    }

    DLLLOCAL QoreStringNode* readLine(bool trim, ExceptionSink* xsink) {
        if (checkByteOrderBefore(xsink)) {
            return nullptr;
        }
        TextStartHelper tsh(*this);
        line_ctx = {getName(), "readLine", "line read", 0};
        bool decoded = useDecoder(false);
        return checkText(checkLineStart(readLineIntern(trim, xsink), xsink), decoded, nullptr, "readLine",
            "line read", 0, xsink);
    }

private:
    //! returns true if text is read with the decoder
    /** @param char_read true for a read of a number of characters, which needs the decoder in a stateful encoding;
        other reads of text need it once the decoder has been used, as the text continues in its shift state, and
        when the text is checked (the encoding_errors option is not \c "keep"), as the decoder checks it
    */
    DLLLOCAL bool useDecoder(bool char_read) const {
        return qore_encoding_private::isStateful(enc)
            && (char_read || decoder.active() || encoding_errors != qore_encoding_errors_t::KEEP);
    }

    //! marks the start of the text as read when it goes out of scope, if bytes were consumed in its scope
    /** A read that consumes no bytes (ex: a read of 0 characters, or an exception raised by the stream before any
        byte) leaves the start of the text, with any byte order mark, to the next read
    */
    class TextStartHelper {
    public:
        /** @param reader the reader
            @param resolve_bom if true, a byte order mark at the start of the text gives the byte order of the
            reader also when the read raises an exception after consuming it (see noteConsumed())
        */
        DLLLOCAL TextStartHelper(StreamReader& reader, bool resolve_bom = true) : reader(reader),
                start(reader.consumed), start_enc(reader.enc) {
            if (resolve_bom && !reader.text_started) {
                reader.text_read = true;
                reader.text_read_start = reader.consumed;
                reader.start_bytes.clear();
                reader.start_bom_enc = nullptr;
            }
        }

        DLLLOCAL ~TextStartHelper() {
            if (reader.text_read) {
                reader.text_read = false;
                // the byte order of a byte order mark consumed at the start of the text applies to the rest of it,
                // also if the read did not resolve it itself because an exception was raised after it was consumed
                if (reader.start_bom_enc && reader.enc == start_enc) {
                    reader.enc = reader.start_bom_enc;
                }
                reader.start_bom_enc = nullptr;
            }
            if (reader.consumed != start) {
                reader.text_started = true;
            }
            // after the start of the text, text in a generic Unicode encoding (ex: "UTF-16") is read in the explicit
            // big-endian encoding (ex: "UTF-16BE") when no byte order mark gave another one: a later line or chunk
            // is not the start of a text, and U+FEFF or U+FFFE at its start is a character, not a byte order mark
            // (qore#8686)
            if (reader.text_started) {
                reader.setFragmentEncoding();
            }
        }

    private:
        StreamReader& reader;
        uint64_t start;
        const QoreEncoding* start_enc;
    };

    //! removes a byte order mark from the given text if it is at the start of the text of the stream
    /** After the start, U+FEFF is a character (a zero width no-break space), and the byte order is known

        @param str the text read
        @param resolved true if a byte order mark at the start of the text was resolved, and consumed if there was
        one, before the text was read (see resolveStartByteOrder()): a U+FEFF at the start of the text read is then a
        character after the mark (qore#8779)
    */
    DLLLOCAL QoreStringNode* removeStartBom(QoreStringNode* str, bool resolved = false) {
        return text_started || resolved ? str : q_remove_bom(str, enc);
    }

    //! applies the encoding_errors option to text read
    /** @param str the text read; may be nullptr
        @param decoded true if the text was read with the decoder, which checks it

        @return \a str, or nullptr if an exception was raised; \a str is then dereferenced
    */
    DLLLOCAL QoreStringNode* checkText(QoreStringNode* str, bool decoded, const char* cls, const char* meth,
            const char* what, int64 line, ExceptionSink* xsink) {
        SimpleRefHolder<QoreStringNode> holder(str);
        if (!str || decoded) {
            return holder.release();
        }
        // text in a generic Unicode encoding without a byte order mark is named in the exception as declared, also
        // after its start, where it is read in its explicit big-endian encoding (qore#8779)
        if (q_check_read_text(*str, getMessageEncoding(str), encoding_errors, cls ? cls : getName(), meth, what,
                xsink, line)) {
            return nullptr;
        }
        return holder.release();
    }

    //! returns a function object that reads bytes from the stream
    DLLLOCAL f_read_t getReadFunc() {
        return std::bind(&StreamReader::readData, this, std::placeholders::_3, std::placeholders::_1,
            std::placeholders::_2, false);
    }

    //! reads a line with the decoder
    /** @param eol the end-of-line marker in any encoding, or nullptr for any of \c "\n", \c "\r", or \c "\r\n"
    */
    DLLLOCAL QoreStringNode* readDecoderLine(const QoreString* eol, bool trim, ExceptionSink* xsink) {
        std::string eol_utf8;
        if (eol) {
            TempEncodingHelper teol(eol, QCS_UTF8, xsink);
            if (*xsink) {
                return nullptr;
            }
            eol_utf8.assign(teol->c_str(), teol->size());
        }
        return decoder.readLine(enc, eol_utf8, trim, true, getReadFunc(), encoding_errors, line_ctx, xsink,
            &line_terminator);
    }

    //! Sets the code units of a carriage return and a line feed in the encoding of the stream, if not set already
    /** @return the width of the code units, or 0 if they cannot be read as units of the same width (the caller then
        ends lines with a line feed only), or -1 if an exception was raised
    */
    DLLLOCAL int setWideLineEnds(ExceptionSink* xsink) {
        if (wide_enc == enc) {
            return (int)wide_cr.size();
        }
        QoreString cr("\r", QCS_UTF8);
        QoreString lf("\n", QCS_UTF8);
        TempEncodingHelper tcr(&cr, enc, xsink);
        if (*xsink) {
            return -1;
        }
        TempEncodingHelper tlf(&lf, enc, xsink);
        if (*xsink) {
            return -1;
        }
        tcr.removeBom();
        tlf.removeBom();
        wide_enc = enc;
        if (tcr->size() != tlf->size() || tcr->size() != enc->getMinCharWidth() || tcr->size() > 4) {
            wide_cr.clear();
            wide_lf.clear();
            return 0;
        }
        wide_cr.assign(tcr->c_str(), tcr->size());
        wide_lf.assign(tlf->c_str(), tlf->size());
        return (int)wide_cr.size();
    }

    //! Reads one line of text in an encoding that is not ASCII-compatible, ending with "\r\n", "\n" or "\r"
    /** The text is read in code units of the width of the encoding's smallest character (2 bytes in UTF-16, 4 in
        UTF-32), so that a character with the bytes of a line end in a code unit (ex: U+010A in UTF-16LE: 0a 01) is
        not a line end.  After a carriage return, the next code unit is peeked to find a line feed; see peekData().
        The byte order of the text is checked by the caller.
    */
    DLLLOCAL QoreStringNode* readLineWideIntern(bool trim, ExceptionSink* xsink) {
        line_terminator.clear();
        // the byte order of a stream in the generic UTF-16 encoding (or a Unicode encoding created on the fly with
        // a byte order mark, ex: "UTF-32") is given by a byte order mark at its start
        char start[4];
        size_t start_len = 0;
        // true if a byte order mark at the start of the text was resolved here
        bool resolved = false;
        if (text_started) {
            // a byte order mark is resolved only at the start of the text: after it, U+FEFF is a character
        } else {
            if (resolveStartByteOrder(start, start_len, resolved, xsink)) {
                return nullptr;
            }
            // without a byte order mark, the text is read in the explicit big-endian encoding of a generic Unicode
            // encoding (qore#8686)
            setFragmentEncoding();
        }

        int width = setWideLineEnds(xsink);
        if (width < 0) {
            return nullptr;
        }
        if (!width) {
            // the line ends of the encoding are not code units of one width: a line feed ends the line
            QoreString nl("\n");
            SimpleRefHolder<QoreStringNode> rv(readLineEolIntern(&nl, trim, xsink, start, start_len, resolved));
            return rv.release();
        }
        const size_t w = width;

        SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));
        size_t start_pos = 0;
        for (size_t i = 1; true; ++i) {
            // a line can be arbitrarily long, so the read can be cancelled
            if (!(i % 1024) && qore_check_cancel(xsink, "StreamReader line read")) {
                return nullptr;
            }
            // the next code unit: the bytes read to resolve the byte order first
            char unit[4];
            size_t got = 0;
            while (got < w && start_pos < start_len) {
                unit[got++] = start[start_pos++];
            }
            if (got < w) {
                qore_offset_t rc = readData(xsink, unit + got, w - got, false);
                if (*xsink) {
                    return nullptr;
                }
                got += rc;
            }
            if (got < w) {
                // the end of the stream; incomplete code unit bytes are part of the line
                if (got) {
                    str->concat(unit, got);
                }
                return str->empty() ? nullptr : removeStartBom(str.release(), resolved);
            }
            if (!memcmp(unit, wide_lf.data(), w)) {
                line_terminator = "\n";
                if (!trim) {
                    str->concat(unit, w);
                }
                return removeStartBom(str.release(), resolved);
            }
            if (!memcmp(unit, wide_cr.data(), w)) {
                line_terminator = "\r";
                if (!trim) {
                    str->concat(unit, w);
                }
                assert(start_pos == start_len);
                // a line feed after the carriage return is part of the line end
                char next[4];
                qore_offset_t rc = peekData(next, w, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rc == (qore_offset_t)w && !memcmp(next, wide_lf.data(), w)) {
                    readData(xsink, next, w);
                    if (*xsink) {
                        return nullptr;
                    }
                    line_terminator = "\r\n";
                    if (!trim) {
                        str->concat(next, w);
                    }
                }
                return removeStartBom(str.release(), resolved);
            }
            str->concat(unit, w);
        }
    }

    //! Reads one line ending with the given end-of-line marker; the byte order of the text is checked by the caller
    /** @param pre bytes already read that start the line, if any
        @param pre_len the number of bytes in \a pre
        @param pre_resolved true if the caller resolved a byte order mark at the start of the text (see
        resolveStartByteOrder())
    */
    DLLLOCAL QoreStringNode* readLineEolIntern(const QoreString* eol, bool trim, ExceptionSink* xsink,
            const char* pre = nullptr, size_t pre_len = 0, bool pre_resolved = false) {
        if (useDecoder(false)) {
            return readDecoderLine(eol, trim, xsink);
        }
        line_terminator.clear();
        // the marker reported as the terminator of a line that ends with it
        TempEncodingHelper eol_utf8(eol, QCS_UTF8, xsink);
        if (*xsink) {
            return nullptr;
        }
        // the byte order of a stream in the generic UTF-16 encoding (or a Unicode encoding created on the fly with
        // a byte order mark, ex: "UTF-32") is given by a byte order mark at its start; it must be known before the
        // end-of-line marker is converted to the encoding of the stream
        char start[4];
        size_t start_len = 0;
        // true if a byte order mark at the start of the text was resolved by the caller or here
        bool resolved = pre_resolved;
        if (pre_len || pre_resolved) {
            // the caller resolved the byte order, with these bytes
            assert(pre_len <= sizeof start);
            memcpy(start, pre, pre_len);
            start_len = pre_len;
        } else if (text_started) {
            // a byte order mark is resolved only at the start of the text: after it, U+FEFF is a character
        } else {
            if (resolveStartByteOrder(start, start_len, resolved, xsink)) {
                return nullptr;
            }
            // without a byte order mark, the text is read in the explicit big-endian encoding of a generic Unicode
            // encoding (qore#8686)
            setFragmentEncoding();
        }

        TempEncodingHelper eolstr(eol, enc, xsink);
        if (*xsink) {
            return nullptr;
        }
        eolstr.removeBom();
        // the bytes that iconv writes at the start of text in a stateful encoding are not in the middle of the text
        if (qore_encoding_private::isStateful(enc)) {
            // the helper's own copy is changed
            eolstr.makeTemp();
            qore_string_private::get(const_cast<QoreString&>(**eolstr))->removeStatefulPrefix();
        }

        SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));

        const size_t eolsize = eolstr->size();
        // the end-of-line marker only ends the line at a character boundary (see QoreMarkerBoundary)
        QoreMarkerBoundary boundary(enc, eolsize);

        // adds a byte to the line; returns true if the line is complete
        auto add_byte = [&](char c) -> bool {
            str->concat(c);
            boundary.update(str->c_str(), str->size());
            return boundary.endsWith(str->c_str(), str->size(), eolstr->c_str(), eolsize);
        };

        // returns the complete line
        auto finish_line = [&]() -> QoreStringNode* {
            line_terminator.assign(eol_utf8->c_str(), eol_utf8->size());
            if (trim) {
                str->terminate(str->size() - eolsize);
            }
            return removeStartBom(str.release(), resolved);
        };

        // bytes read to resolve the byte order that are not a byte order mark belong to the line
        for (size_t i = 0; i < start_len; ++i) {
            if (add_byte(start[i])) {
                return finish_line();
            }
        }

        for (size_t i = 1; true; ++i) {
            // a line can be arbitrarily long, so the read can be cancelled
            if (!(i % 1024) && qore_check_cancel(xsink, "StreamReader line read")) {
                return nullptr;
            }
            char c;
            int64 rc = readData(xsink, &c, 1, false);
            //printd(5, "StreamReader::readLineEol() eol size: %zu rc: %d c: %d str: '%s' (%s)\n", eolsize, rc, c,
            //    str->c_str(), enc->getCode());
            if (*xsink)
                return 0;
            if (!rc)
                return str->empty() ? 0 : removeStartBom(str.release(), resolved);

            if (add_byte(c)) {
                return finish_line();
            }
        }
    }

    //! Reads a string ending with a null byte; the byte order of the text is checked by the caller
    DLLLOCAL QoreStringNode* readNullTerminatedStringIntern(ExceptionSink* xsink) {
        SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));

        while (true) {
            char c;
            int64 rc = readData(xsink, &c, 1, false);
            if (*xsink) {
                return nullptr;
            }
            if (!rc) { // End of stream
                xsink->raiseException("END-OF-STREAM-ERROR", "%d byte%s read of null-terminated string; end of "
                    "stream encountered without a null", (int)str->size(), str->size() == 1 ? "" : "s");
                return nullptr;
            }

            if (!c) {
                break;
            }
            str->concat(c);
        }
        return str.release();
    }

public:
    DLLLOCAL QoreStringNode* readExactString(size_t size, ExceptionSink* xsink) {
        SimpleRefHolder<QoreStringNode> str(readString((int64)size, xsink));
        if (*xsink) {
            return nullptr;
        }
        if (str->size() < size) {
            xsink->raiseException("END-OF-STREAM-ERROR", QLLD " byte%s read of " QLLD "-byte string; end of stream "
                "encountered", (int64)(str->size()), str->size() == 1 ? "" : "s", (int64)size);
            return nullptr;
        }
        assert(str->size() == size);
        return str.release();
    }

private:
    //! Reads one line ending with any end-of-line marker; the byte order of the text is checked by the caller
    DLLLOCAL QoreStringNode* readLineIntern(bool trim, ExceptionSink* xsink) {
        if (useDecoder(false)) {
            return readDecoderLine(nullptr, trim, xsink);
        }
        line_terminator.clear();
        SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));

        while (true) {
            char c;
            int64 rc = readData(xsink, &c, 1, false);
            if (*xsink) {
                return nullptr;
            }
            if (!rc) { // End of stream.
                return str->empty() ? nullptr : str.release();
            }

            if (c == '\n') {
                line_terminator = "\n";
                if (!trim) {
                    str->concat(c);
                }
                return str.release();
            } else if (c == '\r') {
                line_terminator = "\r";
                if (!trim) {
                    str->concat(c);
                }
                int64 p = peek(xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (p == '\n') {
                    readData(xsink, &c, 1);
                    if (*xsink) {
                        return nullptr;
                    }
                    line_terminator = "\r\n";
                    if (!trim) {
                        str->concat((char)p);
                    }
                }
                return str.release();
            }
            str->concat(c);
        }
    }

public:
    DLLLOCAL int64 readi1(ExceptionSink* xsink) {
        signed char i = 0;
        if (readData(xsink, &i, 1) < 0) {
            return 0;
        }
        return i;
    }

    DLLLOCAL int64 readi2(ExceptionSink* xsink) {
        signed short i = 0;
        if (readData(xsink, &i, 2) < 0)
            return 0;
        i = ntohs(i);
        return i;
    }

    DLLLOCAL int64 readi4(ExceptionSink* xsink) {
        int32_t i = 0;
        if (readData(xsink, &i, 4) < 0)
            return 0;
        i = ntohl(i);
        return i;
    }

    DLLLOCAL int64 readi8(ExceptionSink* xsink) {
        int64 i = 0;
        if (readData(xsink, &i, 8) < 0)
            return 0;
        i = i8MSB(i);
        return i;
    }

    DLLLOCAL int64 readi2LSB(ExceptionSink* xsink) {
        signed short i = 0;
        if (readData(xsink, &i, 2) < 0)
            return 0;
        i = i2LSB(i);
        return i;
    }

    DLLLOCAL int64 readi4LSB(ExceptionSink* xsink) {
        int32_t i = 0;
        if (readData(xsink, &i, 4) < 0)
            return 0;
        i = i4LSB(i);
        return i;
    }

    DLLLOCAL int64 readi8LSB(ExceptionSink* xsink) {
        int64 i = 0;
        if (readData(xsink, &i, 8) < 0)
            return 0;
        i = i8LSB(i);
        return i;
    }

    DLLLOCAL int64 readu1(ExceptionSink* xsink) {
        unsigned char i = 0;
        if (readData(xsink, &i, 1) < 0) {
            return 0;
        }
        return i;
    }

    DLLLOCAL int64 readu2(ExceptionSink* xsink) {
        unsigned short i = 0;
        if (readData(xsink, &i, 2) < 0)
            return 0;
        i = ntohs(i);
        return i;
    }

    DLLLOCAL int64 readu4(ExceptionSink* xsink) {
        uint32_t i = 0;
        if (readData(xsink, &i, 4) < 0)
            return 0;
        i = ntohl(i);
        return i;
    }

    DLLLOCAL int64 readu2LSB(ExceptionSink* xsink) {
        unsigned short i = 0;
        if (readData(xsink, &i, 2) < 0)
            return 0;
        i = i2LSB(i);
        return i;
    }

    DLLLOCAL int64 readu4LSB(ExceptionSink* xsink) {
        uint32_t i = 0;
        if (readData(xsink, &i, 4) < 0)
            return 0;
        i = i4LSB(i);
        return i;
    }

    /**
        @brief Peeks the next byte from the input stream.
        @param xsink the exception sink
        @return the next byte available to be read, -1 indicates an error (end of stream is treated as an error)
    */
    int64 peekCheck(ExceptionSink* xsink) {
        int64 rc = peek(xsink);
        if (rc < 0) {
            if (!*xsink) {
                if (rc == -1) {
                    xsink->raiseException("END-OF-STREAM-ERROR", "there is not enough data available in the stream; "
                        "1 byte was requested, and 0 were read");
                } else {
                    assert(*xsink);
                }
            }
            return -1;
        }
        return rc;
    }

    //! Read data until a limit.
    /** @param xsink exception sink
        @param dest destination buffer
        @param limit maximum amount of data to read
        @param require_all if true then throw an exception if the required amount of data cannot be read from the
        stream

        @return amount of data read, -1 in case of error

        @since %Qore 0.9
    */
    DLLLOCAL virtual qore_offset_t read(ExceptionSink* xsink, void* dest, size_t limit, bool require_all = true) {
        return readData(xsink, dest, limit, require_all);
    }

    DLLLOCAL virtual const char* getName() const { return "StreamReader"; }

protected:
    // default buffer size (note that I/O is generally unbuffered in this class)
    static const int STREAMREADER_BUFFER_SIZE = 4096;

    //! Source input stream.
    ReferenceHolder<InputStream> in;
    //! held for each call; see CallHelper
    QoreInUseMark mark;

    //! Encoding of the source input stream.
    const QoreEncoding* enc;

    //! the generic Unicode encoding of the text (ex: \c "UTF-16") when it is read in its explicit big-endian
    //! encoding (see setFragmentEncoding()), or nullptr
    /** The byte order of the text is checked as declared (see checkByteOrderBefore()): a later part of the text,
        which the check can sample, can start with U+FFFE, which is a byte order mark only in the generic encoding
    */
    const QoreEncoding* check_enc = nullptr;

    //! returns the encoding that the byte order of the text is checked against
    DLLLOCAL const QoreEncoding* getCheckEncoding() const {
        return check_enc ? check_enc : enc;
    }

    //! returns the encoding that an \c INVALID-ENCODING exception for \a str names, or nullptr for its own
    /** Text in a generic Unicode encoding without a byte order mark (ex: \c "UTF-16") is named as declared, also
        when it is read in its explicit big-endian encoding (see check_enc; qore#8779)
    */
    DLLLOCAL const QoreEncoding* getMessageEncoding(const QoreStringNode* str) const {
        return check_enc && str->getEncoding() == enc ? check_enc : nullptr;
    }

    //! reads the text in the explicit big-endian encoding of a generic Unicode encoding (ex: \c "UTF-16BE")
    /** Called once the byte order of the text is known to be the one of the generic encoding: when no byte order
        mark is at its start, or after its start: text read then is not the start of a text, and U+FEFF or U+FFFE at
        its start is a character, not a byte order mark, as its encoding says (qore#8686); any other encoding is
        left
    */
    DLLLOCAL void setFragmentEncoding() {
        const QoreEncoding* frag = qore_encoding_private::get(*enc)->getFragmentEncoding(enc);
        if (frag != enc) {
            check_enc = enc;
            enc = frag;
        }
    }

    //! what text read that is not valid in the encoding gives (the encoding_errors option; qore#6604)
    qore_encoding_errors_t encoding_errors;

    //! The start of the text returned while its byte order is not known yet (unbuffered reader)
    std::string sample;

    //! true once the byte order of text in the current encoding has been checked
    bool byte_order_checked = false;

    //! true once text has been read in the current encoding: a byte order mark is only resolved at its start
    bool text_started = false;

    //! the number of bytes consumed by the reads of the reader, less the bytes given back to it
    uint64_t consumed = 0;

    //! true during a read of text at the start of the text, whose first bytes are kept in start_bytes
    bool text_read = false;

    //! the value of consumed at the start of the read of text at the start of the text
    uint64_t text_read_start = 0;

    //! the first bytes consumed by the read of text at the start of the text (at most 4)
    std::string start_bytes;

    //! the encoding of the byte order given by a byte order mark in start_bytes, or nullptr
    const QoreEncoding* start_bom_enc = nullptr;

    //! records bytes consumed by a read; called by readData() with the bytes copied
    /** The first bytes of the text are kept, so that a byte order mark consumed at the start of the text gives the
        byte order of the reader also if the read raises an exception after it (ex: an error of the stream after
        the bytes were read), when the read does not resolve it itself; see TextStartHelper
    */
    DLLLOCAL void noteConsumed(const char* p, size_t n) {
        if (n && text_read && start_bytes.size() < 4 && consumed - text_read_start == start_bytes.size()) {
            start_bytes.append(p, QORE_MIN(n, 4 - start_bytes.size()));
            if (!start_bom_enc) {
                start_bom_enc = q_get_bom_byte_order(enc, start_bytes.data(), start_bytes.size());
            }
        }
        consumed += n;
    }

    //! keeps the shift state of text in a stateful encoding between reads of characters
    QoreStatefulTextDecoder decoder;

    //! the end-of-line marker that ended the last line read in UTF-8; empty if it ended at the end of the stream
    std::string line_terminator;

    //! where the current line is read, for the exception raised by the decoder for text that is not valid
    QoreStatefulTextDecoder::ReadContext line_ctx = {"StreamReader", "readLine", "line read", 0};

    //! the encoding of wide_cr and wide_lf
    const QoreEncoding* wide_enc = nullptr;

    //! a carriage return and a line feed in the code units of wide_enc; empty if they are not units of one width
    std::string wide_cr, wide_lf;

    //! bytes read ahead of the text returned by the unbuffered reader; see peekData()
    std::string pending;

    //! Makes the next bytes of the stream available without reading them, for the byte order check
    /** The unbuffered reader reads no bytes beyond the text it returns (the stream can be read directly between reads
        of the reader), so it has no bytes to sample: the text it reads is checked before it is returned; see
        checkByteOrderAfter()

        @param p receives a pointer to the bytes
        @param len receives the number of bytes
        @param size the number of bytes requested
        @param xsink exception sink

        @return 0 for OK, 1 if no bytes can be sampled, -1 if an exception was raised
    */
    DLLLOCAL virtual int sampleStart(const unsigned char*& p, size_t& len, size_t size, ExceptionSink* xsink) {
        return 1;
    }

    //! Returns true if the code is of a form of UTF-16 or UTF-32
    DLLLOCAL static bool isUnicodeWide(const char* code) {
        return !strncmp(code, "UTF-16", 6) || !strncmp(code, "UTF-32", 6);
    }

    //! Checks text in a UTF-16 or UTF-32 encoding against the bytes available before it is read
    /** Text in the other byte order would be decoded to characters that are not in it (0a 00, a line feed in
        UTF-16LE, read as UTF-16BE is U+0A00), so a reader would find no lines or separators, without an error; see
        q_check_unicode_byte_order()

        @return 0 for OK, -1 if ENCODING-BYTE-ORDER-ERROR or another exception was raised
    */
    DLLLOCAL int checkByteOrderBefore(ExceptionSink* xsink) {
        if (byte_order_checked) {
            return 0;
        }
        const char* code = getCheckEncoding()->getCode();
        if (!isUnicodeWide(code)) {
            byte_order_checked = true;
            return 0;
        }
        const unsigned char* p;
        size_t len;
        int rc = sampleStart(p, len, QORE_UNICODE_BYTE_ORDER_SAMPLE, xsink);
        if (rc) {
            // no bytes to sample: the text is checked after it is read
            return rc < 0 ? -1 : 0;
        }
        return checkSample(p, len, code, xsink);
    }

    //! A UTF-8 signature belongs to the stream start, never to the start of each line
    DLLLOCAL QoreStringNode* checkLineStart(QoreStringNode* str, ExceptionSink* xsink) {
        if (str && !text_started && enc == QCS_UTF8) {
            q_remove_utf8_line_bom(*str);
            // A signature alone does not make a line. A trimmed blank line still has a terminator.
            if (str->empty() && line_terminator.empty()) {
                str->deref();
                return nullptr;
            }
        }
        return checkByteOrderAfter(str, xsink);
    }

    //! Checks text in a UTF-16 or UTF-32 encoding that was read before it is returned
    /** The text is added to the sample until the sample shows the byte order or is complete

        @param str the text read; may be nullptr at the end of the stream or after an exception
        @param xsink exception sink

        @return \a str, or nullptr if an exception was raised; \a str is then dereferenced
    */
    DLLLOCAL QoreStringNode* checkByteOrderAfter(QoreStringNode* str, ExceptionSink* xsink) {
        SimpleRefHolder<QoreStringNode> holder(str);
        if (!str || byte_order_checked) {
            return holder.release();
        }
        const char* code = getCheckEncoding()->getCode();
        if (!isUnicodeWide(code)) {
            byte_order_checked = true;
            return holder.release();
        }
        // a byte order mark consumed at the start of the text is not in the text read, and decides its byte order:
        // the sample starts with it, so that a U+FFFE or U+FEFF after it (ex: fe ff after the UTF-16LE mark ff fe) is
        // not taken for the start of the text (qore#8779)
        if (sample.empty() && text_read && start_bytes.size() >= 2
                && q_get_unicode_byte_order(reinterpret_cast<const unsigned char*>(start_bytes.data()),
                    start_bytes.size()).bom) {
            return checkSample(reinterpret_cast<const unsigned char*>(start_bytes.data()), start_bytes.size(), code,
                xsink) ? nullptr : holder.release();
        }
        sample.append(str->c_str(), QORE_MIN(str->size(), QORE_UNICODE_BYTE_ORDER_SAMPLE - sample.size()));
        if (checkSample(reinterpret_cast<const unsigned char*>(sample.data()), sample.size(), code, xsink)) {
            return nullptr;
        }
        return holder.release();
    }

    //! Checks the sample once it shows a byte order or is complete
    /** @return 0 for OK, -1 if ENCODING-BYTE-ORDER-ERROR was raised
    */
    DLLLOCAL int checkSample(const unsigned char* p, size_t len, const char* code, ExceptionSink* xsink) {
        if (!q_get_unicode_byte_order(p, len).encoding && len < QORE_UNICODE_BYTE_ORDER_SAMPLE) {
            // not decided yet: the text read next is added to the sample
            return 0;
        }
        byte_order_checked = true;
        int rc = q_check_unicode_byte_order(p, len, code, xsink);
        std::string().swap(sample);
        return rc;
    }

private:
    //! Resolves the byte order at the start of the text of a stream in a generic Unicode encoding
    /** In the generic \c "UTF-16" encoding (see resolveUtf16ByteOrder()) or a Unicode encoding created on the fly
        with a byte order mark (ex: \c "UTF-32"; see resolveByteOrder()), a byte order mark at the start is consumed
        and gives the byte order; any other encoding is left, and its byte order mark is removed from the text read
        (see removeStartBom())

        @param start receives the bytes read that are not a byte order mark; must have space for four bytes
        @param start_len receives the number of bytes in \a start
        @param resolved set to true if the encoding is a generic Unicode encoding, whose start was resolved: the text
        read after it does not start with its byte order mark, and U+FEFF at its start is a character
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int resolveStartByteOrder(char* start, size_t& start_len, bool& resolved, ExceptionSink* xsink) {
        if (enc == QCS_UTF16) {
            resolved = true;
            return resolveUtf16ByteOrder(start, start_len, xsink);
        }
        if (!qore_encoding_private::get(*enc)->swapped_bom.empty()) {
            resolved = true;
            return resolveByteOrder(start, start_len, xsink);
        }
        return 0;
    }

    //! Resolves the byte order of a stream in the generic UTF-16 encoding from a byte order mark
    /** If the next bytes are a UTF-16 byte order mark, they are consumed, and the encoding of the stream is set to
        UTF-16LE or UTF-16BE accordingly; otherwise the bytes read are returned to the caller as content, the text
        read at the start is in the generic (big-endian) UTF-16 encoding, and the text read after it in UTF-16BE (see
        TextStartHelper).

        @param start receives the bytes read that are not a byte order mark
        @param start_len receives the number of bytes in \a start (0 - 2)
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int resolveUtf16ByteOrder(char* start, size_t& start_len, ExceptionSink* xsink) {
        assert(enc == QCS_UTF16);
        start_len = 0;
        // the bytes are read rather than peeked, as a byte order mark has two bytes, and only one can be peeked
        int64 rc = readData(xsink, start, 1, false);
        if (*xsink) {
            return -1;
        }
        if (!rc) {
            return 0;
        }
        start_len = 1;
        unsigned char b0 = static_cast<unsigned char>(start[0]);
        if (b0 != 0xfe && b0 != 0xff) {
            return 0;
        }
        rc = readData(xsink, start + 1, 1, false);
        if (*xsink) {
            return -1;
        }
        if (!rc) {
            return 0;
        }
        start_len = 2;
        unsigned char b1 = static_cast<unsigned char>(start[1]);
        if (b0 == 0xfe && b1 == 0xff) {
            enc = QCS_UTF16BE;
            start_len = 0;
        } else if (b0 == 0xff && b1 == 0xfe) {
            enc = QCS_UTF16LE;
            start_len = 0;
        }
        return 0;
    }

    //! Resolves the byte order of a stream in a Unicode encoding created on the fly with a byte order mark
    /** As resolveUtf16ByteOrder(), for an encoding such as \c "UTF-32": if the next bytes are a byte order mark of
        the encoding in either byte order, they are consumed, and the encoding of the stream is set to the encoding
        of that byte order (ex: \c "UTF-32LE"); otherwise the bytes read are returned to the caller as content.

        @param start receives the bytes read that are not a byte order mark; must have space for four bytes
        @param start_len receives the number of bytes in \a start (0 - 4)
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int resolveByteOrder(char* start, size_t& start_len, ExceptionSink* xsink) {
        const qore_encoding_private* ep = qore_encoding_private::get(*enc);
        assert(!ep->bom.empty() && !ep->swapped_bom.empty());
        assert(ep->bom.size() <= 4 && ep->swapped_bom.size() <= 4);
        start_len = 0;
        // returns true if the bytes read are the start of the given byte order mark
        auto is_prefix = [&](const std::string& bom) -> bool {
            return start_len <= bom.size() && !memcmp(start, bom.data(), start_len);
        };
        // the bytes are read one at a time while they can be the start of a byte order mark
        while (true) {
            int64 rc = readData(xsink, start + start_len, 1, false);
            if (*xsink) {
                return -1;
            }
            if (!rc) {
                return 0;
            }
            ++start_len;
            if (!is_prefix(ep->bom) && !is_prefix(ep->swapped_bom)) {
                return 0;
            }
            size_t bom_len;
            const QoreEncoding* bom_enc = ep->getBomEncoding(enc, start, start_len, bom_len);
            if (bom_enc) {
                assert(bom_len == start_len);
                enc = bom_enc;
                start_len = 0;
                return 0;
            }
        }
    }

    //! Read data until a limit.
    /** @param xsink exception sink
        @param dest destination buffer
        @param limit maximum amount of data to read
        @param require_all if true then throw an exception if the required amount of data cannot be read from the stream

        @return amount of data read, -1 in case of error
    */
    DLLLOCAL virtual qore_offset_t readData(ExceptionSink* xsink, void* dest, size_t limit, bool require_all = true) {
        assert(dest);
        assert(limit > 0);
        char* destPtr = static_cast<char*>(dest);
        size_t read = 0;
        // bytes read ahead come first
        if (!pending.empty()) {
            read = QORE_MIN(limit, pending.size());
            memcpy(destPtr, pending.data(), read);
            pending.erase(0, read);
            if (read == limit) {
                noteConsumed(destPtr, read);
                return read;
            }
        }
        while (true) {
            size_t rc = q_checked_stream_read(**in, destPtr + read, limit - read, xsink);
            if (*xsink) {
                // the bytes copied before the error are consumed
                noteConsumed(destPtr, read);
                return -1;
            }
            //printd(5, "StreamReader::readData() dest: %p limit: " QLLD " read: " QLLD " rc: " QLLD " char: %d\n",
            //    dest, limit, read, rc, destPtr[0]);
            if (!rc) {
                if (require_all) {
                    xsink->raiseException("END-OF-STREAM-ERROR", "there is not enough data available in the stream; "
                        QLLD " byte%s requested, but only " QLLD " could be read", (int64)limit,
                        limit == 1 ? " was" : "s were", (int64)read);
                    noteConsumed(destPtr, read);
                    return -1;
                }
                break;
            }
            read += rc;
            if (read == limit)
                break;
        }
        noteConsumed(destPtr, read);
        return read;
    }

    /**
        @brief Peeks the next byte from the input stream.
        @param xsink the exception sink
        @return the next byte available to be read, -1 indicates end of the stream, -2 indicates an error
    */
    virtual int64 peek(ExceptionSink* xsink) {
        if (!pending.empty()) {
            return static_cast<unsigned char>(pending[0]);
        }
        return in->peek(xsink);
    }

    //! Gives bytes read back to the reader, so that they are the start of the next read
    DLLLOCAL virtual void unreadData(const char* data, size_t len) {
        pending.insert(0, data, len);
        consumed -= len;
    }

    //! Copies the next bytes of the stream to a buffer without reading them
    /** The unbuffered reader reads the bytes from the stream and keeps them for the next read of the reader, so the
        stream is then ahead of the text returned by the reader by these bytes; this is only done after a carriage
        return that ends a line of text in an encoding that is not ASCII-compatible, to find a line feed after it

        @param dest the buffer
        @param len the number of bytes to copy
        @param xsink exception sink

        @return the number of bytes copied, which is less than \a len at the end of the stream, or -1 if an exception
        was raised
    */
    DLLLOCAL virtual qore_offset_t peekData(char* dest, size_t len, ExceptionSink* xsink) {
        while (pending.size() < len) {
            char buf[8];
            assert(len - pending.size() <= sizeof buf);
            size_t rc = q_checked_stream_read(**in, buf, len - pending.size(), xsink);
            if (*xsink) {
                return -1;
            }
            if (!rc) {
                break;
            }
            pending.append(buf, rc);
        }
        size_t rv = QORE_MIN(len, pending.size());
        memcpy(dest, pending.data(), rv);
        return rv;
    }
};

#endif // _QORE_STREAMREADER_H
