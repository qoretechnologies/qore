/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    teardown-class-statics-probe.cpp

    Probe shared library linked against libqore for qore#8518: exercises all of libqore's converted
    class static data members (and their fork handlers) both during normal execution and from an
    atexit() handler that runs AFTER libqore's static destructors.

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include <qore/Qore.h>
#include <qore/ModuleManager.h>
#include <qore/ParseOptionMap.h>
#include <qore/QoreEncoding.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/QoreProgram.h>
#include <qore/QoreSandboxManager.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static QoreHttpClientObject* g_atexit_client = nullptr;
static const QoreEncoding* g_init_utf8 = nullptr;
static const QoreEncoding* g_init_latin1 = nullptr;
static int g_live_mode = 0;
static QoreProgram* g_live_pgm = nullptr;

static int check_after_cleanup(const char* phase, bool after_cleanup) {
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

    // 2. QoreEncodingManager::emap, amap, mutex & ~QoreEncodingManager()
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
            fprintf(stderr, "[%s] FAIL: QEM.findCreate(\"UTF-8\") returned %p != init %p (~QoreEncodingManager destroyed emap?)\n",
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
    {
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

    // 5. Fork handlers: thread_container_shards, breakpoint_fork_handler, qem_fork_handler
    {
        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "[%s] FAIL: fork() failed\n", phase);
            return 20;
        }
        if (pid == 0) {
            _exit(0);
        }
        int status = 0;
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "[%s] FAIL: forked child did not exit cleanly (status=%d)\n", phase, status);
            return 21;
        }
    }

    return 0;
}

static int init_live_program() {
    ExceptionSink xsink;
    QoreProgram* pgm = new QoreProgram();
    // Pre-create the helper Program (and its two sandboxed Programs p1/p2) during init so that atexit()
    // exercises the converted class statics directly without constructing a new QoreProgram after libqore's
    // unrelated namespace-scope globals (e.g. qoreFeatureList) have been destroyed.
    const char* code =
        "%modern\n"
        "class MixedProbe {\n"
        "    string check() {\n"
        "        try {\n"
        "            *string d = SandboxManager::getCallerIsolationDomain();\n"
        "            return d ?? 'NOTHING';\n"
        "        } catch (hash<ExceptionInfo> ex) {\n"
        "            return ex.err;\n"
        "        }\n"
        "    }\n"
        "}\n"
        "our Program p1;\n"
        "our Program p2;\n"
        "our object probe_obj;\n"
        "sub setup_mixed() {\n"
        "    SandboxManager sm1();\n"
        "    sm1.setIsolationDomain(\"domain-a\");\n"
        "    SandboxManager sm2();\n"
        "    sm2.setIsolationDomain(\"domain-b\");\n"
        "    p2 = new Program();\n"
        "    p2.setSandboxManager(sm2);\n"
        "    p2.parse(\"%modern\\nobject sub make(code factory) { return factory(); }\\n\", \"p2\");\n"
        "    probe_obj = p2.callFunction(\"make\", object sub () { return new MixedProbe(); });\n"
        "    p1 = new Program();\n"
        "    p1.setSandboxManager(sm1);\n"
        "    p1.parse(\"%modern\\nstring sub run_mixed(object o) { return o.check(); }\\n\", \"p1\");\n"
        "}\n"
        "sub check_mixed() {\n"
        "    string err = p1.callFunction(\"run_mixed\", probe_obj);\n"
        "    if (err != \"SANDBOX-ISOLATION-ERROR\") {\n"
        "        throw \"TEST-FAIL\", sprintf(\"expected SANDBOX-ISOLATION-ERROR, got %y\", err);\n"
        "    }\n"
        "}\n"
        "sub check_tz() {\n"
        "    TimeZone local = TimeZone::get();\n"
        "    if (!local.region().val()) {\n"
        "        throw \"TEST-FAIL\", \"TimeZone::get().region() empty\";\n"
        "    }\n"
        "}\n";
    pgm->parse(code, "live-probe", &xsink, &xsink, 0);
    if (xsink) {
        fprintf(stderr, "[init] FAIL: live-probe parse error:\n");
        xsink.handleExceptions();
        return 30;
    }
    ValueHolder rv(pgm->callFunction("setup_mixed", nullptr, &xsink), &xsink);
    if (xsink) {
        fprintf(stderr, "[init] FAIL: setup_mixed error:\n");
        xsink.handleExceptions();
        return 31;
    }
    g_live_pgm = pgm;
    return 0;
}

static int call_live_fn(const char* phase, const char* fn, int err_rc) {
    ExceptionSink xsink;
    ValueHolder rv(g_live_pgm->callFunction(fn, nullptr, &xsink), &xsink);
    if (xsink) {
        fprintf(stderr, "[%s] FAIL: %s() error:\n", phase, fn);
        xsink.handleExceptions();
        return err_rc;
    }
    return 0;
}

static int check_live(const char* phase, bool at_exit) {
    if (!at_exit) {
        int rc = init_live_program();
        if (rc != 0) {
            return rc;
        }
    }

    // 6. QoreSandboxComposition::MixedIsolationDomain (real fold across two different isolation domains)
    int rc = call_live_fn(phase, "check_mixed", 32);
    if (rc != 0) {
        return rc;
    }

    // 7. AbstractQoreZoneInfo::localtime_path_prefix & localtime_location
    //    Loading /usr/share/zoneinfo/Etc/GMT+5 strips localtime_path_prefix to "Etc/GMT+5" only while
    //    AbstractQoreZoneInfo::localtime_path_prefix is intact.
    struct stat st;
    if (stat("/usr/share/zoneinfo/Etc/GMT+5", &st) == 0) {
        rc = call_live_fn(phase, "check_tz", 33);
        if (rc != 0) {
            return rc;
        }
    }

    return 0;
}

extern "C" DLLEXPORT int teardown_class_statics_init(int live_mode) {
    g_live_mode = live_mode;
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int rc = live_mode ? check_live("init", false) : check_after_cleanup("init", false);
    if (!live_mode) {
        qore_cleanup();
    }
    return rc;
}

extern "C" DLLEXPORT int teardown_class_statics_check() {
    return g_live_mode ? check_live("atexit", true) : check_after_cleanup("atexit", true);
}
