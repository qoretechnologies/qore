/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    JsonStreamReadHandler.h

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

#ifndef _QORE_JSON_STREAM_READ_HANDLER_H
#define _QORE_JSON_STREAM_READ_HANDLER_H

#include <qore/Qore.h>
#include <qore/Transform.h>

#include <string>

//! Stream read handler for JSON SAX parsing - enables true streaming input
/** This class provides a shared implementation for reading from Qore InputStream objects
    and converting the data to UTF-8 for the JSON SAX parser.

    Text in another encoding than UTF-8 is converted as it is read, with a transform that keeps the state of the
    conversion between reads (a character cut off by the end of a read, the byte order of a byte order mark, the shift
    state of a stateful encoding), so that each byte is converted once, in memory bounded by the size of a read; the
    first byte sequence that is not valid in the encoding raises \c INVALID-ENCODING with its byte offset in the
    stream (qore#6719).
*/
class JsonStreamReadHandler {
public:
    //! Constructor
    /** @param s the Qore InputStream object to read from
        @param enc the character encoding of the input stream
    */
    DLLLOCAL JsonStreamReadHandler(QoreObject* s, const QoreEncoding* enc);

    //! Destructor - releases reference to the stream object
    DLLLOCAL ~JsonStreamReadHandler();

    //! Opens the conversion of text in another encoding than UTF-8 to UTF-8
    /** @param where the method that reads, for the \c INVALID-ENCODING exception (ex: \c "parseStream"); it must
        outlive the handler
        @param xsink \c ENCODING-CONVERSION-ERROR is raised here if the encoding cannot be converted

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int init(const char* where, ExceptionSink* xsink);

    //! Reads data from the stream into the output buffer
    /** @param out output buffer to append to
        @param size maximum number of bytes to read
        @return true on success, false on error
    */
    DLLLOCAL bool read(std::string& out, size_t size);

    //! Returns true if an error occurred during reading
    DLLLOCAL bool hasError() const { return has_error; }

    //! Returns the error message if an error occurred
    DLLLOCAL const std::string& getErrorMessage() const { return error_message; }

    //! Raises the error that occurred while reading
    /** An error of the stream is raised as JSON-SAX-PARSE-ERROR, followed by the exception that the stream raised, if
        any, which keeps its call stack and origin (a stream of sandboxed code; qore#7232); an error of the conversion
        of the text (\c INVALID-ENCODING) is raised as it is
    */
    DLLLOCAL void raiseReadError(ExceptionSink* xsink);

private:
    //! the exception that the stream's read() or the conversion raised, kept to be raised with the parser's error
    ExceptionSink stream_xsink;
    QoreObject* stream;
    const QoreEncoding* encoding;
    //! converts text in another encoding than UTF-8 to UTF-8; null for UTF-8 text
    SimpleRefHolder<Transform> conv;
    bool has_error;
    //! true if the error is an error of the conversion, which is raised as it is
    bool conv_error = false;
    //! true once the end of the stream has been read
    bool eof = false;
    std::string error_message;
    //! the bytes read from the stream that the conversion has not taken yet; at most one read
    std::string pending_input;
    //! Buffer for UTF-8 text read and not yet returned
    std::string pending_data;

    //! Reads the next bytes of the stream
    /** @param raw the bytes read; empty at the end of the stream
        @param size the maximum number of bytes to read

        @return 0 for OK, -1 if an error was recorded
    */
    DLLLOCAL int readRaw(std::string& raw, size_t size);

    //! Reads the next text of the stream in another encoding than UTF-8, converted to UTF-8
    /** @param out the text converted; empty at the end of the stream
        @param size the maximum number of bytes to return

        @return true for OK, false if an error was recorded
    */
    DLLLOCAL bool readConverted(std::string& out, size_t size);
};

#endif
