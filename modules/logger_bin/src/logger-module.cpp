/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    logger-module.cpp

    Qore logger module

    Copyright (C) 2017 - 2026 Qore Technologies s.r.o.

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

#include "qore/Qore.h"

#include "qore_logger.h"

#include "QC_LoggerLevel.h"
#include "QC_LoggerPattern.h"
#include "QC_LoggerEvent.h"
#include "QC_LoggerFilter.h"
#include "QC_LoggerLayout.h"
#include "QC_LoggerLayoutPattern.h"
#include "QC_LoggerAppender.h"
#include "QC_LoggerAppenderQueue.h"
#include "QC_RestrictedLogger.h"
#include "QC_LoggerAppenderWithLayout.h"
#include "QC_LoggerAppenderFile.h"
#include "QC_LoggerInterface.h"
#include "QC_Logger.h"
#include "QoreLoggerMasking.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string.h>
#include "qore/intern/QoreNeverDestroyed.h"

static void logger_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);
static void logger_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void logger_module_delete();

extern QoreNamespace LoggerNS;

extern "C" DLLEXPORT void logger_bin_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "logger_bin";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "Qore logger module";
    mod_info.author = "David Nichols <david.nichols@qoretechnologies.com>";
    mod_info.url = "http://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = logger_module_init;
    mod_info.ns_init = logger_module_ns_init;
    mod_info.del = logger_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &LoggerNS;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}

QoreNamespace LoggerNS("Qore::Logger");

#ifndef HOSTNAMEBUFSIZE
#define HOSTNAMEBUFSIZE 512
#endif

#ifdef DEBUG
//! functional domain for debug and unit-test hooks, as in the library: only code that no sandbox governs calls them
#define QDOM_DEBUG_HOOK (QDOM_PROCESS | QDOM_UNCONTROLLED_API)

//! Returns True if the lock that the setters of a Logger or LoggerAppender object take is free now (tests of the code
//! that the registration walks run, qore#7882)
static QoreValue f_dbg_logger_lock_free(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = const_cast<QoreObject*>(get_param_value(params, 0).get<const QoreObject>());
    const QoreClass* cls = obj->getClass();
    if (cls->getClass(CID_LOGGER)) {
        ReferenceHolder<QoreLogger> pd(static_cast<QoreLogger*>(obj->getReferencedPrivateData(CID_LOGGER, xsink)),
            xsink);
        return QoreValue(pd ? pd->dbgLockFree() : false);
    }
    if (cls->getClass(CID_LOGGERAPPENDER)) {
        ReferenceHolder<QoreLoggerAppender> pd(static_cast<QoreLoggerAppender*>(
            obj->getReferencedPrivateData(CID_LOGGERAPPENDER, xsink)), xsink);
        return QoreValue(pd ? pd->dbgLockFree() : false);
    }
    xsink->raiseException("DEBUG-ERROR", "the object is not a Logger or LoggerAppender");
    return QoreValue(false);
}

//! Runs code with the lock held that the setters of a Logger, LoggerAppender or LoggerEvent object take, which can
//! run Qore code with it held (tests of the registration walks, qore#7882, qore#8061)
/** The visitor of the object does not take that lock: it waits only for the lock of the fields that it reads, so a
    registration that reaches the object is made while the code runs
*/
static QoreValue f_dbg_logger_with_lock(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = const_cast<QoreObject*>(get_param_value(params, 0).get<const QoreObject>());
    const ResolvedCallReferenceNode* code = get_param_value(params, 1).get<const ResolvedCallReferenceNode>();
    const QoreClass* cls = obj->getClass();
    if (cls->getClass(CID_LOGGER)) {
        ReferenceHolder<QoreLogger> pd(static_cast<QoreLogger*>(obj->getReferencedPrivateData(CID_LOGGER, xsink)),
            xsink);
        if (pd) {
            pd->dbgWithLock(code, xsink);
        }
    } else if (cls->getClass(CID_LOGGERAPPENDER)) {
        ReferenceHolder<QoreLoggerAppender> pd(static_cast<QoreLoggerAppender*>(
            obj->getReferencedPrivateData(CID_LOGGERAPPENDER, xsink)), xsink);
        if (pd) {
            pd->dbgWithLock(code, xsink);
        }
    } else if (cls->getClass(CID_LOGGEREVENT)) {
        ReferenceHolder<QoreLoggerEvent> pd(static_cast<QoreLoggerEvent*>(
            obj->getReferencedPrivateData(CID_LOGGEREVENT, xsink)), xsink);
        if (pd) {
            pd->dbgWithLock(code, xsink);
        }
    } else {
        xsink->raiseException("DEBUG-ERROR", "the object is not a Logger, LoggerAppender or LoggerEvent");
    }
    return QoreValue();
}

