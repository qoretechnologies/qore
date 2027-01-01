/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreLoggerLevel.cpp LoggerLevel class definition */
/*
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

#include "qore_logger.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "QC_LoggerLevel.h"

QoreLoggerLevel* QoreLoggerLevel::LoggerLevelAll;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelTrace;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelDebug;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelDetail;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelInfo;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelWarn;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelError;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelFatal;
QoreLoggerLevel* QoreLoggerLevel::LoggerLevelOff;

QoreObject* QoreLoggerLevel::LevelAll;
QoreObject* QoreLoggerLevel::LevelTrace;
QoreObject* QoreLoggerLevel::LevelDebug;
QoreObject* QoreLoggerLevel::LevelDetail;
QoreObject* QoreLoggerLevel::LevelInfo;
QoreObject* QoreLoggerLevel::LevelWarn;
QoreObject* QoreLoggerLevel::LevelError;
QoreObject* QoreLoggerLevel::LevelFatal;
QoreObject* QoreLoggerLevel::LevelOff;

static QoreNeverDestroyed<vector_map_t<std::string, QoreObject*>> logger_level_lsmap_storage;
QoreLoggerLevel::lsmap_t& QoreLoggerLevel::lsmap = logger_level_lsmap_storage.value;
static QoreNeverDestroyed<vector_map_t<int64, QoreObject*>> logger_level_limap_storage;
QoreLoggerLevel::limap_t& QoreLoggerLevel::limap = logger_level_limap_storage.value;

static QoreNeverDestroyed<vector_map_t<std::string, QoreLoggerLevel*>> logger_level_llsmap_storage;
QoreLoggerLevel::llsmap_t& QoreLoggerLevel::llsmap = logger_level_llsmap_storage.value;
static QoreNeverDestroyed<vector_map_t<int64, QoreLoggerLevel*>> logger_level_llimap_storage;
QoreLoggerLevel::llimap_t& QoreLoggerLevel::llimap = logger_level_llimap_storage.value;

static QoreNeverDestroyed<QoreRWLock> logger_level_lock_storage;

//! Gets level code value
int64 QoreLoggerLevel::getValue() const {
    return levelCode;
}

//! Gets level string
QoreStringNode* QoreLoggerLevel::getStr() const {
    return levelStr->stringRefSelf();
}

const char* QoreLoggerLevel::getCStr() const {
    return levelStr->c_str();
}

//! Compares logger levels
bool QoreLoggerLevel::isGreaterOrEqual(const QoreLoggerLevel* other) const {
    return levelCode >= other->levelCode;
}

//! Compares two logger levels
bool QoreLoggerLevel::isEqual(const QoreLoggerLevel* other) const {
    return levelCode == other->levelCode;
}

//! Converts the input argument to a level
/**
    Return value is either instantiated or used the existing one if there is any.

    @param level the input level
    @param default_level value to return if conversion is not possible.

    @throw LOGGER-ERROR if defaultLevel is nothing and level not found
*/
QoreObject* QoreLoggerLevel::getLevel(ExceptionSink* xsink, int64 level, const QoreObject* default_level) {
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        limap_t::const_iterator i = limap.find(level);
        if (i != limap.end()) {
            return i->second->objectRefSelf();
        }
    }
    if (default_level) {
        return default_level->objectRefSelf();
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for integer level code "
        "%lld", level));
    return nullptr;
}

//! Converts the input argument to a level.
/**
    Return value is either instantiated or used the existing one if there is any.

    @param level_str the string input level
    @param default_level value to return if conversion is not possible.
    @throw LOGGER-ERROR if default_level is nothing and level_str not found
*/
QoreObject* QoreLoggerLevel::getLevel(ExceptionSink* xsink, const QoreStringNode* level_str,
        const QoreObject* default_level) {
    TempEncodingHelper l(level_str, QCS_DEFAULT, xsink);
    if (*xsink) {
        return nullptr;
    }
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        lsmap_t::const_iterator i = lsmap.find(l->c_str());
        if (i != lsmap.end()) {
            return i->second->objectRefSelf();
        }
    }
    if (default_level) {
        return default_level->objectRefSelf();
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for level \"%s\"",
        l->c_str()));
    return nullptr;
}

