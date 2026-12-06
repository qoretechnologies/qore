/*
    DBI.cpp

    Database Independent SQL Layer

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

#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"

#include "qore/intern/qore_dbi_private.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreMiscMembersOps.h"

#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

typedef std::map<std::string, std::string> strstrmap_t;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<strstrmap_t> driver_mod_map_storage(strstrmap_t{
    {"jdbc", "jni"},
});
strstrmap_t& driver_mod_map = driver_mod_map_storage.value;

typedef safe_dslist<DBIDriver* > dbi_list_t;

// global qore library class for DBI driver management
DBIDriverList DBI;

struct dbi_cap_hash {
   int cap;
   const char* desc;
};

struct dbi_cap_hash dbi_cap_list[] =
{ { DBI_CAP_TIME_ZONE_SUPPORT,      "TimeZoneSupport" },
  { DBI_CAP_CHARSET_SUPPORT,        "CharsetSupport" },
  { DBI_CAP_TRANSACTION_MANAGEMENT, "TransactionManagement" },
  { DBI_CAP_STORED_PROCEDURES,      "StoredProcedures" },
  { DBI_CAP_LOB_SUPPORT,            "LargeObjectSupport" },
  { DBI_CAP_BIND_BY_VALUE,          "BindByValue" },
  { DBI_CAP_BIND_BY_PLACEHOLDER,    "BindByPlaceholder" },
  { DBI_CAP_HAS_EXECRAW,            "HasExecRaw" },
  { DBI_CAP_HAS_STATEMENT,          "HasStatementApi" },
  { DBI_CAP_HAS_SELECT_ROW,         "HasSelectRow" },
  { DBI_CAP_HAS_NUMBER_SUPPORT,     "HasNumberSupport" },
  { DBI_CAP_HAS_OPTION_SUPPORT,     "HasOptionSupport" },
  { DBI_CAP_SERVER_TIME_ZONE,       "ServerTimeZone" },
  { DBI_CAP_AUTORECONNECT,          "AutoReconnect" },
  { DBI_CAP_EVENTS,                 "Events" },
  { DBI_CAP_HAS_DESCRIBE,           "HasDescribe" },
  { DBI_CAP_HAS_ARRAY_BIND,         "HasArrayBind" },
  { DBI_CAP_HAS_RESULTSET_OUTPUT,   "HasResultsetOutput" },
  { DBI_CAP_HAS_TYPED_SELECT,       "HasTypedSelect" },
  { DBI_CAP_HAS_COLUMNAR_SELECT,    "HasColumnarSelect" },
  { DBI_CAP_HAS_BULK_LOAD,          "HasBulkLoad" },
  { DBI_CAP_LOCAL_ONLY,             "LocalOnly" },
  { DBI_CAP_SENSITIVE_DBNAME,       "SensitiveDbName" },
  { DBI_CAP_DESTINATION_OPTIONS,    "DestinationOptions" },
};

#define NUM_DBI_CAPS (sizeof(dbi_cap_list) / sizeof(dbi_cap_hash))

struct qore_dbi_mlist_private {
    dbi_method_list_t l;
    dbi_opt_map_t omap;

    //! registers an option; \a declared is true for the variant with option flags, which decides whether the option
    //! is sensitive (qore#7070)
    DLLLOCAL void registerOption(const char* name, const char* desc, const QoreTypeInfo* type, int flags,
            bool declared) {
        assert(omap.find(name) == omap.end());
        // fail-closed: a flag that this library does not know (of a driver built for a later library) can mean that
        // the value must not be shown, so the option counts as sensitive (qore#7070)
        // the same holds for whether the option chooses the connection target (qore#8343)
        if (flags & ~(QDBI_OPT_SENSITIVE | QDBI_OPT_DESTINATION)) {
            flags = QDBI_OPT_SENSITIVE | QDBI_OPT_DESTINATION;
        }
        omap[name] = DbiOptInfo(desc, type, flags & (QDBI_OPT_SENSITIVE | QDBI_OPT_DESTINATION), declared);
    }

    DLLLOCAL static qore_dbi_mlist_private* get(const qore_dbi_method_list& ml) {
        return ml.priv;
    }
};

qore_dbi_method_list::qore_dbi_method_list() : priv(new qore_dbi_mlist_private) {
}

qore_dbi_method_list::~qore_dbi_method_list() {
    delete priv;
}

// covers open, close_sink, commit, rollback, and begin transaction: q_dbi_close_sink_t is the same function type as
// q_dbi_open_t, so a close_sink method always resolves to this overload
void qore_dbi_method_list::add(int code, q_dbi_open_t method) {
    assert(code == QDBI_METHOD_OPEN
        || code == QDBI_METHOD_CLOSE_SINK
        || code == QDBI_METHOD_COMMIT
        || code == QDBI_METHOD_ROLLBACK
        || code == QDBI_METHOD_BEGIN_TRANSACTION
    );
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// for close
void qore_dbi_method_list::add(int code, q_dbi_close_t method) {
    assert(code == QDBI_METHOD_CLOSE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers select, select_rows, typed select, typed select_rows, and exec
void qore_dbi_method_list::add(int code, q_dbi_select_t method) {
    assert(code == QDBI_METHOD_SELECT || code == QDBI_METHOD_SELECT_ROWS || code == QDBI_METHOD_SELECT_TYPED
        || code == QDBI_METHOD_SELECT_ROWS_TYPED || code == QDBI_METHOD_EXEC || code == QDBI_METHOD_DESCRIBE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers select_columnar
void qore_dbi_method_list::add(int code, q_dbi_select_columnar_t method) {
    assert(code == QDBI_METHOD_SELECT_COLUMNAR);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers select_row and describe
void qore_dbi_method_list::add(int code, q_dbi_select_row_t method) {
    // q_dbi_describe_t is the same function type as q_dbi_select_row_t, so a describe method always
    // resolves to this overload rather than to the q_dbi_select_t one; without QDBI_METHOD_DESCRIBE
    // here no driver can register a describe method in a debug build at all
    assert(code == QDBI_METHOD_SELECT_ROW || code == QDBI_METHOD_DESCRIBE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers execRaw
void qore_dbi_method_list::add(int code, q_dbi_execraw_t method) {
    assert(code == QDBI_METHOD_EXECRAW);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers get_server_version
void qore_dbi_method_list::add(int code, q_dbi_get_server_version_t method) {
    assert(code == QDBI_METHOD_GET_SERVER_VERSION);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers get_client_version
void qore_dbi_method_list::add(int code, q_dbi_get_client_version_t method) {
    assert(code == QDBI_METHOD_GET_CLIENT_VERSION);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers get_driver_real_name
void qore_dbi_method_list::add(int code, q_dbi_get_driver_real_name_t method) {
    assert(code == QDBI_METHOD_GET_DRIVER_REAL_NAME);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt prepare
void qore_dbi_method_list::add(int code, q_dbi_stmt_prepare_t method) {
    assert(code == QDBI_METHOD_STMT_PREPARE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt prepare_raw
void qore_dbi_method_list::add(int code, q_dbi_stmt_prepare_raw_t method) {
    assert(code == QDBI_METHOD_STMT_PREPARE_RAW);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt bind
void qore_dbi_method_list::add(int code, q_dbi_stmt_bind_t method) {
    assert(code == QDBI_METHOD_STMT_BIND || code == QDBI_METHOD_STMT_BIND_PLACEHOLDERS
        || code == QDBI_METHOD_STMT_BIND_VALUES);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt exec, close, define, and affectedRows
void qore_dbi_method_list::add(int code, q_dbi_stmt_exec_t method) {
    assert(code == QDBI_METHOD_STMT_EXEC || code == QDBI_METHOD_STMT_CLOSE || code == QDBI_METHOD_STMT_DEFINE
        || code == QDBI_METHOD_STMT_AFFECTED_ROWS || code == QDBI_METHOD_STMT_FREE
        || code == QDBI_METHOD_STMT_EXEC_DESCRIBE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt fetch_row, get_output and get_output_rows
void qore_dbi_method_list::add(int code, q_dbi_stmt_fetch_row_t method) {
    assert(code == QDBI_METHOD_STMT_FETCH_ROW || code == QDBI_METHOD_STMT_GET_OUTPUT_ROWS
        || code == QDBI_METHOD_STMT_GET_OUTPUT || code == QDBI_METHOD_STMT_DESCRIBE);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt fetch_rows
void qore_dbi_method_list::add(int code, q_dbi_stmt_fetch_rows_t method) {
    assert(code == QDBI_METHOD_STMT_FETCH_ROWS);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt fetch_columns
void qore_dbi_method_list::add(int code, q_dbi_stmt_fetch_columns_t method) {
    assert(code == QDBI_METHOD_STMT_FETCH_COLUMNS);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt fetch_columnar
void qore_dbi_method_list::add(int code, q_dbi_stmt_fetch_columnar_t method) {
    assert(code == QDBI_METHOD_STMT_FETCH_COLUMNAR);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers stmt next
void qore_dbi_method_list::add(int code, q_dbi_stmt_next_t method) {
    assert(code == QDBI_METHOD_STMT_NEXT);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

// covers native bulk-load begin
void qore_dbi_method_list::add(int code, q_dbi_bulk_load_begin_t method) {
    assert(code == QDBI_METHOD_BULK_LOAD_BEGIN);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = reinterpret_cast<void*>(method);
}

// covers native bulk-load rows
void qore_dbi_method_list::add(int code, q_dbi_bulk_load_rows_t method) {
    assert(code == QDBI_METHOD_BULK_LOAD_ROWS);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = reinterpret_cast<void*>(method);
}

// covers native bulk-load end
void qore_dbi_method_list::add(int code, q_dbi_bulk_load_end_t method) {
    assert(code == QDBI_METHOD_BULK_LOAD_END);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = reinterpret_cast<void*>(method);
}

// covers the destinations of a connection
void qore_dbi_method_list::add(int code, q_dbi_get_connect_targets_t method) {
    assert(code == QDBI_METHOD_GET_CONNECT_TARGETS);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = reinterpret_cast<void*>(method);
}

void qore_dbi_method_list::add(int code, q_dbi_option_set_t method) {
    assert(code == QDBI_METHOD_OPT_SET);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

void qore_dbi_method_list::add(int code, q_dbi_option_get_t method) {
    assert(code == QDBI_METHOD_OPT_GET);
    assert(priv->l.find(code) == priv->l.end());
    priv->l[code] = (void*)method;
}

void qore_dbi_method_list::registerOption(const char* name, const char* desc, const QoreTypeInfo* type) {
    // no decision about the sensitivity of the option: it counts as undeclared, and its value is never shown in a
    // masked form of a datasource (qore#7070)
    priv->registerOption(name, desc, type, 0, false);
}

void qore_dbi_method_list::registerOption(const char* name, const char* desc, const QoreTypeInfo* type, int flags) {
    priv->registerOption(name, desc, type, flags, true);
}

DbiArgHelper::DbiArgHelper(const QoreListNode* ol, bool numeric, ExceptionSink* xs) : orig(ol), nl(0), xsink(xs) {
    if (numeric || !orig)
        return;

    // scan input list
    ConstListIterator li(orig);
    while (li.next()) {
        if (li.getValue().getType() == NT_NUMBER) {
            if (!nl) {
                nl = new QoreListNode(autoTypeInfo);
                for (unsigned i = 0; i < li.index(); ++i) {
                    nl->push(orig->getReferencedEntry(i), xs);
                }
            }
            nl->push(li.getValue().getAsFloat(), xs);
            continue;
        }
        if (nl)
            nl->push(li.getReferencedValue(), xs);
    }
}

OptInputHelper::OptInputHelper(ExceptionSink* xs, const qore_dbi_private& driver, const char* opt, bool set,
        const QoreValue v) : xsink(xs), val(v), tmp(false) {
    dbi_opt_map_t::const_iterator i = driver.omap.find(opt);
    if (i == driver.omap.end()) {
        xsink->raiseException("DBI-OPTION-ERROR", "driver '%s' does not support option '%s'", driver.name, opt);
        return;
    }
    if (!set) {
        return;
    }
    const QoreTypeInfo* ti = i->second.typeInfo;
    if (QoreTypeInfo::mayRequireFilter(ti, v)) {
        tmp = true;
        val.ref();
        QoreTypeInfo::acceptInputParam(ti, -1, "<dbi driver option>", val, xsink);
        if (*xsink) {
            return;
        }
    }
    // a string value would be cut at a NUL character by a driver that uses it as a C string; the value is not shown,
    // as an option can be a secret
    if (val.getType() == NT_STRING) {
        // a string can be held in inline short string storage, which has no QoreStringNode
        QoreStringDataHelper str(val);
        QoreStringMaker what("driver '%s' option '%s' value", driver.name, opt);
        q_check_secret_no_nul(str.c_str(), str.size(), what.c_str(), "DBI option values", "DBI-OPTION-ERROR", xsink);
    }
}

qore_dbi_private::qore_dbi_private(const char* nme, const qore_dbi_mlist_private& methods, int cps)
        : name(nme), caps(cps){
    // add methods to internal data structure
    for (dbi_method_list_t::const_iterator i = methods.l.begin(), e = methods.l.end(); i != e; ++i) {
        assert((*i).first > 0 && (*i).first <= QDBI_VALID_CODES);
        switch ((*i).first) {
            case QDBI_METHOD_OPEN:
                assert(!f.open);
                f.open = (q_dbi_open_t)(*i).second;
                break;
            case QDBI_METHOD_CLOSE:
                assert(!f.close);
                f.close = (q_dbi_close_t)(*i).second;
                break;
            case QDBI_METHOD_CLOSE_SINK:
                assert(!f.close_sink);
                f.close_sink = reinterpret_cast<q_dbi_close_sink_t>((*i).second);
                break;
            case QDBI_METHOD_SELECT:
                assert(!f.select);
                f.select = (q_dbi_select_t)(*i).second;
                break;
            case QDBI_METHOD_SELECT_ROWS:
                assert(!f.selectRows);
                f.selectRows = (q_dbi_select_rows_t)(*i).second;
                break;
            case QDBI_METHOD_SELECT_TYPED:
                assert(!f.selectTyped);
                f.selectTyped = (q_dbi_select_typed_t)(*i).second;
                caps |= DBI_CAP_HAS_TYPED_SELECT;
                break;
            case QDBI_METHOD_SELECT_ROWS_TYPED:
                assert(!f.selectRowsTyped);
                f.selectRowsTyped = (q_dbi_select_rows_typed_t)(*i).second;
                caps |= DBI_CAP_HAS_TYPED_SELECT;
                break;
            case QDBI_METHOD_SELECT_COLUMNAR:
                assert(!f.selectColumnar);
                f.selectColumnar = (q_dbi_select_columnar_t)(*i).second;
                caps |= DBI_CAP_HAS_COLUMNAR_SELECT;
                break;

            case QDBI_METHOD_BULK_LOAD_BEGIN:
                assert(!f.bulk_load_begin);
                f.bulk_load_begin = reinterpret_cast<q_dbi_bulk_load_begin_t>((*i).second);
                break;

            case QDBI_METHOD_BULK_LOAD_ROWS:
                assert(!f.bulk_load_rows);
                f.bulk_load_rows = reinterpret_cast<q_dbi_bulk_load_rows_t>((*i).second);
                break;

            case QDBI_METHOD_BULK_LOAD_END:
                assert(!f.bulk_load_end);
                f.bulk_load_end = reinterpret_cast<q_dbi_bulk_load_end_t>((*i).second);
                break;

            case QDBI_METHOD_GET_CONNECT_TARGETS:
                assert(!f.get_connect_targets);
                f.get_connect_targets = reinterpret_cast<q_dbi_get_connect_targets_t>((*i).second);
                break;
            case QDBI_METHOD_SELECT_ROW:
                assert(!f.selectRow);
                f.selectRow = (q_dbi_select_row_t)(*i).second;
                caps |= DBI_CAP_HAS_SELECT_ROW;
                break;
            case QDBI_METHOD_EXEC:
                assert(!f.execSQL);
                f.execSQL = (q_dbi_exec_t)(*i).second;
                break;
            case QDBI_METHOD_EXECRAW:
                assert(!f.execRawSQL);
                f.execRawSQL = (q_dbi_execraw_t)(*i).second;
                caps |= DBI_CAP_HAS_EXECRAW;
                break;
            case QDBI_METHOD_DESCRIBE:
                assert(!f.describe);
                f.describe = (q_dbi_describe_t)(*i).second;
                caps |= DBI_CAP_HAS_DESCRIBE;
                break;
            case QDBI_METHOD_COMMIT:
                assert(!f.commit);
                f.commit = (q_dbi_commit_t)(*i).second;
                break;
            case QDBI_METHOD_ROLLBACK:
                assert(!f.rollback);
                f.rollback = (q_dbi_rollback_t)(*i).second;
                break;
            case QDBI_METHOD_BEGIN_TRANSACTION:
                assert(!f.begin_transaction);
                f.begin_transaction = (q_dbi_begin_transaction_t)(*i).second;
                break;
            case QDBI_METHOD_GET_SERVER_VERSION:
                assert(!f.get_server_version);
                f.get_server_version = (q_dbi_get_server_version_t)(*i).second;
                break;
            case QDBI_METHOD_GET_CLIENT_VERSION:
                assert(!f.get_client_version);
                f.get_client_version = (q_dbi_get_client_version_t)(*i).second;
                break;
            case QDBI_METHOD_GET_DRIVER_REAL_NAME:
                assert(!f.get_driver_real_name);
                f.get_driver_real_name = (q_dbi_get_driver_real_name_t)(*i).second;
                break;

            case QDBI_METHOD_STMT_PREPARE:
                assert(!f.stmt.prepare);
                f.stmt.prepare = (q_dbi_stmt_prepare_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_PREPARE_RAW:
                assert(!f.stmt.prepare_raw);
                f.stmt.prepare_raw = (q_dbi_stmt_prepare_raw_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_BIND:
                assert(!f.stmt.bind);
                f.stmt.bind = (q_dbi_stmt_bind_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_BIND_PLACEHOLDERS:
                assert(!f.stmt.bind_placeholders);
                f.stmt.bind_placeholders = (q_dbi_stmt_bind_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_BIND_VALUES:
                assert(!f.stmt.bind_values);
                f.stmt.bind_values = (q_dbi_stmt_bind_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_EXEC_DESCRIBE:
                assert(!f.stmt.exec_describe);
                f.stmt.exec_describe = (q_dbi_stmt_exec_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_EXEC:
                assert(!f.stmt.exec);
                f.stmt.exec = (q_dbi_stmt_exec_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_FETCH_ROW:
                assert(!f.stmt.fetch_row);
                f.stmt.fetch_row = (q_dbi_stmt_fetch_row_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_FETCH_ROWS:
                assert(!f.stmt.fetch_rows);
                f.stmt.fetch_rows = (q_dbi_stmt_fetch_rows_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_FETCH_COLUMNS:
                assert(!f.stmt.fetch_columns);
                f.stmt.fetch_columns = (q_dbi_stmt_fetch_columns_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_FETCH_COLUMNAR:
                assert(!f.stmt.fetch_columnar);
                f.stmt.fetch_columnar = (q_dbi_stmt_fetch_columnar_t)(*i).second;
                caps |= DBI_CAP_HAS_COLUMNAR_SELECT;
                break;
            case QDBI_METHOD_STMT_DESCRIBE:
                assert(!f.stmt.describe);
                f.stmt.describe = (q_dbi_stmt_fetch_row_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_NEXT:
                assert(!f.stmt.next);
                f.stmt.next = (q_dbi_stmt_next_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_DEFINE:
                assert(!f.stmt.define);
                f.stmt.define = (q_dbi_stmt_define_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_CLOSE:
                assert(!f.stmt.close);
                f.stmt.close = (q_dbi_stmt_close_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_FREE:
                assert(!f.stmt.free);
                f.stmt.free = (q_dbi_stmt_close_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_AFFECTED_ROWS:
                assert(!f.stmt.affected_rows);
                f.stmt.affected_rows = (q_dbi_stmt_affected_rows_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_GET_OUTPUT:
                assert(!f.stmt.get_output);
                f.stmt.get_output = (q_dbi_stmt_get_output_t)(*i).second;
                break;
            case QDBI_METHOD_STMT_GET_OUTPUT_ROWS:
                assert(!f.stmt.get_output_rows);
                f.stmt.get_output_rows = (q_dbi_stmt_get_output_rows_t)(*i).second;
                break;

            case QDBI_METHOD_OPT_SET:
                assert(!f.opt.set);
                f.opt.set = (q_dbi_option_set_t)(*i).second;
                break;
            case QDBI_METHOD_OPT_GET:
                assert(!f.opt.get);
                f.opt.get = (q_dbi_option_get_t)(*i).second;
                break;

#ifdef DEBUG
            default:
                assert(false);
#endif
        }
    }

    // Native bulk loading is a three-method protocol.  Only advertise it when the complete protocol
    // is registered so a partially updated driver can never be dispatched through an incomplete API.
    if (f.bulk_load_begin && f.bulk_load_rows && f.bulk_load_end) {
        caps |= DBI_CAP_HAS_BULK_LOAD;
    } else {
        assert(!f.bulk_load_begin && !f.bulk_load_rows && !f.bulk_load_end);
    }
    // ensure minimum methods are defined; a driver that also supports earlier Qore versions registers both close
    // methods
    assert(f.open);
    assert(f.close || f.close_sink);
    assert(f.select);
    assert(f.selectRows);
    assert(f.execSQL);
    assert(f.commit);
    assert(f.rollback);

    // ensure either no or minimum stmt methods are defined
    assert(!f.stmt.prepare || (f.stmt.prepare_raw && f.stmt.bind && f.stmt.bind_values
            && f.stmt.exec && f.stmt.fetch_row && f.stmt.fetch_rows
            && f.stmt.fetch_columns && f.stmt.next && f.stmt.close
            && f.stmt.affected_rows && f.stmt.get_output
            && f.stmt.get_output_rows && f.stmt.define));

    // ensure either no or minimum opt methods are defined
    assert(!f.opt.set || (f.opt.set && f.opt.get));

    if (f.stmt.prepare) {
        caps |= DBI_CAP_HAS_STATEMENT;
#ifdef DEBUG
    } else {
        assert(!(caps & DBI_CAP_HAS_STATEMENT));
#endif
    }

    if (f.opt.set) {
        caps |= DBI_CAP_HAS_OPTION_SUPPORT;
    }

    // copy options
    omap = methods.omap;
}

int qore_dbi_private::close(Datasource* ds, ExceptionSink* xsink) const {
    assert(xsink);
    if (!f.close_sink) {
        // this method cannot report an error, and its return value is ignored as documented
        f.close(ds);
        return 0;
    }
    // a sink of its own, so that what the driver reports is checked against its return value even when the caller's
    // sink already holds an exception
    ExceptionSink close_xsink;
    [[maybe_unused]] int rc = f.close_sink(ds, &close_xsink);
    assert(!rc == !close_xsink);
    // the driver releases its connection data in every case
    assert(!ds->getPrivateData());
    if (!close_xsink) {
        return 0;
    }
    xsink->assimilate(close_xsink);
    return -1;
}

void qore_dbi_private::closeWithWarnings(Datasource* ds) const {
    ExceptionSink xsink;
    close(ds, &xsink);
    reportCloseWarnings(ds, xsink);
}

void qore_dbi_private::reportCloseWarnings(Datasource* ds, ExceptionSink& xsink) {
    for (QoreException* e = qore_exception_sink_ops(xsink).getException(); e; e = e->next) {
        Queue* q;
        ReferenceHolder<QoreHashNode> h(ds->getEventQueueHash(q, QDBI_EVENT_WARNING), nullptr);
        if (!h) {
            break;
        }
        QoreStringValueHelper err(e->err);
        QoreStringValueHelper desc(e->desc);
        h->setKeyValue("warning", new QoreStringNode(**err), nullptr);
        h->setKeyValue("desc", new QoreStringNode(**desc), nullptr);
        if (!e->arg.isNothing()) {
            h->setKeyValue("info", e->arg.refSelf(), nullptr);
        }
        q->pushAndTakeRef(h.release());
    }
    xsink.clear();
}

QoreListNode* qore_dbi_private::getCapList() const {
    QoreListNode* l = new QoreListNode(stringTypeInfo);
    for (unsigned i = 0; i < NUM_DBI_CAPS; ++i) {
        if (caps & dbi_cap_list[i].cap) {
            l->push(new QoreStringNode(dbi_cap_list[i].desc), nullptr);
        }
    }
    return l;
}

DBIDriver::DBIDriver(qore_dbi_private* p) : priv(p) {
}

DBIDriver::~DBIDriver() {
    delete priv;
}

const char* DBIDriver::getName() const {
    return priv->name;
}

bool DBIDriver::hasStatementAPI() const {
    return priv->hasStatementAPI();
}

QoreHashNode* DBIDriver::getOptionHash() const {
    return priv->getOptionHash();
}

/* it's not necessary to lock this object because it will only be written to in one thread at a time
   (within the module lock)
   note that a safe_dslist is used because it can be safely read in multiple threads while
   being written to (in the lock).  The list should never be that long so the penalty for searching
   a linked list with strcmp() against using a hash with explicit locking around all searches
   should be acceptable...
*/
struct qore_dbi_dlist_private {
    dbi_list_t l;

