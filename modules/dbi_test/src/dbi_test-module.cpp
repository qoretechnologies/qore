/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    dbi_test-module.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    A mock DBI driver used only by the %Qore test suite.  It connects to nothing and can be made to
    fail on command, which is what makes the datasource mutation observer outcome boundaries --
    driver exception, restartable failover, and commit ambiguity -- testable deterministically with
    no external database.

    This module is deliberately not installed; see modules/dbi_test/CMakeLists.txt.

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

#include <qore/Qore.h>
#include <qore/DBI.h>
#include <qore/SQLStatement.h>
#include <qore/QoreSandboxManager.h>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <unistd.h>

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "1.0"
#endif

//! driver option selecting a fault to inject; see dbitest_fault_t
#define DBITEST_OPT_FAULT "fault"
//! driver option returning what the last execution of a prepared statement on the connection ran with
#define DBITEST_OPT_BOUND "bound-stats"
//! driver option giving the number of rows reported as affected by exec operations
#define DBITEST_OPT_ROWS "rows"
//! driver option giving the chunk size used by the simulated bounded stream
#define DBITEST_OPT_STREAM_CHUNK "stream-chunk"
//! driver option returning native bulk-load protocol statistics
#define DBITEST_OPT_BULK_LOAD_STATS "bulk-load-stats"
//! driver option resetting native bulk-load protocol statistics
#define DBITEST_OPT_BULK_LOAD_RESET "bulk-load-reset"
//! driver option that fails when it is set to True on an open connection, as an invalid connection option does
#define DBITEST_OPT_REJECT "reject"
//! driver option returning the number of connections of the driver that are open in the process
#define DBITEST_OPT_LIVE_CONNECTIONS "live-connections"
//! driver option returning the number of statements closed in the process, and how many of them in another thread
//! than the thread that prepared them
#define DBITEST_OPT_STMT_CLOSE_STATS "stmt-close-stats"
//! driver option: if True, its value is the identifier of the connection, which is unique in the process and in its
//! children; otherwise it has no value, so that the configuration of a datasource does not depend on its connection
#define DBITEST_OPT_SESSION "session"
//! driver option declared sensitive (QDBI_OPT_SENSITIVE): a string kept on the connection, as a credential would be
#define DBITEST_OPT_SECRET "secret"
//! driver option registered with option flags and declared not sensitive, whose name can name a credential: its value
//! is masked by name in the masked forms of a datasource (qore#7070)
#define DBITEST_OPT_API_TOKEN "api_token"
//! driver option registered with option flags and declared not sensitive, whose name has "dsn": masked by name in
//! the masked forms of a datasource (qore#7070)
#define DBITEST_OPT_DSN_NAME "dsn_name"
//! driver option registered with an option flag that the Qore library does not know: counted as sensitive, so its
//! value is masked in the masked forms of a datasource (qore#7070)
#define DBITEST_OPT_FUTURE_FLAG "future-flag"
//! the option flag of DBITEST_OPT_FUTURE_FLAG: a bit that no Qore library defines
#define DBITEST_OPT_FLAG_UNKNOWN (1 << 30)

static DBIDriver* DBID_DBITEST = nullptr;
static DBIDriver* DBID_DBITEST_NO_BULK = nullptr;
static DBIDriver* DBID_DBITEST_LEGACY_CLOSE = nullptr;
static DBIDriver* DBID_DBITEST_SENSITIVE_DB = nullptr;
static DBIDriver* DBID_DBITEST_NET = nullptr;
static DBIDriver* DBID_DBITEST_OPT_NAMES = nullptr;
static DBIDriver* DBID_DBITEST_SELECT_ROWS = nullptr;
static DBIDriver* DBID_DBITEST_TX = nullptr;

static void dbitest_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);

//! the option names of the "dbitestoptnames" driver, all registered with option flags and declared not sensitive, for
//! the test of the option name rule (qore#7070, qore#8811)
/** The names that can name a credential or a connection string or URL are masked by their names, whatever the driver
    declares; the others are shown.  examples/test/qore/classes/Datasource/option-name-rule.qtest has the table of the
    names and of how each is shown.
*/
static const char* const dbitest_rule_option_names[] = {
    // the credential-like options of the DBI drivers and of their client libraries
    "conn", "url", "sslpassword", "passfile", "bindpw",
    // generic credential names
    "password", "passwd", "pwd", "client-secret", "client_secret", "token", "auth-token", "access_token", "sas_token",
    "api-key", "apikey", "private_key", "private-key", "sslkey", "ssl-key", "keyfile", "credentials", "cred",
    "ssl-key-passphrase", "trustStorePassword", "keytab", "kerberos-keytab", "ssl_key_file", "authToken", "OAuth2",
    "oauth2-token", "auth", "authorization",
    // connection strings and URIs
    "conninfo", "connstr", "conn-str", "conn_str", "connection-string", "connection_string", "ConnectionString",
    "connect-string", "connect_str", "connection_str", "connectionstr", "connection_info", "connectionInfo",
    "connect_info", "dbconn", "pgconn", "ODBCConn", "conn_params", "connection-params", "connect-descriptor",
    "odbc-conn", "connection", "jdbc-connection", "max-connections", "jdbc-url", "dbconn_url", "dsn", "connection-uri",
    "DBURI", "jdbcuri", "serviceuri",
    // compound forms of "key"
    "jwtkey", "kmskey", "cryptokey", "cipherkey", "pkey", "sharedaccesskey", "accesskeyid", "keyfilepath",
    "keyfilename", "keystorepath", "keystorefile", "keytabfile", "privatekey", "accesskey", "keystore", "keyspacekey",
    "monkeykey",
    // compound forms of "auth"
    "authpw", "authparams", "authmode", "auth-mode", "ldapauth", "iamauth", "kerberosauth", "authenticator", "oauth",
    "authn", "authz", "authority", "authorkey",
    // the non-secret options of the DBI drivers
    "connect-timeout", "connection-timeout", "login-timeout", "query-timeout", "application-name", "keepalives",
    "keepalives-idle", "keepalives-interval", "keepalives-count", "tcp-user-timeout", "recv-timeout", "timezone",
    "qore-timezone", "collation", "classpath", "lob-max-size", "tds-version", "optimized-date-binds", "bigint-native",
    "bigint-string", "fractional-precision", "preserve-case", "optimal-numbers", "string-numbers", "numeric-numbers",
    // names of the client libraries that hold no secret
    "service", "sslcert", "sslrootcert", "sslmode", "krbsrvname", "gssencmode", "wallet", "tnsnames", "binddn",
    // the harmless words of the rule
    "keyspace", "keyspaces", "keyword", "keywords", "monkey", "author", "authors", "security-level", "connect-retries",
    "connection-retry", "connect-attempts", "connection-limit",
};

static void dbitest_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void dbitest_module_delete();

//! per-connection state
//! the number of DbiTestConn objects in the process: the driver's open connections
static std::atomic<int64> dbitest_live_connections(0);
//! the number of statements closed in the process
static std::atomic<int64> dbitest_stmt_closes(0);
//! the number of statements closed in another thread than the one that prepared them
static std::atomic<int64> dbitest_foreign_stmt_closes(0);
//! the last connection identifier assigned; see DbiTestConn::id
static std::atomic<int64> dbitest_last_session(0);

//! the calls of the driver in the process, for the tests of child processes created with fork()
/** A call is "inherited" when it uses a connection or a statement that another process opened or prepared: the
    parent of a child process created with fork(), whose session the child must not change
*/
struct DbiTestCallStats {
    std::atomic<int64> opens{0};
    std::atomic<int64> closes{0};
    std::atomic<int64> commits{0};
    std::atomic<int64> rollbacks{0};
    std::atomic<int64> stmt_closes{0};
    std::atomic<int64> stmt_binds{0};
    //! calls with a connection or a statement of another process
    std::atomic<int64> inherited_calls{0};
};
static DbiTestCallStats dbitest_calls;

//! a gate that holds the next connection open in the driver, so that a test can fork while a thread is opening a
//! connection (and holds the lock of its datasource); see f_dbitest_block_next_open()
class DbiTestOpenGate {
public:
    //! makes the next open wait until release() is called
    void arm() {
        std::lock_guard<std::mutex> lck(m);
        armed = true;
        entered = false;
        released = false;
    }

    //! called by the open method: waits if the gate is armed
    void pass() {
        std::unique_lock<std::mutex> lck(m);
        if (!armed) {
            return;
        }
        armed = false;
        entered = true;
        cond.notify_all();
        while (!released) {
            cond.wait(lck);
        }
    }

    //! waits until an open is waiting at the gate
    void waitEntered() {
        std::unique_lock<std::mutex> lck(m);
        while (!entered) {
            cond.wait(lck);
        }
    }

    //! lets the waiting open continue
    void release() {
        std::lock_guard<std::mutex> lck(m);
        released = true;
        cond.notify_all();
    }

private:
    std::mutex m;
    std::condition_variable cond;
    bool armed = false;
    bool entered = false;
    bool released = false;
};
//! never destroyed: a child process created with fork() while a thread of the parent waits at the gate must not wait
//! for that thread when it destroys the condition at its exit
static DbiTestOpenGate& dbitest_open_gate = *new DbiTestOpenGate;

//! the opens of the driver in the process left before one fails, as a server that refuses a connection does; 0: none
//! fails; see f_dbitest_fail_open()
static std::atomic<int64> dbitest_open_fail_countdown(0);

