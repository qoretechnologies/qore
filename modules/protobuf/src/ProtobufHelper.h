/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ProtobufHelper.h protobuf <-> Qore hash conversion helpers */
/*
    Qore protobuf module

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

#ifndef _QORE_PROTOBUF_HELPER_H
#define _QORE_PROTOBUF_HELPER_H

#include <qore/Qore.h>

#include <google/protobuf/message.h>
#include <google/protobuf/descriptor.h>

#include <algorithm>
#include <string>

//! Helper class for converting between Qore hashes and protobuf messages
class ProtobufHelper {
public:
    //! the maximum number of message levels nested in a message that is converted to or from a hash
    /** a map entry is a message level, as in protobuf; the default recursion limit of protobuf's parsers, so a message
        that can be parsed can be converted, and a message that is converted can be parsed
    */
    static constexpr int MaxNesting = 100;

    //! the maximum number of parts of a name that is looked up in a schema
    /** No element can have more parts in its full name.  protobuf before v22 looks up each prefix of a name that it does
        not find, which takes time in proportion to the square of the size of a name with many parts
    */
    static constexpr size_t MaxSymbolParts = 200;

    //! Returns true if a name has more than \ref MaxSymbolParts parts: no element has such a name
    DLLLOCAL static bool isNoSymbol(const std::string& name) {
        return static_cast<size_t>(std::count(name.begin(), name.end(), '.')) >= MaxSymbolParts;
    }

    //! Convert a protobuf Message to a Qore hash
    /** @param msg the message to convert
        @param where the method converting it, for the \c INVALID-ENCODING exception of a string that is not valid
        UTF-8 (ex: \c "ProtobufSchema::decode()")
        @param xsink for Qore-language exceptions
    */
    DLLLOCAL static QoreHashNode* messageToHash(const google::protobuf::Message& msg, const char* where,
        ExceptionSink* xsink);

    //! Convert a Qore hash to a protobuf Message
    DLLLOCAL static bool hashToMessage(const QoreHashNode* hash,
        google::protobuf::Message* msg, ExceptionSink* xsink);

    //! Returns the hash key of an extension field: its full name in square brackets
    DLLLOCAL static std::string extensionKey(const google::protobuf::FieldDescriptor* field);

    //! Returns an extension field that is set in the message or in a message nested in it, if any
    /** An exception is raised if the thread is cancelled; then the return value is not an answer
    */
    DLLLOCAL static const google::protobuf::FieldDescriptor* findSetExtension(const google::protobuf::Message& msg,
        ExceptionSink* xsink);

private:
    //! Returns the extension field of the message type for a hash key (\c "[full.name]" or \c "full.name"), if any
    DLLLOCAL static const google::protobuf::FieldDescriptor* findExtension(const google::protobuf::Descriptor* desc,
        const char* key);

    DLLLOCAL static QoreValue fieldToQore(const google::protobuf::Message& msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref, const char* where, ExceptionSink* xsink);

    DLLLOCAL static QoreListNode* repeatedFieldToList(const google::protobuf::Message& msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref, const char* where, ExceptionSink* xsink);

    DLLLOCAL static QoreValue repeatedElementToQore(const google::protobuf::Message& msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref, int index, const char* where, ExceptionSink* xsink);

    DLLLOCAL static bool setFieldFromQore(google::protobuf::Message* msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref,
        QoreValue val, ExceptionSink* xsink,
        const google::protobuf::Descriptor* owner_desc = nullptr,
        const google::protobuf::FieldDescriptor* map_field = nullptr);

    DLLLOCAL static bool setRepeatedFieldFromList(google::protobuf::Message* msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref,
        const QoreListNode* list, ExceptionSink* xsink);

    DLLLOCAL static QoreHashNode* mapFieldToHash(const google::protobuf::Message& msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref, const char* where, ExceptionSink* xsink);

    DLLLOCAL static bool setMapFieldFromHash(google::protobuf::Message* msg,
        const google::protobuf::FieldDescriptor* field,
        const google::protobuf::Reflection* ref,
        const QoreHashNode* hash, ExceptionSink* xsink);
};

#endif // _QORE_PROTOBUF_HELPER_H