//! Runs code while the visitor of a Logger, LoggerAppender, LoggerPattern or LoggerEvent object says that its values
//! cannot be read now (tests of the registration walks, qore#8061)
static QoreValue f_dbg_logger_values_busy(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* obj = const_cast<QoreObject*>(get_param_value(params, 0).get<const QoreObject>());
    const ResolvedCallReferenceNode* code = get_param_value(params, 1).get<const ResolvedCallReferenceNode>();
    const QoreClass* cls = obj->getClass();
    if (cls->getClass(CID_LOGGER)) {
        ReferenceHolder<QoreLogger> pd(static_cast<QoreLogger*>(obj->getReferencedPrivateData(CID_LOGGER, xsink)),
            xsink);
        if (pd) {
            pd->dbg_values_busy.run(code, xsink);
        }
    } else if (cls->getClass(CID_LOGGERAPPENDER)) {
        ReferenceHolder<QoreLoggerAppender> pd(static_cast<QoreLoggerAppender*>(
            obj->getReferencedPrivateData(CID_LOGGERAPPENDER, xsink)), xsink);
        if (pd) {
            pd->dbg_values_busy.run(code, xsink);
        }
    } else if (cls->getClass(CID_LOGGERPATTERN)) {
        ReferenceHolder<QoreLoggerPattern> pd(static_cast<QoreLoggerPattern*>(
            obj->getReferencedPrivateData(CID_LOGGERPATTERN, xsink)), xsink);
        if (pd) {
            pd->dbg_values_busy.run(code, xsink);
        }
    } else if (cls->getClass(CID_LOGGEREVENT)) {
        ReferenceHolder<QoreLoggerEvent> pd(static_cast<QoreLoggerEvent*>(
            obj->getReferencedPrivateData(CID_LOGGEREVENT, xsink)), xsink);
        if (pd) {
            pd->dbg_values_busy.run(code, xsink);
        }
    } else {
        xsink->raiseException("DEBUG-ERROR", "the object is not a Logger, LoggerAppender, LoggerPattern or "
            "LoggerEvent");
    }
    return QoreValue();
}

//! Releases the module's static objects without purging LoggerNS, to test post-module-delete safety (qore#9070)
static QoreValue f_dbg_logger_delete_statics(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreLoggerLevel::del();
    QoreLoggerEvent::del();
    QoreLogger::del();
    QoreLoggerLayoutPattern::del();
    return QoreValue();
}

struct LoggerStaticHoldSlot {
    bool armed = false;
    bool parked = false;
    bool released = false;
    bool del_arrived = false;
    bool del_finished = false;
};

struct LoggerStaticHoldState {
    std::mutex mtx;
    std::condition_variable cv;
    LoggerStaticHoldSlot slots[3];
};

static QoreNeverDestroyed<LoggerStaticHoldState> logger_static_hold_storage;

static int parse_static_hold_target(QoreValue val, ExceptionSink* xsink) {
    if (val.getType() != NT_STRING) {
        xsink->raiseException("DEBUG-ERROR", "missing static hold target");
        return -1;
    }
    QoreStringDataHelper name(val);
    if (!strcmp(name.c_str(), "level")) {
        return QLSH_LEVEL;
    }
    if (!strcmp(name.c_str(), "event")) {
        return QLSH_EVENT;
    }
    if (!strcmp(name.c_str(), "layout")) {
        return QLSH_LAYOUT;
    }
    xsink->raiseException("DEBUG-ERROR", "unknown static hold target '%s' (expected 'level', 'event', or 'layout')",
        name.c_str());
    return -1;
}