//! true if this open is the one that f_dbitest_fail_open() armed to fail; disarms it then
static bool dbitest_open_fails() {
    int64 n = dbitest_open_fail_countdown.load();
    while (n > 0) {
        if (dbitest_open_fail_countdown.compare_exchange_weak(n, n - 1)) {
            return n == 1;
        }
    }
    return false;
}

//! the statistics written by the module's delete function; see dbitest_report_at_exit()
static int dbitest_report_fd = -1;
static int64 dbitest_report_base[6];

//! the prefix of the SQL texts that the simulated server records; see DbiTestCommitted
#define DBITEST_TX_PREFIX "tx:"

//! what the simulated server has committed: the SQL texts with the prefix "tx:", in the order of their commits
/** Never destroyed, as a thread can still commit when the process ends
*/
class DbiTestCommitted {
public:
    DLLLOCAL void add(const std::vector<std::string>& v) {
        std::lock_guard<std::mutex> lck(m);
        texts.insert(texts.end(), v.begin(), v.end());
    }

    //! returns the texts committed so far and forgets them
    DLLLOCAL std::vector<std::string> take() {
        std::lock_guard<std::mutex> lck(m);
        std::vector<std::string> rv;
        rv.swap(texts);
        return rv;
    }

private:
    std::mutex m;
    std::vector<std::string> texts;
};
static DbiTestCommitted& dbitest_committed = *new DbiTestCommitted;

class DbiTestConn {
public:
    DLLLOCAL DbiTestConn() {
        ++dbitest_live_connections;
    }

    //! the process that opened the connection
    pid_t pid = getpid();
    //! the identifier of the connection's session
    int64 id = ++dbitest_last_session;
    //! if the identifier is the value of the session option; see DBITEST_OPT_SESSION
    bool report_session = false;

    DLLLOCAL ~DbiTestConn() {
        --dbitest_live_connections;
    }

    DbiTestConn(const DbiTestConn&) = delete;
    DbiTestConn& operator=(const DbiTestConn&) = delete;

    //! the currently armed faults, separated by commas; sticky until changed with the "fault" option
    std::string fault;
    //! the value of the sensitive "secret" option; see DBITEST_OPT_SECRET
    std::string secret;
    //! the value of the "api_token" option; see DBITEST_OPT_API_TOKEN
    std::string api_token;
    //! the value of the "dsn_name" option; see DBITEST_OPT_DSN_NAME
    std::string dsn_name;
    //! the value of the "future-flag" option; see DBITEST_OPT_FUTURE_FLAG
    std::string future_flag;
    //! rows reported as affected by exec operations
    int64 rows = 1;
    //! chunk size for the simulated bounded stream
    int64 stream_chunk = 4096;
    //! true while the native bulk-load protocol is active
    bool bulk_load_active = false;
    //! true after this native operation reported a stream begin boundary
    bool bulk_stream_started = false;
    //! total serialized bytes in the active native operation
    int64 bulk_consumed = 0;
    //! successful native begin calls
    int64 bulk_begins = 0;
    //! native row-block calls
    int64 bulk_blocks = 0;
    //! rows accepted through the native protocol
    int64 bulk_rows = 0;
    //! native end calls
    int64 bulk_ends = 0;
    //! ordinary prepared-statement executions
    int64 stmt_execs = 0;
    int64 stmt_exec_describes = 0;
    //! the number of statements prepared
    int64 stmt_prepares = 0;
    //! the positions that the last execution of a statement with "%v" markers ran with; see DbiTestStmt::positions
    std::vector<std::string> bound_values;
    //! the placeholders that it ran with
    std::vector<std::string> bound_placeholders;
    //! ordinary direct SQL executions
    int64 direct_execs = 0;
    //! commit calls
    int64 commits = 0;
    //! the reconnects made with the "dbitest-reconnect" command of the dbitestnet driver
    int64 reconnects = 0;
    //! the number of driver calls on the connection; deliberately not atomic, as a real driver's connection state is
    //! used only by the thread that holds the connection, so a call from another thread is a data race
    int64 calls = 0;
    //! true if a transaction is open on the simulated server; closing the connection ends it
    bool tx_open = false;
    //! the recorded SQL texts of the open transaction; see DbiTestCommitted
    std::vector<std::string> tx_texts;
    //! the table of the active bulk load, which is recorded like an SQL text with each block of rows
    std::string bulk_table;
    //! true if the fault "rollback-once" has made a rollback fail
    bool rollback_failed = false;

    //! executes a statement on the simulated server
    /** @param str the SQL text
        @param server_autocommit if true, the server commits a statement
        outside a transaction at once, otherwise the statement starts one
    */
    DLLLOCAL void serverExec(const QoreString* str, bool server_autocommit) {
        if (!tx_open && !server_autocommit) {
            tx_open = true;
        }
        if (str && !strncmp(str->c_str(), DBITEST_TX_PREFIX, strlen(DBITEST_TX_PREFIX))) {
            if (tx_open) {
                tx_texts.push_back(str->c_str());
            } else {
                dbitest_committed.add({str->c_str()});
            }
        }
    }

    //! ends the transaction on the simulated server
    DLLLOCAL void serverEnd(bool commit) {
        if (commit && !tx_texts.empty()) {
            dbitest_committed.add(tx_texts);
        }
        tx_texts.clear();
        tx_open = false;
    }

    //! returns true if a request to stop the thread refuses the call before anything is sent (fault "stop-check")
    DLLLOCAL bool refused(const char* what, ExceptionSink* xsink) const {
        return faultIs("stop-check") && qore_check_cancel(xsink, what);
    }

    //! returns true if the given fault is one of the armed faults
    DLLLOCAL bool faultIs(const char* f) const {
        const size_t len = strlen(f);
        size_t start = 0;
        while (start <= fault.size()) {
            size_t end = fault.find(',', start);
            if (end == std::string::npos) {
                end = fault.size();
            }
            if (end - start == len && !fault.compare(start, len, f)) {
                return true;
            }
            start = end + 1;
        }
        return false;
    }

    DLLLOCAL void resetBulkStats() {
        bulk_begins = 0;
        bulk_blocks = 0;
        bulk_rows = 0;
        bulk_ends = 0;
        stmt_execs = 0;
        stmt_exec_describes = 0;
        direct_execs = 0;
        commits = 0;
    }
};

//! per-statement state
class DbiTestStmt {
public:
    QoreString sql;
    //! index of the next row to return from next()
    unsigned row = 0;
    //! true if the statement's connection had the "stmt-close" fault armed when the statement was prepared
    bool fail_close = false;
    //! true if the statement's connection had the "abort-on-stmt-close" fault armed when the statement was prepared
    bool abort_close = false;
    //! the thread that prepared the statement, which holds its connection
    int prepare_tid = 0;
    //! the process that prepared the statement
    pid_t pid = getpid();
    //! what is bound to each "%v" marker of the SQL text, as text: "unset" if nothing was bound to it
    /** Only text is kept
    */
    std::vector<std::string> positions;
    //! the names given to bindPlaceholders()
    std::vector<std::string> placeholders;
    //! the values that the next execution binds with the fault "bind-on-exec"
    QoreListNode* kept = nullptr;

    //! keeps the values for the next execution
    DLLLOCAL void keep(const QoreListNode* l, ExceptionSink* xsink) {
        QoreListNode* old = kept;
        kept = l ? l->listRefSelf() : nullptr;
        if (old) {
            old->deref(xsink);
        }
    }

    //! binds one value; an object cannot be bound
    DLLLOCAL static int bindOne(std::string& pos, QoreValue v, ExceptionSink* xsink) {
        if (v.getType() == NT_OBJECT) {
            xsink->raiseException("DBI-TEST-BIND-ERROR", "an object cannot be bound");
            return -1;
        }
        if (v.isNullOrNothing()) {
            pos = "null";
            return 0;
        }
        QoreStringValueHelper str(v);
        pos = str->c_str();
        return 0;
    }

    //! binds the values one after the other
    /** @param l the values
        @param given_only if true, only as many positions are bound as there are values; otherwise the others are NULL
    */
    DLLLOCAL int bindPositions(const QoreListNode* l, bool given_only, ExceptionSink* xsink) {
        const size_t given = l ? l->size() : 0;
        for (size_t i = 0; i < positions.size() && (i < given || !given_only); ++i) {
            if (bindOne(positions[i], i < given ? l->retrieveEntry(i) : QoreValue(), xsink)) {
                return -1;
            }
        }
        return 0;
    }
};

static DbiTestConn* get_conn(Datasource* ds) {
    DbiTestConn* conn = reinterpret_cast<DbiTestConn*>(ds->getPrivateData());
    // every call that uses a connection gets it here
    if (conn && conn->pid != getpid()) {
        ++dbitest_calls.inherited_calls;
    }
    return conn;
}

//! returns the canned result set as a hash of column lists
static QoreHashNode* dbitest_columns() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    QoreListNode* ids = new QoreListNode(autoTypeInfo);
    ids->push(1LL, nullptr);
    ids->push(2LL, nullptr);
    QoreListNode* vals = new QoreListNode(autoTypeInfo);
    vals->push(new QoreStringNode("a"), nullptr);
    vals->push(new QoreStringNode("b"), nullptr);
    h->setKeyValue("id", ids, nullptr);
    h->setKeyValue("val", vals, nullptr);
    return h.release();
}

