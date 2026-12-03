/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_File.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_CLASS_FILE_H

#define _QORE_CLASS_FILE_H

DLLLOCAL QoreClass* initFileClass(QoreNamespace& qorens);
DLLLOCAL TypedHashDecl* init_hashdecl_PipeInfo(QoreNamespace& ns);

extern void preinitReadOnlyFileClass();
extern void preinitFileClass();

#include <qore/QoreFile.h>

DLLLOCAL inline int check_terminal_io(const QoreObject* self, const char* m, ExceptionSink* xsink) {
    // check for no-terminal-io at runtime with system objecs
    if (self->isSystemObject() && runtime_check_parse_option(PO_NO_TERMINAL_IO)) {
        xsink->raiseException("ILLEGAL-EXPRESSION", "%s() cannot be called with a system constant object when 'no-terminal-io' is set", m);
        return -1;
    }
    // library code that serves code restricted from terminal I/O writes nothing to the terminal for it (qore#7140)
    if (self->isSystemObject() && qore_check_caller_terminal_io(QoreStringMaker("%s()", m).c_str(), xsink)) {
        return -1;
    }
    return 0;
}

//! Refuses a call that changes the state of a process-wide standard I/O object for code that a sandbox governs (qore#7670)
/** Called by the methods of File and ReadOnlyFile that change the state of the object, with the object they are called
    with: the process-wide objects stdin, stdout and stderr (system objects) are shared by every Program of the process.
    A file object that the caller makes is its own.

    @return 0 if the call is allowed, -1 (with SHARED-OBJECT-ERROR raised) if not
*/
/** A file that a process-wide registration accepted (the file of a registered logger appender, for one) is changed
    only by code that no sandbox governs, and by trusted (governed) code as a data change (qore#7882): see
    qore_check_registered_object_change()
*/
DLLLOCAL inline int check_system_object_change(const QoreObject* self, const char* m, ExceptionSink* xsink) {
    if (self->isSystemObject()) {
        return qore_check_system_object_change(m, xsink);
    }
    return qore_check_registered_object_change(self, QRCK_DATA, nullptr, 0, "change the state of", xsink);
}

//! Refuses a call that changes the state of a process-wide standard I/O object for code that a sandbox governs, and
//! the call of trusted (governed) code that opens a file that a process-wide registration accepted (qore#7882)
/** Opening a registered file changes what it writes to for every user of the registry: an attach-class change,
    which code that a sandbox governs cannot make (see qore_check_registered_object_change())
*/
DLLLOCAL inline int check_system_object_attach(const QoreObject* self, const char* m, ExceptionSink* xsink) {
    if (self->isSystemObject()) {
        return qore_check_system_object_change(m, xsink);
    }
    return qore_check_registered_object_change(self, QRCK_ATTACH, nullptr, 0, "open", xsink);
}

//! Refuses a call that changes the state of a process-wide standard I/O object for code that a sandbox governs; for
//! a change that the filesystem sandbox decides for every file (an owner, a lock), not the rule of registered objects
DLLLOCAL inline int check_system_object_only(const QoreObject* self, const char* m, ExceptionSink* xsink) {
    return self->isSystemObject() ? qore_check_system_object_change(m, xsink) : 0;
}

//! Returns true if the descriptor of the file is, or shares the open file description of, a process-wide standard
//! stream (qore#8338, qore#8347)
/** The descriptor is a standard stream if its number is 0, 1 or 2; it shares one after File::redirect() onto a standard
    stream, or onto a File that shares one, or when a standard stream was redirected onto a File whose description it
    shares (the mark of a shared description is never cleared; see QoreFileDescriptionShare)
*/
DLLLOCAL bool qore_file_refers_to_standard_stream(const QoreFile& f);

//! Returns true if the file is a standard I/O object or its own descriptor is number 0, 1 or 2 (qore#8347)
DLLLOCAL bool qore_file_has_standard_descriptor(const QoreFile& f);

//! Redirects the file onto the target as QoreFile::redirect(), refusing for code that check_system_object_change()
//! refuses a file whose own descriptor is a standard descriptor (number 0, 1 or 2) and a target that is or shares a
//! standard stream, checked with both files locked (qore#8338, qore#8347)
/** The standard I/O objects themselves are checked by the caller (File::redirect()).  Then the calling code must own
    both objects (qore_check_caller_owns_object(); the standard I/O objects are left out), also checked with both files
    locked (qore#8356)

    @return 0 for success, -1 for an error (an exception is raised)
*/
DLLLOCAL int qore_file_redirect_guarded(QoreFile& f, QoreFile& target, const QoreObject& self_obj,
    const QoreObject& target_obj, ExceptionSink* xsink);

//! Refuses a call that acts on the open file description, the file or the terminal of a process-wide standard stream
//! for code that check_system_object_change() refuses (qore#8338)
/** Called by the methods of File and ReadOnlyFile that act on what the descriptor refers to rather than on the object
    (its position, locks, owner, terminal attributes) and by File::redirect() for its target: they are refused for a
    system object as by check_system_object_change(), and also for a File whose descriptor is a standard descriptor
    (number 0, 1 or 2) or shares the open file description of a standard stream

    @return 0 if the call is allowed, -1 (with SHARED-OBJECT-ERROR raised) if not
*/
DLLLOCAL inline int check_standard_stream_change(const QoreObject* self, const QoreFile& f, const char* m,
        ExceptionSink* xsink) {
    if (self->isSystemObject()) {
        return qore_check_system_object_change(m, xsink);
    }
    return qore_file_refers_to_standard_stream(f) ? qore_check_system_object_change(m, xsink, true) : 0;
}

//! Refuses a call that closes or replaces the descriptor of a process-wide standard stream for code that
//! check_system_object_change() refuses (qore#8347)
/** Called by the methods that close or replace the object's own descriptor (open(), open2(), close(), redirect() for
    the object, the methods that reopen a File): they are refused for a system object as by
    check_system_object_change(), and also for a File whose own descriptor is number 0, 1 or 2, as closing or replacing
    it closes or replaces the process's standard stream.  A File that only shares a standard stream's open file
    description holds a descriptor of its own, which these methods only close or replace

    @return 0 if the call is allowed, -1 (with SHARED-OBJECT-ERROR raised) if not
*/
DLLLOCAL inline int check_standard_descriptor_change(const QoreObject* self, const QoreFile& f, const char* m,
        ExceptionSink* xsink) {
    if (self->isSystemObject()) {
        return qore_check_system_object_change(m, xsink);
    }
    return qore_file_has_standard_descriptor(f) ? qore_check_system_object_change(m, xsink, true) : 0;
}

//! Refuses a call that attaches \a v (a queue, a target file) to a file that a process-wide registration accepted
//! for code that a sandbox governs, unless \a v is registered too (qore#7882)
DLLLOCAL inline int check_registered_file_attach(const QoreObject* self, const QoreObject* v, const char* what,
        ExceptionSink* xsink) {
    QoreValue av(const_cast<QoreObject*>(v));
    return qore_check_registered_object_change(self, QRCK_ATTACH, v ? &av : nullptr, v ? 1 : 0, what, xsink);
}

#endif // _QORE_CLASS_FILE_H
