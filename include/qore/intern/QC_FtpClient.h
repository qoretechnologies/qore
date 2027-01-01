/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_FtpClient.h

    QoreFtpClient class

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

#ifndef _QORE_CLASS_FTPCLIENT_H

#define _QORE_CLASS_FTPCLIENT_H

#include <qore/AbstractPrivateData.h>
#include <qore/QoreFtpClient.h>
#include "qore/intern/QoreIoClassesOps.h"

DLLEXPORT extern qore_classid_t CID_FTPCLIENT;
DLLLOCAL extern QoreClass* QC_FTPCLIENT;

DLLLOCAL QoreClass *initFtpClientClass(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_FtpResponseInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_FtpEntryInfo(QoreNamespace& ns);

class QoreFtpClientClass : public AbstractPrivateData, public QoreFtpClient, public AbstractDestructorPrivateData {
public:
    DLLLOCAL inline QoreFtpClientClass() {}

    DLLLOCAL inline QoreFtpClientClass(const QoreString *url, ExceptionSink *xsink) : QoreFtpClient(url, xsink) {}

    using AbstractPrivateData::deref;
    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_ftp_client_ops(this).cleanup(xsink);
            delete this;
        }
    }

    //! Disconnects the client; called by the destructor, or in its place if it is not run
    DLLLOCAL void objectReleased(ExceptionSink* xsink) override {
        // disconnect to clean up async control op and sockets
        disconnect();
        // have to clear callbacks before destroying
        qore_ftp_client_ops(this).cleanup(xsink);
    }

    DLLLOCAL QoreStringNode* copyUrlPath() const;
    DLLLOCAL QoreStringNode* copyUserName() const;
    DLLLOCAL QoreStringNode* copyPassword() const;
    DLLLOCAL QoreStringNode* copyHostName() const;

protected:
    DLLLOCAL virtual ~QoreFtpClientClass() {}
};

DLLLOCAL QoreListNode* qore_ftp_client_check_values(AbstractPrivateData* pd);

#endif // _QORE_CLASS_FTPCLIENT_H