//! Converts the input argument to a level
QoreLoggerLevel* QoreLoggerLevel::getLoggerLevel(ExceptionSink* xsink, int64 level) {
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        llimap_t::const_iterator i = llimap.find(level);
        if (i != llimap.end()) {
            i->second->ref();
            return i->second;
        }
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for integer level code "
        "%lld", level));
    return nullptr;
}

//! Converts the input argument to a level.
QoreLoggerLevel* QoreLoggerLevel::getLoggerLevel(ExceptionSink* xsink, const QoreStringNode* level_str) {
    TempEncodingHelper l(level_str, QCS_DEFAULT, xsink);
    if (*xsink) {
        return nullptr;
    }
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        llsmap_t::const_iterator i = llsmap.find(l->c_str());
        if (i != llsmap.end()) {
            i->second->ref();
            return i->second;
        }
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for level \"%s\"",
        l->c_str()));
    return nullptr;
}

QoreLoggerLevel* QoreLoggerLevel::getRefStaticLevel(QoreLoggerLevel* const& static_lvl) {
    QoreAutoRWReadLocker al(logger_level_lock_storage.value);
#ifdef DEBUG
    qore_logger_dbg_hold_read(QLSH_LEVEL);
#endif
    if (!static_lvl) {
        return nullptr;
    }
    static_lvl->ref();
    return static_lvl;
}

//! Returns closest lower logger level
/**
    @param xsink exception sink
    @param level the logger level
    @param found optional output flag set to false instead of raising LOGGER-ERROR when level is not found
    @return \c LoggerLevel or \c NOTHING if there is no lower level

    @throw LOGGER-ERROR if level not found (and \a found is not supplied)
*/
QoreObject* QoreLoggerLevel::getNextLowerLevel(ExceptionSink* xsink, int64 level, bool* found) {
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        limap_t::const_iterator i = limap.find(level);
        if (i != limap.end()) {
            if (found) {
                *found = true;
            }
            if (i != limap.begin()) {
                --i;
                return i->second->objectRefSelf();
            }
            return nullptr;
        }
    }
    if (found) {
        *found = false;
        return nullptr;
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for integer level code "
        "%lld", level));
    return nullptr;
}

//! Returns closest higher logger level
/**
    @param xsink exception sink
    @param level the logger level
    @param found optional output flag set to false instead of raising LOGGER-ERROR when level is not found
    @return \c LoggerLevel or \c NOTHING if there is no higher level

    @throw LOGGER-ERROR if level not found (and \a found is not supplied)
*/
QoreObject* QoreLoggerLevel::getNextHigherLevel(ExceptionSink* xsink, int64 level, bool* found) {
    {
        QoreAutoRWReadLocker al(logger_level_lock_storage.value);
        limap_t::const_iterator i = limap.find(level);
        if (i != limap.end()) {
            if (found) {
                *found = true;
            }
            ++i;
            if (i != limap.end()) {
                return i->second->objectRefSelf();
            }
            return nullptr;
        }
    }
    if (found) {
        *found = false;
        return nullptr;
    }
    xsink->raiseException("LOGGER-ERROR", new QoreStringNodeMaker("Cannot get valid level for integer level code "
        "%lld", level));
    return nullptr;
}

static QoreObject* getLevelOrThrow(QoreObject* const& level, ExceptionSink* xsink) {
    QoreAutoRWReadLocker al(logger_level_lock_storage.value);
    if (!level) {
        xsink->raiseException("LOGGER-ERROR", "logger module has been shut down");
        return nullptr;
    }
    return level->objectRefSelf();
}

//! Returns an OFF Level
QoreObject* QoreLoggerLevel::getLevelOff(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelOff, xsink);
}