//! returns row \a i of the canned result set
static QoreHashNode* dbitest_row(unsigned i) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    h->setKeyValue("id", (int64)(i + 1), nullptr);
    h->setKeyValue("val", new QoreStringNode(i ? "b" : "a"), nullptr);
    return h.release();
}

static QoreListNode* dbitest_rows() {
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
    l->push(dbitest_row(0), nullptr);
    l->push(dbitest_row(1), nullptr);
    return l.release();
}

static QoreHashNode* dbitest_describe() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    for (unsigned i = 0; i < 2; ++i) {
        ReferenceHolder<QoreHashNode> col(new QoreHashNode(autoTypeInfo), nullptr);
        col->setKeyValue("name", new QoreStringNode(i ? "val" : "id"), nullptr);
        col->setKeyValue("native_type", new QoreStringNode(i ? "text" : "integer"), nullptr);
        col->setKeyValue("internal_id", (int64)i, nullptr);
        col->setKeyValue("maxsize", (int64)(i ? 64 : 8), nullptr);
        h->setKeyValue(i ? "val" : "id", col.release(), nullptr);
    }
    return h.release();
}

//! drives a simulated bounded stream through the datasource mutation observer stream API
/** This is the C++ API a real driver uses while streaming a \c COPY payload: the core never sees
    the payload, only the declared and consumed byte counts.

    @return 0 for OK, -1 if the observer stopped the stream
*/
static int dbitest_run_copy(Datasource* ds, int64 total_bytes, int64 chunk, ExceptionSink* xsink) {
    if (chunk <= 0) {
        chunk = 4096;
    }
    DbiTestConn* conn = get_conn(ds);
    if (ds->reportMutationStreamBegin(total_bytes, xsink)) {
        // the consumer refused the stream before it started; a real driver sends nothing and
        // reports no end boundary of its own
        return -1;
    }
    int64 consumed = 0;
    while (consumed < total_bytes) {
        consumed += chunk;
        if (consumed > total_bytes) {
            consumed = total_bytes;
        }
        if (conn->faultIs("stream") && consumed >= total_bytes / 2) {
            // the server failed while the payload was being sent; this is a driver failure and not
            // a consumer rejection, and the two must remain distinguishable at the end boundary
            xsink->raiseException("DBI-TEST-STREAM-ERROR", "injected stream failure");
            ExceptionSink end_xsink;
            ds->reportMutationStreamEnd(consumed, false, &end_xsink);
            end_xsink.clear();
            return -1;
        }
        if (ds->reportMutationStreamProgress(consumed, xsink)) {
            // the caller aborted the stream; report the end so that the consumer sees the boundary
            ExceptionSink end_xsink;
            ds->reportMutationStreamEnd(consumed, false, &end_xsink);
            end_xsink.clear();
            return -1;
        }
    }
    ds->reportMutationStreamEnd(consumed, true, xsink);
    return 0;
}

/* ------------------------------------------------------------------------- connection methods */

//! set by Qore::DbiTest::fail_next_open(): the next open fails once, as when the database cannot be reached
static std::atomic<bool> dbitest_fail_next_open{false};

static int dbitest_open(Datasource* ds, ExceptionSink* xsink) {
    dbitest_open_gate.pass();
    if (dbitest_fail_next_open.exchange(false)) {
        xsink->raiseException("DBI-TEST-OPEN-ERROR", "injected failure opening the connection");
        return -1;
    }
    assert(!ds->getPrivateData());
    if (dbitest_open_fails()) {
        xsink->raiseException("DBI-TEST-OPEN-ERROR", "injected failure opening the connection");
        return -1;
    }
    ds->setPrivateData(new DbiTestConn);
    ++dbitest_calls.opens;
    return 0;
}

//! the close method of drivers that cannot report an error
static int dbitest_close(Datasource* ds) {
    ++dbitest_calls.closes;
    DbiTestConn* conn = get_conn(ds);
    ds->setPrivateData(nullptr);
    delete conn;
    return 0;
}

#ifdef QDBI_METHOD_CLOSE_SINK
//! the close method that reports errors; the "close" fault makes it report one
/** As a real driver must, it releases the connection in every case: the datasource is closed after the call even
    when an error is reported.
*/
static int dbitest_close_sink(Datasource* ds, ExceptionSink* xsink) {
    ++dbitest_calls.closes;
    std::unique_ptr<DbiTestConn> conn(get_conn(ds));
    ds->setPrivateData(nullptr);
    if (conn && conn->faultIs("close")) {
        xsink->raiseException("DBI-TEST-CLOSE-ERROR", "injected failure closing the connection");
        return -1;
    }
    return 0;
}
#endif

//! returns true if the simulated server commits statements outside a transaction
static bool dbitest_server_autocommit(const Datasource* ds) {
    return !strcmp(ds->getDriverName(), "dbitesttx");
}

static QoreValue dbitest_select(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("select")) {
        xsink->raiseException("DBI-TEST-SELECT-ERROR", "injected select failure");
        return QoreValue();
    }
    // the server executes the statement, and the connection is lost before the answer
    if (conn->faultIs("store-abort")) {
        conn->serverExec(str, dbitest_server_autocommit(ds));
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss before the answer");
        ds->connectionAborted(xsink);
        return QoreValue();
    }
    return dbitest_columns();
}

static QoreValue dbitest_select_rows(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("select")) {
        xsink->raiseException("DBI-TEST-SELECT-ERROR", "injected select failure");
        return QoreValue();
    }
    return dbitest_rows();
}

//! the list that dbitest_select_rows_by_sql() also keeps a reference to for "dbitest-rows-shared"; created when the
//! module is initialized, released when it is deleted
static QoreListNode* dbitest_shared_rows = nullptr;

//! selectRows() of the "dbitestselectrows" driver, which has no native selectRow(): the SQL selects the result
/** For the tests of the library's selectRow() fallback (qore#9146): "dbitest-rows <n>" returns a list of n rows,
    "dbitest-rows-shared" a list of one row that the driver also keeps a reference to, "dbitest-rows-hash" a single
    row as a hash, "dbitest-rows-int" an integer (as a driver that returns the affected row count of a statement
    without a result set does), "dbitest-rows-nothing" no value, and "dbitest-rows-bad-row" a list whose row is not a
    hash; any other SQL returns the two canned rows
*/
static QoreValue dbitest_select_rows_by_sql(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("select")) {
        xsink->raiseException("DBI-TEST-SELECT-ERROR", "injected select failure");
        return QoreValue();
    }
    const char* sql = str ? str->c_str() : "";
    if (!strcmp(sql, "dbitest-rows-shared")) {
        return dbitest_shared_rows->listRefSelf();
    }
    if (!strcmp(sql, "dbitest-rows-hash")) {
        return dbitest_row(0);
    }
    if (!strcmp(sql, "dbitest-rows-int")) {
        return (int64)3;
    }
    if (!strcmp(sql, "dbitest-rows-nothing")) {
        return QoreValue();
    }
    if (!strcmp(sql, "dbitest-rows-bad-row")) {
        ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);
        l->push(new QoreStringNode("not a row"), xsink);
        return l.release();
    }
    if (!strncmp(sql, "dbitest-rows ", 13)) {
        long n = strtol(sql + 13, nullptr, 10);
        ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);
        for (long i = 0; i < n; ++i) {
            l->push(dbitest_row((unsigned)i), xsink);
        }
        return l.release();
    }
    return dbitest_rows();
}

static QoreHashNode* dbitest_select_row(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("select")) {
        xsink->raiseException("DBI-TEST-SELECT-ERROR", "injected select failure");
        return nullptr;
    }
    // PgsqlTable resolves an unqualified name against pg_temp before loading metadata.  The mock
    // target is a normal table, so return no row for this one catalog probe; all other selects keep
    // the deterministic canned result used by the existing dbitest suite.
    if (str && strstr(str->c_str(), "pg_my_temp_schema")) {
        return nullptr;
    }
    return dbitest_row(0);
}

static QoreHashNode* dbitest_describe_meth(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("select")) {
        xsink->raiseException("DBI-TEST-SELECT-ERROR", "injected select failure");
        return nullptr;
    }
    return dbitest_describe();
}