void qore_logger_dbg_hold_read(QoreLoggerStaticHoldTarget target) {
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::unique_lock<std::mutex> lk(st.mtx);
    LoggerStaticHoldSlot& s = st.slots[target];
    if (!s.armed || s.parked) {
        return;
    }
    s.parked = true;
    st.cv.notify_all();
    st.cv.wait(lk, [&]() { return s.released; });
}

void qore_logger_dbg_del_arrived(QoreLoggerStaticHoldTarget target) {
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::lock_guard<std::mutex> lk(st.mtx);
    LoggerStaticHoldSlot& s = st.slots[target];
    if (!s.armed) {
        return;
    }
    s.del_arrived = true;
    st.cv.notify_all();
}

void qore_logger_dbg_del_finished(QoreLoggerStaticHoldTarget target) {
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::lock_guard<std::mutex> lk(st.mtx);
    LoggerStaticHoldSlot& s = st.slots[target];
    if (!s.armed) {
        return;
    }
    s.del_finished = true;
    st.cv.notify_all();
}

static QoreValue f_dbg_logger_static_hold_arm(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    int idx = parse_static_hold_target(get_param_value(params, 0), xsink);
    if (idx < 0) {
        return QoreValue();
    }
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::lock_guard<std::mutex> lk(st.mtx);
    st.slots[idx] = LoggerStaticHoldSlot{true, false, false, false, false};
    st.cv.notify_all();
    return QoreValue();
}

static QoreValue f_dbg_logger_static_hold_wait_parked(const QoreListNode* params, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    int idx = parse_static_hold_target(get_param_value(params, 0), xsink);
    if (idx < 0) {
        return QoreValue();
    }
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::unique_lock<std::mutex> lk(st.mtx);
    st.cv.wait(lk, [&]() { return st.slots[idx].parked || st.slots[idx].released; });
    return QoreValue();
}

static QoreValue f_dbg_logger_static_hold_wait_del_blocked(const QoreListNode* params, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    int idx = parse_static_hold_target(get_param_value(params, 0), xsink);
    if (idx < 0) {
        return QoreValue(false);
    }
    int64 timeout_ms = get_param_value(params, 1).getAsBigInt();
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::unique_lock<std::mutex> lk(st.mtx);
    st.cv.wait(lk, [&]() { return st.slots[idx].del_arrived || st.slots[idx].del_finished; });
    st.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() { return st.slots[idx].del_finished; });
    return QoreValue(!st.slots[idx].del_finished);
}

static QoreValue f_dbg_logger_static_hold_release(const QoreListNode* params, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    int idx = parse_static_hold_target(get_param_value(params, 0), xsink);
    if (idx < 0) {
        return QoreValue();
    }
    LoggerStaticHoldState& st = logger_static_hold_storage.value;
    std::lock_guard<std::mutex> lk(st.mtx);
    st.slots[idx].released = true;
    st.slots[idx].armed = false;
    st.cv.notify_all();
    return QoreValue();
}
#endif

//! Internal helper for the Logger user module (qore#9755); not part of the public API
static QoreValue f_log_mask_pass_commands(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreStringNodeValueHelper msg(get_param_value(params, 0));
    return qore_log_mask_pass_commands(*msg, xsink);
}

static void logger_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    LoggerNS.addBuiltinVariant("log_mask_pass_commands", f_log_mask_pass_commands, QCF_NO_FLAGS,
        QDOM_DEFAULT, stringTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "msg");