    DLLLOCAL ~qore_dbi_dlist_private() {
        dbi_list_t::iterator i;
        while ((i = l.begin()) != l.end()) {
            DBIDriver* driv = *i;
            l.erase(i);
            delete driv;
        }
    }

    DLLLOCAL DBIDriver* find_intern(const char* name) const {
        for (dbi_list_t::const_iterator i = l.begin(); i != l.end(); ++i) {
            if (!strcmp(name, (*i)->getName())) {
                return *i;
            }
        }

        return nullptr;
    }

    DLLLOCAL QoreListNode* getDriverList() const {
        if (l.empty()) {
            return nullptr;
        }

        QoreListNode* lst = new QoreListNode(stringTypeInfo);

        for (dbi_list_t::const_iterator i = l.begin(); i != l.end(); ++i) {
            lst->push(new QoreStringNode((*i)->getName()), nullptr);
        }

        return lst;
    }
};

DBIDriverList::DBIDriverList() : priv(new qore_dbi_dlist_private) {
}

DBIDriverList::~DBIDriverList() {
    delete priv;
}

DBIDriver* qore_dbi_driver_list_ops::find_internImpl(DBIDriverList* b, const char* name) {
    return b->priv->find_intern(name);
}

DBIDriver* DBIDriverList::find(const char* name) const {
    // try to load the driver if it doesn't exist
    // ignore any exceptions
    ExceptionSink xs;
    DBIDriver* d = find(name, &xs);
    xs.clear();
    return d;
}

