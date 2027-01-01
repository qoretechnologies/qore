/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QC_JsonStreamWriter.h JSON Stream Writer class definition */
/*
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

#ifndef _QORE_QC_JSONSTREAMWRITER_H
#define _QORE_QC_JSONSTREAMWRITER_H

#include "qore-json-module.h"

#include "qore/intern/QoreInUseMark.h"

#include <vector>

DLLEXPORT extern qore_classid_t CID_JSONSTREAMWRITER;
DLLEXPORT extern QoreClass* QC_JSONSTREAMWRITER;

DLLLOCAL QoreClass* initJsonStreamWriterClass(QoreNamespace& ns);

class JsonStreamWriter : public AbstractPrivateData {
public:
    //! Constructor
    /** @param stream the object of the stream, which the writer's internal member "stream" keeps
        @param os the private data of the stream; the writer takes the reference
        @param format formatting option (JGF_NONE or JGF_ADD_FORMATTING)
        @param max_depth how many levels deep objects and arrays may be nested; in a sandbox, at most
        JSON_MAX_NESTING_DEPTH
    */
    DLLLOCAL JsonStreamWriter(QoreObject* stream, OutputStream* os, int format, int max_depth);

    DLLLOCAL virtual ~JsonStreamWriter();

    //! Write the start of a JSON object '{'
    DLLLOCAL int startObject(ExceptionSink* xsink);

    //! Write the end of a JSON object '}'
    DLLLOCAL int endObject(ExceptionSink* xsink);

    //! Write the start of a JSON array '['
    DLLLOCAL int startArray(ExceptionSink* xsink);

    //! Write the end of a JSON array ']'
    DLLLOCAL int endArray(ExceptionSink* xsink);

    //! Write an object key
    DLLLOCAL int key(const QoreStringNode* k, ExceptionSink* xsink);

    //! Write a string value
    DLLLOCAL int stringValue(const QoreStringNode* str, ExceptionSink* xsink);

    //! Write a number value (integer)
    DLLLOCAL int numberValue(int64 n, ExceptionSink* xsink);

    //! Write a number value (float)
    DLLLOCAL int numberValue(double n, ExceptionSink* xsink);

    //! Write a boolean value
    DLLLOCAL int boolValue(bool b, ExceptionSink* xsink);

    //! Write a null value
    DLLLOCAL int nullValue(ExceptionSink* xsink);

    //! Write any Qore value as JSON
    DLLLOCAL int value(QoreValue v, ExceptionSink* xsink);

    //! Flush the stream
    DLLLOCAL int flush(ExceptionSink* xsink);

    //! Held by each call of a method of the writer; the write() method of the stream can call the writer again
    QoreInUseMark mark;

private:
    //! Container type for tracking state
    enum ContainerType {
        CT_NONE,
        CT_OBJECT,
        CT_ARRAY
    };

    //! State for each nesting level
    struct ContainerState {
        ContainerType type;
        bool needComma;     //!< Whether next element needs a leading comma
        bool expectValue;   //!< In object, true after key (expecting value)

        ContainerState(ContainerType t) : type(t), needComma(false), expectValue(false) {}
    };

    //! A weak reference to the object of the stream, to see if it was deleted
    QoreObjectWeakRefHolder stream;
    SimpleRefHolder<OutputStream> os;       //!< Output stream
    std::vector<ContainerState> stack;      //!< Container state stack
    int format;                             //!< Formatting option
    QoreString buffer;                      //!< Write buffer

    //! Write raw string to stream
    DLLLOCAL int writeRaw(const char* str, size_t len, ExceptionSink* xsink);
    DLLLOCAL int writeRaw(const char* str, ExceptionSink* xsink);
    DLLLOCAL int writeRaw(const QoreString& str, ExceptionSink* xsink);

    //! Write comma if needed
    DLLLOCAL int writeCommaIfNeeded(ExceptionSink* xsink);

    //! Write newline and indentation if formatting
    DLLLOCAL int writeNewlineIndent(ExceptionSink* xsink);

    //! Write a JSON-escaped string (with quotes)
    DLLLOCAL int writeJsonString(const QoreStringNode* str, ExceptionSink* xsink);

    //! Check for an interrupt in a sandbox
    DLLLOCAL bool checkSandboxLimits(ExceptionSink* xsink);

    //! Check that an object or array can be opened with the given number of others around it
    /** Called before anything is written; returns 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkDepth(int level, ExceptionSink* xsink);

    //! Check the depth of a whole value with the given number of objects and arrays around it
    DLLLOCAL int checkValueDepth(QoreValue v, int level, ExceptionSink* xsink);

    //! Write any Qore value as JSON; its depth has been checked
    DLLLOCAL int valueIntern(QoreValue v, ExceptionSink* xsink);

    //! Ensure key/value sequencing is valid
    DLLLOCAL bool ensureKeyAllowed(ExceptionSink* xsink);
    DLLLOCAL bool ensureValueAllowed(ExceptionSink* xsink);
    DLLLOCAL void markValueWritten();

    //! Current depth
    DLLLOCAL int depth() const { return (int)stack.size(); }

    //! Iteration counter for interrupt checks
    int iteration;

    //! How many levels deep objects and arrays may be nested, if no sandbox lowers it
    int max_depth;

    //! Cached sandbox manager
    //! the governing sandbox, for its nesting and interrupt limits; not a policy check
    QoreSandboxManagerHelper smh{QoreSandboxManagerHelper::All};
};

#endif // _QORE_QC_JSONSTREAMWRITER_H