//! shared implementation for exec and execRaw
static QoreValue dbitest_exec_intern(Datasource* ds, const QoreString* str, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);

    // a real driver inspects its own command text; the ban on classification applies to the core,
    // not to drivers
    if (str && !strncmp(str->c_str(), "dbitest-copy ", 13)) {
        int64 total = strtoll(str->c_str() + 13, nullptr, 10);
        const int64 chunk = conn->stream_chunk;
        if (dbitest_run_copy(ds, total, chunk, xsink)) {
            return QoreValue();
        }
        return total;
    }

    // "dbitest-reconnect": the driver reconnects without Datasource::open(), as a driver whose client library resets
    // a connection that the server closed does; it reconnects to the destinations checked at open only (qore#8669)
    if (str && !strcmp(str->c_str(), "dbitest-reconnect")) {
        ++conn->calls;
#ifdef QORE_HAS_DBI_CHECK_RECONNECT
        if (qore_dbi_check_reconnect(ds, xsink)) {
            // the connection is not reestablished: the next use reopens the datasource, which checks it again
            ds->connectionAborted(xsink);
            return QoreValue();
        }
#endif
        return ++conn->reconnects;
    }

    // "dbitest-reconnect-after-error": as "dbitest-reconnect", after the operation raised an exception of its own,
    // as a driver does that reports the transaction lost with the connection before it reconnects; the decision must
    // not depend on the exception already raised (qore#8669)
    if (str && !strcmp(str->c_str(), "dbitest-reconnect-after-error")) {
        ++conn->calls;
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss before a reconnect");
#ifdef QORE_HAS_DBI_CHECK_RECONNECT
        if (qore_dbi_check_reconnect(ds, xsink)) {
            ds->connectionAborted(xsink);
            return QoreValue();
        }
#endif
        ++conn->reconnects;
        return QoreValue();
    }

    // "dbitest-result-set": the result is a statement of the connection, as a driver returns a result set (a cursor
    // of Oracle, for example) with Datasource::getSQLStatementObjectForResultSet() (qore#9565)
    if (str && !strcmp(str->c_str(), "dbitest-result-set")) {
        ++conn->calls;
        std::unique_ptr<DbiTestStmt> s(new DbiTestStmt);
        s->sql = *str;
        s->prepare_tid = q_gettid();
        // the function takes the statement's data in every case, also when it throws
        return ds->getSQLStatementObjectForResultSet(s.release());
    }

    ++conn->direct_execs;
    ++conn->calls;

    // the server executes the statement, and the connection is lost before the answer
    if (conn->faultIs("store-abort")) {
        conn->serverExec(str, dbitest_server_autocommit(ds));
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss before the answer");
        ds->connectionAborted(xsink);
        return QoreValue();
    }
    if (conn->faultIs("abort-on-exec")) {
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss while executing a statement");
        ds->connectionAborted(xsink);
        return QoreValue();
    }
    if (conn->faultIs("exec")) {
        xsink->raiseException("DBI-TEST-EXEC-ERROR", "injected exec failure");
        return QoreValue();
    }
    // the server closed the idle connection: the driver connects again and executes the statement if no work of a
    // transaction is lost
    if (conn->faultIs("idle-drop-no-login")) {
        // the same, but the server refuses the new connection
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected login failure after a connection loss");
        ds->connectionLost(xsink);
        ds->connectionAborted(xsink);
        return QoreValue();
    }
    if (conn->faultIs("idle-drop")) {
        conn->fault.clear();
        const bool lost = ds->activeTransaction();
        const bool begun = conn->tx_open && dbitest_server_autocommit(ds);
        if (lost) {
            xsink->raiseException("DBI-TEST-TRANSACTION-ERROR", "injected connection loss in a transaction");
        }
        ds->connectionLost(xsink);
        conn->serverEnd(false);
        if (lost) {
            ds->connectionRecovered(xsink);
            return QoreValue();
        }
        // the transaction is started again on the new connection
        conn->tx_open = begun;
    }
    if (conn->refused("executing a statement", xsink)) {
        return QoreValue();
    }
    conn->serverExec(str, dbitest_server_autocommit(ds));
    return conn->rows;
}

static QoreValue dbitest_exec(Datasource* ds, const QoreString* str, const QoreListNode* args,
        ExceptionSink* xsink) {
    return dbitest_exec_intern(ds, str, xsink);
}

static QoreValue dbitest_execraw(Datasource* ds, const QoreString* str, ExceptionSink* xsink) {
    return dbitest_exec_intern(ds, str, xsink);
}

//! with the fault "tx-state", a commit or a rollback fails if the driver does not see the transaction that it ends
static int dbitest_check_tx_state(Datasource* ds, const DbiTestConn* conn, ExceptionSink* xsink) {
    if (!conn->faultIs("tx-state") || ds->isInTransaction()) {
        return 0;
    }
    xsink->raiseException("DBI-TEST-STATE-ERROR", "the datasource is not in a transaction");
    return -1;
}

static int dbitest_commit(Datasource* ds, ExceptionSink* xsink) {
    ++dbitest_calls.commits;
    DbiTestConn* conn = get_conn(ds);
    ++conn->commits;
    ++conn->calls;
    if (dbitest_check_tx_state(ds, conn, xsink)) {
        return -1;
    }
    if (conn->faultIs("abort-on-commit")) {
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss while committing");
        ds->connectionAborted(xsink);
        return -1;
    }
    if (conn->faultIs("commit-silent")) {
        // a driver that reports a failed commit without an exception; the core raises one for it
        return -1;
    }
    if (conn->faultIs("commit")) {
        // nothing is sent: the transaction stays open on the server
        xsink->raiseException("DBI-TEST-COMMIT-ERROR", "injected commit failure");
        return -1;
    }
    if (conn->faultIs("commit-rc0")) {
        // as "commit", but only the exception reports the error
        xsink->raiseException("DBI-TEST-COMMIT-ERROR", "injected commit failure with the return value 0");
        return 0;
    }
    if (conn->refused("committing", xsink)) {
        return -1;
    }
    conn->serverEnd(true);
    if (conn->faultIs("commit-done")) {
        xsink->raiseException("DBI-TEST-COMMIT-ERROR", "injected failure after the server has committed");
        return -1;
    }
    return 0;
}

static int dbitest_begin_transaction(Datasource* ds, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    ++conn->calls;
    if (conn->tx_open) {
        return 0;
    }
    if (conn->refused("starting a transaction", xsink)) {
        return -1;
    }
    conn->tx_open = true;
    if (conn->faultIs("begin")) {
        xsink->raiseException("DBI-TEST-BEGIN-ERROR", "injected failure after the server has started the transaction");
        return -1;
    }
    return 0;
}

static int dbitest_rollback(Datasource* ds, ExceptionSink* xsink) {
    ++dbitest_calls.rollbacks;
    DbiTestConn* conn = get_conn(ds);
    ++conn->calls;
    if (dbitest_check_tx_state(ds, conn, xsink)) {
        return -1;
    }
    if (conn->faultIs("rollback")) {
        xsink->raiseException("DBI-TEST-ROLLBACK-ERROR", "injected rollback failure");
        return -1;
    }
    if (conn->faultIs("rollback-rc0")) {
        // as "rollback", but only the exception reports the error
        xsink->raiseException("DBI-TEST-ROLLBACK-ERROR", "injected rollback failure with the return value 0");
        return 0;
    }
    if (conn->faultIs("rollback-once") && !conn->rollback_failed) {
        conn->rollback_failed = true;
        xsink->raiseException("DBI-TEST-ROLLBACK-ERROR", "injected failure of the first rollback");
        return -1;
    }
    if (conn->refused("rolling back", xsink)) {
        return -1;
    }
    conn->serverEnd(false);
    return 0;
}

static QoreValue dbitest_get_server_version(Datasource* ds, ExceptionSink* xsink) {
    return new QoreStringNode("dbitest-server-1.0");
}

static QoreValue dbitest_get_client_version(const Datasource* ds, ExceptionSink* xsink) {
    return new QoreStringNode("dbitest-client-1.0");
}

static QoreStringNode* dbitest_get_driver_real_name(Datasource* ds, ExceptionSink* xsink) {
    return new QoreStringNode("DBI Test Driver");
}

//! returns the logical row count and validates the hash-of-columns shape
static int64 dbitest_bulk_row_count(const QoreHashNode* rows, ExceptionSink* xsink) {
    int64 count = -1;
    ConstHashIterator hi(rows);
    int64 col = 0;
    while (hi.next()) {
        if (col && !(col % 100) && qore_check_cancel(xsink, "dbitest native bulk-load row count")) {
            return -1;
        }
        QoreValue value = hi.get();
        ++col;
        if (value.getType() != NT_LIST) {
            continue;
        }
        int64 size = value.get<const QoreListNode>()->size();
        if (count < 0) {
            count = size;
        } else if (count != size) {
            xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "column '%s' has " QLLD " rows; expected " QLLD,
                hi.getKey(), size, count);
            return -1;
        }
    }
    return count < 0 ? (rows->empty() ? 0 : 1) : count;
}

//! returns a stable serialized-size approximation for one mock-driver value
static int64 dbitest_bulk_value_bytes(QoreValue value, ExceptionSink* xsink) {
    if (value.isNullOrNothing()) {
        return 2;
    }
    if (value.getType() == NT_BINARY) {
        return value.get<const BinaryNode>()->size();
    }
    QoreStringValueHelper str(value, QCS_UTF8, xsink);
    return *xsink ? -1 : str->strlen();
}

//! starts the deterministic native bulk-load simulation
static int dbitest_bulk_load_begin(Datasource* ds, const QoreString* table, const QoreListNode* columns,
        const QoreHashNode* options, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (conn->faultIs("bulk-unavailable")) {
        return 1;
    }
    if (conn->faultIs("bulk-begin")) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "injected native bulk-load begin failure");
        return -1;
    }
    if (conn->bulk_load_active) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "a native bulk-load operation is already active");
        return -1;
    }
    if (!table || table->empty() || !columns || columns->empty()) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "a target table and at least one column are required");
        return -1;
    }

    conn->bulk_consumed = 0;
    conn->bulk_stream_started = false;
    bool stream_bounds = true;
    if (options) {
        QoreValue value = options->getKeyValue("stream_bounds");
        if (value.getType() == NT_BOOLEAN) {
            stream_bounds = value.getAsBool();
        }
    }
    if (stream_bounds && ds->sqlMutationObserverActive()) {
        if (ds->reportMutationStreamBegin(0, xsink)) {
            return -1;
        }
        conn->bulk_stream_started = true;
    }
    conn->bulk_table = table->c_str();
    conn->bulk_load_active = true;
    ++conn->bulk_begins;
    return 0;
}