DBIDriver* DBIDriverList::find(const char* name, ExceptionSink* xsink) const {
    // a string that cannot be a driver name, such as a datasource string or a path, is not looked up and not loaded as
    // a module, whose error would show it (qore#6961)
    if (!q_dbi_valid_driver_name(name)) {
        return nullptr;
    }
    DBIDriver* d = priv->find_intern(name);
    if (d) {
        return d;
    }

    const char* dbi_name = name;
    // try to load the driver if it doesn't exist
    // see if the module name differs from the DBI driver name
    strstrmap_t::iterator i = driver_mod_map.find(name);
    if (i != driver_mod_map.end()) {
        name = i->second.c_str();
    }
    if (MM.runTimeLoadModule(name, xsink)) {
        return nullptr;
    }

    return priv->find_intern(dbi_name);
}

DBIDriver* DBIDriverList::registerDriver(const char* name, const qore_dbi_method_list& methods, int caps) {
    assert(!priv->find_intern(name));

    DBIDriver* dd = new DBIDriver(new qore_dbi_private(name, *qore_dbi_mlist_private::get(methods), caps));
    priv->l.push_back(dd);
    return dd;
}

QoreListNode* qore_dbi_driver_list_ops::getDriverListImpl(DBIDriverList* b) {
    return b->priv->getDriverList();
}

