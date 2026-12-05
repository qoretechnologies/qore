/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    teardown-class-statics-probe.cpp

    Probe shared library linked against libqore for qore#8518: exercises libqore's class static data
    members both during normal execution and from an atexit() handler that runs AFTER libqore's
    static destructors.

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include <qore/Qore.h>
#include <qore/ParseOptionMap.h>
#include <qore/QoreEncoding.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/QoreProgram.h>
#include <qore/QoreSandboxManager.h>

#include <cstdio>
#include <cstring>

static QoreHttpClientObject* g_atexit_client = nullptr;

static int check_all(const char* phase, bool after_cleanup) {
    // 1. ParseOptionMap::map & ParseOptionMap::rmap
    QoreParseOptions po = ParseOptionMap::find_code("strict-args");
    if (po != PO_STRICT_ARGS) {
        fprintf(stderr, "[%s] FAIL: ParseOptionMap::find_code(\"strict-args\") returned unexpected value\n", phase);
        return 10;
    }
    const char* po_name = ParseOptionMap::find_name(PO_STRICT_ARGS);
    if (!po_name || strcmp(po_name, "strict-args") != 0) {
        fprintf(stderr, "[%s] FAIL: ParseOptionMap::find_name(PO_STRICT_ARGS) returned %s\n", phase,
            po_name ? po_name : "(null)");
        return 11;
    }

    // 2. QoreEncodingManager::emap, amap, mutex
    const QoreEncoding* utf8 = QEM.findCreate("UTF-8");
    const QoreEncoding* latin1 = QEM.findCreate("ISO-8859-1");
    if (!utf8 || !latin1) {
        fprintf(stderr, "[%s] FAIL: QEM.findCreate() returned null\n", phase);
        return 12;
    }

    // 3. qore_httpclient_priv::static_default_headers & pct_encoding_map
    {
        ExceptionSink xsink;
        QoreHttpClientObject* client = new QoreHttpClientObject();
        QoreHashNode* hdrs = client->getDefaultHeaders();
        if (!hdrs) {
            fprintf(stderr, "[%s] FAIL: QoreHttpClientObject::getDefaultHeaders() returned null\n", phase);
            if (!after_cleanup) {
                client->deref(&xsink);
            } else {
                g_atexit_client = client;
            }
            return 13;
        }
        bool has_ua = hdrs->existsKey("User-Agent");
        bool has_ae = hdrs->existsKey("Accept-Encoding");
        hdrs->deref(&xsink);
        if (!has_ua || !has_ae) {
            fprintf(stderr, "[%s] FAIL: static_default_headers missing User-Agent(%d) or Accept-Encoding(%d)\n",
                phase, (int)has_ua, (int)has_ae);
            if (!after_cleanup) {
                client->deref(&xsink);
            } else {
                g_atexit_client = client;
            }
            return 14;
        }
        if (!after_cleanup) {
            client->deref(&xsink);
        } else {
            // QoreHttpClientObject::deref() touches AsyncIoController, which qore_cleanup() already tore down;
            // keep reachable for clean leak-check accounting at process exit.
            g_atexit_client = client;
        }
    }

    // 4. QoreBreakpoint::lck_breakpoint & breakpointList
    {
        ExceptionSink xsink;
        QoreBreakpoint* bkpt = new QoreBreakpoint();
        unsigned bkpt_id = bkpt->getBreakpointId();
        QoreBreakpoint* resolved = QoreBreakpoint::resolveBreakpointId(bkpt_id);
        if (resolved != bkpt) {
            fprintf(stderr, "[%s] FAIL: QoreBreakpoint::resolveBreakpointId(%u) returned %p != %p\n",
                phase, bkpt_id, (void*)resolved, (void*)bkpt);
            bkpt->deref(&xsink);
            return 18;
        }
        bkpt->deref(&xsink);
    }

    // 5. QoreSandboxComposition::MixedIsolationDomain (via SandboxManager isolation domain)
    {
        ExceptionSink xsink;
        QoreSandboxManager sm1;
        QoreSandboxManager sm2;
        sm1.setIsolationDomain("domain-a", &xsink);
        sm2.setIsolationDomain("domain-b", &xsink);
        if (xsink || sm1.getIsolationDomain() != "domain-a" || sm2.getIsolationDomain() != "domain-b") {
            fprintf(stderr, "[%s] FAIL: QoreSandboxManager::getIsolationDomain() mismatch\n", phase);
            xsink.clear();
            return 21;
        }
    }

    return 0;
}

extern "C" DLLEXPORT int teardown_class_statics_init() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int rc = check_all("init", false);
    qore_cleanup();
    return rc;
}

extern "C" DLLEXPORT int teardown_class_statics_check() {
    return check_all("atexit", true);
}