//! Returns a FATAL Level
QoreObject* QoreLoggerLevel::getLevelFatal(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelFatal, xsink);
}

//! Returns an ERROR Level
QoreObject* QoreLoggerLevel::getLevelError(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelError, xsink);
}

//! Returns a WARN Level
QoreObject* QoreLoggerLevel::getLevelWarn(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelWarn, xsink);
}

//! Returns an INFO Level
QoreObject* QoreLoggerLevel::getLevelInfo(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelInfo, xsink);
}

//! Returns a DETAIL Level
QoreObject* QoreLoggerLevel::getLevelDetail(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelDetail, xsink);
}

//! Returns a DEBUG Level
QoreObject* QoreLoggerLevel::getLevelDebug(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelDebug, xsink);
}

//! Returns a TRACE Level
QoreObject* QoreLoggerLevel::getLevelTrace(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelTrace, xsink);
}

//! Returns an ALL Level
QoreObject* QoreLoggerLevel::getLevelAll(ExceptionSink* xsink) {
    return getLevelOrThrow(LevelAll, xsink);
}

void QoreLoggerLevel::init() {
    LoggerLevelAll = new QoreLoggerLevel(QLL_ALL, new QoreStringNode("ALL"));
    LoggerLevelTrace = new QoreLoggerLevel(QLL_TRACE, new QoreStringNode("TRACE"));
    LoggerLevelDebug = new QoreLoggerLevel(QLL_DEBUG, new QoreStringNode("DEBUG"));
    LoggerLevelDetail = new QoreLoggerLevel(QLL_DETAIL, new QoreStringNode("DETAIL"));
    LoggerLevelInfo = new QoreLoggerLevel(QLL_INFO, new QoreStringNode("INFO"));
    LoggerLevelWarn = new QoreLoggerLevel(QLL_WARN, new QoreStringNode("WARN"));
    LoggerLevelError = new QoreLoggerLevel(QLL_ERROR, new QoreStringNode("ERROR"));
    LoggerLevelFatal = new QoreLoggerLevel(QLL_FATAL, new QoreStringNode("FATAL"));
    LoggerLevelOff = new QoreLoggerLevel(QLL_OFF, new QoreStringNode("OFF"));

    llsmap.insert(llsmap_t::value_type("ALL", LoggerLevelAll));
    llsmap.insert(llsmap_t::value_type("TRACE", LoggerLevelTrace));
    llsmap.insert(llsmap_t::value_type("DEBUG", LoggerLevelDebug));
    llsmap.insert(llsmap_t::value_type("DETAIL", LoggerLevelDetail));
    llsmap.insert(llsmap_t::value_type("INFO", LoggerLevelInfo));
    llsmap.insert(llsmap_t::value_type("WARN", LoggerLevelWarn));
    llsmap.insert(llsmap_t::value_type("ERROR", LoggerLevelError));
    llsmap.insert(llsmap_t::value_type("FATAL", LoggerLevelFatal));
    llsmap.insert(llsmap_t::value_type("OFF", LoggerLevelOff));

    llimap.insert(llimap_t::value_type(QLL_ALL, LoggerLevelAll));
    llimap.insert(llimap_t::value_type(QLL_TRACE, LoggerLevelTrace));
    llimap.insert(llimap_t::value_type(QLL_DEBUG, LoggerLevelDebug));
    llimap.insert(llimap_t::value_type(QLL_DETAIL, LoggerLevelDetail));
    llimap.insert(llimap_t::value_type(QLL_INFO, LoggerLevelInfo));
    llimap.insert(llimap_t::value_type(QLL_WARN, LoggerLevelWarn));
    llimap.insert(llimap_t::value_type(QLL_ERROR, LoggerLevelError));
    llimap.insert(llimap_t::value_type(QLL_FATAL, LoggerLevelFatal));
    llimap.insert(llimap_t::value_type(QLL_OFF, LoggerLevelOff));

    // These objects have module lifetime and must not retain whichever Program happens to load the module first.
    LevelAll = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelAll);
    LevelTrace = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelTrace);
    LevelDebug = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelDebug);
    LevelDetail = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelDetail);
    LevelInfo = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelInfo);
    LevelWarn = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelWarn);
    LevelError = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelError);
    LevelFatal = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelFatal);
    LevelOff = new QoreObject(QC_LOGGERLEVEL, nullptr, LoggerLevelOff);
    // one object of each level for every Program: no code changes them, and a logger that a process-wide registration
    // accepted takes them as data (qore#7882)
    for (QoreObject* o : {LevelAll, LevelTrace, LevelDebug, LevelDetail, LevelInfo, LevelWarn, LevelError, LevelFatal,
            LevelOff}) {
        qore_mark_process_constant_object(o);
    }

    lsmap.insert(lsmap_t::value_type("ALL", LevelAll));
    lsmap.insert(lsmap_t::value_type("TRACE", LevelTrace));
    lsmap.insert(lsmap_t::value_type("DEBUG", LevelDebug));
    lsmap.insert(lsmap_t::value_type("DETAIL", LevelDetail));
    lsmap.insert(lsmap_t::value_type("INFO", LevelInfo));
    lsmap.insert(lsmap_t::value_type("WARN", LevelWarn));
    lsmap.insert(lsmap_t::value_type("ERROR", LevelError));
    lsmap.insert(lsmap_t::value_type("FATAL", LevelFatal));
    lsmap.insert(lsmap_t::value_type("OFF", LevelOff));

    limap.insert(limap_t::value_type(QLL_ALL, LevelAll));
    limap.insert(limap_t::value_type(QLL_TRACE, LevelTrace));
    limap.insert(limap_t::value_type(QLL_DEBUG, LevelDebug));
    limap.insert(limap_t::value_type(QLL_DETAIL, LevelDetail));
    limap.insert(limap_t::value_type(QLL_INFO, LevelInfo));
    limap.insert(limap_t::value_type(QLL_WARN, LevelWarn));
    limap.insert(limap_t::value_type(QLL_ERROR, LevelError));
    limap.insert(limap_t::value_type(QLL_FATAL, LevelFatal));
    limap.insert(limap_t::value_type(QLL_OFF, LevelOff));

}