void DBI_concat_numeric(QoreString* str, QoreValue v) {
    if (v.isNullOrNothing()) {
        str->concat("null");
        return;
    }

    qore_type_t t = v.getType();
    QoreStringValueHelper string_value(v);
    if (t == NT_FLOAT || (t == NT_STRING && strchr(string_value->c_str(), '.'))) {
        size_t offset = str->size();
        q_concat_float_printf(*str, "%g", v.getAsFloat());
        // issue 1556: external modules that call setlocale() can change
        // the decimal point character used here from '.' to ','
        // only search the double added, QoreString::sprintf() concatenates
        q_fix_decimal(str, offset);
        return;
    } else if (t == NT_NUMBER) {
        v.get<const QoreNumberNode>()->getStringRepresentation(*str);
        return;
    }
    str->sprintf("%lld", v.getAsBigInt());
}

int DBI_concat_string(QoreString* str, QoreValue v, ExceptionSink* xsink) {
    assert(xsink);
    if (v.isNullOrNothing()) {
        return 0;
    }

    QoreStringValueHelper tstr(v, str->getEncoding(), xsink);
    if (*xsink) {
        return -1;
    }

    str->concat(*tstr, xsink);
    return *xsink;
}

static char* check_datasource_chars(char* str, const char* chars) {
    char* p;
    char* str0 = str;
    while (true) {
        // get dbname
        p = strchrs(str0, chars);
        if (!p) {
            break;
        }
        // rule out invalid matches with a ':' with non-digits following
        if ((*p == ':') && !isdigit(*(p + 1))) {
            str0 = p + 1;
            continue;
        }
        break;
    }
    return p;
}