//! accepts one deterministic native row block and reports cumulative serialized bytes
static int dbitest_bulk_load_rows(Datasource* ds, const QoreHashNode* rows, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (!conn->bulk_load_active) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "no native bulk-load operation is active");
        return -1;
    }
    int64 row_count = dbitest_bulk_row_count(rows, xsink);
    if (*xsink) {
        return -1;
    }

    int64 bytes = row_count;
    ConstHashIterator hi(rows);
    int64 col = 0;
    while (hi.next()) {
        if (col && !(col % 100) && qore_check_cancel(xsink, "dbitest native bulk-load column serialization")) {
            return -1;
        }
        QoreValue value = hi.get();
        if (value.getType() == NT_LIST) {
            ConstListIterator li(value.get<const QoreListNode>());
            int64 row = 0;
            while (li.next()) {
                if (row && !(row % 100)
                    && qore_check_cancel(xsink, "dbitest native bulk-load value serialization")) {
                    return -1;
                }
                int64 value_bytes = dbitest_bulk_value_bytes(li.getValue(), xsink);
                if (*xsink) {
                    return -1;
                }
                bytes += value_bytes + 1;
                ++row;
            }
        } else {
            int64 value_bytes = dbitest_bulk_value_bytes(value, xsink);
            if (*xsink) {
                return -1;
            }
            bytes += (value_bytes + 1) * row_count;
        }
        ++col;
    }

    ++conn->bulk_blocks;
    conn->bulk_rows += row_count;
    conn->bulk_consumed += bytes;
    {
        QoreString table(conn->bulk_table);
        conn->serverExec(&table, dbitest_server_autocommit(ds));
    }
    if (conn->faultIs("bulk-rows")) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "injected native bulk-load row failure");
        return -1;
    }
    if (conn->faultIs("abort-on-bulk")) {
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss in a bulk load");
        ds->connectionAborted(xsink);
        return -1;
    }
    if (conn->bulk_stream_started && ds->reportMutationStreamProgress(conn->bulk_consumed, xsink)) {
        return -1;
    }
    return 0;
}

//! finishes or aborts the deterministic native bulk-load simulation
static int dbitest_bulk_load_end(Datasource* ds, bool success, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (!conn->bulk_load_active) {
        xsink->raiseException("DBI-TEST-BULK-LOAD-ERROR", "no native bulk-load operation is active");
        return -1;
    }
    conn->bulk_load_active = false;
    ++conn->bulk_ends;
    if (conn->bulk_stream_started) {
        conn->bulk_stream_started = false;
        ds->reportMutationStreamEnd(conn->bulk_consumed, success, xsink);
    }
    return *xsink ? -1 : 0;
}

static int dbitest_opt_set(Datasource* ds, const char* opt, const QoreValue val, ExceptionSink* xsink) {
    DbiTestConn* conn = get_conn(ds);
    if (!conn) {
        // options set while the connection is closed are stored by the core and replayed on open()
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_FAULT)) {
        QoreStringNodeValueHelper str(val);
        conn->fault = str->c_str();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_ROWS)) {
        conn->rows = val.getAsBigInt();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_SECRET)) {
        QoreStringNodeValueHelper str(val);
        conn->secret = str->c_str();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_API_TOKEN)) {
        QoreStringNodeValueHelper str(val);
        conn->api_token = str->c_str();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_DSN_NAME)) {
        QoreStringNodeValueHelper str(val);
        conn->dsn_name = str->c_str();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_FUTURE_FLAG)) {
        QoreStringNodeValueHelper str(val);
        conn->future_flag = str->c_str();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_SESSION)) {
        conn->report_session = val.getAsBool();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_STREAM_CHUNK)) {
        conn->stream_chunk = val.getAsBigInt();
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_BULK_LOAD_RESET)) {
        if (val.getAsBool()) {
            conn->resetBulkStats();
        }
        return 0;
    }
    if (!strcmp(opt, DBITEST_OPT_REJECT)) {
        if (val.getAsBool()) {
            xsink->raiseException("DBI-TEST-OPTION-ERROR", "injected failure setting option '%s'", opt);
            return -1;
        }
        return 0;
    }
    return 0;
}

static QoreValue dbitest_opt_get(const Datasource* ds, const char* opt) {
    if (!strcmp(opt, DBITEST_OPT_LIVE_CONNECTIONS)) {
        return dbitest_live_connections.load();
    }
    if (!strcmp(opt, DBITEST_OPT_STMT_CLOSE_STATS)) {
        ReferenceHolder<QoreHashNode> stats(new QoreHashNode(autoTypeInfo), nullptr);
        stats->setKeyValue("closes", dbitest_stmt_closes.load(), nullptr);
        stats->setKeyValue("foreign_closes", dbitest_foreign_stmt_closes.load(), nullptr);
        return stats.release();
    }
    DbiTestConn* conn = reinterpret_cast<DbiTestConn*>(const_cast<Datasource*>(ds)->getPrivateData());
    if (!conn) {
        return QoreValue();
    }
    if (!strcmp(opt, DBITEST_OPT_FAULT)) {
        return new QoreStringNode(conn->fault);
    }
    if (!strcmp(opt, DBITEST_OPT_SECRET)) {
        return new QoreStringNode(conn->secret);
    }
    if (!strcmp(opt, DBITEST_OPT_API_TOKEN)) {
        return new QoreStringNode(conn->api_token);
    }
    if (!strcmp(opt, DBITEST_OPT_DSN_NAME)) {
        return new QoreStringNode(conn->dsn_name);
    }
    if (!strcmp(opt, DBITEST_OPT_FUTURE_FLAG)) {
        return new QoreStringNode(conn->future_flag);
    }
    if (!strcmp(opt, DBITEST_OPT_SESSION)) {
        return conn->report_session ? QoreValue(conn->id) : QoreValue();
    }
    if (!strcmp(opt, DBITEST_OPT_ROWS)) {
        return conn->rows;
    }
    if (!strcmp(opt, DBITEST_OPT_STREAM_CHUNK)) {
        return conn->stream_chunk;
    }
    if (!strcmp(opt, DBITEST_OPT_BOUND)) {
        auto list = [] (const std::vector<std::string>& v) {
            QoreListNode* l = new QoreListNode(stringTypeInfo);
            for (const std::string& i : v) {
                l->push(new QoreStringNode(i), nullptr);
            }
            return l;
        };
        ReferenceHolder<QoreHashNode> stats(new QoreHashNode(autoTypeInfo), nullptr);
        stats->setKeyValue("values", list(conn->bound_values), nullptr);
        stats->setKeyValue("placeholders", list(conn->bound_placeholders), nullptr);
        stats->setKeyValue("prepares", conn->stmt_prepares, nullptr);
        stats->setKeyValue("execs", conn->stmt_execs, nullptr);
        return stats.release();
    }
    if (!strcmp(opt, DBITEST_OPT_BULK_LOAD_STATS)) {
        ReferenceHolder<QoreHashNode> stats(new QoreHashNode(autoTypeInfo), nullptr);
        stats->setKeyValue("begins", conn->bulk_begins, nullptr);
        stats->setKeyValue("blocks", conn->bulk_blocks, nullptr);
        stats->setKeyValue("rows", conn->bulk_rows, nullptr);
        stats->setKeyValue("ends", conn->bulk_ends, nullptr);
        stats->setKeyValue("stmt_exec_describes", conn->stmt_exec_describes, nullptr);
        stats->setKeyValue("stmt_execs", conn->stmt_execs, nullptr);
        stats->setKeyValue("direct_execs", conn->direct_execs, nullptr);
        stats->setKeyValue("sql_execs", conn->stmt_execs + conn->direct_execs, nullptr);
        stats->setKeyValue("commits", conn->commits, nullptr);
        return stats.release();
    }
    return QoreValue();
}

/* -------------------------------------------------------------------------- statement methods */

static DbiTestStmt* get_stmt(SQLStatement* stmt) {
    DbiTestStmt* s = reinterpret_cast<DbiTestStmt*>(stmt->getPrivateData());
    // every call that uses a statement gets it here
    if (s && s->pid != getpid()) {
        ++dbitest_calls.inherited_calls;
    }
    return s;
}

//! @param parse if the text is searched for "%v" markers
static int dbitest_stmt_prepare_intern(SQLStatement* stmt, const QoreString& str, const QoreListNode* args,
        bool parse, ExceptionSink* xsink) {
    DbiTestStmt* s = get_stmt(stmt);
    if (!s) {
        s = new DbiTestStmt;
        stmt->setPrivateData(s);
    }
    s->sql = str;
    s->row = 0;
    s->prepare_tid = q_gettid();
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    s->fail_close = conn && conn->faultIs("stmt-close");
    s->abort_close = conn && conn->faultIs("abort-on-stmt-close");
    s->positions.clear();
    for (const char* p = parse ? strstr(str.c_str(), "%v") : nullptr; p; p = strstr(p + 2, "%v")) {
        s->positions.push_back("unset");
    }
    s->placeholders.clear();
    s->keep(args, xsink);
    if (conn) {
        ++conn->calls;
        ++conn->stmt_prepares;
        if (!conn->faultIs("bind-on-exec")) {
            return s->bindPositions(args, conn->faultIs("bind-given"), xsink);
        }
    }
    return 0;
}

