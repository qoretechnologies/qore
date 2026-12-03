/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreModuleIsolation.h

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

#ifndef _QORE_INTERN_QOREMODULEISOLATION_H
#define _QORE_INTERN_QOREMODULEISOLATION_H

//! Sets the dlopen() flags of a binary module that declares QORE_MODULE_ISOLATED_DEPENDENCIES (qore#8402)
/** Where its dependencies can be isolated (glibc, without interposed memory allocation functions), the module is
    opened with \c RTLD_LOCAL|RTLD_DEEPBIND instead of \c RTLD_GLOBAL.

    @param flags the dlopen() flags of the module, changed when the module is isolated

    @return true if \a flags were changed to isolate the module, false if it cannot be isolated here
*/
DLLLOCAL bool qore_module_isolation_set_flags(int& flags);

//! Records the dlopen() handle of a binary module opened with the flags of qore_module_isolation_set_flags()
DLLLOCAL void qore_module_isolation_register(void* handle);

//! Forgets the dlopen() handle of a binary module before it is closed; a handle that was not recorded is ignored
DLLLOCAL void qore_module_isolation_forget(void* handle);

#endif
