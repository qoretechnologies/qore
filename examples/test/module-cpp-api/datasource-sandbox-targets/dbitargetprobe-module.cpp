/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file dbitargetprobe-module.cpp a test binary module with DBI drivers that report the destinations of their
    connections to the sandbox

    Test scaffolding for the sandbox check of DBI connections (qore#5747): before a driver opens a connection that code
    governed by a sandbox restricting network or filesystem access chose, the Qore library asks the driver for the
    destinations of the connection (QDBI_METHOD_GET_CONNECT_TARGETS), checks them against the sandbox, and gives the
    driver the checked destinations (Datasource::getCheckedConnectTargets()).  This module is built into the build
    tree and never installed.

    The driver \c "dbitargetprobe" connects to nothing.  It reports the destinations of a connection from the host name
    of the datasource:
    - a host name starting with \c "/" or \c "@": the UNIX socket of that path
    - \c "bad": an invalid destination (a hash without a host or a socket)
    - \c "none": no destination
    - \c "raise": the driver refuses the connection itself (\c DBITARGETPROBE-REFUSED)
    - any other value: a comma-separated list of hosts, each with the port of the datasource, or 5432

    <tt>select("checked")</tt> returns the checked destinations that the driver was given when the connection was
    opened (\c NOTHING if it was given none), and <tt>select("current")</tt> those that the datasource has now.  Closing
    a connection to the database \c "close-warning" fails (\c PROBE-CLOSE-WARNING), so that the library reports a
    warning event on the datasource's event queue when no caller receives the error.  After
    <tt>DbiTargetProbe::setFailOptions(True)</tt>, setting an option on an open connection fails
    (\c PROBE-OPTION-ERROR), so an open of a datasource with options fails and closes the connection; the library
    reports the error closing it to \c "close-warning" as a warning event.

    The option \c "host" replaces the host name of the datasource as the destination, and the option \c "other"
    chooses nothing.  The driver \c "dbitargetoptprobe" is \c "dbitargetprobe" declaring DBI_CAP_DESTINATION_OPTIONS
    and \c "host" as its only destination option; \c "dbitargetprobe" declares neither, so the setter of every option
    counts as code that chose the connection (qore#8343).  \c "dbitargetfutureprobe" registers \c "other"
    with an option flag that the library does not know (it counts), and \c "dbitargetnoflagprobe" registers \c "other"
    without option flags (it counts).  <tt>select("restricted_at_set")</tt> returns qore_dbi_connect_restricted() as the
    option-setting function saw it the last time an option was set on the open connection.

    The driver \c "dbinotargetprobe" is \c "dbitargetprobe" without the destination method: it cannot report the
    destinations of its connections.

    The driver \c "dbilocalprobe" declares DBI_CAP_LOCAL_ONLY and opens no destination: when a connection is opened, it
    checks the database name, if it is an absolute path, with qore_dbi_check_connect_path() for reading.
    <tt>select("restricted")</tt> returns qore_dbi_connect_restricted() for the connection.

    <tt>select("address <address>")</tt> and <tt>select("address <host> <address>")</tt> check a numeric address
    (IPv4 or IPv6) that a connection of the driver reached with qore_dbi_check_connect_address() (with the host name,
    if given), and return \c True if it is allowed.

    The functions of the namespace \c DbiTargetProbe report how often the drivers were called:
    - <tt>opens()</tt>: the number of connections that the drivers opened
    - <tt>targetCalls()</tt>: the number of calls of the destination method of \c "dbitargetprobe"
    - <tt>reset()</tt>: sets both to 0

    Qore Programming Language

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
#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <netinet/in.h>

#include <atomic>
#include <cstring>
#include <string>

namespace {
//! the namespace of the module, copied into each Program that loads it
QoreNamespace ProbeNs("DbiTargetProbe");

//! the number of connections that the drivers opened
std::atomic<int64> probe_opens{0};

//! the number of calls of the destination method
std::atomic<int64> probe_target_calls{0};

//! when set, setting an option on an open connection fails
std::atomic<bool> probe_fail_options{false};

//! the connection of a driver: the checked destinations that it was given when it was opened
struct ProbeConnection {
    QoreListNode* checked = nullptr;
    //! the first line of the database file read through its pinned path (dbipinprobe)
    std::string content;
    //! qore_dbi_connect_restricted() as the driver's option-setting function saw it the last time an option was set
    //! on the open connection (-1: never), with the code that is setting it among the choosers (qore#8343)
    int restricted_at_set = -1;

    ~ProbeConnection() {
        if (checked) {
            checked->deref(nullptr);
        }
    }
};

int probe_open(Datasource* ds, ExceptionSink* xsink) {
    ProbeConnection* conn = new ProbeConnection;
#ifdef QDBI_METHOD_GET_CONNECT_TARGETS
    if (const QoreListNode* checked = ds->getCheckedConnectTargets()) {
        conn->checked = checked->listRefSelf();
    }
#endif
    ds->setPrivateData(conn);
    ds->setQoreEncoding(QCS_DEFAULT);
    ++probe_opens;
    return 0;
}

int probe_close(Datasource* ds) {
    delete ds->getPrivateData<ProbeConnection>();
    ds->setPrivateData(nullptr);
    return 0;
}

#ifdef QDBI_METHOD_CLOSE_SINK
//! as probe_close(), but closing a connection to the database "close-warning" fails, so that the library reports a
//! warning event on the datasource's event queue when no caller receives the error (qore#8320)
int probe_close_sink(Datasource* ds, ExceptionSink* xsink) {
    probe_close(ds);
    const std::string db = ds->getDBName() ? ds->getDBName() : "";
    if (db == "close-warning") {
        xsink->raiseException("PROBE-CLOSE-WARNING", "the probe connection reports an error closing it");
        return -1;
    }
    return 0;
}
#endif

#ifdef QDBI_METHOD_GET_CONNECT_TARGETS
//! returns the destinations of a connection from the host name of the datasource; see the file comment
QoreListNode* probe_get_connect_targets(Datasource* ds, ExceptionSink* xsink) {
    ++probe_target_calls;
    std::string host = ds->getHostName() ? ds->getHostName() : "";
    // the option "host", if set, replaces the host name (qore#8343): an option that chooses the destination
    if (const QoreHashNode* opts = ds->getConnectOptions()) {
        QoreValue v = opts->getKeyValue("host");
        if (v.getType() == NT_STRING) {
            host = v.get<const QoreStringNode>()->c_str();
        }
    }
    if (host == "raise") {
        xsink->raiseException("DBITARGETPROBE-REFUSED", "the driver refuses the connection");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    if (host == "alias-denied") {
        // simulates a driver resolving an alias/DSN to a hidden internal address and port (qore#10174)
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("host", new QoreStringNode("203.0.113.42"), xsink);
        h->setKeyValue("port", 1521, xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (host == "alias-unres") {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("host", new QoreStringNode("secret-internal.invalid"), xsink);
        h->setKeyValue("port", 1521, xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (host == "alias-badport") {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("host", new QoreStringNode("secret-internal.corp"), xsink);
        h->setKeyValue("port", 70000, xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (host == "alias-socket") {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("socket", new QoreStringNode("/var/run/secret-db/.s.PGSQL.5432"), xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (host == "alias-abstract") {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("socket", new QoreStringNode("@secret-abstract-sock"), xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (host == "none") {
        return rv.release();
    }
    if (host == "bad") {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("port", 5432, xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    if (!host.empty() && (host[0] == '/' || host[0] == '@')) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("socket", new QoreStringNode(host), xsink);
        rv->push(h.release(), xsink);
        return rv.release();
    }
    int port = ds->getPort() ? ds->getPort() : 5432;
    size_t start = 0;
    while (true) {
        size_t end = host.find(',', start);
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("host", new QoreStringNode(host.substr(start, end == std::string::npos ? std::string::npos
            : end - start)), xsink);
        h->setKeyValue("port", port, xsink);
        rv->push(h.release(), xsink);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return rv.release();
}
#endif

int probe_local_open(Datasource* ds, ExceptionSink* xsink) {
#ifdef QORE_HAS_DBI_CHECK_CONNECT_PATH
    const char* db = ds->getDBName();
    if (db && !strcmp(db, "cfg-alias")) {
        // simulates a driver checking a host config file resolved from an alias (qore#10174)
        if (qore_dbi_check_connect_path(ds, "/etc/secret-oracle/tnsnames.ora", QSEC_READ, xsink)) {
            return -1;
        }
    } else if (db && db[0] == '/' && qore_dbi_check_connect_path(ds, db, QSEC_READ, xsink)) {
        return -1;
    }
#endif
    return probe_open(ds, xsink);
}

//! dbipinprobe: pins the database name, if it is an absolute path, with qore_dbi_pin_connect_path() and reads the
//! first line of the file opened with qore_dbi_pinned_path_open(); for a name ending with ".new", the file and a file that
//! belongs to it ("-journal") are created and written through the pinned path (qore#7518)
int probe_pin_open(Datasource* ds, ExceptionSink* xsink) {
    std::string content;
#ifdef QORE_HAS_DBI_PIN_CONNECT_PATH
    const char* db = ds->getDBName();
    if (db && !strcmp(db, "pin-alias")) {
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, "/etc/secret-oracle/sqlnet.ora", QSEC_READ, xsink);
        if (!pin) {
            return -1;
        }
        qore_dbi_pinned_path_free(pin);
    } else if (db && !strcmp(db, "pin-dir-alias")) {
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, "/etc/secret-oracle/", QSEC_READ, xsink);
        if (!pin) {
            return -1;
        }
        qore_dbi_pinned_path_free(pin);
    } else if (db && db[0] == '/') {
        size_t len = strlen(db);
#ifndef _Q_WINDOWS
        if (len > 7 && !strcmp(db + len - 7, ".dbireg")) {
            // the rules of the DBI form of a pinned path, which the module API for pinned paths does not share
            // (qore#8548): a path pinned without read access is opened for reading, the files that belong to the file
            // are named by suffixes, one is removed with write access only, and a link is not followed
            QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, db, QSEC_WRITE | QSEC_CREATE, xsink);
            if (!pin) {
                return -1;
            }
            std::string res;
            int fd = qore_dbi_pinned_path_open(pin, nullptr, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            res += fd >= 0 ? "created" : "CREATED!";
            if (fd >= 0) {
                close(fd);
            }
            fd = qore_dbi_pinned_path_open(pin, nullptr, O_RDONLY, 0);
            res += fd >= 0 ? "|rdonly" : "|RDONLY!";
            if (fd >= 0) {
                close(fd);
            }
            fd = qore_dbi_pinned_path_open(pin, "-wal", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            res += fd >= 0 ? "|suffix" : "|SUFFIX!";
            if (fd >= 0) {
                close(fd);
            }
            res += !qore_dbi_pinned_path_unlink(pin, "-wal") ? "|unlink" : "|UNLINK!";
            std::string lnk = std::string(qore_dbi_pinned_path_leaf(pin)) + "-lnk";
            if (qore_dbi_pinned_path_dirfd(pin) != AT_FDCWD
                    && !symlinkat(qore_dbi_pinned_path_leaf(pin), qore_dbi_pinned_path_dirfd(pin), lnk.c_str())) {
                fd = qore_dbi_pinned_path_open(pin, "-lnk", O_RDONLY, 0);
                res += (fd < 0 && errno == ELOOP) ? "|link" : "|LINK!";
                if (fd >= 0) {
                    close(fd);
                }
                unlinkat(qore_dbi_pinned_path_dirfd(pin), lnk.c_str(), 0);
            }
            res += !qore_dbi_pinned_path_access(pin, nullptr, F_OK) ? "|access" : "|ACCESS!";
            qore_dbi_pinned_path_free(pin);
            if (probe_open(ds, xsink)) {
                return -1;
            }
            ds->getPrivateData<ProbeConnection>()->content = res;
            return 0;
        }
#endif
        // a database name ending with ".new" is created
        bool create = len > 4 && !strcmp(db + len - 4, ".new");
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, db, create ? (QSEC_READ | QSEC_WRITE | QSEC_CREATE)
            : QSEC_READ, xsink);
        if (!pin) {
            return -1;
        }
        int fd;
        if (create) {
            fd = qore_dbi_pinned_path_open(pin, nullptr, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) {
                (void)!write(fd, "created\n", 8);
                close(fd);
                fd = qore_dbi_pinned_path_open(pin, "-journal", O_WRONLY | O_CREAT | O_TRUNC, 0644);
                if (fd >= 0) {
                    (void)!write(fd, "journal\n", 8);
                    close(fd);
                }
            }
            if (fd >= 0) {
                fd = qore_dbi_pinned_path_open(pin, nullptr, O_RDONLY, 0);
            }
        } else {
            fd = qore_dbi_pinned_path_open(pin, nullptr, O_RDONLY, 0);
        }
        int err = errno;
        std::string checks;
        if (!create && fd >= 0) {
            // a path checked for reading is not opened for writing, and a suffix cannot leave the directory
            int wfd = qore_dbi_pinned_path_open(pin, nullptr, O_WRONLY, 0);
            checks += (wfd < 0 && errno == EACCES) ? "|ro" : "|RW!";
            if (wfd >= 0) {
                close(wfd);
            }
            int sfd = qore_dbi_pinned_path_open(pin, "/../escape", O_RDONLY, 0);
            checks += (sfd < 0 && errno == EINVAL) ? "|slash" : "|SLASH!";
            if (sfd >= 0) {
                close(sfd);
            }
        }
        qore_dbi_pinned_path_free(pin);
        if (fd < 0) {
            xsink->raiseErrnoException("DBIPINPROBE-ERROR", err, "cannot open '%s'", db);
            return -1;
        }
        char buf[256];
        ssize_t n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            content = buf;
        }
        content += checks;
    }
#endif
    if (probe_open(ds, xsink)) {
        return -1;
    }
    ds->getPrivateData<ProbeConnection>()->content = content;
    return 0;
}

//! dbipinpriorprobe: pins the database name, if it is an absolute path, with qore_dbi_pin_connect_path() for reading,
//! with a sink that holds an exception already, and reads the first line of the file (qore#8669)
/** The pin is decided without regard to the exception: an allowed path is pinned (the exception is then discarded),
    and a refused one raises its error after it.
*/
int probe_pin_prior_open(Datasource* ds, ExceptionSink* xsink) {
    std::string content;
#ifdef QORE_HAS_DBI_PIN_CONNECT_PATH
    const char* db = ds->getDBName();
    if (db && !strcmp(db, "pin-alias")) {
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, "/etc/secret-oracle/sqlnet.ora", QSEC_READ, xsink);
        if (!pin) {
            return -1;
        }
        qore_dbi_pinned_path_free(pin);
    } else if (db && !strcmp(db, "pin-dir-alias")) {
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, "/etc/secret-oracle/", QSEC_READ, xsink);
        if (!pin) {
            return -1;
        }
        qore_dbi_pinned_path_free(pin);
    } else if (db && db[0] == '/') {
        ExceptionSink pin_xsink;
        pin_xsink.raiseException("DBIPINPROBE-PRIOR-ERROR", "an exception raised before the path is pinned");
        QoreDbiPinnedPath* pin = qore_dbi_pin_connect_path(ds, db, QSEC_READ, &pin_xsink);
        if (!pin) {
            xsink->assimilate(pin_xsink);
            return -1;
        }
        pin_xsink.clear();
        int fd = qore_dbi_pinned_path_open(pin, nullptr, O_RDONLY, 0);
        int err = errno;
        qore_dbi_pinned_path_free(pin);
        if (fd < 0) {
            xsink->raiseErrnoException("DBIPINPROBE-ERROR", err, "cannot open '%s'", db);
            return -1;
        }
        char buf[256];
        ssize_t n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            content = buf;
        }
    }
#endif
    if (probe_open(ds, xsink)) {
        return -1;
    }
    ds->getPrivateData<ProbeConnection>()->content = content;
    return 0;
}

QoreValue probe_select(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    ProbeConnection* conn = ds->getPrivateData<ProbeConnection>();
    assert(conn);
    TempEncodingHelper str(sql, QCS_DEFAULT, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (!strcmp(str->c_str(), "checked")) {
        return conn->checked ? conn->checked->listRefSelf() : QoreValue();
    }
    if (!strcmp(str->c_str(), "content")) {
        return new QoreStringNode(conn->content);
    }
#ifdef QDBI_METHOD_GET_CONNECT_TARGETS
    if (!strcmp(str->c_str(), "current")) {
        const QoreListNode* checked = ds->getCheckedConnectTargets();
        return checked ? checked->listRefSelf() : QoreValue();
    }
#endif
#ifdef QORE_HAS_DBI_CHECK_CONNECT_PATH
    if (!strcmp(str->c_str(), "restricted")) {
        return qore_dbi_connect_restricted(ds);
    }
    if (!strcmp(str->c_str(), "restricted_at_set")) {
        return conn->restricted_at_set < 0 ? QoreValue() : QoreValue(conn->restricted_at_set > 0);
    }
#endif
#ifdef QORE_HAS_DBI_CHECK_RECONNECT
    if (!strcmp(str->c_str(), "reconnect")) {
        if (qore_dbi_check_reconnect(ds, xsink)) {
            return QoreValue();
        }
        return true;
    }
#endif
#ifdef QORE_HAS_DBI_CHECK_CONNECT_ADDRESS
    if (!strncmp(str->c_str(), "address ", 8)) {
        // "address <address>" or "address <host> <address>"
        std::string rest(str->c_str() + 8);
        std::string host, addr = rest;
        size_t sp = rest.find(' ');
        if (sp != std::string::npos) {
            host = rest.substr(0, sp);
            addr = rest.substr(sp + 1);
        }
        struct sockaddr_storage ss;
        memset(&ss, 0, sizeof ss);
        socklen_t len;
        struct sockaddr_in* in4 = reinterpret_cast<struct sockaddr_in*>(&ss);
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&ss);
        if (inet_pton(AF_INET, addr.c_str(), &in4->sin_addr) == 1) {
            in4->sin_family = AF_INET;
            in4->sin_port = htons(5432);
            len = sizeof *in4;
        } else if (inet_pton(AF_INET6, addr.c_str(), &in6->sin6_addr) == 1) {
            in6->sin6_family = AF_INET6;
            in6->sin6_port = htons(5432);
            len = sizeof *in6;
        } else {
            xsink->raiseException("DBITARGETPROBE-ERROR", "invalid address '%s'", addr.c_str());
            return QoreValue();
        }
        if (qore_dbi_check_connect_address(ds, host.empty() ? nullptr : host.c_str(),
                reinterpret_cast<struct sockaddr*>(&ss), len, xsink)) {
            return QoreValue();
        }
        return true;
    }
#endif
    return QoreValue();
}

QoreValue probe_exec(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    return 0;
}

QoreValue probe_execraw(Datasource* ds, const QoreString* sql, ExceptionSink* xsink) {
    return 0;
}

int probe_commit(Datasource* ds, ExceptionSink* xsink) {
    return 0;
}

QoreValue f_opens(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return (int64)probe_opens;
}

QoreValue f_targetCalls(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return (int64)probe_target_calls;
}

QoreValue f_reset(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    probe_opens = 0;
    probe_target_calls = 0;
    return QoreValue();
}

//! accepts every option value; the driver reads its options from the datasource (Datasource::getConnectOptions())
/** On an open connection, it records whether the connection is restricted as a driver that reconnects from its
    option-setting function sees it: the code that is setting the option counts as its setter (qore#8343)
*/
int probe_opt_set(Datasource* ds, const char* opt, const QoreValue val, ExceptionSink* xsink) {
    if (ProbeConnection* conn = ds->getPrivateData<ProbeConnection>()) {
        conn->restricted_at_set = qore_dbi_connect_restricted(ds) ? 1 : 0;
        if (probe_fail_options) {
            xsink->raiseException("PROBE-OPTION-ERROR", "the probe connection refuses option '%s'", opt);
            return -1;
        }
    }
    return 0;
}

QoreValue f_set_fail_options(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    probe_fail_options = get_param_value(args, 0).getAsBool();
    return QoreValue();
}

QoreValue probe_opt_get(const Datasource* ds, const char* opt) {
    return QoreValue();
}

//! registers a driver with the methods that both drivers have
/** The options \c "host" (which replaces the host name of the datasource as the destination) and \c "other" (which
    chooses nothing) are registered for every driver; with \a declare_destinations, the driver declares
    DBI_CAP_DESTINATION_OPTIONS and \c "host" as its only destination option (qore#8343), otherwise it declares neither
    and the setter of every option counts as code that chose the connection (fail-closed)
*/
//! how a driver registers its options (qore#8343)
enum ProbeOptionMode {
    //! no destination declaration: every option setter counts
    POM_UNDECLARED,
    //! DBI_CAP_DESTINATION_OPTIONS, "host" with QDBI_OPT_DESTINATION and "other" with flags 0
    POM_DECLARED,
    //! POM_DECLARED, but "other" with an option flag that the library does not know: it counts
    POM_FUTURE_FLAG,
    //! POM_DECLARED, but "other" registered without option flags: it counts
    POM_NO_FLAGS,
};

void probe_register(const char* name, q_dbi_open_t open, bool targets, int caps,
        ProbeOptionMode mode = POM_UNDECLARED) {
    bool declare_destinations = mode != POM_UNDECLARED;
    qore_dbi_method_list methods;
    methods.add(QDBI_METHOD_OPEN, open);
    methods.add(QDBI_METHOD_CLOSE, probe_close);
#ifdef QDBI_METHOD_CLOSE_SINK
    methods.add(QDBI_METHOD_CLOSE_SINK, probe_close_sink);
#endif
    methods.add(QDBI_METHOD_SELECT, probe_select);
    methods.add(QDBI_METHOD_SELECT_ROWS, probe_select);
    methods.add(QDBI_METHOD_EXEC, probe_exec);
    methods.add(QDBI_METHOD_EXECRAW, probe_execraw);
    methods.add(QDBI_METHOD_COMMIT, probe_commit);
    methods.add(QDBI_METHOD_ROLLBACK, probe_commit);
#ifdef QDBI_METHOD_GET_CONNECT_TARGETS
    if (targets) {
        methods.add(QDBI_METHOD_GET_CONNECT_TARGETS, probe_get_connect_targets);
    }
#endif
    methods.add(QDBI_METHOD_OPT_SET, probe_opt_set);
    methods.add(QDBI_METHOD_OPT_GET, probe_opt_get);
#ifdef QORE_HAVE_DBI_DESTINATION_OPTIONS
    if (declare_destinations) {
        methods.registerOption("host", "the destination host, replacing the host name", stringTypeInfo,
            QDBI_OPT_DESTINATION);
        caps |= DBI_CAP_DESTINATION_OPTIONS;
    } else
#endif
    {
        methods.registerOption("host", "the destination host, replacing the host name", stringTypeInfo, 0);
    }
    if (mode == POM_FUTURE_FLAG) {
        methods.registerOption("other", "an option that chooses nothing", stringTypeInfo, 1 << 7);
    } else if (mode == POM_NO_FLAGS) {
        methods.registerOption("other", "an option that chooses nothing", stringTypeInfo);
    } else {
        methods.registerOption("other", "an option that chooses nothing", stringTypeInfo, 0);
    }
    DBI.registerDriver(name, methods, caps);
}

QoreValue f_msg_restricted(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef QORE_HAS_DBI_CONNECT_DENIED_MSG
    return qore_dbi_msg_restricted();
#else
    return false;
#endif
}

QoreValue f_raise_connect_denied(const void* ptr, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef QORE_HAS_DBI_CONNECT_DENIED_MSG
    const QoreStringNode* err = get_param_value(args, 0).get<const QoreStringNode>();
    const QoreStringNode* rdesc = get_param_value(args, 1).get<const QoreStringNode>();
    const QoreStringNode* fdesc = get_param_value(args, 2).get<const QoreStringNode>();
    qore_dbi_raise_connect_denied(xsink, err->c_str(), rdesc->c_str(), fdesc->c_str());
#endif
    return QoreValue();
}

void dbitargetprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    ProbeNs.addBuiltinVariant(nullptr, "opens", f_opens, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "targetCalls", f_targetCalls, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "reset", f_reset, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "setFailOptions", f_set_fail_options, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, boolTypeInfo, QORE_PARAM_NO_ARG, "fail");
    ProbeNs.addBuiltinVariant(nullptr, "msgRestricted", f_msg_restricted, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    ProbeNs.addBuiltinVariant(nullptr, "raiseConnectDenied", f_raise_connect_denied, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 3, stringTypeInfo, QORE_PARAM_NO_ARG, "err",
        stringTypeInfo, QORE_PARAM_NO_ARG, "restricted_desc",
        stringTypeInfo, QORE_PARAM_NO_ARG, "full_desc");
    probe_register("dbitargetprobe", probe_open, true, DBI_CAP_TRANSACTION_MANAGEMENT);
    // "dbitargetprobe" declaring its destination options (qore#8343)
    probe_register("dbitargetoptprobe", probe_open, true, DBI_CAP_TRANSACTION_MANAGEMENT, POM_DECLARED);
    probe_register("dbitargetfutureprobe", probe_open, true, DBI_CAP_TRANSACTION_MANAGEMENT, POM_FUTURE_FLAG);
    probe_register("dbitargetnoflagprobe", probe_open, true, DBI_CAP_TRANSACTION_MANAGEMENT, POM_NO_FLAGS);
    probe_register("dbilocalprobe", probe_local_open, false, DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef DBI_CAP_LOCAL_ONLY
        | DBI_CAP_LOCAL_ONLY
#endif
    );
    probe_register("dbinotargetprobe", probe_open, false, DBI_CAP_TRANSACTION_MANAGEMENT);
    probe_register("dbipinprobe", probe_pin_open, false, DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef DBI_CAP_LOCAL_ONLY
        | DBI_CAP_LOCAL_ONLY
#endif
    );
    probe_register("dbipinpriorprobe", probe_pin_prior_open, false, DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef DBI_CAP_LOCAL_ONLY
        | DBI_CAP_LOCAL_ONLY
#endif
    );
}

void dbitargetprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(ProbeNs.copy());
}

void dbitargetprobe_module_delete() {
}
}

extern "C" DLLEXPORT void dbitargetprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "dbitargetprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module with DBI drivers that report the destinations of their connections";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = dbitargetprobe_module_init;
    mod_info.ns_init = dbitargetprobe_module_ns_init;
    mod_info.del = dbitargetprobe_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