static int dbitest_stmt_prepare(SQLStatement* stmt, const QoreString& str, const QoreListNode* args,
        ExceptionSink* xsink) {
    return dbitest_stmt_prepare_intern(stmt, str, args, true, xsink);
}

static int dbitest_stmt_prepare_raw(SQLStatement* stmt, const QoreString& str, ExceptionSink* xsink) {
    return dbitest_stmt_prepare_intern(stmt, str, nullptr, false, xsink);
}

static int dbitest_stmt_bind(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink) {
    ++dbitest_calls.stmt_binds;
    DbiTestStmt* s = get_stmt(stmt);
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    if (!s || !conn) {
        return 0;
    }
    if (conn->faultIs("bind-on-exec")) {
        s->keep(&l, xsink);
        return 0;
    }
    if (conn->faultIs("stop-bind") && qore_check_cancel(xsink, "binding values")) {
        return -1;
    }
    int rc = s->bindPositions(&l, conn->faultIs("bind-given"), xsink);
    return conn->faultIs("bind-rc0") ? 0 : rc;
}

static int dbitest_stmt_bind_placeholders(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink) {
    ++dbitest_calls.stmt_binds;
    DbiTestStmt* s = get_stmt(stmt);
    if (!s) {
        return 0;
    }
    for (size_t i = 0; i < l.size(); ++i) {
        if (s->placeholders.size() <= i) {
            s->placeholders.push_back("unset");
        }
        if (DbiTestStmt::bindOne(s->placeholders[i], l.retrieveEntry(i), xsink)) {
            return -1;
        }
    }
    return 0;
}

static int dbitest_stmt_exec(SQLStatement* stmt, ExceptionSink* xsink) {
    DbiTestStmt* s = get_stmt(stmt);
    if (s) {
        s->row = 0;
    }
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    if (conn) {
        ++conn->stmt_execs;
        ++conn->calls;
        if (s) {
            if (conn->faultIs("bind-on-exec") && s->bindPositions(s->kept, true, xsink)) {
                return -1;
            }
            conn->bound_values = s->positions;
            conn->bound_placeholders = s->placeholders;
        }
        if (s && conn->faultIs("store-abort")) {
            conn->serverExec(&s->sql, dbitest_server_autocommit(ds));
            xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss before the answer");
            ds->connectionAborted(xsink);
            return -1;
        }
        if (conn->faultIs("abort-on-exec")) {
            xsink->raiseException("DBI-TEST-CONNECTION-ERROR",
                "injected connection loss while executing a statement");
            ds->connectionAborted(xsink);
            return -1;
        }
        if (conn->faultIs("stmt-exec") || conn->faultIs("exec")) {
            xsink->raiseException("DBI-TEST-STMT-EXEC-ERROR", "injected statement exec failure");
            return -1;
        }
        if (conn->faultIs("stmt-exec-rc0")) {
            xsink->raiseException("DBI-TEST-STMT-EXEC-ERROR", "injected statement exec failure");
            return 0;
        }
        if (conn->refused("executing a statement", xsink)) {
            return -1;
        }
        if (s) {
            conn->serverExec(&s->sql, dbitest_server_autocommit(ds));
        }
    }
    return 0;
}

static int dbitest_stmt_exec_describe(SQLStatement* stmt, ExceptionSink* xsink) {
    // This driver counts its metadata callback in stmt_execs as well.
    Datasource* ds = stmt->getDatasource();
    if (DbiTestConn* conn = ds ? get_conn(ds) : nullptr) {
        ++conn->stmt_exec_describes;
    }
    return dbitest_stmt_exec(stmt, xsink);
}

static int dbitest_stmt_affected_rows(SQLStatement* stmt, ExceptionSink* xsink) {
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    return conn ? (int)conn->rows : 0;
}

static QoreHashNode* dbitest_stmt_get_output(SQLStatement* stmt, ExceptionSink* xsink) {
    return dbitest_columns();
}

static QoreHashNode* dbitest_stmt_get_output_rows(SQLStatement* stmt, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("rows", dbitest_rows(), xsink);
    return h.release();
}

static int dbitest_stmt_define(SQLStatement* stmt, ExceptionSink* xsink) {
    return 0;
}

static QoreHashNode* dbitest_stmt_fetch_row(SQLStatement* stmt, ExceptionSink* xsink) {
    DbiTestStmt* s = get_stmt(stmt);
    return (s && s->row) ? dbitest_row(s->row - 1) : dbitest_row(0);
}

static QoreListNode* dbitest_stmt_fetch_rows(SQLStatement* stmt, int rows, ExceptionSink* xsink) {
    return dbitest_rows();
}

static QoreHashNode* dbitest_stmt_fetch_columns(SQLStatement* stmt, int rows, ExceptionSink* xsink) {
    return dbitest_columns();
}

static QoreHashNode* dbitest_stmt_describe(SQLStatement* stmt, ExceptionSink* xsink) {
    return dbitest_describe();
}

static bool dbitest_stmt_next(SQLStatement* stmt, ExceptionSink* xsink) {
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    if (conn && conn->faultIs("abort-on-next")) {
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss while fetching");
        ds->connectionAborted(xsink);
        return false;
    }
    DbiTestStmt* s = get_stmt(stmt);
    if (!s || s->row >= 2) {
        return false;
    }
    ++s->row;
    return true;
}

