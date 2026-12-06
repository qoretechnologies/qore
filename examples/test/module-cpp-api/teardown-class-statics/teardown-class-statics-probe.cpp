/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    teardown-class-statics-probe.cpp

    Probe shared library linked against libqore for qore#8518: exercises libqore's converted class
    static data members both during normal execution and from an atexit() handler that runs AFTER
    libqore's static destructors.

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include <qore/Qore.h>
#include <qore/ParseOptionMap.h>
#include <qore/QoreEncoding.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/QoreProgram.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static QoreHttpClientObject* g_atexit_client = nullptr;
static const QoreEncoding* g_init_utf8 = nullptr;
static const QoreEncoding* g_init_latin1 = nullptr;

static constexpr int kMinSection = 1;
static constexpr int kMaxSection = 5;

// Returns 0 on success (only_section == 0 means all sections enabled, 1..5 means only that section),
// or a non-zero error code if QORE_TEARDOWN_ONLY_SECTION is set to an invalid value.
static int parse_only_section(const char* phase, int& only_section) {
    only_section = 0;
    const char* only = getenv("QORE_TEARDOWN_ONLY_SECTION");
    if (!only || !*only) {
        return 0;
    }
    errno = 0;
    char* end = nullptr;
    long val = strtol(only, &end, 10);
    if (errno != 0 || end == only || *end != '\0' || val < kMinSection || val > kMaxSection) {
        fprintf(stderr, "[%s] FAIL: invalid QORE_TEARDOWN_ONLY_SECTION='%s' (expected %d-%d)\n",
            phase, only, kMinSection, kMaxSection);
        return 20;
    }
    only_section = static_cast<int>(val);
    return 0;
}

static int check_all(const char* phase, bool after_cleanup) {
    int only_section = 0;
    if (int rc = parse_only_section(phase, only_section)) {
        return rc;
    }

    // 1. ParseOptionMap::map & ParseOptionMap::rmap
    if (!only_section || only_section == 1) {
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
    }

    // 2. QoreEncodingManager::emap, amap, mutex & ~QoreEncodingManager()
    if (!only_section || only_section == 2) {
        const QoreEncoding* utf8 = QEM.findCreate("UTF-8");
        const QoreEncoding* latin1 = QEM.findCreate("ISO-8859-1");
        if (!utf8 || !latin1) {
            fprintf(stderr, "[%s] FAIL: QEM.findCreate() returned null\n", phase);
            return 12;
        }
        if (!after_cleanup) {
            g_init_utf8 = utf8;
            g_init_latin1 = latin1;
        } else {
            if (utf8 != g_init_utf8) {
                fprintf(stderr, "[%s] FAIL: QEM.findCreate(\"UTF-8\") returned %p != init %p\n",
                    phase, (const void*)utf8, (const void*)g_init_utf8);
                return 13;
            }
            if (!utf8->isMultiByte() || utf8->getMaxCharWidth() != 4) {
                fprintf(stderr, "[%s] FAIL: UTF-8 encoding corrupted (isMultiByte=%d, maxWidth=%u)\n",
                    phase, (int)utf8->isMultiByte(), utf8->getMaxCharWidth());
                return 14;
            }
            if (latin1 != g_init_latin1) {
                fprintf(stderr, "[%s] FAIL: QEM.findCreate(\"ISO-8859-1\") returned %p != init %p\n",
                    phase, (const void*)latin1, (const void*)g_init_latin1);
                return 15;
            }
        }
    }

    // 3. qore_httpclient_priv::static_default_headers & pct_encoding_map
    if (!only_section || only_section == 3) {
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
            return 16;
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
            return 17;
        }

        // Exercises qore_httpclient_priv::pct_encoding_map.find() via setEncodeChar() for both a char
        // already in pct_encoding_map (' ') and a char not in it ('@').
        ReferenceHolder<QoreHashNode> opts(new QoreHashNode(autoTypeInfo), &xsink);
        opts->setKeyValue("encode_chars", new QoreStringNode(" @"), &xsink);
        int opt_rc = client->setOptions(*opts, &xsink);
        if (opt_rc || xsink) {
            fprintf(stderr, "[%s] FAIL: QoreHttpClientObject::setOptions(encode_chars) failed (rc=%d)\n",
                phase, opt_rc);
            xsink.clear();
            if (!after_cleanup) {
                client->deref(&xsink);
            } else {
                g_atexit_client = client;
            }
            return 18;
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
    if (!only_section || only_section == 4) {
        ExceptionSink xsink;
        QoreBreakpoint* bkpt = new QoreBreakpoint();
        unsigned bkpt_id = bkpt->getBreakpointId();
        QoreBreakpoint* resolved = QoreBreakpoint::resolveBreakpointId(bkpt_id);
        if (resolved != bkpt) {
            fprintf(stderr, "[%s] FAIL: QoreBreakpoint::resolveBreakpointId(%u) returned %p != %p\n",
                phase, bkpt_id, (void*)resolved, (void*)bkpt);
            bkpt->deref(&xsink);
            return 19;
        }
        bkpt->deref(&xsink);
    }

    // 5. the reference type cached in a builtin type, which outlives the reference types that the cleanup deletes
    // (qore_get_complex_reference_type() returns it without a lookup)
    if (!only_section || only_section == 5) {
        const struct {
            const QoreTypeInfo* value_type;
            const char* name;
        } refs[] = {
            {bigIntTypeInfo, "reference<int>"},
            {stringTypeInfo, "reference<string>"},
        };
        for (const auto& r : refs) {
            const QoreTypeInfo* ti = qore_get_complex_reference_type(r.value_type);
            const char* name = ti ? typeInfoGetName(ti) : nullptr;
            if (!name || strcmp(name, r.name) != 0) {
                fprintf(stderr, "[%s] FAIL: qore_get_complex_reference_type() returned %s, expected %s\n", phase,
                    name ? name : "(null)", r.name);
                return 21;
            }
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