#ifdef DEBUG
    LoggerNS.addBuiltinVariant("dbg_logger_with_lock", f_dbg_logger_with_lock, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "obj",
        codeTypeInfo, QORE_PARAM_NO_ARG, "code");
    LoggerNS.addBuiltinVariant("dbg_logger_values_busy", f_dbg_logger_values_busy, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 2, objectTypeInfo, QORE_PARAM_NO_ARG, "obj",
        codeTypeInfo, QORE_PARAM_NO_ARG, "code");
    LoggerNS.addBuiltinVariant("dbg_logger_lock_free", f_dbg_logger_lock_free, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, boolTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "obj");
    LoggerNS.addBuiltinVariant("dbg_logger_delete_statics", f_dbg_logger_delete_statics, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 0);
    LoggerNS.addBuiltinVariant("dbg_logger_static_hold_arm", f_dbg_logger_static_hold_arm, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "target");
    LoggerNS.addBuiltinVariant("dbg_logger_static_hold_wait_parked", f_dbg_logger_static_hold_wait_parked, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "target");
    LoggerNS.addBuiltinVariant("dbg_logger_static_hold_wait_del_blocked", f_dbg_logger_static_hold_wait_del_blocked,
        QCF_NO_FLAGS, QDOM_DEBUG_HOOK, boolTypeInfo, 2, stringTypeInfo, QORE_PARAM_NO_ARG, "target",
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "timeout_ms");
    LoggerNS.addBuiltinVariant("dbg_logger_static_hold_release", f_dbg_logger_static_hold_release, QCF_NO_FLAGS,
        QDOM_DEBUG_HOOK, nothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "target");
