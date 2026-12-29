/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_reflection.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_MODULE_REFLECTION_QORE_REFLECTION_H

#define _QORE_MODULE_REFLECTION_QORE_REFLECTION_H

#include "qore/Qore.h"
#include "qore/QoreSandboxManager.h"

#include <cassert>
#include <cstring>
#include <string>

//! ClassAccessInfo hashdecl
DLLLOCAL extern const TypedHashDecl* hashdeclClassAccessInfo;

//! MethodAccessInfo hashdecl
DLLLOCAL extern const TypedHashDecl* hashdeclMethodAccessInfo;

DLLLOCAL inline QoreProgram* qore_reflection_get_runtime_program(RuntimeConfig& runtime_cfg) {
    QoreProgram* pgm = runtime_cfg.getProgram();
    return pgm ? pgm : getProgram();
}

DLLLOCAL inline const QoreTypeInfo* qore_reflection_get_type_from_string(const char* typestr, QoreProgram* pgm,
        ExceptionSink* xsink) {
    return qore_get_type_from_string(typestr, pgm, *xsink);
}

DLLLOCAL inline const QoreTypeInfo* qore_reflection_get_type_from_string(const char* typestr,
        RuntimeConfig& runtime_cfg, ExceptionSink* xsink, QoreProgram** pgm = nullptr) {
    QoreProgram* runtime_pgm = qore_reflection_get_runtime_program(runtime_cfg);
    if (pgm) {
        *pgm = runtime_pgm;
    }
    return qore_reflection_get_type_from_string(typestr, runtime_pgm, xsink);
}

//! Returns a name for an error message: its first part if it is long, as it can come from outside
DLLLOCAL inline std::string qore_reflection_get_name_shown(const char* name) {
    constexpr size_t MaxShown = 200;
    size_t len = strnlen(name, MaxShown + 1);
    if (len <= MaxShown) {
        return std::string(name, len);
    }
    // the name is not cut within a UTF-8 character
    len = MaxShown;
    while (len && (static_cast<unsigned char>(name[len]) & 0xc0) == 0x80) {
        --len;
    }
    return std::string(name, len) + "...";
}

//! Changes the exception for a name in serialized data that gives no type to \c DESERIALIZATION-ERROR with the reason
/** Any other exception is not changed
*/
DLLLOCAL inline void qore_reflection_rename_deserialization_error(ExceptionSink* xsink) {
    assert(*xsink);
    QoreStringValueHelper err(xsink->getExceptionErr());
    if (strcmp(err->c_str(), "UNKNOWN-TYPE") && strcmp(err->c_str(), "UNKNOWN-TYPED-HASH")) {
        return;
    }
    // the description of the exception stays after this text
    QoreStringMaker reason("%s: ", err->c_str());
    xsink->renamePrependLastException("DESERIALIZATION-ERROR", "%s", reason.c_str());
}

//! The private-data visitors of the classes whose objects designate declarations: they give the values that the
//! declarations hold to the value-aware registration checks of code that no sandbox governs, which code that a
//! sandbox governs refuses (see QoreDeclarationValuesForCheck; qore#6948)
DLLLOCAL QoreListNode* reflection_class_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_type_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_typed_hash_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_typed_hash_member_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_function_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_method_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* reflection_namespace_values(AbstractPrivateData* pd);

#endif
