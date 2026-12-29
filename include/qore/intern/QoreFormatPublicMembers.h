/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFormatPublicMembers.h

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
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note: the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_QOREFORMATPUBLICMEMBERS_H
#define _QORE_QOREFORMATPUBLICMEMBERS_H

//! while it exists, objects are formatted with their public members only in the current thread
/** For a text that others than the code that formats it can read, such as the text of an exception in a log: the
    non-public members of an object are left out also where the calling code could read them.  Applies to every object
    in the value, also in containers and in the members of other objects
*/
class QoreFormatPublicMembersHelper {
public:
    DLLEXPORT QoreFormatPublicMembersHelper();

    DLLEXPORT ~QoreFormatPublicMembersHelper();

    QoreFormatPublicMembersHelper(const QoreFormatPublicMembersHelper&) = delete;
    QoreFormatPublicMembersHelper& operator=(const QoreFormatPublicMembersHelper&) = delete;

    //! returns True if objects are formatted with their public members only in the current thread
    DLLLOCAL static bool active();

private:
    bool previous;
};

#endif