static int dbitest_stmt_close(SQLStatement* stmt, ExceptionSink* xsink) {
    std::unique_ptr<DbiTestStmt> s(get_stmt(stmt));
    stmt->setPrivateData(nullptr);
    if (s) {
        s->keep(nullptr, xsink);
    }
    ++dbitest_stmt_closes;
    ++dbitest_calls.stmt_closes;
    if (s && s->prepare_tid != q_gettid()) {
        ++dbitest_foreign_stmt_closes;
    }
    Datasource* ds = stmt->getDatasource();
    DbiTestConn* conn = ds ? get_conn(ds) : nullptr;
    if (conn) {
        ++conn->calls;
    }
    // the statement is freed in every case
    if (s && s->fail_close) {
        xsink->raiseException("DBI-TEST-STMT-CLOSE-ERROR", "injected failure closing a statement");
        return -1;
    }
    if (s && s->abort_close && conn) {
        // the connection's data is freed by this call
        xsink->raiseException("DBI-TEST-CONNECTION-ERROR", "injected connection loss while closing a statement");
        ds->connectionAborted(xsink);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------------ module glue */

//! reports the destination of a dbitestnet connection: the host name and port of the datasource, or the UNIX socket
//! named by a host name that is an absolute path; the driver connects to nothing
static QoreListNode* dbitest_get_connect_targets(Datasource* ds, ExceptionSink* xsink) {
    const char* host = ds->getHostName();
    if (!host || !*host) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "the dbitestnet driver needs a host name or socket path");
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> t(new QoreHashNode(autoTypeInfo), xsink);
    if (*host == '/') {
        t->setKeyValue("socket", new QoreStringNode(host), xsink);
    } else {
        int port = ds->getPort();
        t->setKeyValue("host", new QoreStringNode(host), xsink);
        t->setKeyValue("port", port ? port : 5432, xsink);
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    rv->push(t.release(), xsink);
    return rv.release();
}

//! registers the driver's methods
/** @param methods the method list to populate
    @param bulk_load registers the native bulk-load methods
    @param close_sink registers the close method that reports errors as well as the one that cannot, as a driver
    that also supports earlier %Qore versions does; otherwise only the one that cannot report errors is registered
    @param select_row registers the native selectRow() method; otherwise selectRows() returns the result that the SQL
    selects (dbitest_select_rows_by_sql()), and the library's selectRow() fallback is used
    @param exec_describe registers the metadata callback for prepared statements
*/
static void dbitest_add_methods(qore_dbi_method_list& methods, bool bulk_load, bool close_sink,
        bool select_row = true, bool exec_describe = true) {
    methods.add(QDBI_METHOD_OPEN, dbitest_open);
    methods.add(QDBI_METHOD_CLOSE, dbitest_close);
#ifdef QDBI_METHOD_CLOSE_SINK
    if (close_sink) {
        methods.add(QDBI_METHOD_CLOSE_SINK, dbitest_close_sink);
    }
#endif
    methods.add(QDBI_METHOD_SELECT, dbitest_select);
    if (select_row) {
        methods.add(QDBI_METHOD_SELECT_ROWS, dbitest_select_rows);
        methods.add(QDBI_METHOD_SELECT_ROW, dbitest_select_row);
    } else {
        methods.add(QDBI_METHOD_SELECT_ROWS, dbitest_select_rows_by_sql);
    }
    methods.add(QDBI_METHOD_DESCRIBE, dbitest_describe_meth);
    methods.add(QDBI_METHOD_EXEC, dbitest_exec);
    methods.add(QDBI_METHOD_EXECRAW, dbitest_execraw);
    methods.add(QDBI_METHOD_COMMIT, dbitest_commit);
    methods.add(QDBI_METHOD_ROLLBACK, dbitest_rollback);
    // NOTE: no begin_transaction method is registered on purpose, so that the core issues an
    // explicit commit for autocommit operations; that is what makes autocommit commit ambiguity
    // reachable in tests
    methods.add(QDBI_METHOD_GET_SERVER_VERSION, dbitest_get_server_version);
    methods.add(QDBI_METHOD_GET_CLIENT_VERSION, dbitest_get_client_version);
    methods.add(QDBI_METHOD_GET_DRIVER_REAL_NAME, dbitest_get_driver_real_name);

    if (bulk_load) {
        methods.add(QDBI_METHOD_BULK_LOAD_BEGIN, dbitest_bulk_load_begin);
        methods.add(QDBI_METHOD_BULK_LOAD_ROWS, dbitest_bulk_load_rows);
        methods.add(QDBI_METHOD_BULK_LOAD_END, dbitest_bulk_load_end);
    }

    methods.add(QDBI_METHOD_STMT_PREPARE, dbitest_stmt_prepare);
    methods.add(QDBI_METHOD_STMT_PREPARE_RAW, dbitest_stmt_prepare_raw);
    methods.add(QDBI_METHOD_STMT_BIND, dbitest_stmt_bind);
    methods.add(QDBI_METHOD_STMT_BIND_PLACEHOLDERS, dbitest_stmt_bind_placeholders);
    methods.add(QDBI_METHOD_STMT_BIND_VALUES, dbitest_stmt_bind);
    methods.add(QDBI_METHOD_STMT_EXEC, dbitest_stmt_exec);
    if (exec_describe) {
        methods.add(QDBI_METHOD_STMT_EXEC_DESCRIBE, dbitest_stmt_exec_describe);
    }
    methods.add(QDBI_METHOD_STMT_AFFECTED_ROWS, dbitest_stmt_affected_rows);
    methods.add(QDBI_METHOD_STMT_GET_OUTPUT, dbitest_stmt_get_output);
    methods.add(QDBI_METHOD_STMT_GET_OUTPUT_ROWS, dbitest_stmt_get_output_rows);
    methods.add(QDBI_METHOD_STMT_DEFINE, dbitest_stmt_define);
    methods.add(QDBI_METHOD_STMT_FETCH_ROW, dbitest_stmt_fetch_row);
    methods.add(QDBI_METHOD_STMT_FETCH_ROWS, dbitest_stmt_fetch_rows);
    methods.add(QDBI_METHOD_STMT_FETCH_COLUMNS, dbitest_stmt_fetch_columns);
    methods.add(QDBI_METHOD_STMT_DESCRIBE, dbitest_stmt_describe);
    methods.add(QDBI_METHOD_STMT_NEXT, dbitest_stmt_next);
    methods.add(QDBI_METHOD_STMT_CLOSE, dbitest_stmt_close);

    methods.add(QDBI_METHOD_OPT_SET, dbitest_opt_set);
    methods.add(QDBI_METHOD_OPT_GET, dbitest_opt_get);

    methods.registerOption(DBITEST_OPT_FAULT, "the faults to inject, separated by commas: \"select\", \"exec\", "
        "\"commit\", \"commit-silent\" (the commit fails without an exception), \"rollback\", \"tx-state\" (a "
        "commit or a rollback fails if the driver does not see a transaction), \"abort-on-exec\", "
        "\"store-abort\" (the server executes a statement and the connection is lost before the answer), "
        "\"abort-on-commit\", \"stmt-exec\", \"stmt-exec-rc0\" (the same with the return value 0), \"stream\", "
        "\"bulk-unavailable\", \"bulk-begin\", \"bulk-rows\", \"commit-done\" (the commit fails "
        "after the server has committed), \"commit-rc0\" (the commit fails with an exception and the return value "
        "0), \"rollback-rc0\" (the same for a rollback), \"rollback-once\" (the first rollback on the connection "
        "fails), "
        "\"begin\" (the begin of the dbitesttx driver fails after the server has started the transaction), "
        "\"stop-check\" (begin, exec, commit and rollback are refused before anything is sent when the thread is to "
        "stop), \"bind-on-exec\" (values are only kept when they are bound, and are bound to as many positions as "
        "there are values when the statement is executed), \"bind-given\" (only as many positions are bound as there "
        "are values), \"bind-rc0\" (a failed bind has the return value 0), \"stop-bind\" (a bind is refused when the "
        "thread is to stop), \"close\" (closing the connection reports an error), \"stmt-close\" "
        "(closing a statement prepared afterwards reports an error), or \"abort-on-stmt-close\" (the connection is "
        "lost when a statement prepared afterwards is closed); an empty string clears them", stringTypeInfo, 0);
    methods.registerOption(DBITEST_OPT_SECRET, "a string kept on the connection, declared sensitive as a credential "
        "would be", stringTypeInfo, QDBI_OPT_SENSITIVE);
    methods.registerOption(DBITEST_OPT_API_TOKEN, "a string kept on the connection, declared not sensitive although "
        "its name names a credential", stringTypeInfo, 0);
    methods.registerOption(DBITEST_OPT_DSN_NAME, "a string kept on the connection, declared not sensitive although "
        "its name names a connection string", stringTypeInfo, 0);
    methods.registerOption(DBITEST_OPT_FUTURE_FLAG, "a string kept on the connection, registered with an option flag "
        "that the Qore library does not know", stringTypeInfo, DBITEST_OPT_FLAG_UNKNOWN);
    // "fault" and "rows" are registered with option flags (not sensitive), so their values can be shown in the
    // masked forms of a datasource; the other options are registered without flags, which makes no decision about
    // their sensitivity, and their values are masked (qore#7070)
    methods.registerOption(DBITEST_OPT_ROWS, "the number of rows reported as affected by exec operations",
        bigIntTypeInfo, 0);
    methods.registerOption(DBITEST_OPT_STREAM_CHUNK, "the chunk size in bytes used by the simulated bounded stream",
        bigIntTypeInfo);
    methods.registerOption(DBITEST_OPT_BOUND, "what the last execution of a prepared statement ran with, and the "
        "numbers of statements prepared and executed");
    methods.registerOption(DBITEST_OPT_BULK_LOAD_STATS, "native bulk-load protocol statistics");
    methods.registerOption(DBITEST_OPT_BULK_LOAD_RESET, "reset native bulk-load protocol statistics", boolTypeInfo);
    methods.registerOption(DBITEST_OPT_REJECT, "if True, setting this option on an open connection fails",
        boolTypeInfo);
    methods.registerOption(DBITEST_OPT_LIVE_CONNECTIONS, "the number of the driver's open connections in the "
        "process");
    methods.registerOption(DBITEST_OPT_STMT_CLOSE_STATS, "the number of statements closed in the process "
        "(\"closes\"), and how many of them were closed in another thread than the thread that prepared them "
        "(\"foreign_closes\")");
    methods.registerOption(DBITEST_OPT_SESSION, "if True, the value is the identifier of the connection's session, "
        "unique in the process and its children", boolTypeInfo);
}

//! the module's namespace, for the tests of child processes created with fork()
static QoreNamespace DbiTestNS("Qore::DbiTest");

//! returns the calls of the driver in the process
static QoreHashNode* dbitest_get_call_stats_hash() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), nullptr);
    h->setKeyValue("opens", dbitest_calls.opens.load(), nullptr);
    h->setKeyValue("closes", dbitest_calls.closes.load(), nullptr);
    h->setKeyValue("commits", dbitest_calls.commits.load(), nullptr);
    h->setKeyValue("rollbacks", dbitest_calls.rollbacks.load(), nullptr);
    h->setKeyValue("stmt_closes", dbitest_calls.stmt_closes.load(), nullptr);
    h->setKeyValue("stmt_binds", dbitest_calls.stmt_binds.load(), nullptr);
    h->setKeyValue("inherited_calls", dbitest_calls.inherited_calls.load(), nullptr);
    return h.release();
}

//! Qore::DbiTest::get_call_stats(): returns the driver calls made in the process
/** The keys are \c opens, \c closes, \c commits, \c rollbacks, \c stmt_closes, \c stmt_binds and \c inherited_calls (calls
    with a connection or a statement of another process); a child process created with fork() starts with the counts
    of its parent
*/
static QoreValue f_dbitest_get_call_stats(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return dbitest_get_call_stats_hash();
}

//! Qore::DbiTest::report_at_exit(int fd): the module's delete function writes the calls made from now on to fd
/** For a child process created with fork() that ends its script: the delete function of the module runs when the
    process ends, after its Programs, with their datasources, were destroyed.  The line written is
    "opens=N closes=N commits=N rollbacks=N stmt_closes=N inherited_calls=N"
*/
static QoreValue f_dbitest_report_at_exit(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    dbitest_report_fd = (int)get_param_value(args, 0).getAsBigInt();
    dbitest_report_base[0] = dbitest_calls.opens.load();
    dbitest_report_base[1] = dbitest_calls.closes.load();
    dbitest_report_base[2] = dbitest_calls.commits.load();
    dbitest_report_base[3] = dbitest_calls.rollbacks.load();
    dbitest_report_base[4] = dbitest_calls.stmt_closes.load();
    dbitest_report_base[5] = dbitest_calls.inherited_calls.load();
    return QoreValue();
}

//! Qore::DbiTest::block_next_open(): the next connection opened by the driver waits until release_open() is called
static QoreValue f_dbitest_block_next_open(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    dbitest_open_gate.arm();
    return QoreValue();
}

//! Qore::DbiTest::wait_open_blocked(): waits until a connection waits in the driver after block_next_open()
static QoreValue f_dbitest_wait_open_blocked(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    dbitest_open_gate.waitEntered();
    return QoreValue();
}

//! Qore::DbiTest::release_open(): lets the connection that waits in the driver open
static QoreValue f_dbitest_release_open(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    dbitest_open_gate.release();
    return QoreValue();
}