bool q_dbi_valid_driver_name(const char* name) {
    if (!name || !*name) {
        return false;
    }
    for (const char* p = name; *p; ++p) {
        // ASCII letters and digits only, independent of the locale
        unsigned char c = static_cast<unsigned char>(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

int q_dbi_raise_invalid_driver_name(ExceptionSink* xsink, const char* err) {
    assert(xsink);
    xsink->raiseException(err, "the DBI driver name is not valid: a driver name has only ASCII letters, digits, '_' "
        "and '-'; it is not shown, as it can be a datasource string with credentials (a datasource string is accepted "
        "only where a datasource string is expected, never as a driver name)");
    return -1;
}

// returns true if the host name has only characters that a host name or an IP address can have (qore#6988)
/** ASCII letters, digits, '.', '-', '_', and ':', '[' and ']' for an IPv6 address; a host with any other character
    (such as a control character, which could forge a line of a log, or the text of a datasource string that is not a
    host name) is not shown
*/
static bool q_ds_valid_host_name(const char* host, size_t len) {
    // a NUL character, which would end the host as a C string, is not valid either
    for (const char* p = host, *e = host + len; p < e; ++p) {
        // independent of the locale
        unsigned char c = static_cast<unsigned char>(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'
            || c == '_' || c == ':' || c == '[' || c == ']')) {
            return false;
        }
    }
    return true;
}

void q_ds_append_masked(QoreString& str, const char* driver, const char* host, int port) {
    q_ds_append_masked(str, driver, host, host ? strlen(host) : 0, port);
}

void q_ds_append_masked(QoreString& str, const char* driver, const char* host, size_t host_len, int port) {
    str.sprintf("%s:" QORE_DS_MASK "/" QORE_DS_MASK "@" QORE_DS_MASK,
        q_dbi_valid_driver_name(driver) ? driver : QORE_DS_MASK);
    if (host && host_len) {
        str.sprintf("%%%s", q_ds_valid_host_name(host, host_len) ? host : QORE_DS_MASK);
        if (port) {
            str.sprintf(":%d", port);
        }
    }
}

void q_ds_append_masked(QoreString& str, const Datasource& ds) {
    q_ds_append_masked(str, ds.getDriverName(), ds.getHostNameStr().c_str(), ds.getPort());
}

void q_ds_append_masked_string(QoreString& str, const char* ds) {
    const char* colon = ds ? strchr(ds, ':') : nullptr;
    if (colon && colon != ds) {
        std::string driver(ds, colon - ds);
        if (q_dbi_valid_driver_name(driver.c_str())) {
            str.sprintf("%s:" QORE_DS_MASK, driver.c_str());
            return;
        }
    }
    str.concat(QORE_DS_MASK);
}

// returns the port value of a datasource hash, or 0 if it has none that is valid
static int q_ds_hash_port(const QoreHashNode* h) {
    QoreValue v = h->getKeyValue("port");
    switch (v.getType()) {
        case NT_INT: {
            int64 port = v.getAsBigInt();
            return (port > 0 && port <= 65535) ? static_cast<int>(port) : 0;
        }
        case NT_STRING: {
            // the value can be an inline short string, which has no QoreStringNode
            QoreStringDataHelper str(v);
            assert(str);
            const char* p = str.c_str();
            if (!*p || str.size() > 5) {
                return 0;
            }
            int port = 0;
            for (; *p; ++p) {
                if (*p < '0' || *p > '9') {
                    return 0;
                }
                port = port * 10 + (*p - '0');
            }
            return port <= 65535 ? port : 0;
        }
        default:
            return 0;
    }
}

void q_ds_append_masked_hash(QoreString& str, const QoreHashNode* h) {
    q_ds_append_masked_flags(str, h, 0);
}

static QoreStringNode* q_ds_shown_option_value(const QoreValue v);

/* The option name rule (qore#7070, qore#8811): the name of an option can name a credential or a connection string or
   URL that can embed one if, without case:
   - it has a word of the list "anywhere" anywhere in it
   - the words of the name (see q_dbi_option_name_words()) joined without separators have an entry of the list
     "joined" in them
   - the last word of the name is an entry of the list "last-word"
   - a word of the name is <prefix><stem><suffix>, where the stem is an entry of the list "word", and the prefix and
     the suffix are each empty or an entry of the stem's lists "<stem>-prefix" and "<stem>-suffix"

   The words "key" and "auth" are matched as words or as the known compound forms of a word, as they are parts of
   other words (such as "keyspace", "monkey" and "author"); the word "conn" is matched in the names of connection
   strings and as the last word of a name, which names the value of the option, as a name such as "connect-timeout"
   names no connection string.  Each entry of the lists is needed: the test of the rule shows for each one that a name
   that must be masked is shown without it (see q_dbi_option_name_is_sensitive_without()).
*/
namespace {
struct QoreDbiOptNameSkip;

//! a list of the option name rule
struct QoreDbiOptNameList {
    //! the name of the list
    const char* name;
    //! the entries of the list, in lower case
    const char* const* entries;
    //! the number of entries
    size_t size;

    //! returns true if \a str is an entry of the list other than the entry that \a skip leaves out
    bool has(const std::string& str, const QoreDbiOptNameSkip& skip) const;

    //! returns true if entry \a i of the list is left out by \a skip
    bool skipped(size_t i, const QoreDbiOptNameSkip& skip) const;
};

//! the entry of a list of the option name rule that is left out, for the test of the rule
struct QoreDbiOptNameSkip {
    //! the list, or nullptr if no entry is left out
    const QoreDbiOptNameList* list = nullptr;
    //! the index of the entry in the list
    size_t index = 0;
};

bool QoreDbiOptNameList::skipped(size_t i, const QoreDbiOptNameSkip& skip) const {
    return skip.list == this && skip.index == i;
}

bool QoreDbiOptNameList::has(const std::string& str, const QoreDbiOptNameSkip& skip) const {
    for (size_t i = 0; i < size; ++i) {
        if (!skipped(i, skip) && str == entries[i]) {
            return true;
        }
    }
    return false;
}

// the words that make a name name a credential anywhere in it
const char* const q_dbi_optname_anywhere[] = {"pass", "pwd", "secret", "token", "cred", "url", "dsn"};
// the names of connection strings, in the words of a name joined without separators
const char* const q_dbi_optname_joined[] = {"conninfo", "connstr", "connectstring", "connectionstring"};
// the last words of a name that name a connection, whose value can be a connection string
const char* const q_dbi_optname_last_word[] = {"conn", "connection"};
// the stems of words that name a credential or a URI
const char* const q_dbi_optname_word[] = {"key", "auth", "uri"};
// the prefixes of "key" in a word: kinds of keys (ex: "apikey", "sslkey", "privatekey")
const char* const q_dbi_optname_key_prefix[] = {
    "access", "account", "aes", "api", "app", "client", "crypt", "data", "enc", "encrypt", "encryption", "gpg",
    "hmac", "host", "license", "master", "pgp", "priv", "private", "pub", "public", "root", "rsa", "server", "service",
    "session", "shared", "sign", "signing", "ssh", "ssl", "storage", "tls", "user",
};
// the suffixes of "key" in a word: forms that hold a key (ex: "keys", "keyfile", "keystore")
const char* const q_dbi_optname_key_suffix[] = {
    "chain", "data", "der", "file", "files", "material", "pair", "path", "pem", "ring", "s", "store", "str", "string",
    "tab", "text",
};
// the prefixes of "auth" in a word: kinds of authentication (ex: "oauth", "basicauth")
const char* const q_dbi_optname_auth_prefix[] = {
    "api", "app", "basic", "bearer", "client", "db", "digest", "gss", "http", "krb", "ntlm", "o", "proxy", "sasl",
    "user",
};
// the suffixes of "auth" in a word: forms of authentication and what holds it (ex: "authorization", "authkey")
const char* const q_dbi_optname_auth_suffix[] = {
    "cert", "code", "cookie", "data", "enticate", "entication", "file", "header", "info", "key", "n", "orisation",
    "orization", "ority", "s", "str", "string", "user", "z",
};

#define QORE_DBI_OPTNAME_LIST(name, a) {name, a, sizeof(a) / sizeof(a[0])}
const QoreDbiOptNameList q_dbi_optname_lists[] = {
    QORE_DBI_OPTNAME_LIST("anywhere", q_dbi_optname_anywhere),
    QORE_DBI_OPTNAME_LIST("joined", q_dbi_optname_joined),
    QORE_DBI_OPTNAME_LIST("last-word", q_dbi_optname_last_word),
    QORE_DBI_OPTNAME_LIST("word", q_dbi_optname_word),
    QORE_DBI_OPTNAME_LIST("key-prefix", q_dbi_optname_key_prefix),
    QORE_DBI_OPTNAME_LIST("key-suffix", q_dbi_optname_key_suffix),
    QORE_DBI_OPTNAME_LIST("auth-prefix", q_dbi_optname_auth_prefix),
    QORE_DBI_OPTNAME_LIST("auth-suffix", q_dbi_optname_auth_suffix),
};
#undef QORE_DBI_OPTNAME_LIST

// the indexes of the lists in q_dbi_optname_lists
enum QoreDbiOptNameListIndex : size_t {
    QDOL_ANYWHERE = 0,
    QDOL_JOINED,
    QDOL_LAST_WORD,
    QDOL_WORD,
    QDOL_KEY_PREFIX,
    QDOL_KEY_SUFFIX,
    QDOL_AUTH_PREFIX,
    QDOL_AUTH_SUFFIX,
    QDOL_COUNT,
};
static_assert(QDOL_COUNT == sizeof(q_dbi_optname_lists) / sizeof(q_dbi_optname_lists[0]),
    "every list of the option name rule has an index");

//! returns true if the ASCII character is a lower-case letter
bool q_dbi_optname_lower(char c) {
    return c >= 'a' && c <= 'z';
}

//! returns true if the ASCII character is an upper-case letter
bool q_dbi_optname_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

//! returns true if the ASCII character is a digit
bool q_dbi_optname_digit(char c) {
    return c >= '0' && c <= '9';
}

//! returns the words of an option name in lower case
/** Words are separated by every character other than an ASCII letter or digit, between a lower-case and an upper-case
    letter (so that "apiKey" is read as "api" and "key"), and between a letter and a digit (so that "oauth2" is read as
    "oauth" and "2")
*/
std::vector<std::string> q_dbi_option_name_words(const char* key) {
    std::vector<std::string> words;
    std::string word;
    char prev = '\0';
    for (const char* p = key; *p; ++p) {
        char c = *p;
        bool letter = q_dbi_optname_lower(c) || q_dbi_optname_upper(c);
        if (!letter && !q_dbi_optname_digit(c)) {
            if (!word.empty()) {
                words.push_back(std::move(word));
                word.clear();
            }
            prev = '\0';
            continue;
        }
        if (!word.empty() && ((q_dbi_optname_lower(prev) && q_dbi_optname_upper(c))
            || (q_dbi_optname_digit(prev) != q_dbi_optname_digit(c)))) {
            words.push_back(std::move(word));
            word.clear();
        }
        word += q_dbi_optname_upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
        prev = c;
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    return words;
}

//! returns true if the word is <prefix><stem><suffix>, with the prefix and the suffix each empty or in their lists
bool q_dbi_optname_stem_match(const std::string& word, const char* stem, const QoreDbiOptNameList* prefixes,
        const QoreDbiOptNameList* suffixes, const QoreDbiOptNameSkip& skip) {
    size_t len = strlen(stem);
    for (size_t pos = word.find(stem); pos != std::string::npos; pos = word.find(stem, pos + 1)) {
        std::string pre = word.substr(0, pos);
        std::string post = word.substr(pos + len);
        if ((pre.empty() || (prefixes && prefixes->has(pre, skip)))
            && (post.empty() || (suffixes && suffixes->has(post, skip)))) {
            return true;
        }
    }
    return false;
}

//! the option name rule; \a skip gives an entry of a list of the rule that is left out, for the test of the rule
bool q_dbi_option_name_rule(const char* key, const QoreDbiOptNameSkip& skip) {
    const QoreDbiOptNameList* lists = q_dbi_optname_lists;
    {
        const QoreDbiOptNameList& l = lists[QDOL_ANYWHERE];
        for (const char* p = key; *p; ++p) {
            for (size_t i = 0; i < l.size; ++i) {
                if (!l.skipped(i, skip) && !strncasecmp(p, l.entries[i], strlen(l.entries[i]))) {
                    return true;
                }
            }
        }
    }
    std::vector<std::string> words = q_dbi_option_name_words(key);
    if (words.empty()) {
        return false;
    }
    if (lists[QDOL_LAST_WORD].has(words.back(), skip)) {
        return true;
    }
    {
        std::string joined;
        for (const std::string& w : words) {
            joined += w;
        }
        const QoreDbiOptNameList& l = lists[QDOL_JOINED];
        for (size_t i = 0; i < l.size; ++i) {
            if (!l.skipped(i, skip) && joined.find(l.entries[i]) != std::string::npos) {
                return true;
            }
        }
    }
    const QoreDbiOptNameList& stems = lists[QDOL_WORD];
    for (size_t i = 0; i < stems.size; ++i) {
        if (stems.skipped(i, skip)) {
            continue;
        }
        const char* stem = stems.entries[i];
        const QoreDbiOptNameList* prefixes = nullptr;
        const QoreDbiOptNameList* suffixes = nullptr;
        if (!strcmp(stem, "key")) {
            prefixes = &lists[QDOL_KEY_PREFIX];
            suffixes = &lists[QDOL_KEY_SUFFIX];
        } else if (!strcmp(stem, "auth")) {
            prefixes = &lists[QDOL_AUTH_PREFIX];
            suffixes = &lists[QDOL_AUTH_SUFFIX];
        }
        for (const std::string& w : words) {
            if (q_dbi_optname_stem_match(w, stem, prefixes, suffixes, skip)) {
                return true;
            }
        }
    }
    return false;
}
}

// returns true if the name of an option can name a credential or a connection string or URL that can embed one (see
// the option name rule above); the value of such an option is masked whatever the driver declares (defense in depth
// against an option declared not sensitive by mistake; qore#7070, qore#8811)
bool q_dbi_option_name_is_sensitive(const char* key) {
    return q_dbi_option_name_rule(key, QoreDbiOptNameSkip());
}

int q_dbi_option_name_is_sensitive_without(const char* key, const char* list, const char* entry) {
    for (const QoreDbiOptNameList& l : q_dbi_optname_lists) {
        if (strcmp(l.name, list)) {
            continue;
        }
        for (size_t i = 0; i < l.size; ++i) {
            if (!strcmp(l.entries[i], entry)) {
                QoreDbiOptNameSkip skip;
                skip.list = &l;
                skip.index = i;
                return q_dbi_option_name_rule(key, skip) ? 1 : 0;
            }
        }
        break;
    }
    return -1;
}

QoreHashNode* q_dbi_option_name_rule_hash() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    for (const QoreDbiOptNameList& l : q_dbi_optname_lists) {
        ReferenceHolder<QoreListNode> entries(new QoreListNode(stringTypeInfo), nullptr);
        for (size_t i = 0; i < l.size; ++i) {
            entries->push(new QoreStringNode(l.entries[i]), nullptr);
        }
        rv->setKeyValue(l.name, entries.release(), nullptr);
    }
    return rv.release();
}

// returns the value of Qore's own pool option "min" or "max" to show, or nullptr if it is masked: these options are
// never given to a driver (DatasourcePool takes them as the pool's size), and a pool size is not a credential, so a
// non-negative integer, or a string of decimal digits, is shown whatever the driver; any other value of these options
// is masked (qore#7545)
static QoreStringNode* q_dbi_shown_pool_size_option(const QoreValue v) {
    if (v.getType() == NT_INT) {
        int64 i = v.getAsBigInt();
        if (i < 0) {
            return nullptr;
        }
        QoreStringNode* rv = new QoreStringNode;
        rv->sprintf(QLLD, i);
        return rv;
    }
    // the value can be an inline short string, which has no QoreStringNode: the helper holds its bytes either way, and
    // gives nullptr for a value that is not a string
    QoreStringDataHelper str(v);
    if (!str) {
        return nullptr;
    }
    // at most 18 digits: a value that cannot be an int64 pool size is masked
    size_t len = str.size();
    if (!len || len > 18) {
        return nullptr;
    }
    for (const char* p = str.c_str(), *e = p + len; p < e; ++p) {
        if (*p < '0' || *p > '9') {
            return nullptr;
        }
    }
    return new QoreStringNode(str.c_str());
}

// the one path for the value of a driver option in every masked form of a datasource (the safe URL, the masked hash,
// the options of a db:// connection's information and ping results, mask_datasource_options()): returns the value
// to show as a string, or nullptr if the value is masked: if the driver is not loaded (\a dd is nullptr), if the
// option cannot be shown (see qore_dbi_private::isOptionShowable(): also if its name can name a credential, see
// q_dbi_option_name_is_sensitive()), or if the value cannot be shown in a datasource
// string (see q_ds_shown_option_value()) (qore#7070); Qore's own pool options "min" and "max" have their own rule
// (see q_dbi_shown_pool_size_option(); qore#7545)
static QoreStringNode* q_dbi_shown_option(const qore_dbi_private* dd, const char* key, const QoreValue v) {
    // Qore's own pool options are shown by their own rule, whatever the driver (qore#7545)
    if (!strcmp(key, "min") || !strcmp(key, "max")) {
        return q_dbi_shown_pool_size_option(v);
    }
    if (!dd || !dd->isOptionShowable(key)) {
        return nullptr;
    }
    return q_ds_shown_option_value(v);
}

QoreHashNode* q_dbi_mask_options(const char* driver, const QoreHashNode* opts) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    if (!opts || opts->empty()) {
        return rv.release();
    }
    // the driver is looked up among the drivers already loaded only: masking never loads a module, which could fail
    // or be refused; fail-closed, every value is masked when the driver is not loaded (qore#7070)
    const qore_dbi_private* dd = nullptr;
    if (q_dbi_valid_driver_name(driver)) {
        DBIDriver* d = qore_dbi_driver_list_ops(DBI).find_intern(driver);
        if (d) {
            dd = qore_dbi_private::get(*d);
        }
    }
    ConstHashIterator i(opts);
    while (i.next()) {
        // the value of an option that the driver declares not sensitive is shown only as the masked forms of a
        // datasource show it: as a string, if it can be shown in a datasource string (see q_ds_masked_hash()); a value
        // such as a URL or a connection string with credentials, or a container, is masked as well
        QoreStringNode* val = q_dbi_shown_option(dd, i.getKey(), i.get());
        rv->setKeyValue(i.getKey(), val ? val : new QoreStringNode(QORE_DS_MASK), nullptr);
    }
    return rv.release();
}

// parses a datasource string for its masked description; returns the hash of its parts, or nullptr if it cannot be
// parsed or is ambiguous, with \a driver set to its driver name if it starts with a valid one; never raises an
// exception
static QoreHashNode* q_ds_parse_for_mask(const QoreString& ds, std::string& driver) {
    // the string is never shown, and an exception raised parsing it is not raised to the caller
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(q_parse_datasource_string(ds, &xsink), &xsink);
    if (xsink) {
        xsink.clear();
        // the text in the default encoding, as the driver name is looked for in ASCII
        TempEncodingHelper tmp(ds, QCS_DEFAULT, &xsink);
        if (xsink) {
            xsink.clear();
            return nullptr;
        }
        const char* p = tmp->c_str();
        const char* colon = strchr(p, ':');
        if (colon && colon != p) {
            std::string d(p, colon - p);
            if (q_dbi_valid_driver_name(d.c_str())) {
                driver = d;
            }
        }
        return nullptr;
    }
    // the option block is found from the last '{' of the string, so a '{' in the password can make the text after it,
    // with the real database name and host, the option block, and a part of the password the host; an option with
    // '@', which separates the credentials from the database name, makes the split ambiguous, so only the driver is
    // shown then (qore#6988)
    QoreValue opts = h->getKeyValue("options");
    if (opts.getType() == NT_HASH) {
        ConstHashIterator i(opts.get<const QoreHashNode>());
        while (i.next()) {
            QoreStringDataHelper val(i.get());
            if (strchr(i.getKey(), '@') || (val && memchr(val.c_str(), '@', val.size()))) {
                QoreStringDataHelper d(h->getKeyValue("type"));
                if (d && q_dbi_valid_driver_name(d.c_str())) {
                    driver = d.c_str();
                }
                return nullptr;
            }
        }
    }
    return h.release();
}

// appends the description of a string that is described by its driver name only
static void q_ds_append_driver_only(QoreString& str, const std::string& driver) {
    if (driver.empty()) {
        str.concat(QORE_DS_MASK);
    } else {
        str.sprintf("%s:" QORE_DS_MASK, driver.c_str());
    }
}

void q_ds_append_masked_string_desc(QoreString& str, const QoreString& ds) {
    q_ds_append_masked_string_flags(str, ds, 0);
}

void q_ds_append_masked_string_flags(QoreString& str, const QoreString& ds, unsigned flags) {
    std::string driver;
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(q_ds_parse_for_mask(ds, driver), &xsink);
    if (!h) {
        q_ds_append_driver_only(str, driver);
        return;
    }
    q_ds_append_masked_flags(str, *h, flags);
}

QoreHashNode* q_ds_masked_string_hash(const QoreString& ds, unsigned flags) {
    std::string driver;
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> h(q_ds_parse_for_mask(ds, driver), &xsink);
    if (!h) {
        QoreHashNode* rv = new QoreHashNode(autoTypeInfo);
        rv->setKeyValue("type", new QoreStringNode(driver.empty() ? QORE_DS_MASK : driver.c_str()), nullptr);
        return rv;
    }
    return q_ds_masked_hash(*h, flags);
}

// returns true if the database name can be shown: it is not empty and has no control character, which could forge a
// line of a log, and no NUL character (qore#7017)
/* the name is shown only if it is valid UTF-8 and has no character that could make it more than a database name
   (qore#7017):
   - no control character (C0, DEL or C1), which could forge a line of a log, and no bidirectional formatting
     character, which could make it display as other text
   - none of the separators of a datasource string ("@", "%", "{", "}", "(", ")"), which would make the description
     show another host or options than the datasource's
   - no "=" or ";" and no "://": a database name can be a connection string of its own (ex: a PostgreSQL conninfo
     string such as "host=h user=u password=p dbname=d", a URI, or an ODBC string with "PWD="), with credentials
*/
static bool q_ds_valid_db_name(const char* db, size_t len) {
    if (!len) {
        return false;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(db);
    const unsigned char* e = p + len;
    while (p < e) {
        unsigned c = *p;
        unsigned cp;
        size_t n;
        if (c < 0x80) {
            cp = c;
            n = 1;
        } else if ((c & 0xe0) == 0xc0) {
            cp = c & 0x1f;
            n = 2;
        } else if ((c & 0xf0) == 0xe0) {
            cp = c & 0x0f;
            n = 3;
        } else if ((c & 0xf8) == 0xf0) {
            cp = c & 0x07;
            n = 4;
        } else {
            return false;
        }
        if (static_cast<size_t>(e - p) < n) {
            return false;
        }
        for (size_t i = 1; i < n; ++i) {
            if ((p[i] & 0xc0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (p[i] & 0x3f);
        }
        // overlong forms, surrogates and values above U+10FFFF are not valid UTF-8
        if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10ffff))
            || (cp >= 0xd800 && cp <= 0xdfff)) {
            return false;
        }
        if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f)
            || cp == 0x061c || cp == 0x200e || cp == 0x200f || (cp >= 0x202a && cp <= 0x202e)
            || (cp >= 0x2066 && cp <= 0x2069)) {
            return false;
        }
        switch (cp) {
            case '@': case '%': case '{': case '}': case '(': case ')': case '=': case ';':
                return false;
            case ':':
                if (static_cast<size_t>(e - p) >= 3 && p[1] == '/' && p[2] == '/') {
                    return false;
                }
                break;
        }
        p += n;
    }
    return true;
}

