/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    YamlStreamReadHandler.h

    Qore Programming Language

    Copyright 2003 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_YAML_STREAM_READ_HANDLER_H
#define _QORE_YAML_STREAM_READ_HANDLER_H

#include <qore/Qore.h>
#include <yaml.h>

#include <string>

//! Stream read handler for libyaml - enables true streaming input from Qore InputStreams
/** This class provides a shared implementation for reading from Qore InputStream objects
    and feeding the data to libyaml's parser. It handles:
    - Pending data buffering for encoding conversion
    - InputStream.read() method calls
    - EOF detection and non-binary type checking
    - Encoding conversion to UTF-8
    - libyaml callback interface
*/
class YamlStreamReadHandler {
public:
    //! Constructor
    /** @param s the Qore InputStream object to read from
        @param enc the character encoding of the input stream
        @param owner the object whose \c stream and \c reader internal members hold the references to the stream and
        to the StreamReader that the handler creates, where the garbage collector can follow them, so that the
        handler only has weak references to them; with no owner, the handler is used within one call and references
        them itself
        @param owner_cls the class of the internal members of \a owner
    */
    DLLLOCAL YamlStreamReadHandler(QoreObject* s, const QoreEncoding* enc, QoreObject* owner = nullptr,
            const QoreClass* owner_cls = nullptr);

    //! Destructor - releases the references to the stream and the reader when the handler has no owner
    DLLLOCAL ~YamlStreamReadHandler();

    //! libyaml read callback - reads from Qore InputStream
    /** @param data pointer to the YamlStreamReadHandler instance
        @param buffer destination buffer for data
        @param size maximum number of bytes to read
        @param size_read output parameter for actual bytes read

        @return 1 on success, 0 on error
    */
    DLLLOCAL static int yaml_read_handler(void* data, unsigned char* buffer,
                                           size_t size, size_t* size_read);

    //! Setup parser to use this handler
    /** @param parser the libyaml parser to configure
    */
    DLLLOCAL void setupParser(yaml_parser_t* parser);

    //! Returns true if an error occurred during reading
    DLLLOCAL bool hasError() const { return has_error; }

    //! Returns the error message if an error occurred
    DLLLOCAL const std::string& getErrorMessage() const { return error_message; }

    //! Returns the code of the exception raised while reading, if any (ex: \c "ENCODING-BYTE-ORDER-ERROR")
    DLLLOCAL const std::string& getErrorCode() const { return error_code; }

    //! Raises the error that occurred while reading
    /** The exception raised while reading is raised again with its code and description; any other error is
        raised as @p default_err
    */
    DLLLOCAL void raiseError(ExceptionSink* xsink, const char* default_err) const {
        // the exception of the stream itself, which keeps its call stack and origin (a stream of sandboxed code;
        // qore#7232)
        if (stream_xsink) {
            xsink->assimilate(stream_xsink);
        } else if (!error_code.empty()) {
            xsink->raiseException(error_code.c_str(), "%s", error_message.c_str());
        } else {
            xsink->raiseException(default_err, "stream read error: %s", error_message.c_str());
        }
    }

private:
    //! the exception that the stream raised while reading, kept to be raised by raiseError()
    mutable ExceptionSink stream_xsink;
    //! the stream; with an owner a weak reference, so that a call raises an exception if the stream was deleted
    QoreObject* stream;
    const QoreEncoding* encoding;
    //! a Qore StreamReader reading the text of the stream in an encoding other than UTF-8, created at the first read;
    //! referenced as the stream is
    QoreObject* reader = nullptr;
    //! the object referencing the stream and the reader in its internal members, if any
    QoreObject* owner;
    //! the class of the internal members of the owner
    const QoreClass* owner_cls;
    bool has_error;
    std::string error_message;
    //! the code of the exception raised while reading, if any
    std::string error_code;

    //! Records the exception in the sink as the error of the handler and clears it
    DLLLOCAL void setError(ExceptionSink& xsink, const char* default_message);

    //! Reads the next text of the stream in its encoding, converted to UTF-8
    /** Text in another encoding than UTF-8 is read in whole characters with a Qore StreamReader, which also refuses
        text in the other byte order than its UTF-16 or UTF-32 encoding

        @return 0 for OK (\a utf8 is empty at the end of the stream), -1 if an error was recorded
    */
    DLLLOCAL int readText(size_t size, std::string& utf8);
    //! Buffer for encoding conversion
    std::string pending_data;
};

#endif