//! Qore::DbiTest::fail_next_open(bool fail = True): the next connection opened by the driver fails with
//! DBI-TEST-OPEN-ERROR; False clears the request
static QoreValue f_dbitest_fail_next_open(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    dbitest_fail_next_open = get_param_value(args, 0).getAsBool();
    return QoreValue();
}

//! Qore::DbiTest::fail_open(int n): the nth connection that the driver opens from now on in the process fails with
//! DBI-TEST-OPEN-ERROR (1 = the next one), as a server that refuses a connection does; 0 disarms it
static QoreValue f_dbitest_fail_open(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 n = get_param_value(args, 0).getAsBigInt();
    dbitest_open_fail_countdown.store(n > 0 ? n : 0);
    return QoreValue();
}

//! Qore::DbiTest::take_committed(): returns the SQL texts with the prefix "tx:" that the simulated server has
//! committed in the process since the last call
static QoreValue f_dbitest_take_committed(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (const std::string& t : dbitest_committed.take()) {
        rv->push(new QoreStringNode(t), xsink);
    }
    return rv.release();
}

//! Qore::DbiTest::concat_numeric(auto v): formats \a v with DBI_concat_numeric() for tests (issue #10157)
static QoreValue f_dbitest_concat_numeric(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreValue v = get_param_value(args, 0);
    SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
    DBI_concat_numeric(*rv, v);
    return rv.release();
}

static void dbitest_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    DbiTestNS.addBuiltinVariant("get_call_stats", f_dbitest_get_call_stats, QCF_NO_FLAGS, QDOM_DATABASE,
        hashTypeInfo);
    DbiTestNS.addBuiltinVariant("concat_numeric", f_dbitest_concat_numeric, QCF_NO_FLAGS, QDOM_DATABASE,
        stringTypeInfo, 1, autoTypeInfo, QORE_PARAM_NO_ARG, "val");
    DbiTestNS.addBuiltinVariant("report_at_exit", f_dbitest_report_at_exit, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "fd");
    DbiTestNS.addBuiltinVariant("block_next_open", f_dbitest_block_next_open, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo);
    DbiTestNS.addBuiltinVariant("wait_open_blocked", f_dbitest_wait_open_blocked, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo);
    DbiTestNS.addBuiltinVariant("release_open", f_dbitest_release_open, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo);
    DbiTestNS.addBuiltinVariant("fail_next_open", f_dbitest_fail_next_open, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo, 1, boolTypeInfo, QoreValue(true), "fail");
    DbiTestNS.addBuiltinVariant("fail_open", f_dbitest_fail_open, QCF_NO_FLAGS, QDOM_DATABASE,
        nothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "n");
    DbiTestNS.addBuiltinVariant("take_committed", f_dbitest_take_committed, QCF_NO_FLAGS, QDOM_DATABASE,
        listTypeInfo);

    qore_dbi_method_list methods;
    dbitest_add_methods(methods, true, true);

    DBID_DBITEST = DBI.registerDriver("dbitest", methods, DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE
        | DBI_CAP_HAS_EXECRAW | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);

    // A second name with the same deterministic behavior but no native methods proves the capability
    // fallback without depending on any optional external database module.
    qore_dbi_method_list no_bulk_methods;
    dbitest_add_methods(no_bulk_methods, false, true);
    DBID_DBITEST_NO_BULK = DBI.registerDriver("dbitestnobulk", no_bulk_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW
        | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);

    // A third name registers only the close method that cannot report an error, as a driver written for earlier
    // Qore versions does, so that the fallback to it is tested.
    qore_dbi_method_list legacy_close_methods;
    dbitest_add_methods(legacy_close_methods, false, false);
    DBID_DBITEST_LEGACY_CLOSE = DBI.registerDriver("dbitestlegacyclose", legacy_close_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW
        | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);

    // A fourth name declares that its database name can hold credentials, as a driver whose database name can be a
    // connection string or URL does, so that the masking of the database name is tested (qore#7275).
    qore_dbi_method_list sensitive_db_methods;
    dbitest_add_methods(sensitive_db_methods, true, true);
    DBID_DBITEST_SENSITIVE_DB = DBI.registerDriver("dbitestsensitivedb", sensitive_db_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW
        | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE
#ifdef QORE_HAVE_DBI_SENSITIVE_DBNAME
        | DBI_CAP_SENSITIVE_DBNAME
#endif
        );
    // A fifth name reports the destinations of its connections (the host name and port, or a UNIX socket), as a
    // network driver does, so that the checks of a sandbox that restricts network or filesystem access apply to its
    // connections, and its "dbitest-reconnect" command reconnects as a driver does on its own (qore#8669).
    qore_dbi_method_list net_methods;
    dbitest_add_methods(net_methods, false, true);
    net_methods.add(QDBI_METHOD_GET_CONNECT_TARGETS, dbitest_get_connect_targets);
    DBID_DBITEST_NET = DBI.registerDriver("dbitestnet", net_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW
        | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);
    // A sixth name registers the option names of the test of the option name rule, all declared not sensitive, so
    // that only their names decide whether their values are masked; "declared-sensitive" is declared sensitive and
    // "undeclared" is registered without option flags (qore#7070, qore#8811).
    qore_dbi_method_list opt_names_methods;
    dbitest_add_methods(opt_names_methods, false, true);
    for (const char* optname : dbitest_rule_option_names) {
        opt_names_methods.registerOption(optname, "an option of the test of the option name rule", stringTypeInfo,
            0);
    }
    opt_names_methods.registerOption("declared-sensitive", "an option declared sensitive", stringTypeInfo,
        QDBI_OPT_SENSITIVE);
    opt_names_methods.registerOption("undeclared", "an option registered without option flags", stringTypeInfo);
    DBID_DBITEST_OPT_NAMES = DBI.registerDriver("dbitestoptnames", opt_names_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW
        | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);
    // A seventh name registers no native selectRow() method, and its selectRows() returns the result that the SQL
    // selects, so that the library's selectRow() fallback is tested with every kind of result (qore#9146).
    qore_dbi_method_list select_rows_methods;
    dbitest_add_methods(select_rows_methods, false, true, false);
    DBID_DBITEST_SELECT_ROWS = DBI.registerDriver("dbitestselectrows", select_rows_methods,
        DBI_CAP_TRANSACTION_MANAGEMENT | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW | DBI_CAP_HAS_DESCRIBE);
    dbitest_shared_rows = new QoreListNode(autoTypeInfo);
    dbitest_shared_rows->push(dbitest_row(0), nullptr);

    // a driver that starts transactions with its begin method, as the PostgreSQL driver does: the simulated server
    // commits a statement outside a transaction at once
    qore_dbi_method_list tx_methods;
    dbitest_add_methods(tx_methods, true, true);
    tx_methods.add(QDBI_METHOD_BEGIN_TRANSACTION, dbitest_begin_transaction);
    DBID_DBITEST_TX = DBI.registerDriver("dbitesttx", tx_methods, DBI_CAP_TRANSACTION_MANAGEMENT
        | DBI_CAP_SERVER_AUTOCOMMIT
        | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);

    // A driver that can only describe an executed result (qore#10030).
    qore_dbi_method_list result_only;
    dbitest_add_methods(result_only, true, true, true, false);
    DBI.registerDriver("dbitestresultonly", result_only, DBI_CAP_TRANSACTION_MANAGEMENT
        | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);

    // A begin method alone does not mean that the server commits statements (qore#9797).
    qore_dbi_method_list manual_methods;
    dbitest_add_methods(manual_methods, true, true);
    manual_methods.add(QDBI_METHOD_BEGIN_TRANSACTION, dbitest_begin_transaction);
    DBI.registerDriver("dbitestmanual", manual_methods, DBI_CAP_TRANSACTION_MANAGEMENT
        | DBI_CAP_BIND_BY_VALUE | DBI_CAP_HAS_EXECRAW | DBI_CAP_HAS_SELECT_ROW | DBI_CAP_HAS_DESCRIBE);
}

static void dbitest_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(DbiTestNS.copy());
}

static void dbitest_module_delete() {
    if (dbitest_shared_rows) {
        ExceptionSink xsink;
        dbitest_shared_rows->deref(&xsink);
        dbitest_shared_rows = nullptr;
    }
    if (dbitest_report_fd < 0) {
        return;
    }
    char buf[256];
    int len = snprintf(buf, sizeof(buf), "opens=%lld closes=%lld commits=%lld rollbacks=%lld stmt_closes=%lld "
        "inherited_calls=%lld\n",
        (long long)(dbitest_calls.opens.load() - dbitest_report_base[0]),
        (long long)(dbitest_calls.closes.load() - dbitest_report_base[1]),
        (long long)(dbitest_calls.commits.load() - dbitest_report_base[2]),
        (long long)(dbitest_calls.rollbacks.load() - dbitest_report_base[3]),
        (long long)(dbitest_calls.stmt_closes.load() - dbitest_report_base[4]),
        (long long)(dbitest_calls.inherited_calls.load() - dbitest_report_base[5]));
    if (len > 0) {
        ssize_t rc = write(dbitest_report_fd, buf, len);
        (void)rc;
    }
    dbitest_report_fd = -1;
}

extern "C" DLLEXPORT void dbitest_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "dbitest";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "mock DBI driver for the Qore test suite";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "http://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = dbitest_module_init;
    mod_info.ns_init = dbitest_module_ns_init;
    mod_info.del = dbitest_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &DbiTestNS;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