// returns the database name of a datasource hash in UTF-8 if it can be shown (see q_ds_valid_db_name()), or nullptr
static QoreStringNode* q_ds_shown_db_name(const QoreValue v) {
    QoreStringDataHelper db(v);
    if (!db || db.empty()) {
        return nullptr;
    }
    // the value can be in any encoding: it is checked and shown in UTF-8
    ExceptionSink xsink;
    QoreString str(db.c_str(), db.size(), db.getEncoding());
    TempEncodingHelper utf8(str, QCS_UTF8, &xsink);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    if (!q_ds_valid_db_name(utf8->c_str(), utf8->size())) {
        return nullptr;
    }
    return new QoreStringNode(utf8->c_str(), utf8->size(), QCS_UTF8);
}

// returns true if the name has only ASCII letters, digits, '_', '-' and '.': an encoding or an option name that can be
// shown (qore#7017)
static bool q_ds_valid_name(const char* name, size_t len) {
    if (!len) {
        return false;
    }
    for (const char* p = name, *e = name + len; p < e; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'
            || c == '.')) {
            return false;
        }
    }
    return true;
}

// returns the string form of the value of an option for a masked datasource, if it can be shown in a datasource string:
// a string, an integer, a floating-point number, an arbitrary-precision number or a boolean whose string form has only
// printable ASCII characters, none of the separators of a datasource string or of its option block (@ % { } ( ) , =),
// no ";" and no "://"; nullptr otherwise, then the value is masked (fail-closed; qore#7070)
static QoreStringNode* q_ds_shown_option_value(const QoreValue v) {
    switch (v.getType()) {
        case NT_STRING:
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_BOOLEAN:
            break;
        default:
            return nullptr;
    }
    QoreStringValueHelper str(v);
    // a string in an encoding that is not ASCII-compatible has bytes that are not printable ASCII and is masked
    for (const char* p = str->c_str(), *e = p + str->size(); p < e; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e || strchr("@%{}(),=;", c)) {
            return nullptr;
        }
    }
    if (strstr(str->c_str(), "://")) {
        return nullptr;
    }
    return new QoreStringNode(str->c_str());
}

