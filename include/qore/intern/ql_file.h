/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  ql_file.h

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

#ifndef QORE_QL_FILE_H

#define QORE_QL_FILE_H

DLLLOCAL void init_file_functions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_StatInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_FilesystemInfo(QoreNamespace& ns);

#if defined(DEBUG) && !defined(_Q_WINDOWS)
//! Debug-only: arms the test hook of the next rename_no_replace() (see dbg_rename_no_replace_fallback())
/** The next call takes the hard-link fallback as if the system had no atomic no-replace rename; if \a unlink_errno
    is not 0, the removal of the source fails with that error without removing it; if \a replacement is not empty,
    the file at that path is then renamed to the target name, replacing the link made, as another process could do,
    before the fallback undoes the link (qore#8210)
*/
DLLLOCAL void qore_dbg_rename_no_replace_fallback(int unlink_errno, const char* replacement);
#endif

#endif