void QoreLoggerLevel::del() {
#ifdef DEBUG
    qore_logger_dbg_del_arrived(QLSH_LEVEL);
#endif
    QoreObject* to_deref[9];
    {
        QoreAutoRWWriteLocker al(logger_level_lock_storage.value);
        to_deref[0] = LevelAll; LevelAll = nullptr;
        to_deref[1] = LevelTrace; LevelTrace = nullptr;
        to_deref[2] = LevelDebug; LevelDebug = nullptr;
        to_deref[3] = LevelDetail; LevelDetail = nullptr;
        to_deref[4] = LevelInfo; LevelInfo = nullptr;
        to_deref[5] = LevelWarn; LevelWarn = nullptr;
        to_deref[6] = LevelError; LevelError = nullptr;
        to_deref[7] = LevelFatal; LevelFatal = nullptr;
        to_deref[8] = LevelOff; LevelOff = nullptr;

        lsmap.clear();
        limap.clear();
        llsmap.clear();
        llimap.clear();

        LoggerLevelAll = nullptr;
        LoggerLevelTrace = nullptr;
        LoggerLevelDebug = nullptr;
        LoggerLevelDetail = nullptr;
        LoggerLevelInfo = nullptr;
        LoggerLevelWarn = nullptr;
        LoggerLevelError = nullptr;
        LoggerLevelFatal = nullptr;
        LoggerLevelOff = nullptr;
    }
    for (QoreObject* o : to_deref) {
        if (o) {
            o->deref(nullptr);
        }
    }
#ifdef DEBUG
    qore_logger_dbg_del_finished(QLSH_LEVEL);
#endif
}