QoreHashNode* q_ds_masked_hash(const QoreHashNode* h, unsigned flags) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    // the values can be inline short strings, which have no QoreStringNode; the helpers hold their bytes, and a value
    // that is not a string gives nullptr
    QoreStringDataHelper type(h ? h->getKeyValue("type") : QoreValue());
    rv->setKeyValue("type", new QoreStringNode(type && q_dbi_valid_driver_name(type.c_str()) ? type.c_str()
        : QORE_DS_MASK), nullptr);
    rv->setKeyValue("user", new QoreStringNode(QORE_DS_MASK), nullptr);
    // the driver is looked up among the drivers already loaded only, and only for the forms that show more than the
    // masked description: masking never loads a module
    const qore_dbi_private* dd = nullptr;
    if ((flags & (QDS_MASK_SHOW_DB | QDS_MASK_SHOW_OPTIONS)) && type && q_dbi_valid_driver_name(type.c_str())) {
        DBIDriver* d = qore_dbi_driver_list_ops(DBI).find_intern(type.c_str());
        if (d) {
            dd = qore_dbi_private::get(*d);
        }
    }
    {
        // the database name of a loaded driver that declares that its database name can hold credentials
        // (DBI_CAP_SENSITIVE_DBNAME) is always masked; otherwise it is shown only under the rule of
        // q_ds_valid_db_name() (qore#7275); the capability of a driver that is not loaded is not known, so the rule
        // alone decides then
        QoreStringNode* db = (flags & QDS_MASK_SHOW_DB) && h && !(dd && (dd->getCaps() & DBI_CAP_SENSITIVE_DBNAME))
            ? q_ds_shown_db_name(h->getKeyValue("db")) : nullptr;
        rv->setKeyValue("db", db ? db : new QoreStringNode(QORE_DS_MASK), nullptr);
    }
    if (!h) {
        return rv.release();
    }
    if (flags & QDS_MASK_SHOW_OPTIONS) {
        QoreStringDataHelper charset(h->getKeyValue("charset"));
        if (charset && charset.size()) {
            rv->setKeyValue("charset", new QoreStringNode(q_ds_valid_name(charset.c_str(), charset.size())
                ? charset.c_str() : QORE_DS_MASK), nullptr);
        }
    }
    QoreStringDataHelper host(h->getKeyValue("host"));
    if (host && host.size()) {
        rv->setKeyValue("host", new QoreStringNode(q_ds_valid_host_name(host.c_str(), host.size()) ? host.c_str()
            : QORE_DS_MASK), nullptr);
        int port = q_ds_hash_port(h);
        if (port) {
            rv->setKeyValue("port", port, nullptr);
        }
    }
    if (flags & QDS_MASK_SHOW_OPTIONS) {
        QoreValue opts = h->getKeyValue("options");
        if (opts.getType() == NT_HASH && !opts.get<const QoreHashNode>()->empty()) {
            // the value of an option is shown only if the driver is already loaded and declares the option without
            // declaring it sensitive (QDBI_OPT_SENSITIVE), and if the value can be shown in a datasource string;
            // every other value is masked: an option of a driver that is not loaded, that the driver does not declare
            // (a defensive backstop: the library refuses to set such an option) or that it declares sensitive
            // (qore#7070);
            // the driver is never loaded here
            ReferenceHolder<QoreHashNode> oh(new QoreHashNode(autoTypeInfo), nullptr);
            bool valid = true;
            ConstHashIterator i(opts.get<const QoreHashNode>());
            while (i.next()) {
                const char* key = i.getKey();
                if (!q_ds_valid_name(key, strlen(key))) {
                    valid = false;
                    break;
                }
                QoreStringNode* val = q_dbi_shown_option(dd, key, i.get());
                oh->setKeyValue(key, val ? val : new QoreStringNode(QORE_DS_MASK), nullptr);
            }
            if (valid) {
                rv->setKeyValue("options", oh.release(), nullptr);
            } else {
                rv->setKeyValue("options", new QoreStringNode(QORE_DS_MASK), nullptr);
            }
        }
    }
    return rv.release();
}

int q_ds_mask_flags(const QoreHashNode* opts, unsigned& flags, ExceptionSink* xsink) {
    flags = 0;
    if (!opts) {
        return 0;
    }
    ConstHashIterator i(opts);
    while (i.next()) {
        const char* key = i.getKey();
        unsigned flag;
        if (!strcmp(key, "show_db")) {
            flag = QDS_MASK_SHOW_DB;
        } else if (!strcmp(key, "show_options")) {
            flag = QDS_MASK_SHOW_OPTIONS;
        } else {
            xsink->raiseException("DATASOURCE-MASK-ERROR", "unknown option for the masked form of a datasource; the "
                "options are \"show_db\" and \"show_options\"");
            return -1;
        }
        if (i.get().getAsBool()) {
            flags |= flag;
        }
    }
    return 0;
}

void q_ds_append_masked_flags(QoreString& str, const QoreHashNode* h, unsigned flags) {
    ReferenceHolder<QoreHashNode> m(q_ds_masked_hash(h, flags), nullptr);
    // every value of the masked hash is a string that can be shown, or an int (the port)
    QoreStringDataHelper type(m->getKeyValue("type"));
    QoreStringDataHelper db(m->getKeyValue("db"));
    str.sprintf("%s:" QORE_DS_MASK "/" QORE_DS_MASK "@%s", type.c_str(), db.c_str());
    QoreStringDataHelper charset(m->getKeyValue("charset"));
    if (charset) {
        str.sprintf("(%s)", charset.c_str());
    }
    QoreStringDataHelper host(m->getKeyValue("host"));
    if (host) {
        str.sprintf("%%%s", host.c_str());
        QoreValue port = m->getKeyValue("port");
        if (port.getType() == NT_INT) {
            str.sprintf(":%lld", port.getAsBigInt());
        }
    }
    QoreValue opts = m->getKeyValue("options");
    if (opts.getType() == NT_HASH) {
        str.concat('{');
        ConstHashIterator i(opts.get<const QoreHashNode>());
        bool first = true;
        while (i.next()) {
            if (!first) {
                str.concat(',');
            }
            first = false;
            // each value is QORE_DS_MASK or a string that can be shown (see q_ds_masked_hash())
            QoreStringDataHelper val(i.get());
            str.sprintf("%s=%s", i.getKey(), val ? val.c_str() : QORE_DS_MASK);
        }
        str.concat('}');
    } else if (!opts.isNothing()) {
        str.concat("{" QORE_DS_MASK "}");
    }
}