#endif
    QoreLoggerEvent::init(&xsink);
    if (xsink) {
        return;
    }
    QoreLogger::init(&xsink);
    if (xsink) {
        return;
    }

    // set up Logger namespace
    QoreClass* cls = initLoggerPatternClass(LoggerNS);
    cls->addBuiltinConstant("ESCAPE_CHAR", new QoreStringNode(ESCAPE_STR), Public, stringTypeInfo);
    LoggerNS.addSystemClass(cls);

    preinitLoggerInterfaceClass();
    preinitLoggerClass();

    cls = initLoggerLevelClass(LoggerNS);
    //! The highest logger level
    cls->addBuiltinConstant("OFF", QLL_OFF, Public, bigIntTypeInfo);
    //! Logger level for fatal errors
    cls->addBuiltinConstant("FATAL", QLL_FATAL, Public, bigIntTypeInfo);
    //! Logger level for (non-fatal) errors
    cls->addBuiltinConstant("ERROR", QLL_ERROR, Public, bigIntTypeInfo);
    //! Logger level for warnings
    cls->addBuiltinConstant("WARN", QLL_WARN, Public, bigIntTypeInfo);
    //! Logger level for informational messages
    cls->addBuiltinConstant("INFO", QLL_INFO, Public, bigIntTypeInfo);
    //! Logger level for detail messages
    cls->addBuiltinConstant("DETAIL", QLL_DETAIL, Public, bigIntTypeInfo);
    //! Logger level for debugging messages
    cls->addBuiltinConstant("DEBUG", QLL_DEBUG, Public, bigIntTypeInfo);
    //! Logger level for trace messages
    cls->addBuiltinConstant("TRACE", QLL_TRACE, Public, bigIntTypeInfo);
    //! The lowest logger level
    cls->addBuiltinConstant("ALL", QLL_ALL, Public, bigIntTypeInfo);

    // initialize constants
    QoreLoggerLevel::init();
    {
        const QoreTypeInfo* llti = cls->getTypeInfo();
        //! The highest logger level
        cls->addBuiltinConstant("LevelOff", QoreLoggerLevel::LevelOff->objectRefSelf(), Public, llti);
        //! Logger level for fatal errors
        cls->addBuiltinConstant("LevelFatal", QoreLoggerLevel::LevelFatal->objectRefSelf(), Public, llti);
        //! Logger level for (non-fatal) errors
        cls->addBuiltinConstant("LevelError", QoreLoggerLevel::LevelError->objectRefSelf(), Public, llti);
        //! Logger level for warnings
        cls->addBuiltinConstant("LevelWarn", QoreLoggerLevel::LevelWarn->objectRefSelf(), Public, llti);
        //! Logger level for informational messages
        cls->addBuiltinConstant("LevelInfo", QoreLoggerLevel::LevelInfo->objectRefSelf(), Public, llti);
        //! Logger level for detail messages
        cls->addBuiltinConstant("LevelDetail", QoreLoggerLevel::LevelDetail->objectRefSelf(), Public, llti);
        //! Logger level for debugging messages
        cls->addBuiltinConstant("LevelDebug", QoreLoggerLevel::LevelDebug->objectRefSelf(), Public, llti);
        //! Logger level for trace messages
        cls->addBuiltinConstant("LevelTrace", QoreLoggerLevel::LevelTrace->objectRefSelf(), Public, llti);
        //! The lowest logger level
        cls->addBuiltinConstant("LevelAll", QoreLoggerLevel::LevelAll->objectRefSelf(), Public, llti);
    }
    LoggerNS.addSystemClass(cls);

    LoggerNS.addSystemClass(initLoggerEventClass(LoggerNS));
    LoggerNS.addSystemClass(initLoggerLayoutClass(LoggerNS));

    cls = initLoggerFilterClass(LoggerNS);
    cls->addBuiltinConstant("ACCEPT", ACCEPT, Public, bigIntTypeInfo);
    cls->addBuiltinConstant("NEUTRAL", NEUTRAL, Public, bigIntTypeInfo);
    cls->addBuiltinConstant("DENY", DENY, Public, bigIntTypeInfo);
    LoggerNS.addSystemClass(cls);

    char buf[HOSTNAMEBUFSIZE + 1];
    if (gethostname(buf, HOSTNAMEBUFSIZE)) {
        xsink.raiseException("GETHOSTNAME-ERROR", "gethostname() failed: %s", strerror(errno));
        return;
    }

    cls = initLoggerLayoutPatternClass(LoggerNS);
    cls->addBuiltinConstant("DEFAULT_PATTERN", new QoreStringNode(DEFAULT_PATTERN), Public, stringTypeInfo);
    cls->addBuiltinConstant("DEFAULT_DATE_FORMAT", new QoreStringNode(DEFAULT_DATE_FORMAT), Public,
        stringTypeInfo);
    QoreLoggerLayoutPattern::HostName = new QoreStringNode(buf);
    cls->addBuiltinConstant("HostName", QoreLoggerLayoutPattern::HostName->stringRefSelf(), Public, stringTypeInfo);
    LoggerNS.addSystemClass(cls);

    preinitLoggerAppenderClass();
    preinitLoggerAppenderQueueClass();

    cls = initLoggerAppenderClass(LoggerNS);
    cls->addBuiltinConstant("EVENT_OPEN", EVENT_OPEN, Public, bigIntTypeInfo);
    cls->addBuiltinConstant("EVENT_LOG", EVENT_LOG, Public, bigIntTypeInfo);
    cls->addBuiltinConstant("EVENT_CLOSE", EVENT_CLOSE, Public, bigIntTypeInfo);
    LoggerNS.addSystemClass(cls);

    LoggerNS.addSystemClass(initLoggerAppenderQueueClass(LoggerNS));
    LoggerNS.addSystemClass(initLoggerAppenderWithLayoutClass(LoggerNS));

    cls = initLoggerAppenderFileClass(LoggerNS);
    cls->addBuiltinConstant("EVENT_REOPEN", EVENT_REOPEN, Public, bigIntTypeInfo);
    cls->addBuiltinConstant("DEFAULT_OPEN_FLAGS", DEFAULT_OPEN_FLAGS, Public, bigIntTypeInfo);
    LoggerNS.addSystemClass(cls);

    LoggerNS.addSystemClass(initLoggerInterfaceClass(LoggerNS));
    LoggerNS.addSystemClass(initLoggerClass(LoggerNS));
    LoggerNS.addSystemClass(initRestrictedLoggerClass(LoggerNS));
}

static void logger_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(LoggerNS.copy());
}

static void logger_module_delete() {
    LoggerNS.clear(nullptr);
    QoreLoggerLevel::del();
    QoreLoggerEvent::del();
    QoreLogger::del();
    QoreLoggerLayoutPattern::del();
}