/*
  parseDatasource()
  parses strings of the form: driver:user/pass@db(encoding)%host:post{option1,option2=value}
  everything except "@db" is optional
*/
QoreHashNode* parseDatasource(const char* ds, ExceptionSink* xsink) {
    static const char* DATASOURCE_PARSE_ERROR = "DATASOURCE-PARSE-ERROR";

    if (!ds || !ds[0]) {
        xsink->raiseException(DATASOURCE_PARSE_ERROR, "empty text passed to parseDatasource()");
        return nullptr;
    }

    // the string is never shown in an exception, as it can contain a user name, a password and a database name; only
    // its driver name is shown (qore#6961)
    auto parse_error = [ds, xsink](const char* fmt, const char* arg = nullptr) -> QoreHashNode* {
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);
        desc->sprintf(fmt, arg);
        desc->concat(" in datasource string '");
        q_ds_append_masked_string(**desc, ds);
        desc->concat('\'');
        xsink->raiseException(DATASOURCE_PARSE_ERROR, desc.release());
        return nullptr;
    };

    QoreStringNode* driver = nullptr;
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    // use a QoreString to create a temporary buffer
    QoreString tmp(ds);
    tmp.trim();
    char* str = const_cast<char*>(tmp.c_str());

    // first remove the option substring from the string, if any
    if (tmp.size() > 2 && tmp[tmp.size() - 1] == '}') {
        char* p = strrchr(str, '{');
        if (p) {
            // remove } char from final string
            tmp.terminate(tmp.size() - 1);
            // terminate the string before the option string
            tmp.terminate(p - str);
            ++p;
            // parse option hash
            ReferenceHolder<QoreHashNode> opt(new QoreHashNode(autoTypeInfo), xsink);

            while (true) {
                if (!*p) {
                    break;
                }
                char* eq = strchr(p, '=');
                char* oend = strchr(p, ',');
                size_t len = 0;
                // if there is only an option left with no more options and no value
                if (!eq && !oend) {
                    opt->setKeyValue(p, true, xsink);
                    p += strlen(p);
                } else {
                    // if there is more than one option and the next option to be parsed has no value
                    if (oend && (!eq || oend < eq)) {
                        len = oend - p;
                        QoreString tmp(p, len);
                        opt->setKeyValue(tmp.c_str(), true, nullptr);
                        p += len;
                    } else {
                        // here we must have an equals sign
                        assert(eq);
                        if (eq == p) {
                            return parse_error("missing value after '=' in option specification");
                        }
                        *eq = '\0';
                        ++eq;
                        len = oend ? oend - eq : strlen(eq);
                        if (opt->existsKey(p)) {
                            // the option name is not shown either, as it is text of the string (qore#6961)
                            return parse_error("an option is repeated in the option specification");
                        }

                        QoreString key(p);
                        key.trim();

                        QoreString value(eq, len);
                        value.trim();

                        opt->setKeyValue(key.c_str(), new QoreStringNode(value), nullptr);

                        p = eq + len;
                    }
                }
                if (oend) {
                    ++p;
                }
            }

            // the option block is found from the last '{', so a '{' in a password can make a part of the password
            // and the database name an option; an option name never has '@', which separates the credentials from
            // the database name, so such a string is refused, and its option names are not shown, as they can be a
            // part of a password (qore#6988)
            ConstHashIterator oi(*opt);
            while (oi.next()) {
                if (strchr(oi.getKey(), '@')) {
                    return parse_error("an option name in the option specification has '@'; a password with '{' can "
                        "be given in a datasource hash");
                }
            }

            h->setKeyValue("options", opt.release(), nullptr);
        }
    }

    char* p = strchr(str, ':');
    // make sure this is the driver name and not the port at the end
    if (p) {
        *p = '\0';
        if (strchrs(str, "@/%")) {
            // this is the port at the end, so skip it
            *p = ':';
        } else {
            driver = new QoreStringNode(str);
            h->setKeyValue("type", driver, nullptr);
            str = p + 1;
        }
    }

    bool has_pass = false;
    p = strchr(str, '/');
    // make sure this is not the start of a path for an in-memory DB with no username and password
    if (p) {
        if ((*str == '@') && ((p == (str + 1)) || (*(str + 1) && (p == (str + 2)) && (*(p - 1) == '.')))) {
            p = nullptr;
        // make sure this is not a path in an option
        } else if (strchr(p + 1, '}')) {
            *p = '\0';
            const char* p0 = strchr(str, '{');
            *p = '/';
            if (p0) {
                p = nullptr;
            }
        }
    }
    if (p) {
        *p = '\0';
        if (*str) {
            h->setKeyValue("user", new QoreStringNode(str), nullptr);
        }
        str = p + 1;
        has_pass = true;
    }

    // take last '@' sign in string in case there's one in the password
    p = strrchr(str, '@');
    if (!p) {
        return parse_error("missing database name delimited by '@'");
    }

    *p = '\0';
    if (p != str) {
        if (has_pass) {
            h->setKeyValue("pass", new QoreStringNode(str), nullptr);
        } else {
            h->setKeyValue("user", new QoreStringNode(str), nullptr);
        }
    }
    str = p + 1;

    char* db = str;
    p = strchr(str, '(');
    if (p) {
        char* end = strchr(p, ')');
        if (!end) {
            return parse_error("missing closing parenthesis in charset specification");
        }
        *p = '\0';  // terminate for db
        *end = '\0';  // terminate charset
        p++;
        h->setKeyValue("charset", new QoreStringNode(p), nullptr);
        str = end + 1;
    }

    // get db name
    p = check_datasource_chars(str, "%:");
    if (!p) {
        h->setKeyValue("db", new QoreStringNode(db), nullptr);
    } else {
        char tok = *p;
        *p = '\0';

        h->setKeyValue("db", new QoreStringNode(db), nullptr);
        str = p + 1;

        if (tok == '%') {
            const char* hstr = str;
            tok = '\0';
            if (*str == '[') {
                // an IPv6 address in brackets, which has colons of its own (issue #6997)
                p = strchr(str, ']');
                if (!p || p == str + 1) {
                    return parse_error("missing IPv6 address or closing ']' after '%%['");
                }
                *p = '\0';
                hstr = str + 1;
                str = p + 1;
                if (*str == ':') {
                    tok = ':';
                    ++str;
                }
            } else {
                // the first ':' after the host gives the port (issue #6997)
                p = strchr(str, ':');
                if ((p == str) || !*str) {
                    return parse_error("missing hostname string after '%%' delimeter");
                }
                if (p) {
                    tok = ':';
                    *p = '\0';
                    str = p + 1;
                } else {
                    str += strlen(str);
                }
            }

            h->setKeyValue("host", new QoreStringNode(hstr), nullptr);
        }

        if (tok == ':') {
            // a port is a number from 1 to 65535: a port that is 0 (which the Datasource API takes as the default
            // port), larger, negative or not a number is an error (issue #6997)
            char* pstr = str;
            while (isdigit(*pstr)) {
                ++pstr;
            }
            if (*pstr) {
                return parse_error("invalid characters present in port number");
            }
            int port = 0;
            if (pstr - str <= 5) {
                port = atoi(str);
            }
            if (port < 1 || port > 65535) {
                return parse_error("invalid port number (the port must be from 1 to 65535)");
            }
            h->setKeyValue("port", port, nullptr);
            str = pstr;
        }

        if (*str) {
            return parse_error("unrecognized characters at end of datasource definition");
        }
    }

    return h.release();
}

QoreStringNode* makeConfigString(const QoreHashNode* h, ExceptionSink* xsink) {
    // "type" key is required
    QoreValue type_val = h->getKeyValue("type");
    QoreStringValueHelper type_str(type_val);
    if (type_val.isNullOrNothing() || (type_val.getType() == NT_STRING
        && !type_str->size())) {
        xsink->raiseException("MAKE-DATASOURCE-STRING-ERROR",
            "missing or empty 'type' key in datasource configuration hash");
        return nullptr;
    }
    if (type_val.getType() != NT_STRING) {
        xsink->raiseException("MAKE-DATASOURCE-STRING-ERROR",
            "'type' key must be a string; got type '%s'", type_val.getTypeName());
        return nullptr;
    }

    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(type_str->c_str()));
    str->concat(':');

    // user
    QoreValue user_val = h->getKeyValue("user");
    QoreStringValueHelper user_str(user_val);
    if (!user_val.isNullOrNothing() && user_val.getType() == NT_STRING
        && user_str->size()) {
        str->concat(user_str->c_str());
    }

    // password
    QoreValue pass_val = h->getKeyValue("pass");
    QoreStringValueHelper pass_str(pass_val);
    if (!pass_val.isNullOrNothing() && pass_val.getType() == NT_STRING
        && pass_str->size()) {
        str->concat('/');
        str->concat(pass_str->c_str());
    }

    // '@' is always present
    str->concat('@');

    // db
    QoreValue db_val = h->getKeyValue("db");
    QoreStringValueHelper db_str(db_val);
    if (!db_val.isNullOrNothing() && db_val.getType() == NT_STRING
        && db_str->size()) {
        str->concat(db_str->c_str());
    }

    // charset
    QoreValue charset_val = h->getKeyValue("charset");
    QoreStringValueHelper charset_str(charset_val);
    if (!charset_val.isNullOrNothing() && charset_val.getType() == NT_STRING
        && charset_str->size()) {
        str->sprintf("(%s)", charset_str->c_str());
    }

    // host
    bool has_host = false;
    QoreValue host_val = h->getKeyValue("host");
    QoreStringValueHelper host_str(host_val);
    if (!host_val.isNullOrNothing() && host_val.getType() == NT_STRING
        && host_str->size()) {
        // an IPv6 address has colons of its own: it is given in brackets, as parse_datasource() expects it (issue #6997)
        if (strchr(host_str->c_str(), ':') && host_str->c_str()[0] != '[') {
            str->sprintf("%%[%s]", host_str->c_str());
        } else {
            str->sprintf("%%%s", host_str->c_str());
        }
        has_host = true;
    }

    // port (only emitted if host is also present, since the parser expects %host:port)
    if (has_host) {
        QoreValue port_val = h->getKeyValue("port");
        if (!port_val.isNullOrNothing()) {
            int64 port = port_val.getAsBigInt();
            if (port) {
                str->sprintf(":%lld", port);
            }
        }
    }

    // options
    QoreValue opts_val = h->getKeyValue("options");
    if (!opts_val.isNullOrNothing() && opts_val.getType() == NT_HASH) {
        const QoreHashNode* opts = opts_val.get<const QoreHashNode>();
        bool has_options = false;
        ConstHashIterator hi(*opts);
        while (hi.next()) {
            QoreValue v = hi.get();
            if (v.isNullOrNothing() || (v.getType() == NT_BOOLEAN && !v.getAsBool())) {
                continue;
            }

            if (has_options) {
                str->concat(',');
            } else {
                str->concat('{');
                has_options = true;
            }
            str->concat(hi.getKey());
            if (v.getType() == NT_BOOLEAN && v.getAsBool()) {
                continue;
            }

            QoreStringValueHelper sv(v);
            str->sprintf("=%s", sv->c_str());
        }
        if (has_options) {
            str->concat('}');
        }
    }

    return str.release();
}
