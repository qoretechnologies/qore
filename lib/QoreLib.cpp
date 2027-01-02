/* -*- indent-tabs-mode: nil -*- */
/*
    QoreLib.cpp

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

#include "qore/Qore.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreAllocFailure.h"

#include <exception>
#include <unistd.h>
#ifndef _Q_WINDOWS
#include <fcntl.h>
#endif
#include "qore/intern/qore_number_private.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreFormatBounds.h"
#include "qore/intern/QoreFormatPublicMembers.h"
#include "qore/intern/QoreHttpFieldName.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/AbstractPollableIoObjectBase.h"
#include "qore/intern/qore_qd_private.h"
#include "qore/intern/ql_crypto.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/StringReaderHelper.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreQuestionMarkOperatorNode.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreDiagnosticOutput.h"
#include "qore/intern/QoreTeardownIteration.h"
#include "qore/intern/QoreTextWork.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <climits>
#include <clocale>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include <strings.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>

#if defined(HAVE_USELOCALE) && defined(__APPLE__)
// newlocale()/uselocale() are declared here on Darwin and in <locale.h> elsewhere
#include <xlocale.h>
#endif

#ifdef HAVE_PWD_H
#include <dirent.h>
#include <grp.h>
#include <pwd.h>
#endif

FeatureList qoreFeatureList;

#define cpp_str(s) #s
#define cpp_xstr(s) cpp_str(s)

// global library variables
const char* qore_version_string      = VERSION;
int qore_version_major               = VERSION_MAJOR;
int qore_version_minor               = VERSION_MINOR;
int qore_version_sub                 = VERSION_SUB;
int qore_version_patch               = VERSION_PATCH;
int qore_target_bits                 = TARGET_BITS;

// obsolete: no more svn
int qore_build_number                = 0;

// qore_git_hash is defined in qore_git_revision.cpp (separate TU to avoid
// full SCU recompile on every commit)
const char* qore_target_os           = TARGET_OS;
const char* qore_target_arch         = TARGET_ARCH;
const char* qore_module_dir          = MODULE_DIR;
const char* qore_user_module_dir     = USER_MODULE_DIR;
const char* qore_module_ver_dir      = MODULE_VER_DIR;
const char* qore_user_module_ver_dir = USER_MODULE_VER_DIR;
const char* qore_install_prefix      = QORE_INSTALL_PREFIX;
const char* qore_cplusplus_compiler  = QORE_LIB_CXX;
const char* qore_cflags              = QORE_LIB_CFLAGS;
const char* qore_ldflags             = QORE_LIB_LDFLAGS;
const char* qore_build_host          = QORE_BUILD_HOST;

int qore_min_mod_api_major = QORE_MODULE_COMPAT_API_MAJOR;
int qore_min_mod_api_minor = QORE_MODULE_COMPAT_API_MINOR;

DLLLOCAL QoreListNode* ARGV = nullptr;
DLLLOCAL QoreListNode* QORE_ARGV = nullptr;

// default location for Qore builtin C++ code
const QoreProgramLocation loc_builtin("<builtin>", -1, -1);

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> random_salt_storage;
QoreString& random_salt = random_salt_storage.value;

DLLLOCAL bool q_disable_gc = false;

// issue #3045: module options
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> mod_opt_lock_storage;
DLLLOCAL QoreThreadLock& mod_opt_lock = mod_opt_lock_storage.value;
typedef std::map<std::string, QoreValue> mod_opt_val_map_t;
typedef std::map<std::string, mod_opt_val_map_t> mod_opt_map_t;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<mod_opt_map_t> mod_opt_map_storage;
DLLLOCAL mod_opt_map_t& mod_opt_map = mod_opt_map_storage.value;

// application registry: write requires QDOM_PROCESS, read is unrestricted
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> app_reg_lock_storage;
DLLLOCAL QoreThreadLock& app_reg_lock = app_reg_lock_storage.value;
typedef std::map<std::string, QoreValue> app_reg_map_t;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<app_reg_map_t> app_reg_map_storage;
DLLLOCAL app_reg_map_t& app_reg_map = app_reg_map_storage.value;

// sets a module option with mod_opt_lock held; the replaced value is returned in old
static void qore_set_module_option_intern(std::string mod, std::string opt, QoreValue val, QoreValue& old);

// the module options and the application registry can be used in a child process created with fork() (see
// QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> mod_opt_fork_handler(mod_opt_lock, QFLR_LEAF, "module_options");
static QoreNeverDestroyed<QoreForkThreadLock> app_reg_fork_handler(app_reg_lock, QFLR_LEAF, "app_registry");

#ifndef HAVE_LOCALTIME_R
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> lck_localtime_storage;
DLLLOCAL QoreThreadLock& lck_localtime = lck_localtime_storage.value;
#endif

#ifndef HAVE_GMTIME_R
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> lck_gmtime_storage;
DLLLOCAL QoreThreadLock& lck_gmtime = lck_gmtime_storage.value;
#endif

#if defined(HAVE_GETPWUID_R) || defined(HAVE_GETPWNAM_R)
static long pwsize = 0;
#else
// for the getpwuid() and getpwnam() functions
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> lck_passwd_storage;
static QoreThreadLock& lck_passwd = lck_passwd_storage.value;
#endif

#if defined(HAVE_GETGRGID_R) || defined(HAVE_GETGRNAM_R)
static long grsize = 0;
#else
// for the getgrgid() and getgrnam() functions
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> lck_group_storage;
static QoreThreadLock& lck_group = lck_group_storage.value;
#endif

// time zone information source
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreTimeZoneManager> QTZM_storage;
QoreTimeZoneManager& QTZM = QTZM_storage.value;

// the time zone maps can be used in a child process created with fork() (see QoreForkHandlers.h); a zone is loaded
// with the zone map locked, which can check for cancellation (the thread list)
// never destroyed, like the locks that it handles (qore#8458)
static QoreNeverDestroyed<QoreForkRWLock> qtzm_fork_handler(QTZM.getZoneLockForFork(), QFLR_TIME_ZONES, "time_zones");
// never destroyed, like the locks that it handles (qore#8458)
static QoreNeverDestroyed<QoreForkRWLock> qtzm_offset_fork_handler(QTZM.getOffsetLockForFork(), QFLR_LEAF,
    "utc_offset_zones");

// parse location for objects parsed on the command-line
QoreCommandLineLocation qoreCommandLineLocation;

// for base64 encoding
char table64[64] = {
   'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H',
   'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P',
   'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X',
   'Y', 'Z', 'a', 'b', 'c', 'd', 'e', 'f',
   'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n',
   'o', 'p', 'q', 'r', 's', 't', 'u', 'v',
   'w', 'x', 'y', 'z', '0', '1', '2', '3',
   '4', '5', '6', '7', '8', '9', '+', '/',
};

template<>
DLLLOCAL vector_set_t<const char*>::iterator vector_set_t<const char*>::find(const char* const& v) {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

template<>
DLLLOCAL vector_set_t<const char*>::const_iterator vector_set_t<const char*>::find(const char* const& v) const {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

// same as find, just for map compatibility
template<>
DLLLOCAL vector_set_t<const char*>::iterator vector_set_t<const char*>::lower_bound(const char* const& v) {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

// same as find, just for map compatibility
template<>
DLLLOCAL vector_set_t<const char*>::const_iterator vector_set_t<const char*>::lower_bound(const char* const& v) const {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

template<>
DLLLOCAL vector_set_t<char*>::iterator vector_set_t<char*>::find(char* const& v) {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

template<>
DLLLOCAL vector_set_t<char*>::const_iterator vector_set_t<char*>::find(char* const& v) const {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

// same as find, just for map compatibility
template<>
DLLLOCAL vector_set_t<char*>::iterator vector_set_t<char*>::lower_bound(char* const& v) {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

// same as find, just for map compatibility
template<>
DLLLOCAL vector_set_t<char*>::const_iterator vector_set_t<char*>::lower_bound(char* const& v) const {
    return std::find_if(vector.begin(), vector.end(), string_compare(v));
}

const qore_option_s qore_option_list_l[] = {
   { QORE_OPT_ATOMIC_OPERATIONS,
     "HAVE_ATOMIC_OPERATIONS",
     QO_OPTION,
     std::atomic_int{}.is_lock_free(),
   },
   { QORE_OPT_STACK_GUARD,
     "HAVE_STACK_GUARD",
     QO_OPTION,
#ifdef QORE_MANAGE_STACK
     true
#else
     false
#endif
   },
   { QORE_OPT_SIGNAL_HANDLING,
     "HAVE_SIGNAL_HANDLING",
     QO_OPTION,
#ifdef HAVE_SIGNAL_HANDLING
     true
#else
     false
#endif
   },
   { QORE_OPT_LIBRARY_DEBUGGING,
     "HAVE_LIBRARY_DEBUGGING",
     QO_OPTION,
#ifdef DEBUG
     true
#else
     false
#endif
   },
   { QORE_OPT_RUNTIME_STACK_TRACE,
     "HAVE_RUNTIME_THREAD_STACK_TRACE",
     QO_OPTION,
     true
   },
   { QORE_OPT_TERMIOS,
     "HAVE_TERMIOS",
     QO_OPTION,
#ifdef HAVE_TERMIOS_H
     true
#else
     false
#endif
   },
   { QORE_OPT_UNIX_USERMGT,
     "HAVE_UNIX_USERMGT",
     QO_OPTION,
#ifdef HAVE_GETUID
     true
#else
     false
#endif
   },
   { QORE_OPT_UNIX_FILEMGT,
     "HAVE_UNIX_FILEMGT",
     QO_OPTION,
#ifdef HAVE_CHOWN
     true
#else
     false
#endif
   },
   { QORE_OPT_FILE_LOCKING,
     "HAVE_FILE_LOCKING",
     QO_OPTION,
#ifdef HAVE_STRUCT_FLOCK
     true
#else
     false
#endif
   },
   { QORE_OPT_DETERMINISTIC_GC,
     "HAVE_DETERMINISTIC_GC",
     QO_OPTION,
     true
   },
   { QORE_OPT_UNCONTROLLED_API_RESTRICTION_CLASSES,
     "HAVE_UNCONTROLLED_API_RESTRICTION_CLASSES",
     QO_OPTION,
     true
   },
   { QORE_OPT_SHA,
     "HAVE_SHA",
     QO_ALGORITHM,
     false
   },
   { QORE_OPT_SHA224,
     "HAVE_SSH224",
     QO_ALGORITHM,
     true
   },
   { QORE_OPT_SHA256,
     "HAVE_SSH256",
     QO_ALGORITHM,
     true
   },
   { QORE_OPT_SHA384,
     "HAVE_SSH384",
     QO_ALGORITHM,
     true
   },
   { QORE_OPT_SHA512,
     "HAVE_SSH512",
     QO_ALGORITHM,
     true
   },
   { QORE_OPT_MDC2,
     "HAVE_MDC2",
     QO_ALGORITHM,
#ifndef OPENSSL_NO_MDC2
     true
#else
     false
#endif
   },
   { QORE_OPT_RC5,
     "HAVE_RC5",
     QO_ALGORITHM,
#ifndef OPENSSL_NO_RC5
     true
#else
     false
#endif
   },
   { QORE_OPT_MD2,
     "HAVE_MD2",
     QO_ALGORITHM,
#ifndef OPENSSL_NO_MD2
     true
#else
     false
#endif
   },
   { QORE_OPT_DSS,
    "HAVE_DSS",
    QO_ALGORITHM,
    false
  },
  { QORE_OPT_FUNC_ROUND,
     "HAVE_ROUND",
     QO_FUNCTION,
#ifdef HAVE_ROUND
     true
#else
     false
#endif
   },
   // HAVE_TIMEGM is always true now, we don't use the system function anymore anyway
   { QORE_OPT_FUNC_TIMEGM,
     "HAVE_TIMEGM",
     QO_FUNCTION,
     true
   },
   { QORE_OPT_FUNC_SETEUID,
     "HAVE_SETEUID",
     QO_FUNCTION,
#ifdef HAVE_SETEUID
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_SETEGID,
     "HAVE_SETEGID",
     QO_FUNCTION,
#ifdef HAVE_SETEGID
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_SYSTEM,
     "HAVE_SYSTEM",
     QO_FUNCTION,
#ifdef HAVE_SYSTEM
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_KILL,
     "HAVE_KILL",
     QO_FUNCTION,
#ifdef HAVE_KILL
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_FORK,
     "HAVE_FORK",
     QO_FUNCTION,
#ifdef HAVE_FORK
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_GETPPID,
     "HAVE_GETPPID",
     QO_FUNCTION,
#ifdef HAVE_GETPPID
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_STATVFS,
     "HAVE_STATVFS",
     QO_FUNCTION,
#ifdef Q_HAVE_STATVFS
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_SETSID,
     "HAVE_SETSID",
     QO_FUNCTION,
#ifdef HAVE_SETSID
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_IS_EXECUTABLE,
     "HAVE_IS_EXECUTABLE",
     QO_FUNCTION,
#ifdef HAVE_PWD_H
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_CLOSE_ALL_FD,
     "HAVE_CLOSE_ALL_FD",
     QO_FUNCTION,
#if defined(HAVE_UNISTD_H) && defined(_SC_OPEN_MAX)
     true
#else
     false
#endif
   },
   { QORE_OPT_FUNC_GET_NETIF_LIST,
     "HAVE_GET_NETIF_LIST",
     QO_FUNCTION,
#ifdef HAVE_GETIFADDRS
     true
#else
     false
#endif
   },
   // Brotli, Zstd, and LZ4 are required since Qore 3.0
   { QORE_OPT_FUNC_BROTLI,
     "HAVE_BROTLI",
     QO_FUNCTION,
     true
   },
   { QORE_OPT_FUNC_ZSTD,
     "HAVE_ZSTD",
     QO_FUNCTION,
     true
   },
   { QORE_OPT_FUNC_LZ4,
     "HAVE_LZ4",
     QO_FUNCTION,
     true
   },
   // TLS certificate pinning is always available since Qore 3.0 (qore#8723)
   { QORE_OPT_SSL_PINNED_CERT,
     "HAVE_SSL_PINNED_CERT",
     QO_OPTION,
     true
   },
   // HTTPClient::setPersistent() binds the client to its connection since Qore 3.0 (qore#9677)
   { QORE_OPT_HTTPCLIENT_PERSISTENT_CONNECTION,
     "HAVE_HTTPCLIENT_PERSISTENT_CONNECTION",
     QO_OPTION,
     true
   },
   // Per-allocation transaction IDs on DatasourcePool, Datasource, and AbstractDatasource (qore#9337)
   { QORE_OPT_DATASOURCE_TRANSACTION_ID,
     "HAVE_DATASOURCE_TRANSACTION_ID",
     QO_OPTION,
     true
   },
};

const qore_option_s* qore_option_list = qore_option_list_l;

#define QORE_OPTION_LIST_SIZE (sizeof(qore_option_list_l) / sizeof(qore_option_s))

size_t qore_option_list_size = QORE_OPTION_LIST_SIZE;

int q_add_module_to_blacklist(const char* name, const char* msg) {
    return QMM.addModuleToBlacklist(name, msg);
}

bool qore_option_runtime_value(const qore_option_s& o) {
    // the options that also depend on how the library was initialized: the value of the matching constant
    // (HAVE_DETERMINISTIC_GC, HAVE_SIGNAL_HANDLING; qore#8357)
    if (!o.value) {
        return false;
    }
    if (!strcmp(o.option, QORE_OPT_DETERMINISTIC_GC)) {
        return qore_is_gc_enabled();
    }
    if (!strcmp(o.option, QORE_OPT_SIGNAL_HANDLING)) {
        return !(qore_library_options & QLO_DISABLE_SIGNAL_HANDLING);
    }
    return true;
}

bool q_get_option_value(const char* opt) {
    for (unsigned i = 0; i < QORE_OPTION_LIST_SIZE; ++i) {
        if (!strcasecmp(opt, qore_option_list_l[i].option)) {
            return qore_option_runtime_value(qore_option_list_l[i]);
        }
    }
    return false;
}

bool q_get_option_constant_value(const char* opt) {
    for (unsigned i = 0; i < QORE_OPTION_LIST_SIZE; ++i) {
        if (!strcasecmp(opt, qore_option_list_l[i].constant)) {
            return qore_option_runtime_value(qore_option_list_l[i]);
        }
    }
    return false;
}

// reads a field width or a precision; a number larger than INT_MAX is INT_MAX
static int get_number(char** param) {
    int num = 0;
    while (qore_isdigit(**param)) {
        int digit = **param - '0';
        num = num > (INT_MAX - digit) / 10 ? INT_MAX : num * 10 + digit;
        ++(*param);
    }
    //printd(5, "get_number(%x: %s) num: %d\n", *param, *param, num);
    return num;
}

// print options
#define P_JUSTIFY_LEFT      1
#define P_INCLUDE_PLUS      2
#define P_SPACE_FILL        4
#define P_ZERO_FILL         8

// A module can change the decimal point to a comma with setlocale() (issue 1556).
// Preserve the precision, exponent and padding of an explicit printf conversion.
static void q_normalize_decimal_point(QoreString& str, size_t offset) {
    if (char* p = const_cast<char*>(strchr(str.c_str() + offset, ','))) {
        *p = '.';
    }
}

// writes a NaN for a floating-point conversion of the printf functions as glibc writes it: the sign of a negative NaN,
// else '+' or ' ' by the flags; "nan" or "NAN" by the conversion; padded with spaces to the width (a '0' flag does not
// apply); the C library of macOS writes a NaN without any sign, even with the '+' flag (qore#8393)
static void q_concat_printf_nan(QoreString& str, double val, int opts, int width, bool upper) {
    assert(std::isnan(val));
    char buf[4];
    size_t len = 0;
    if (std::signbit(val)) {
        buf[len++] = '-';
    } else if (opts & P_INCLUDE_PLUS) {
        buf[len++] = '+';
    } else if ((opts & P_SPACE_FILL) && width != -1) {
        // the format has the ' ' flag only with a width
        buf[len++] = ' ';
    }
    memcpy(buf + len, upper ? "NAN" : "nan", 3);
    len += 3;
    unsigned pad = (width > 0 && static_cast<size_t>(width) > len) ? static_cast<unsigned>(width - len) : 0;
    if (pad && !(opts & P_JUSTIFY_LEFT)) {
        str.addch(' ', pad);
    }
    str.concat(buf, len);
    if (pad && (opts & P_JUSTIFY_LEFT)) {
        str.addch(' ', pad);
    }
}

bool qore_has_debug() {
#ifdef DEBUG
   return true;
#else
   return false;
#endif
}

static constinit QoreEnvFlag trace_cow_copy_env("QORE_TRACE_COW_COPY");

// documented in QoreLibIntern.h
void qore_trace_cow_copy(const AbstractQoreNode* node) {
    if (!trace_cow_copy_env.get() || !node) {
        return;
    }
    size_t size = 0;
    switch (node->getType()) {
        // note: safe; the argument is a node, never an inline short string, which no AbstractQoreNode holds
        case NT_STRING: size = static_cast<const QoreStringNode*>(node)->size(); break;
        case NT_LIST: size = static_cast<const QoreListNode*>(node)->size(); break;
        case NT_HASH: size = static_cast<const QoreHashNode*>(node)->size(); break;
        case NT_BINARY: size = static_cast<const BinaryNode*>(node)->size(); break;
        default: break;
    }
    fprintf(stderr, "QORE-COW-COPY: %s %zu\n", node->getTypeName(), size);
}

int parse_raise_stack_error(const QoreProgramLocation* loc) {
    // the library's initialization finalizes its builtin classes with no Program (qore_init()): there is no parse to
    // report the error to, and their hierarchies are fixed and shallow; with a small main thread stack (RLIMIT_STACK
    // of 192K or less), whose limit leaves less than its parse stack reserve above the depth of the initialization,
    // the error crashed the process instead of letting the parse of the program's code fail (qore#7663)
    if (!getProgram()) {
        return 0;
    }
    parseException(loc ? *loc : loc_builtin, QORE_PARSE_STACK_ERR, new QoreStringNode(QORE_PARSE_STACK_DESC));
    return -1;
}

const QoreException* qore_find_thread_stack_error(const ExceptionSink& xsink) {
    // a run-time stack error depends on the thread only in a thread whose total stack size is smaller than the default
    // thread stack size; with at least that much stack, the code that exceeded it is assumed to have a bug
    bool small_stack = q_thread_stack_smaller_than_default();
    for (const QoreException* e = qore_es_private::get(xsink)->head; e; e = e->next) {
        // the error code can be an inline short string, which has no QoreStringNode
        QoreStringDataHelper err(e->err);
        if (!err) {
            continue;
        }
        if (!strcmp(err.c_str(), QORE_PARSE_STACK_ERR) || !strcmp(err.c_str(), QORE_ALLOCATION_FAILURE_ERR)
                || (small_stack && !strcmp(err.c_str(), "STACK-LIMIT-EXCEEDED"))) {
            return e;
        }
    }
    return nullptr;
}

bool qore_has_thread_stack_error(const ExceptionSink& xsink) {
    return qore_find_thread_stack_error(xsink) != nullptr;
}

#ifndef NDEBUG
thread_local constinit const AbstractQoreNode* qore_parse_init_entry = nullptr;
#endif

thread_local constinit ParseNarrowedTypeScope* ParseNarrowedTypeScope::current = nullptr;
thread_local constinit bool ParseImplicitArgTypeHelper::narrowed = false;
thread_local constinit bool ParseImplicitArgTypeHelper::inferred = false;

void ParseNode::markNarrowedType(QoreValue val, bool inferred) {
    // a value has a type of its own, and only a parse node is evaluated
    if (val.hasNode()) {
        if (auto* node = dynamic_cast<ParseNode*>(val.getInternalNode())) {
            node->parse_analysis.setFlag(QoreParseAnalysis::NarrowedType);
            if (inferred) {
                node->parse_analysis.setFlag(QoreParseAnalysis::InferredType);
            }
        }
    }
}

bool ParseNode::valueHasNarrowedType(const QoreValue& val) {
    const auto* node = val.hasNode() ? dynamic_cast<const ParseNode*>(val.getInternalNode()) : nullptr;
    return node && node->hasNarrowedType();
}

bool ParseNode::valueHasInferredType(const QoreValue& val) {
    const auto* node = val.hasNode() ? dynamic_cast<const ParseNode*>(val.getInternalNode()) : nullptr;
    return node && node->hasInferredType();
}

namespace {
//! The nesting depth of the expressions being parse-initialized in this thread; see QORE_EVAL_STACK_CHECK_INTERVAL
thread_local unsigned parse_init_depth = 0;

#ifndef NDEBUG
//! Records the node whose parse initialization is made for its scope; see qore_parse_init_entry
class ParseInitEntryHelper {
public:
    explicit ParseInitEntryHelper(const AbstractQoreNode* n) : old(qore_parse_init_entry) {
        qore_parse_init_entry = n;
    }

    ~ParseInitEntryHelper() {
        qore_parse_init_entry = old;
    }

private:
    const AbstractQoreNode* old;
};
#endif

//! Counts a level of nesting of parse initialization for its scope
class ParseInitDepthHelper {
public:
    ParseInitDepthHelper() : depth(++parse_init_depth) {
    }

    ~ParseInitDepthHelper() {
        --parse_init_depth;
    }

    //! Returns the nesting depth of this level
    unsigned get() const {
        return depth;
    }

private:
    unsigned depth;
};
}

//! Raises the parse error for an expression that parse_init_value() cannot initialize in the thread's stack
/** The node is not parse-initialized, so it must not stay where the code containing it continues its own parse
    initialization: that code would use it as an initialized expression (the values of a hash that has no value types,
    a variable reference that is not resolved; issue #6047).  The parse has failed, and the expression is replaced
    with NOTHING of no known type.

    Out of line, so that it does not add to the code of parse_init_value() on its path for every expression

    @return -1
*/
static QORE_INTERN_NOINLINE int parse_init_value_stack_exceeded(AbstractQoreNode* n, QoreValue& val,
        QoreParseContext& parse_context) {
    const ParseNode* pn = dynamic_cast<const ParseNode*>(n);
    int rc = parse_raise_stack_error(pn ? pn->loc : nullptr);
    {
        ParseExceptionSink xsink;
        val.discard(*xsink);
        val = QoreValue();
    }
    parse_context.typeInfo = nullptr;
    return rc;
}

int parse_init_value(QoreValue& val, QoreParseContext& parse_context) {
    parse_context.analysis.clear();
    if (val.hasNode()) {
        AbstractQoreNode* n = val.getInternalNode();
        //printd(5, "parse_init_value() n: %p '%s'\n", n, get_type_name(n));
        // parse initialization recurses with the nesting of the code: it stops while enough stack remains
        if (q_thread_parse_stack_reserve_exceeded()) {
            return parse_init_value_stack_exceeded(n, val, parse_context);
        }
        // every nested expression is parse-initialized here, one level deeper than the expression containing it, so
        // flagging the nodes at every QORE_EVAL_STACK_CHECK_INTERVAL'th level makes the evaluation of any chain of
        // nested expressions check the stack at least that often; the node to flag is the one that parse
        // initialization leaves in the value, which is the one evaluated at run time
        ParseInitDepthHelper depth;
#ifndef NDEBUG
        ParseInitEntryHelper entry(n);
#endif
        int rc = n->parseInit(val, parse_context);
        if (!(depth.get() % QORE_EVAL_STACK_CHECK_INTERVAL) && val.hasNode()) {
            AbstractQoreNode* rn = val.getInternalNode();
            // only expressions are evaluated; values may be shared with code that is already running
            if (rn->needs_eval()) {
                rn->setEvalChecksStack();
            }
        }
        return rc;
    }

    parse_context.typeInfo = val.getFullTypeInfo();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    if (!val.isNothing()) {
        parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    }
    parse_context.analysis.known_type = parse_context.typeInfo;
    return 0;
}

int parse_init_same_level(AbstractQoreNode* n, QoreValue& val, QoreParseContext& parse_context) {
#ifndef NDEBUG
    ParseInitEntryHelper entry(n);
#endif
    return n->parseInit(val, parse_context);
}

void qore_set_result_parse_analysis(QoreParseContext& parse_context, const QoreTypeInfo* typeInfo) {
    parse_context.analysis.clear();
    if (!QoreTypeInfo::hasType(typeInfo)) {
        return;
    }
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.known_type = typeInfo;
    if (QoreTypeInfo::parseReturns(typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
        parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    }
}

QoreParseContext::QoreParseContext(LocalVar* oflag, QoreProgram* pgm) : pgm(pgm), oflag(oflag),
        class_ctx(oflag ? QoreTypeInfo::getUniqueReturnClass(oflag->getTypeInfo()) : nullptr) {
}

QoreAbstractIteratorBase::QoreAbstractIteratorBase() : tid(q_gettid()) {
}

QoreAbstractIteratorBase::~QoreAbstractIteratorBase() {
}

int QoreAbstractIteratorBase::check(ExceptionSink* xsink) const {
   if (tid != q_gettid()) {
      xsink->raiseException("ITERATOR-THREAD-ERROR", "this %s object was created in TID %d; it is an error to access it from any other thread (accessed from TID %d)", getName(), tid, q_gettid());
      return -1;
   }
   return 0;
}

QoreIteratorBase::QoreIteratorBase() {
}

QoreIteratorBase::~QoreIteratorBase() {
}

FeatureList::FeatureList() {
   // register default features
   push_back("sql");
   push_back("threads");
   push_back("DGC");
   push_back("NaNBoxing");
   push_back("HTTP2");
   push_back("HTTP3");
   push_back("JIT");
#ifdef DEBUG
   push_back("debug");
#endif
}

FeatureList::~FeatureList() {
}

// process a string argument from a *printf*-style string format specification
static void process_opt_string(QoreString& tbuf, QoreValue qv, int type, int opts, bool char_width, int width, ExceptionSink* xsink) {
    QoreStringValueHelper astr(qv);
    // use the character width and not the byte length for formatting fields if applicable
    int length = char_width ? astr->getCharWidth(xsink) : astr->size();
    //printd(5, "process_opt_string() astr: '%s' len: %d width: %d type: %d\n", astr->c_str(), length, width, type);
    if ((width != -1) && (length > width) && !type) {
        width = length;
    }
    if ((width != -1) && (length > width)) {
        if (char_width && type) {
            // count of positions
            int c = 0;
            // the characters of a string in a stateful encoding are walked in its text in UTF-8, as they have no
            // bytes of their own
            TempEncodingHelper walk_str;
            const QoreString* walk = *astr;
            if (qore_string_private::get(**astr)->isStateful()) {
                if (!walk_str.set(*astr, QCS_UTF8, xsink)) {
                    return;
                }
                walk = *walk_str;
            }
            UnicodeCharacterIterator i(*walk);
            while (i.next(xsink) && c < width) {
                int ucs = i.getValue();
                int w = qore_get_unicode_character_width(ucs);
                if ((c + w) > width) {
                    // pad with dots
                    while (c < width) {
                        tbuf.concat('.');
                        ++c;
                    }
                    break;
                }

                c += w;
                tbuf.concatUnicode(ucs, xsink);
                if (*xsink) {
                    break;
                }
            }
        } else {
            tbuf.concat(*astr, (size_t)width, xsink); // string encodings are converted here if necessary
        }
    } else {
        if ((width != -1) && (opts & P_JUSTIFY_LEFT)) {
            tbuf.concat(*astr, xsink);
            while (width > length) {
                tbuf.concat(' ');
                --width;
            }
        } else {
            while (width > length) {
                tbuf.concat(' ');
                --width;
            }
            tbuf.concat(*astr, xsink);
        }
    }
}

// if type = 0 then field widths are soft limits, otherwise they are hard
// the largest field width and precision of a conversion: an integer or floating-point conversion with no larger one
// has an output shorter than INT_MAX bytes (a double adds at most 311 characters to its precision), which every C
// library formats; the C libraries differ for longer outputs (glibc formats one of INT_MAX bytes, macOS fails), so the
// limit is checked before any is used
static constexpr int QORE_SPRINTF_MAX_FIELD = INT_MAX - 1024;

// the largest field width or precision that is not checked against the sandbox memory limit
static constexpr int QORE_SPRINTF_CHECKED_FIELD = 4096;

// the conversions whose field width or precision is checked against QORE_SPRINTF_MAX_FIELD
static const char QORE_SPRINTF_LIMITED_CONVERSIONS[] = "swpdoxXaAeEfFgG";

// raises an exception for a conversion with a field width or precision larger than QORE_SPRINTF_MAX_FIELD
static void process_opt_limit_error(const char* str, const char* param, ExceptionSink* xsink) {
    xsink->raiseException("SPRINTF-ERROR", "the format conversion \"%.*s\" has a field width or precision larger "
        "than %d", static_cast<int>(param - str + 1), str, QORE_SPRINTF_MAX_FIELD);
}

// raises an exception for a conversion whose output cannot be formatted, as it would be longer than INT_MAX characters
static void process_opt_format_error(const char* str, const char* param, ExceptionSink* xsink) {
    xsink->raiseException("SPRINTF-ERROR", "the output of the format conversion \"%.*s\" cannot be formatted, as "
        "it would be longer than %d characters", static_cast<int>(param - str + 1), str, INT_MAX);
}

// appends a field width or a precision to the C format of a conversion
static char* process_opt_append_number(char* f, const char* end, int num) {
    int rc = snprintf(f, end - f, "%d", num);
    // the format buffer is sized for the longest int
    assert(rc > 0 && rc < end - f);
    return f + rc;
}

static int process_opt(QoreString *cstr, char* param, QoreValue qv, int type, bool& arg_used, ExceptionSink* xsink) {
    assert(arg_used == true);
    char* str = param;
    int opts = 0;
    int width = -1;
    int decimals = -1;
    // the C format of the conversion: '%', at most three flags, the width, '.' and the precision (each an int of at
    // most 11 characters), the length modifier ("ll", "I64" or MPFR's 'R'), the conversion and the terminator
    char fmt[1 + 3 + 11 + 1 + 11 + 3 + 1 + 1], *f;
    const char* fmt_end = fmt + sizeof(fmt);
    QoreString tbuf(cstr->getEncoding());

    printd(5, "process_opt(): param: %s type: %d qv->getType(): %s refs: %d\n",
            param, type, qv.getTypeName(), qv.hasNode() ? qv.getInternalNode()->reference_count() : -1);
    qore_type_t t = qv.getType();
#ifdef DEBUG
    if (t == NT_STRING) {
        QoreStringValueHelper nstr(qv);
        printd(5, "process_opt() %p (%d) \"%s\"\n", nstr->getBuffer(), (int)(nstr->strlen()), nstr->getBuffer());
    }
#endif

    // if it's just '%%' then output a single '%' and do not process arguments
    if (param[1] == '%') {
        cstr->concat('%');
        arg_used = false;
        return 1;
    }

    loop:
    switch (*(++param)) {
        case '-': opts |= P_JUSTIFY_LEFT; goto loop;
        case '+': opts |= P_INCLUDE_PLUS; goto loop;
        case ' ': opts |= P_SPACE_FILL; opts &= ~P_ZERO_FILL; goto loop;
        case '0': opts |= P_ZERO_FILL; opts &= ~P_SPACE_FILL; goto loop;
    }
    if (qore_isdigit(*param)) {
        width = get_number(&param);
    }
    if ((*param) == '.') {
        param++;
        decimals = get_number(&param);
    }
    if (decimals < 0) {
        decimals = -1;
    }

    if ((width > QORE_SPRINTF_MAX_FIELD || decimals > QORE_SPRINTF_MAX_FIELD) && *param
            && strchr(QORE_SPRINTF_LIMITED_CONVERSIONS, *param)) {
        process_opt_limit_error(str, param, xsink);
        return static_cast<int>(param - str);
    }
    // the field is built in a string of its own and then copied to the output: a large one is checked against the
    // sandbox memory limit first
    if ((width > QORE_SPRINTF_CHECKED_FIELD || decimals > QORE_SPRINTF_CHECKED_FIELD) && *param
        && strchr(QORE_SPRINTF_LIMITED_CONVERSIONS, *param)) {
        // only the floating-point conversions use a precision
        int field = strchr("aAeEfFgG", *param) ? std::max(width, decimals) : width;
        if (field > 0
            && qore_sb_check_alloc(qore_sb_mul(static_cast<size_t>(field), 2), xsink, "string formatting")) {
            return static_cast<int>(param - str);
        }
    }

    char p = *param;
    switch (*param) {
        case 's': {
            process_opt_string(tbuf, qv, type, opts, false, width, xsink);
            break;
        }
        case 'w': {
            process_opt_string(tbuf, qv, type, opts, true, width, xsink);
            break;
        }
        case 'p':
            p = 'x';
        case 'd':
        case 'o':
        case 'x':
        case 'X': {
            // recreate the sprintf format argument
            f = fmt;
            *(f++) = '%';
            if (opts & P_JUSTIFY_LEFT) {
                *(f++) = '-';
            }
            if (opts & P_INCLUDE_PLUS) {
                *(f++) = '+';
            }
            if (width != -1) {
                if (opts & P_SPACE_FILL) {
                    *(f++) = ' ';
                } else if (opts & P_ZERO_FILL) {
                    *(f++) = '0';
                }
                f = process_opt_append_number(f, fmt_end, width);
            }
#ifdef _Q_WINDOWS
            *(f++) = 'I';
            *(f++) = '6';
            *(f++) = '4';
#else
            *(f++) = 'l';
            *(f++) = 'l';
#endif
            *(f++) = p; // 'd', etc;
            *f = '\0';
            assert(f < fmt_end);
            int64 val = qv.getAsBigInt();
            if (qore_string_private::get(tbuf)->sprintfChecked(fmt, val)) {
                process_opt_format_error(str, param, xsink);
                return static_cast<int>(param - str);
            }
            if (type && (width != -1)) {
                tbuf.terminate(width);
            }
            break;
        }
        case 'A':
        case 'a':
        case 'G':
        case 'g':
        case 'F':
        case 'f':
        case 'E':
        case 'e': {
            // recreate the sprintf format argument
            f = fmt;
            *(f++) = '%';
            if (opts & P_JUSTIFY_LEFT) {
                *(f++) = '-';
            }
            if (opts & P_INCLUDE_PLUS) {
                *(f++) = '+';
            }
            if (width != -1) {
                if (opts & P_SPACE_FILL) {
                    *(f++) = ' ';
                } else if (opts & P_ZERO_FILL) {
                    *(f++) = '0';
                }
                f = process_opt_append_number(f, fmt_end, width);
            }
            if (decimals != -1) {
                *(f++) = '.';
                f = process_opt_append_number(f, fmt_end, decimals);
            }
            if (t == NT_NUMBER) {
                *(f++) = QORE_MPFR_SPRINTF_ARG;
                *(f++) = *param; // a|A|e|E|f|F|g|G
                *f = '\0';
                assert(f < fmt_end);
                // the integer part of a number can be long enough to make the output longer than INT_MAX characters
                if (qore_number_private::sprintf(*qv.get<const QoreNumberNode>(), tbuf, fmt)) {
                    process_opt_format_error(str, param, xsink);
                    return static_cast<int>(param - str);
                }
            } else {
                *(f++) = *param; // a|A|e|E|f|F|g|G
                *f = '\0';
                assert(f < fmt_end);
                double val = qv.getAsFloat();
                size_t offset = tbuf.size();
                if (std::isnan(val)) [[unlikely]] {
                    q_concat_printf_nan(tbuf, val, opts, width, *param >= 'A' && *param <= 'Z');
                } else if (qore_string_private::get(tbuf)->sprintfChecked(fmt, val)) {
                    process_opt_format_error(str, param, xsink);
                    return static_cast<int>(param - str);
                }
                q_normalize_decimal_point(tbuf, offset);
                //printd(5, "fmt: '%s' val: %f tbuf: '%s'\n", fmt, val, tbuf.c_str());
            }
            if (type && (width != -1)) {
                tbuf.terminate(width);
            }
            break;
        }
        case 'n':
        case 'N': {
            QoreNodeAsStringHelper t(qv, *param == 'N'
                                    ? (width == -1 ? FMT_NORMAL : width)
                                    : FMT_NONE, xsink);
            tbuf.concat(*t, xsink);
            break;
        }
        case 'y': {
            QoreNodeAsStringHelper t(qv, FMT_YAML_SHORT, xsink);
            tbuf.concat(*t, xsink);
            break;
        }
        case 'Y': {
            QoreNodeAsStringHelper t(qv, FMT_YAML_LONG, xsink);
            tbuf.concat(*t, xsink);
            break;
        }
        default:
            // if the format argument is not understood, then make sure and just consume the '%' char
            tbuf.concat('%');
            param = str;
            arg_used = false;
    }

    cstr->concat(&tbuf, xsink);
    return (int)(param - str);
}

static QoreStringNode* qore_sprintf_intern(ExceptionSink* xsink, const QoreStringNode* fmt,
    const QoreListNode* arg_list, size_t arg_offset, int field, int last_arg = -1,
    bool ignore_broken_sprintf = false) {
    // a format string in an encoding that is not ASCII-compatible is processed in UTF-8, and the result is converted
    // back to its encoding: a conversion specification is not ASCII bytes in such an encoding (UTF-16*, EBCDIC), and
    // a "%" can be part of a shifted run in a stateful encoding (ex: "+ACU-" in UTF-7)
    if (!fmt->getEncoding()->isAsciiCompat()) {
        SimpleRefHolder<QoreStringNode> utf8_fmt(fmt->convertEncoding(QCS_UTF8, xsink));
        if (!utf8_fmt) {
            return nullptr;
        }
        SimpleRefHolder<QoreStringNode> rv(qore_sprintf_intern(xsink, *utf8_fmt, arg_list, arg_offset, field,
            last_arg, ignore_broken_sprintf));
        if (!rv) {
            return nullptr;
        }
        return rv->convertEncoding(fmt->getEncoding(), xsink);
    }
    SimpleRefHolder<QoreStringNode> buf(new QoreStringNode(fmt->getEncoding()));

    // Native formatting uses its source-bound invocation, or canonical semantics without a Qore call site.
    bool broken_sprintf = !ignore_broken_sprintf && qore_get_native_semantic_policy().brokenSprintf();

    const char* pstr = fmt->c_str();
    size_t l = fmt->strlen();
    size_t arg_size = last_arg == -1
        ? (arg_list ? arg_list->size() : 0)
        : QORE_MIN(static_cast<size_t>(last_arg), arg_list ? arg_list->size() : 0);

    // the bytes that the arguments add to the text
    QoreTextWork work(**buf);
    //printd(5, "qore_sprintf_intern() bs: %d arg_offset: %zd arg_size: %zd last_arg: %d arg_list: %p (%zd) fmt: '%s'\n", broken_sprintf, arg_offset, arg_size, last_arg, arg_list, arg_list ? arg_list->size() : 0, fmt->c_str());
    for (size_t i = 0; i < l; ++i) {
        if (pstr[i] == '%' && (!broken_sprintf || arg_offset < arg_size)) {
            bool arg_used = true;
            bool use_arg;
            QoreValue param_value{};
            if (arg_offset < arg_size) {
                param_value = get_param_value(arg_list, arg_offset++);
                use_arg = true;
            } else {
                use_arg = false;
            }
            i += process_opt(*buf, (char*)&pstr[i], param_value, field, arg_used, xsink);
            if (*xsink || work.check(xsink)) {
                return nullptr;
            }
            if (use_arg && !arg_used) {
                --arg_offset;
            }
        } else {
            buf->concat(pstr[i]);
            if (pstr[i] == '%' && pstr[i+1] == '%') {
                ++i;
            }
        }
    }

    return buf.release();
}

QoreStringNode* q_sprintf(const QoreListNode* params, int field, int offset, ExceptionSink* xsink) {
    assert(xsink);

    QoreValue pv = get_param_value(params, offset);
    if (pv.getType() != NT_STRING) {
        return new QoreStringNode;
    }

    QoreStringNodeValueHelper fmt(pv);
    return qore_sprintf_intern(xsink, *fmt, params, offset + 1, field, -1, false);
}

QoreStringNode* q_vsprintf(const QoreListNode* params, int field, int offset, ExceptionSink* xsink) {
    assert(xsink);
    QoreValue pv = get_param_value(params, offset);
    if (pv.getType() != NT_STRING) {
        return new QoreStringNode;
    }

    QoreStringNodeValueHelper fmt(pv);

    pv = get_param_value(params, offset + 1);
    int arg_offset;
    int last_arg;
    const QoreListNode* arg_list;
    // issue #3184: vsprintf(fmt, ()) resulted in non-broken behavior as a corner case
    bool ignore_broken_sprintf = false;
    if (pv.getType() == NT_LIST) {
        arg_list = pv.get<const QoreListNode>();
        arg_offset = 0;
        last_arg = -1;
        ignore_broken_sprintf = arg_list->empty();
    } else {
        // only process the single argument from the top-level arg list
        if (pv.isNothing()) {
            arg_list = nullptr;
            arg_offset = 0;
            last_arg = 0;
        } else {
            arg_list = params;
            arg_offset = offset + 1;
            last_arg = offset + 2;
        }
    }

    return qore_sprintf_intern(xsink, *fmt, arg_list, arg_offset, field, last_arg, ignore_broken_sprintf);
}

thread_local constinit QoreFormatBoundsHelper* QoreFormatBoundsHelper::graph = nullptr;

// set while objects are formatted with their public members only in this thread
static thread_local constinit bool format_public_members = false;

QoreFormatPublicMembersHelper::QoreFormatPublicMembersHelper() : previous(format_public_members) {
    format_public_members = true;
}

QoreFormatPublicMembersHelper::~QoreFormatPublicMembersHelper() {
    format_public_members = previous;
}

bool QoreFormatPublicMembersHelper::active() {
    return format_public_members;
}

QoreFormatBoundsHelper::~QoreFormatBoundsHelper() {
    if (entered) {
        ctx->exitContainer();
    }
    if (output) {
        graph = previous;
        if (objects) {
            for (const auto& entry : *objects) {
                const_cast<QoreObject*>(entry.first)->tDeref();
            }
        }
    }
}

bool QoreFormatBoundsHelper::renderSharedObject(QoreString& str, const QoreObject& obj, int foff) {
    if (ctx && !ctx->expandsShared()) {
        return false; // explicitly bounded formatting uses its own anchors and aliases
    }
    assert(graph && graph->output == &str);
    auto& objects = graph->objects;
    if (!objects) {
        objects.reset(new ObjectIds);
    }
    auto entry = objects->emplace(&obj, objects->size() + 1);
    if (entry.second) {
        // Keep the address valid if another thread changes the graph. Existence references allow
        // the Qore destructor to run normally, and their release does not execute user code.
        obj.tRef();
        return false;
    }
    if (foff < FMT_YAML_LONG) {
        str.addch(' ', FMT_YAML_LONG - foff);
    }
    if (q_yaml_format(foff)) {
        str.sprintf("\"{reference to %s object #%zu}\"", obj.getClassName(), entry.first->second);
    } else {
        str.sprintf("{reference to %s object #%zu}", obj.getClassName(), entry.first->second);
    }
    return true;
}

// applies the format bounds while the standard formatter expands the value, so that the bounds work with every
// value format specification ("%n", "%N", "%y", and "%Y") and their output formats are preserved
void QoreFormatBoundsContext::scan(const QoreValue val) {
    unsigned nodes = 0;
    scanIntern(val, 0, nodes);
}

//! the nesting depth from which the scan of the format bounds continues without recursion (qore#6117)
static constexpr unsigned QORE_FORMAT_SCAN_RECURSION_LIMIT = 64;

bool QoreFormatBoundsContext::scanEnter(const QoreValue val, unsigned depth, unsigned& nodes) {
    const AbstractQoreNode* node;
    switch (val.getType()) {
        case NT_HASH:
        case NT_LIST:
        case NT_OBJECT:
            node = val.getInternalNode();
            break;
        default:
            return false;
    }

    if (nodes >= max_scan_nodes) {
        return false;
    }
    ++nodes;

    nmap_t::iterator i = counts.lower_bound(node);
    if (i != counts.end() && i->first == node) {
        // the container is already known; count the reference and do not expand it again; this also terminates
        // the scan of recursive references
        ++(i->second);
        return false;
    }
    counts.insert(i, nmap_t::value_type(node, 1));

    return !bounds.max_depth || depth < bounds.max_depth;
}

namespace {
// releases the copy of the data of an object, or of a list or hash, that the scan expands; as in the recursive scan,
// an exception raised by the release is reported when the sink is destroyed
struct FormatScanDataDeref {
    template <typename T>
    void operator()(T* c) const {
        ExceptionSink xs;
        c->deref(&xs);
    }
};

// a container whose values the scan without recursion is scanning, and the position in it
class FormatScanFrame {
public:
    FormatScanFrame(const QoreValue val, unsigned depth) : depth(depth) {
        switch (val.getType()) {
            case NT_HASH:
                // the contents that the container has now: they can change through a weak reference (qore#9670)
                data.reset(qore_hash_private::get(*val.get<const QoreHashNode>())->copyIfDesignated());
                hash_iter.reset(new ConstHashIterator(data ? data.get() : val.get<const QoreHashNode>()));
                break;
            case NT_LIST:
                list_data.reset(qore_list_private::get(*val.get<const QoreListNode>())->copyIfDesignated());
                list = list_data ? list_data.get() : val.get<const QoreListNode>();
                break;
            case NT_OBJECT: {
                // any exception here is ignored; the format pass reports it
                ExceptionSink xs;
                data.reset(qore_object_private::get(*val.get<const QoreObject>())->copyDataForCaller(&xs, false));
                xs.clear();
                if (data) {
                    hash_iter.reset(new ConstHashIterator(data.get()));
                }
                break;
            }
            default:
                assert(false);
                break;
        }
    }

    // gets the next value in the container; returns false if there are no more
    bool next(QoreValue& value) {
        if (list) {
            if (list_pos == list->size()) {
                return false;
            }
            value = list->retrieveEntry(list_pos++);
            return true;
        }
        if (!hash_iter || !hash_iter->next()) {
            return false;
        }
        value = hash_iter->get();
        return true;
    }

    unsigned depth;

private:
    const QoreListNode* list = nullptr;
    size_t list_pos = 0;
    std::unique_ptr<QoreHashNode, FormatScanDataDeref> data;
    std::unique_ptr<QoreListNode, FormatScanDataDeref> list_data;
    std::unique_ptr<ConstHashIterator> hash_iter;
};
}

// cold and not inlined: it must not change how the recursive scan, which scans the values met in practice, is compiled
__attribute__((cold, noinline)) void QoreFormatBoundsContext::scanWithoutRecursion(const QoreValue val, unsigned depth,
        unsigned& nodes) {
    // the values are scanned in the same order as by the recursion in scanIntern()
    std::vector<FormatScanFrame> stack;
    stack.emplace_back(val, depth);
    while (!stack.empty()) {
        QoreValue value;
        if (!stack.back().next(value)) {
            stack.pop_back();
            continue;
        }
        unsigned child_depth = stack.back().depth + 1;
        if (scanEnter(value, child_depth, nodes)) {
            stack.emplace_back(value, child_depth);
        }
    }
}

void QoreFormatBoundsContext::scanIntern(const QoreValue val, unsigned depth, unsigned& nodes) {
    if (!scanEnter(val, depth, nodes)) {
        return;
    }

    // a deeply nested value is scanned without recursion, so that it cannot overflow the stack (qore#6117)
    if (depth >= QORE_FORMAT_SCAN_RECURSION_LIMIT) {
        scanWithoutRecursion(val, depth, nodes);
        return;
    }

    switch (val.getType()) {
        case NT_HASH: {
            QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> snapshot(val.get<const QoreHashNode>(), nullptr);
            ConstHashIterator hi(*snapshot);
            while (hi.next()) {
                scanIntern(hi.get(), depth + 1, nodes);
            }
            break;
        }
        case NT_LIST: {
            QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(val.get<const QoreListNode>(), nullptr);
            ConstListIterator li(*snapshot);
            while (li.next()) {
                scanIntern(li.getValue(), depth + 1, nodes);
            }
            break;
        }
        case NT_OBJECT: {
            // any exception here is ignored; the format pass reports it
            ExceptionSink xs;
            QoreHashNodeHolder h(qore_object_private::get(*val.get<const QoreObject>())->copyDataForCaller(&xs, false),
                &xs);
            xs.clear();
            if (h) {
                ConstHashIterator hi(*h);
                while (hi.next()) {
                    scanIntern(hi.get(), depth + 1, nodes);
                }
            }
            break;
        }
        default:
            assert(false);
            break;
    }
}

int QoreFormatBoundsContext::enterContainer(QoreString& str, const AbstractQoreNode* node, const char* elision) {
    if (overBudget(str)) {
        return 1;
    }

    // a container already expanded is rendered as an alias to its anchor; there are no anchors with expand_shared
    nmap_t::const_iterator ai = anchors.find(node);
    if (ai != anchors.end()) {
        str.sprintf("*%u", ai->second);
        return 1;
    }

    if (bounds.max_depth && depth >= bounds.max_depth) {
        truncated = true;
        str.concat(elision);
        return 1;
    }

    // containers referenced only once cannot be referenced again and therefore get no anchor; containers not
    // reached by the scan pass are treated as if they were shared, as they could be referenced recursively
    if (!bounds.expand_shared) {
        nmap_t::const_iterator ci = counts.find(node);
        if (ci == counts.end() || ci->second > 1) {
            unsigned id = ++last_anchor;
            anchors[node] = id;
            str.sprintf("&%u ", id);
        }
    }

    ++depth;
    return 0;
}

bool QoreFormatBoundsContext::elideElements(QoreString& str, size_t count, size_t total) {
    if (bounds.max_elements && count >= bounds.max_elements) {
        truncated = true;
        str.sprintf("...<%zu more>", total - count);
        return true;
    }
    return overBudget(str);
}

bool QoreFormatBoundsContext::elideKey(QoreString& str, const char* key, bool yaml) {
    const size_t rem = remaining(str);
    size_t len = strlen(key);
    if (len <= rem) {
        return false;
    }
    if (rem) {
        // the beginning of the key, up to the end of a character
        len = rem;
        for (int i = 0; i < 3 && len && (static_cast<unsigned char>(key[len]) & 0xc0) == 0x80; ++i) {
            --len;
        }
        if (yaml) {
            // the YAML formats quote a key with control characters and escape them, also in a part of it
            q_concat_yaml_key(str, std::string(key, len).c_str());
        } else {
            str.concat(key, len);
        }
        str.concat("...<truncated>");
        truncated = ended = true;
    } else {
        overBudget(str);
    }
    return true;
}

bool QoreFormatBoundsContext::elideNumber(QoreString& str, size_t size) {
    // the size is that of the longest text: a number that is not large is always rendered, as the output of any other
    // value that is not a string can exceed the limit by its size
    constexpr size_t MinSize = 1024;
    if (size <= MinSize || size <= remaining(str)) {
        return false;
    }
    str.concat("<number>...<truncated>");
    truncated = true;
    return true;
}

int QoreFormatBoundsContext::renderString(QoreString& str, const QoreStringNode* val, int foff,
        ExceptionSink* xsink) {
    size_t rem = remaining(str);
    if (val->strlen() <= rem) {
        return 0;
    }
    if (!rem) {
        overBudget(str);
        return 1;
    }

    // the budget is in bytes and substr() takes characters, so the string rendered here can be longer than the
    // budget in a multi-byte encoding, as can the escapes of the YAML formats (up to 6 bytes for a character); the
    // budget check made before the next value is rendered ends the output in any case
    SimpleRefHolder<QoreStringNode> sub;
    if (val->getEncoding() == QCS_UTF8 && !qore_string_encoding_valid(*val)) {
        // substr() raises an exception for a string that is not valid; such a string is written as it is when it fits,
        // so its beginning is written as bytes, which do not end inside of a character that begins there
        size_t len = rem;
        for (int i = 0; i < 3 && len && (static_cast<unsigned char>(val->c_str()[len]) & 0xc0) == 0x80; ++i) {
            --len;
        }
        sub = new QoreStringNode(val->c_str(), len, QCS_UTF8);
    } else {
        sub = val->substr(0, static_cast<qore_offset_t>(rem), xsink);
        if (*xsink) {
            return -1;
        }
    }
    if (sub->size() == val->size()) {
        // nothing is left out: as many characters as bytes are left, and a character has more than one here
        return 0;
    }
    // the YAML formats also escape control characters (qore#301)
    if (q_yaml_format(foff)) {
        if (q_concat_yaml_quoted(str, **sub, '"', xsink)) {
            return -1;
        }
    } else {
        str.concat('"');
        str.concatEscape(*sub, '"', '\\', xsink);
        if (*xsink) {
            return -1;
        }
        str.concat('"');
    }
    str.concat("...<truncated>");
    truncated = ended = true;
    return 1;
}

namespace {
//! returns True if the conversion character consumes an argument in process_opt()
static bool format_conversion_uses_arg(char conv) {
    switch (conv) {
        case 's':
        case 'w':
        case 'p':
        case 'd':
        case 'o':
        case 'x':
        case 'X':
        case 'A':
        case 'a':
        case 'G':
        case 'g':
        case 'F':
        case 'f':
        case 'E':
        case 'e':
        case 'n':
        case 'N':
        case 'y':
        case 'Y':
            return true;
        default:
            return false;
    }
}

//! returns True if the conversion character expands a value and therefore has to be bounded
static bool format_conversion_is_value(char conv) {
    return conv == 'n' || conv == 'N' || conv == 'y' || conv == 'Y';
}

//! returns the format offset used by process_opt() for a value conversion character
/** @param conv the conversion character
    @param width the field width given with the conversion or -1 if none was given; the field width is the
    format offset with the "%N" conversion
*/
static int format_conversion_offset(char conv, int width) {
    switch (conv) {
        case 'n':
            return FMT_NONE;
        case 'N':
            return width == -1 ? FMT_NORMAL : width;
        case 'Y':
            return FMT_YAML_LONG;
        default:
            assert(conv == 'y');
            return FMT_YAML_SHORT;
    }
}
}

QoreStringNode* q_format_bounded(const QoreValue val, int foff, const QoreFormatBounds& bounds,
        ExceptionSink* xsink) {
    assert(xsink);
    QoreFormatBoundsContext ctx(bounds);
    if (!bounds.expand_shared) {
        ctx.scan(val);
    }

    SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
    QoreFormatBoundsContextHelper ch(&ctx);
    if (val.getAsString(**rv, foff, xsink)) {
        return nullptr;
    }
    return rv.release();
}

static QoreStringNode* qore_sprintf_bounded_intern(ExceptionSink* xsink, const QoreString& fmt,
        const QoreListNode* args, size_t arg_offset, int field, const QoreFormatBounds& bounds) {
    assert(xsink);

    // see qore_sprintf_intern()
    if (!fmt.getEncoding()->isAsciiCompat()) {
        TempEncodingHelper utf8_fmt(fmt, QCS_UTF8, xsink);
        if (!utf8_fmt) {
            return nullptr;
        }
        SimpleRefHolder<QoreStringNode> rv(qore_sprintf_bounded_intern(xsink, **utf8_fmt, args, arg_offset, field,
            bounds));
        if (!rv) {
            return nullptr;
        }
        return rv->convertEncoding(fmt.getEncoding(), xsink);
    }

    // the value-formatting conversions are rendered here subject to the bounds given and are replaced by "%s"
    // conversions taking the rendered string; all other conversions are passed through to the standard formatter
    SimpleRefHolder<QoreStringNode> new_fmt(new QoreStringNode(fmt.getEncoding()));
    ReferenceHolder<QoreListNode> new_args(new QoreListNode(autoTypeInfo), xsink);

    const char* pstr = fmt.c_str();
    size_t len = fmt.strlen();
    size_t arg_size = args ? args->size() : 0;

    for (size_t i = 0; i < len; ++i) {
        if (pstr[i] != '%') {
            new_fmt->concat(pstr[i]);
            continue;
        }

        // find the conversion character; flags, the field width, and the precision precede it
        size_t j = i + 1;
        while (j < len && pstr[j] != '%' && !qore_isalpha(pstr[j])) {
            ++j;
        }
        if (j == len) {
            // an incomplete conversion at the end of the format string is output verbatim
            new_fmt->concat(&pstr[i], len - i);
            break;
        }

        char conv = pstr[j];
        if (conv == '%' && j == i + 1) {
            new_fmt->concat("%%");
            i = j;
            continue;
        }

        bool uses_arg = format_conversion_uses_arg(conv) && arg_offset < arg_size;
        if (uses_arg && format_conversion_is_value(conv)) {
            // the value is rendered here in the format given by the conversion and subject to the bounds; the
            // conversion is replaced by "%s" taking the string rendered
            const char* wstr = &pstr[i + 1];
            int width = qore_isdigit(*wstr)
                ? get_number(const_cast<char**>(&wstr))
                : -1;
            SimpleRefHolder<QoreStringNode> val(q_format_bounded(args->retrieveEntry(arg_offset++),
                format_conversion_offset(conv, width), bounds, xsink));
            if (!val) {
                return nullptr;
            }
            new_args->push(val.release(), xsink);
            new_fmt->concat("%s");
        } else {
            new_fmt->concat(&pstr[i], j - i + 1);
            if (uses_arg) {
                new_args->push(args->getReferencedEntry(arg_offset++), xsink);
            }
        }
        i = j;
    }

    return qore_sprintf_intern(xsink, *new_fmt, *new_args, 0, field, -1, true);
}

QoreStringNode* q_vsprintf_bounded(const QoreString& fmt, const QoreListNode* args, int field,
        const QoreFormatBounds& bounds, ExceptionSink* xsink) {
    return qore_sprintf_bounded_intern(xsink, fmt, args, 0, field, bounds);
}

QoreStringNode* q_sprintf_bounded(const QoreListNode* params, int field, int offset,
        const QoreFormatBounds& bounds, ExceptionSink* xsink) {
    assert(xsink);
    QoreValue pv = get_param_value(params, offset);
    if (pv.getType() != NT_STRING) {
        return new QoreStringNode;
    }
    QoreStringNodeValueHelper fmt(pv);
    return qore_sprintf_bounded_intern(xsink, **fmt, params, offset + 1, field, bounds);
}

namespace {
//! counts the parts of a value until a limit is exceeded; see q_value_exceeds()
class ValuePartsCounter {
public:
    ValuePartsCounter(int64 limit, unsigned max_depth, ExceptionSink* xsink) : left(limit),
            max_depth(max_depth), xsink(xsink) {
    }

    //! returns true if the count ends: the limit is exceeded or an exception was raised
    bool add(const QoreValue v, unsigned depth) {
        qore_type_t t = v.getType();
        switch (t) {
            case NT_STRING: {
                // also a short string or an enum value, which have no node of their own
                QoreStringDataHelper str(v);
                return countParts(str.size());
            }
            case NT_BINARY:
                return countParts(v.get<const BinaryNode>()->size());
            case NT_NUMBER:
                // a number of a few bytes can have a text of any size
                return countParts(qore_number_private::get(*v.get<const QoreNumberNode>())->getMaxTextSize());
            case NT_LIST:
            case NT_HASH:
                return countParts(0) || addContainer(v.getInternalNode(), t, depth);
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH: {
                if (countParts(0)) {
                    return true;
                }
                ReferenceHolder<> n(qore_weak_container_target(v), xsink);
                return n && addContainer(*n, n->getType(), depth);
            }
            default:
                return countParts(0);
        }
    }

private:
    //! how many bytes of a string or of binary data count as one more part
    static constexpr size_t PartBytes = 256;
    //! how many parts are counted until the cancellation of the thread and the limits of a sandbox are looked at
    static constexpr int64 CheckInterval = 1024;

    int64 left;
    //! the least parts that the lists and hashes that are being visited still have
    int64 pending = 0;
    int64 unchecked = 0;
    const unsigned max_depth;
    ExceptionSink* xsink;

    bool countParts(size_t bytes) {
        const int64 n = 1 + static_cast<int64>(bytes / PartBytes);
        left -= n;
        if (left < 0) {
            return true;
        }
        if ((unchecked += n) >= CheckInterval) {
            unchecked = 0;
            return qore_check_cancel(xsink, "value_exceeds()");
        }
        return false;
    }

    bool addContainer(const AbstractQoreNode* n, qore_type_t t, unsigned depth) {
        if (depth >= max_depth) {
            return false;
        }
        // the caller gives the depth, and the code that calls can have used most of its stack
        if (q_check_stack(xsink)) {
            return true;
        }
        // another thread can change a list or hash that a weak reference designates: a copy of it is read
        ValueHolder copy(xsink);
        if (qore_weak_designated_container(n)) {
            copy = qore_weak_designated_snapshot(n, false, xsink);
            if (*xsink) {
                return true;
            }
            n = copy->getInternalNode();
        }
        // the count ends as soon as what is left cannot be enough: the copies that are held at the same time, such as
        // those of a list that a weak reference in it designates, have no more elements than the limit in this way
        pending += t == NT_LIST ? static_cast<const QoreListNode*>(n)->size()
            : 2 * static_cast<const QoreHashNode*>(n)->size();
        if (pending > left) {
            return true;
        }
        if (t == NT_LIST) {
            ConstListIterator it(static_cast<const QoreListNode*>(n));
            while (it.next()) {
                --pending;
                if (add(it.getValue(), depth + 1)) {
                    return true;
                }
            }
            return false;
        }
        ConstHashIterator it(static_cast<const QoreHashNode*>(n));
        while (it.next()) {
            pending -= 2;
            if (countParts(strlen(it.getKey())) || add(it.get(), depth + 1)) {
                return true;
            }
        }
        return false;
    }
};
}

bool q_value_exceeds(const QoreValue val, int64 parts, unsigned max_depth, ExceptionSink* xsink) {
    assert(xsink);
    assert(parts >= 0);
    return ValuePartsCounter(parts, max_depth, xsink).add(val, 0) && !*xsink;
}

int q_get_format_bounds(QoreFormatBounds& bounds, const QoreHashNode* h, ExceptionSink* xsink) {
    assert(xsink);
    if (!h) {
        return 0;
    }

    struct {
        const char* key;
        size_t* val;
    } limits[] = {
        {"max_bytes", &bounds.max_bytes},
        {"max_elements", &bounds.max_elements},
    };

    for (auto& i : limits) {
        QoreValue v = h->getKeyValue(i.key);
        if (v.isNothing()) {
            continue;
        }
        int64 iv = v.getAsBigInt();
        if (iv < 0) {
            xsink->raiseException("FORMAT-BOUNDS-ERROR", "format bounds key \"%s\" cannot be negative (got "
                QLLD ")", i.key, iv);
            return -1;
        }
        *i.val = static_cast<size_t>(iv);
    }

    QoreValue v = h->getKeyValue("max_depth");
    if (!v.isNothing()) {
        int64 iv = v.getAsBigInt();
        if (iv < 0) {
            xsink->raiseException("FORMAT-BOUNDS-ERROR", "format bounds key \"max_depth\" cannot be negative "
                "(got " QLLD ")", iv);
            return -1;
        }
        bounds.max_depth = iv > UINT_MAX ? UINT_MAX : static_cast<unsigned>(iv);
    }

    bounds.expand_shared = h->getKeyValue("expand_shared").getAsBool();
    return 0;
}

//! returns the class context of the caller if it may access the private members of \a cls, otherwise nullptr
/** As the lookups of method calls (see QoreClass::findStaticMethod()): a class context outside the class hierarchy of
    \a cls has no more access than code without a class context (qore#6782)
*/
static const qore_class_private* runtime_call_ref_ctx(const qore_class_private* cls) {
    const qore_class_private* class_ctx = runtime_get_class();
    return class_ctx && cls->runtimeCheckPrivateClassAccess(class_ctx) ? class_ctx : nullptr;
}

//! returns true if the caller may access the private members of \a cls (see runtime_call_ref_ctx())
static bool runtime_call_ref_ctx_may_access(const qore_class_private* cls) {
    return runtime_call_ref_ctx(cls) != nullptr;
}

//! finds the method that a call reference by name gives the caller, as a method call of the name finds it
/** The lookup has the caller's class context only if it may access the class; a caller without such a context gets
    the public method of the name if the method found first is not public (qore#6704, qore#6782), and a caller with
    such a context the method of the name that it can call, skipping a private method of a class that it may not
    access, such as one of another parent class of the object (qore#6759)

    @param callable set to true if the caller may call the method returned: a public method, or with the class context
    kept, a method that it may call (qore_class_private::runtimeContextCanCallMethod(), the rule of the variant search
    of a call); a call reference is not made to another method (qore#6782, qore#6759)

    @param obj_cls the class of the object that the reference is bound to, if any: a normal method is looked up with
    the caller's class context only if the context may also access this class, as a method call on the object does
    (qore_class_private::getMethodForEval()), so a class-scoped name cannot reach a private method of a parent class
    through an object of another branch of the hierarchy (qore#6806); a static method does not depend on the object

    @param found_ctx set to the class context that the method was found with, if any, which a call of a reference
    to it selects its variants with (qore#6859)

    @return the method found, or nullptr if there is no method of the name
*/
static const QoreMethod* runtime_call_ref_find_method(const qore_class_private* pcls, const char* name,
        ClassAccess& access, bool& callable, const qore_class_private*& found_ctx,
        const qore_class_private* obj_cls = nullptr) {
    const qore_class_private* class_ctx = runtime_call_ref_ctx(pcls);
    const qore_class_private* normal_ctx = class_ctx;
    if (normal_ctx && obj_cls && obj_cls != pcls && !obj_cls->runtimeCheckPrivateClassAccess(normal_ctx)) {
        normal_ctx = nullptr;
    }
    const QoreMethod* meth = pcls->runtimeFindCommittedMethodForEval(name, access, normal_ctx);
    const qore_class_private* ctx = normal_ctx;
    if (!meth) {
        meth = pcls->runtimeFindCommittedStaticMethod(name, access, class_ctx);
        ctx = class_ctx;
    }
    if (!meth) {
        callable = false;
        return nullptr;
    }
    found_ctx = ctx;
    if (access > Public) {
        // the method that a call of the name makes from here, if the caller cannot call the method found first
        meth = pcls->runtimeFindCallableCommittedMethod(name, meth, access, ctx);
    } else {
        // a public method found through private inheritance that the context's own hierarchy overrides (qore#6798)
        meth = pcls->runtimeCheckPublicContextOverride(name, meth, access, ctx);
    }
    // a method found with a class context does not have the access of the method of the class itself that the
    // context may access (see qore_class_private::runtimeFindCommittedMethodForEval()), so the method is checked
    callable = access == Public || (ctx && qore_class_private::runtimeContextCanCallMethod(*meth, ctx));
    return meth;
}

static QoreValue do_method_intern(QoreObject* self, const QoreMethod* meth, ClassAccess access, bool callable,
        const char* name, const qore_class_private* pcls, const qore_class_private* found_ctx, QoreObject* code_obj,
        ExceptionSink* xsink) {
    // the constructor, destructor and copy method run only when an object is created, deleted or copied, also when
    // a base class declares them (qore#6783)
    if (qore_class_private::checkReferenceable(*meth, xsink)) {
        return QoreValue();
    }
    if (!meth->isStatic() && !self) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "non-static method \"%s\" is not accessible without an object "
            "context", name);
        return QoreValue();
    }
    // the method was looked up with the caller's class context only if that context may access the class that was
    // searched (see runtime_call_ref_find_method()): a method that is not public was found for a caller that may call
    // it, as a method call finds it; without such a context, only a public method is returned (qore#6782); a method
    // that the caller cannot call, such as a private method of another parent class of the object than those of its
    // class context, is not returned either (qore#6759)
    if (!callable) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "%s method \"%s\" is not accessible in this context",
            privpub(access), name);
        return QoreValue();
    }
    // see if non-static method is part of self's class hierarchy
    if (!meth->isStatic()) {
        // by identity: a method of another class with the same name and signature is not a method of the object
        // (qore#7036); a method of a private:internal parent class of the caller's class context is bound for the
        // context's code, which calls it directly on the objects of its subclasses, if the context is a class of the
        // object's hierarchy, by identity (qore#6859)
        bool priv;
        if (!qore_class_private::getBoundMethodClass(*self->getClass(), *meth->getClass(), priv,
                runtime_get_class())) {
            xsink->raiseException("CALL-REFERENCE-ERROR", "\"%s\" is not accessible from an object of " \
                "class '%s' as the classes are not in the same hierarchy", name, self->getClassName());
            // no call reference with the error (issue #5866)
            return QoreValue();
        }
        // a method of a privately inherited class (named with its class) is not accessible from outside the class
        // hierarchy of the object, as a call of it is not (qore#6782)
        if (priv && !runtime_call_ref_ctx_may_access(qore_class_private::get(*self->getClass()))) {
            xsink->raiseException("CALL-REFERENCE-ERROR", "method \"%s\" of privately-inherited class '%s' is not "
                "accessible in this context", name, meth->getClass()->getName());
            return QoreValue();
        }
    }
    if (self) {
        // the reference has the class context that the creating code looked the method up with, for the variants
        // that a call of it can select, as a call reference made in that code (\o.m()) has: not the class of the
        // method, whose context could select every variant of the method, also a private:internal or private variant
        // that the creating code cannot call (qore#6859); a reference to a private method made in its class can still
        // be called from anywhere
        return QoreValue(new RunTimeResolvedMethodReferenceNode(&loc_builtin, self, meth, found_ctx,
            code_obj));
    }
    // a value created at run time: it records the permissions of the code creating it, which a call through it runs
    // with (see ResolvedCallReferenceNodeIntern::getCreatorParseOptions())
    return QoreValue(LocalStaticMethodCallReferenceNode::newReference(&loc_builtin, *meth, ::getProgram(),
        runtime_get_class(), LocalStaticMethodCallReferenceNode::getRuntimeReceiverTypeInfo(*meth, pcls->cls,
        runtime_get_class()), xsink));
}

QoreValue get_call_reference_intern(QoreObject* self, const QoreStringNode* identifier, QoreObject* code_obj,
        ExceptionSink* xsink) {
    // the value of an enum member cannot hold a call reference, which could be called later (qore#9207)
    if (qore_enum_member_eval_refuses_user_code(xsink, "getting a call reference by name")) {
        return QoreValue();
    }
    // the identifier is resolved as a C string, which would be cut at a NUL character and name another function or
    // method
    if (q_check_no_nul(identifier->c_str(), identifier->size(), "identifier", "identifiers", "CALL-REFERENCE-ERROR",
            xsink)) {
        return QoreValue();
    }
    TempEncodingHelper name(identifier, QCS_DEFAULT, xsink);
    if (*xsink) {
        return QoreValue();
    }
    bool scoped_ref = strstr(name->c_str(), "::");
    if (scoped_ref) {
        NamedScope ns(name->c_str());
        const QoreClass* cls = qore_root_ns_private::get(*(getRootNS()))->runtimeFindScopedClassWithMethod(ns);
        if (cls) {
            const qore_class_private* pcls = qore_class_private::get(*cls);
            ClassAccess access;
            bool callable;
            const qore_class_private* found_ctx = nullptr;
            // the object's class is checked as for a method call on the object (qore#6806)
            const QoreMethod* meth = runtime_call_ref_find_method(pcls, ns.getIdentifier(), access, callable,
                found_ctx, self ? qore_class_private::get(*self->getClass()) : nullptr);
            //printd(5, "get_call_reference_intern() '%s' -> cls: '%s' ctx: '%s' meth: %p\n", name->c_str(), cls->getName(), class_ctx ? class_ctx->name.c_str() : "n/a", meth);
            if (meth) {
                return do_method_intern(self, meth, access, callable, name->c_str(), pcls, found_ctx, code_obj, xsink);
            }
        }
    } else if (self) {
        const qore_class_private* pcls = qore_class_private::get(*self->getClass());
        ClassAccess access;
        bool callable;
        const qore_class_private* found_ctx = nullptr;
        const QoreMethod* meth = runtime_call_ref_find_method(pcls, name->c_str(), access, callable, found_ctx);
        if (meth) {
            return do_method_intern(self, meth, access, callable, name->c_str(), pcls, found_ctx, code_obj, xsink);
        }
    }

    const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(*getRootNS(), name->c_str());
    if (fe) {
        return new FunctionCallReferenceNode(&loc_builtin, fe->getFunction(), ::getProgram());
    }

    xsink->raiseException("CALL-REFERENCE-ERROR", "cannot resolve \"%s\" to any callable reference", name->c_str());
    return QoreValue();
}

QoreValue qore_call_reference_with_lent_call(QoreValue rv, const QoreCarriedLentCall& rec, ExceptionSink* xsink) {
    if (!rec || !rv) {
        return rv;
    }
    if (qore_call_reference_carry_lent_call(rv, rec, xsink)) {
        rv.discard(xsink);
        return QoreValue();
    }
    return rv;
}

QoreValue get_call_reference_by_name(QoreObject* self, const QoreStringNode* identifier, QoreObject* code_obj,
        ExceptionSink* xsink) {
    // a reference made by name in a lent Program call carries the record of the call, if any (qore#8690)
    QoreCarriedLentCall rec;
    rec.captureInCall();
    return qore_call_reference_with_lent_call(get_call_reference_intern(self, identifier, code_obj, xsink), rec,
        xsink);
}

static void concatASCII(QoreString &str, unsigned char c) {
    str.sprintf("ascii %03d", c);
    if (c >= 32 && c < 127) {
        str.sprintf(" ('%c')", c);
    }
}

void qore_base64_raise_premature_end(ExceptionSink* xsink, size_t offset) {
    xsink->raiseException("BASE64-PARSE-ERROR", "premature end of base64 string at string byte offset %lu",
        static_cast<unsigned long>(offset));
}

void qore_base64_raise_invalid_char(ExceptionSink* xsink, char c, bool url) {
    QoreStringNode* desc = new QoreStringNode;
    concatASCII(*desc, c);
    if (url) {
        desc->concat(" is an invalid base64-url character according to RFC-4648");
    } else {
        desc->concat(" is an invalid base64 character");
    }
    xsink->raiseException("BASE64-PARSE-ERROR", desc);
}

static char get_base64_value(ExceptionSink* xsink, const char* buf, size_t len, size_t& offset, bool end_ok,
        bool url = false) {
    while (offset < len && (buf[offset] == '\n' || buf[offset] == '\r')) {
        ++offset;
    }

    if (offset >= len) {
        if (!end_ok) {
            qore_base64_raise_premature_end(xsink, offset);
        }
        return -1;
    }

    char c = buf[offset];

    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (url) {
        if (c == '-') {
            return 62;
        }
        if (c == '_') {
            return 63;
        }
    } else {
        if (c == '+') {
            return 62;
        }
        if (c == '/') {
            return 63;
        }
    }

    qore_base64_raise_invalid_char(xsink, c, url);
    return -1;
}

static BinaryNode* parse_base64_intern(ExceptionSink* xsink, const char* buf, size_t len, bool url) {
    if (!len) {
        return new BinaryNode;
    }

    size_t alloc_len = (len / 4) * 3 + 3;
    char* binbuf = (char*)malloc(alloc_len);
    if (!binbuf) {
        xsink->outOfMemory();
        return nullptr;
    }
    size_t blen = 0;

    size_t pos = 0;
    while (pos < len) {
        // add first 6 bits
        char b = get_base64_value(xsink, buf, len, pos, true, url);
        if (xsink->isEvent()) {
            free(binbuf);
            return nullptr;
        }
        // if we've reached the end of the buffer here (e.g. trailing CR/LF), then exit the loop
        if (pos >= len) {
            break;
        }

        // get second 6 bits
        ++pos;
        char c = get_base64_value(xsink, buf, len, pos, false, url);
        if (xsink->isEvent()) {
            free(binbuf);
            return nullptr;
        }
        // do first byte (1st char=upper 6 bits, 2nd char=lower 2)
        binbuf[blen++] = (b << 2) | (c >> 4);

        // check special cases
        ++pos;
        // line breaks can come before the padding as before every character (RFC-2045; qore#8164)
        while (pos < len && (buf[pos] == '\n' || buf[pos] == '\r')) {
            ++pos;
        }
        if ((pos < len && buf[pos] == '=') || (url && pos >= len)) {
            break;
        }

        // low 4 bits from 2nd char become high 4 bits of next value
        b = (c & 15) << 4;

        // get third 6 bits
        c = get_base64_value(xsink, buf, len, pos, false, url);
        if (xsink->isEvent()) {
            free(binbuf);
            return nullptr;
        }
        // do second byte (2nd char=upper 4 bits, 3rd char=lower 4 bits)
        binbuf[blen++] = b | (c >> 2);

        // check special cases
        ++pos;
        // line breaks can come before the padding as before every character (RFC-2045; qore#8164)
        while (pos < len && (buf[pos] == '\n' || buf[pos] == '\r')) {
            ++pos;
        }
        if ((pos < len && buf[pos] == '=') || (url && pos >= len)) {
            break;
        }

        // low 2 bits from 3rd char become high 2 bits of next value
        b = (c & 3) << 6;

        // get fourth 6 bits
        c = get_base64_value(xsink, buf, len, pos, false, url);
        if (xsink->isEvent()) {
            free(binbuf);
            return nullptr;
        }

        binbuf[blen++] = b | c;
        ++pos;
    }
    return new BinaryNode(binbuf, blen);
}

BinaryNode* qore_parse_base64_url(const char* buf, size_t len, ExceptionSink* xsink) {
    return parse_base64_intern(xsink, buf, len, true);
}

BinaryNode* qore_parse_base64(const char* buf, size_t len, ExceptionSink* xsink) {
    return parse_base64_intern(xsink, buf, len, false);
}

// see: RFC-4648: https://datatracker.ietf.org/doc/html/rfc4648#page-7
BinaryNode* parseBase64Url(const char* buf, int len, ExceptionSink* xsink) {
    if (len <= 0) {
        return new BinaryNode;
    }
    return parse_base64_intern(xsink, buf, static_cast<size_t>(len), true);
}

// see: RFC-1421: http://www.ietf.org/rfc/rfc1421.txt and RFC-2045: http://www.ietf.org/rfc/rfc2045.txt
BinaryNode* parseBase64(const char* buf, int len, ExceptionSink* xsink) {
    if (len <= 0) {
        return new BinaryNode;
    }
    return parse_base64_intern(xsink, buf, static_cast<size_t>(len), false);
}

int get_nibble(char c, ExceptionSink* xsink) {
    if (qore_isdigit(c)) {
        return c - 48;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 55;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 87;
    }

    xsink->raiseException("PARSE-HEX-ERROR", "invalid hex digit found '%c'", c);
    return -1;
}

BinaryNode* parseHex(const char* buf, int len, ExceptionSink* xsink) {
    if (!len) {
        return new BinaryNode();
    }

    if ((len / 2) * 2 != len) {
        xsink->raiseException("PARSE-HEX-ERROR", "cannot parse an odd number of hex digits (%d digit%s)", len, len == 1 ? "" : "s");
        return nullptr;
    }

    char* binbuf = (char* )malloc(sizeof(char) * (len / 2));
    int blen = 0;

    const char* end = buf + len;
    while (buf < end) {
        int b = get_nibble(*buf, xsink);
        if (b < 0) {
            free(binbuf);
            return nullptr;
        }
        buf++;
        int l = get_nibble(*buf, xsink);
        if (l < 0) {
            free(binbuf);
            return nullptr;
        }
        buf++;
        binbuf[blen++] = b << 4 | l;
    }
    return new BinaryNode(binbuf, blen);
}

static int parse_get_nibble(const QoreProgramLocation* loc, char c) {
    if (qore_isdigit(c)) {
        return c - 48;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 55;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 87;
    }

    parseException(*loc, "PARSE-HEX-ERROR", "invalid hex digit found '%c'", c);
    return -1;
}

// for use while parsing - parses a null-terminated string and raises parse exceptions for errors
BinaryNode* parseHex(const QoreProgramLocation* loc, const char* buf, int len) {
   if (!buf || !(*buf))
      return new BinaryNode();

   char* binbuf = (char* )malloc(sizeof(char) * (len / 2));
   int blen = 0;

   const char* end = buf + len;
   while (buf < end) {
      int b = parse_get_nibble(loc, *buf);
      if (b < 0) {
         free(binbuf);
         return 0;
      }
      buf++;
#if 0
      // this can never happen; the parser guarantees an even number of digits
      if (!(*buf)) {
         free(binbuf);
         parseError("PARSE-HEX-ERROR", "cannot parse an odd number of hex digits (%d digit%s)", len, len == 1 ? "" : "s");
         return 0;
      }
#endif

      int l = parse_get_nibble(loc, *buf);
      if (l < 0) {
         free(binbuf);
         return 0;
      }
      buf++;
      binbuf[blen++] = b << 4 | l;
   }
   return new BinaryNode(binbuf, blen);
}

char* make_class_name(const char* str) {
   char* cn = q_basename(str);
   char* p = strrchr(cn, '.');
   if (p && p != cn)
      *p = '\0';
   p = cn;
   while (*p) {
      if (*p == '-')
         *p = '_';
      p++;
   }
   return cn;
}

void print_node(FILE* fp, const QoreValue qv, ExceptionSink* xsink) {
    printd(5, "print_node() node: %s\n", qv.getTypeName());
    // print(), printf() and vprintf() for code that library code serves (qore#7140)
    if (qore_check_caller_terminal_io("print(), printf() and vprintf()", xsink)) {
        return;
    }
    QoreStringValueHelper str(qv);
    // the text is written up to its first NUL character, as fputs(3) wrote it before; write errors are ignored as
    // they were then
    const char* buf = str->c_str();
    size_t len = strlen(buf);
    if ((fp == stdout || fp == stderr) && qore_program_output(fp == stdout ? 1 : 2, buf, len, xsink)) {
        return;
    }
    qore_stdio_write(fp, buf, len, xsink, "print");
}

void qore_setup_argv(int pos, int argc, char* argv[]) {
    ARGV = new QoreListNode(stringTypeInfo);
    QORE_ARGV = new QoreListNode(stringTypeInfo);
    int end = argc - pos;
    for (int i = 0; i < argc; i++) {
        if (i < end)
            ARGV->push(new QoreStringNode(argv[i + pos]), nullptr);
        QORE_ARGV->push(new QoreStringNode(argv[i]), nullptr);
    }
}

// returns a list with the strings of the given list tagged with the default encoding; a string is read with
// QoreStringDataHelper, which reads both of its representations, as one of up to QoreValue::SHORTSTR_MAX_BYTES bytes
// can be held inline, with no QoreStringNode to change (qore#7038)
static QoreListNode* qore_argv_in_default_encoding(const QoreListNode* l) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    ConstListIterator li(l);
    while (li.next()) {
        QoreStringDataHelper str(li.getValue());
        assert(str);
        rv->push(new QoreStringNode(str.c_str(), str.size(), QCS_DEFAULT), nullptr);
    }
    return rv.release();
}

void qore_tag_argv_encoding() {
    // the lists are replaced before any Program copies them (see qore_program_private)
    for (QoreListNode** l : {&ARGV, &QORE_ARGV}) {
        if (!*l) {
            continue;
        }
        QoreListNode* tagged = qore_argv_in_default_encoding(*l);
        (*l)->deref(nullptr);
        *l = tagged;
    }
}

/** The read-only copy of the environment of the process when the library was initialized (see
    qore_get_startup_environment()): made by init_lib_intern() in qore_init(), before any module is loaded and before
    any %Qore code runs, and never changed afterwards, so it is read without a lock; released by
    delete_global_variables() in qore_cleanup()
*/
static QoreHashNode* qore_startup_env = nullptr;

void init_lib_intern(char* env[]) {
   // set up environment hash; the environment is read under the environment lock, and its strings are not
   // modified, since other threads (of a program embedding the library) may read them at the same time
   ENV = new QoreHashNode(autoTypeInfo);
   // the read-only startup copy shares the value strings of ENV, which are never changed in place: each holder of
   // them has a reference of its own, so a change made by Program code to its copy of ENV copies the string first
   assert(!qore_startup_env);
   qore_startup_env = new QoreHashNode(stringTypeInfo);
   {
      QoreEnvironmentReadLock env_lock;
      for (int i = 0; env[i]; ++i) {
         const char* p = strchr(env[i], '=');
         if (p) {
            std::string key(env[i], p - env[i]);
            QoreStringNode* val = new QoreStringNode(p + 1);
            // a name that the environment holds more than once has the value of its first entry in the startup copy,
            // the value that getenv() returns; ENV has the value of the last entry, as before
            if (!qore_startup_env->existsKey(key.c_str())) {
               qore_startup_env->setKeyValue(key.c_str(), val->refSelf(), nullptr);
            }
            ENV->setKeyValue(key.c_str(), val, nullptr);
            //printd(5, "creating $ENV{\"%s\"} = \"%s\"\n", key.c_str(), p + 1);
         }
      }
   }

   // initialize process-default local time zone
   QTZM.init();

   // other misc initialization
#if defined(HAVE_GETPWUID_R) || defined(HAVE_GETPWNAM_R)
   pwsize = sysconf(_SC_GETPW_R_SIZE_MAX);
   if (pwsize == -1)
      pwsize = 4096; // more than enough?
#endif
#if defined(HAVE_GETGRGID_R) || defined(HAVE_GETGRNAM_R)
   grsize = sysconf(_SC_GETGR_R_SIZE_MAX);
   if (grsize == -1)
      grsize = 4096; // more than enough?
#endif
}

void qore_release_argv() {
    if (QORE_ARGV) {
        QORE_ARGV->deref(nullptr);
        QORE_ARGV = nullptr;
    }
    if (ARGV) {
        ARGV->deref(nullptr);
        ARGV = nullptr;
    }
}

void delete_global_variables() {
    QORE_TRACE("delete_global_variables()");
    qore_release_argv();
    if (ENV)
        ENV->deref(0);
    if (qore_startup_env) {
        // the values are strings: releasing them runs no code
        qore_startup_env->deref(nullptr);
        qore_startup_env = nullptr;
    }
}

const QoreHashNode* qore_get_startup_environment() {
    return qore_startup_env;
}

bool qore_get_startup_environment_value(const char* name, std::string& value) {
    if (!qore_startup_env || !name) {
        return false;
    }
    QoreValue v = qore_startup_env->getKeyValue(name);
    if (v.isNothing()) {
        return false;
    }
    // QoreStringValueHelper also reads a string held inline in a value
    QoreStringValueHelper str(v);
    value.assign(str->c_str(), str->size());
    return true;
}

struct tm *q_localtime(const time_t* clock, struct tm* tms) {
   // the C library reads the TZ environment variable
   QoreEnvironmentReadLock env_lock;
#ifdef HAVE_LOCALTIME_R
   localtime_r(clock, tms);
#else
   lck_localtime.lock();
   struct tm *t = localtime(clock);
   memcpy(tms, t, sizeof(struct tm));
   lck_localtime.unlock();
#endif
   return tms;
}

struct tm *q_gmtime(const time_t* clock, struct tm* tms) {
#ifdef HAVE_GMTIME_R
   gmtime_r(clock, tms);
#else
   lck_gmtime.lock();
   struct tm *t = gmtime(clock);
   memcpy(tms, t, sizeof(struct tm));
   lck_gmtime.unlock();
#endif
   return tms;
}

const char* q_find_first_path_sep(const char* path) {
#ifdef _Q_WINDOWS
   // on windows we have to find either '\\' (standard directory separator character) or '/' (UNIX-style, also accepted on Windows)
   const char* p = path;
   while (*p) {
      if (*p == '/' || *p == '\\')
         return p;
      ++p;
   }
   return 0;
#else
   return strchr(path, QORE_DIR_SEP);
#endif
}

const char* q_find_last_path_sep(const char* path) {
#ifdef _Q_WINDOWS
   // on windows we have to find either '\\' (standard directory separator character) or '/' (UNIX-style, also accepted on Windows)
   const char* p = path;
   const char* rv = 0;
   while (*p) {
      if (*p == '/' || *p == '\\')
         rv = p;
      ++p;
   }
   return rv;
#else
   return strrchr(path, QORE_DIR_SEP);
#endif
}

size_t q_find_last_path_sep_windows(const QoreString& path) {
    const QoreEncoding* enc = path.getEncoding();
    if (enc != QCS_UTF8) {
        const qore_char_boundary b = qore_string_private::get_char_alignment(enc);
        if (b.charlen) {
            // ASCII-compatible multi-byte encodings (Shift_JIS, CP932, GBK, Big5, EUC-*): walk character
            // boundaries from the start so a trail byte equal to '\\' (0x5c on Windows) is never mistaken
            // for a separator, while keeping the raw bytes intact (no lossy UTF-8 round trip, qore#9026).
            // Note: for non-Windows encodings such as ISO 6937, an invalid diacritic lead byte followed by
            // '/' or '\\' is stepped as one 2-byte sequence by b.charlen.
            const char* p = path.c_str();
            const size_t len = path.size();
            size_t last = (size_t)-1;
            size_t i = 0;
            while (i < len) {
                qore_offset_t clen = b.charlen(p + i, len - i);
                if (clen == 1 && (p[i] == '/' || p[i] == '\\')) {
                    last = i;
                }
                i += (clen > 0 ? static_cast<size_t>(clen) : 1);
            }
            return last;
        }
    }
    // on Windows find either '\\' (standard directory separator) or '/' (UNIX-style, also accepted on Windows)
    size_t pos = std::string_view(path.c_str(), path.size()).find_last_of("/\\");
    return pos == std::string_view::npos ? (size_t)-1 : pos;
}

size_t q_find_last_path_sep(const QoreString& path) {
#ifdef _Q_WINDOWS
    return q_find_last_path_sep_windows(path);
#else
    // POSIX kernels treat byte 0x2f as a path separator anywhere, regardless of character encoding (qore#9026)
    size_t pos = std::string_view(path.c_str(), path.size()).find_last_of(QORE_DIR_SEP_STR);
    return pos == std::string_view::npos ? (size_t)-1 : pos;
#endif
}

// thread-safe basename function (resulting pointer must be free()ed)
char* q_basename(const char* path) {
   const char* p = q_find_last_path_sep(path);
   if (!p)
      return strdup(path);
   return strdup(p + 1);
}

// returns a pointer within the same string
char* q_basenameptr(const char* path) {
   const char* p = q_find_last_path_sep(path);
   if (!p)
      return (char* )path;
   return (char*)p + 1;
}

// thread-safe dirname function (resulting pointer must be free()ed)
char* q_dirname(const char* path) {
   const char* p = q_find_last_path_sep(path);
   if (!p || p == path) {
      char* x = (char* )malloc(sizeof(char) * 2);
      x[0] = !p ? '.' : QORE_DIR_SEP;
      x[1] = '\0';
      return x;
   }
   char* x = (char* )malloc(sizeof(char) * (p - path + 1));
   strncpy(x, path, p - path);
   x[p - path] = '\0';
   return x;
}

void* q_realloc(void* ptr, size_t size) {
    void* p = realloc(ptr, size);
    if (!p) {
        free(ptr);
    }
    return p;
}

static inline void assign_hv(QoreHashNode* h, const char* key, char* val) {
   h->setKeyValue(key, new QoreStringNode(val), 0);
}

static inline void assign_hv(QoreHashNode* h, const char* key, int val) {
   h->setKeyValue(key, val, 0);
}

#ifdef HAVE_PWD_H
static QoreHashNode* pwd2hash(const struct passwd& pw) {
   ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
   // assign values
   assign_hv(*h, "pw_name", pw.pw_name);
   assign_hv(*h, "pw_passwd", pw.pw_passwd);
   assign_hv(*h, "pw_gecos", pw.pw_gecos);
   assign_hv(*h, "pw_dir", pw.pw_dir);
   assign_hv(*h, "pw_shell", pw.pw_shell);
   assign_hv(*h, "pw_uid", pw.pw_uid);
   assign_hv(*h, "pw_gid", pw.pw_gid);
   return h.release();
}

QoreHashNode* q_getpwuid(uid_t uid) {
   struct passwd *pw;
#ifdef HAVE_GETPWUID_R
   struct passwd pw_rec;
   char* buf = (char* )malloc(pwsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getpwuid_r(uid, &pw_rec, buf, pwsize, &pw);
   if (rc)
      errno = rc;
#else
   AutoLocker al(&lck_passwd);
   pw = getpwuid(uid);
#endif
   return !pw ? 0 : pwd2hash(*pw);
}

QoreHashNode* q_getpwnam(const char* name) {
   struct passwd *pw;
#ifdef HAVE_GETPWNAM_R
   struct passwd pw_rec;
   char* buf = (char* )malloc(pwsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getpwnam_r(name, &pw_rec, buf, pwsize, &pw);
   if (rc)
      errno = rc;
#else
   AutoLocker al(&lck_passwd);
   pw = getpwnam(name);
#endif
   return !pw ? 0 : pwd2hash(*pw);
}

int q_uname2uid(const char* name, uid_t& uid) {
   struct passwd *pw;
#ifdef HAVE_GETPWNAM_R
   struct passwd pw_rec;
   char* buf = (char* )malloc(pwsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getpwnam_r(name, &pw_rec, buf, pwsize, &pw);
   if (!rc)
      uid = pw_rec.pw_uid;
   return rc;
#else
   AutoLocker al(&lck_passwd);
   pw = getpwnam(name);
   if (!pw)
      return errno;
   uid = pw->pw_uid;
   return 0;
#endif
}

static QoreHashNode* gr2hash(struct group& gr) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    // assign values
    assign_hv(*h, "gr_name", gr.gr_name);
    assign_hv(*h, "gr_passwd", gr.gr_passwd);
    assign_hv(*h, "gr_gid", gr.gr_gid);

    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
    for (char* *p = gr.gr_mem; *p; ++p)
        l->push(new QoreStringNode(*p), nullptr);

    h->setKeyValue("gr_mem", l.release(), 0);
    return h.release();
}

QoreHashNode* q_getgrgid(gid_t gid) {
   struct group *gr;
#ifdef HAVE_GETGRGID_R
   struct group gr_rec;
   char* buf = (char* )malloc(grsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getgrgid_r(gid, &gr_rec, buf, grsize, &gr);
   if (rc)
      errno = rc;
#else
   AutoLocker al(&lck_group);
   gr = getgrgid(gid);
#endif
   return !gr ? 0 : gr2hash(*gr);
}

QoreHashNode* q_getgrnam(const char* name) {
   struct group *gr;
#ifdef HAVE_GETGRNAM_R
   struct group gr_rec;
   char* buf = (char* )malloc(grsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getgrnam_r(name, &gr_rec, buf, grsize, &gr);
   if (rc)
      errno = rc;
#else
   AutoLocker al(&lck_group);
   gr = getgrnam(name);
#endif
   return !gr ? 0 : gr2hash(*gr);
}

int q_gname2gid(const char* name, gid_t &gid) {
   struct group *gr;
#ifdef HAVE_GETGRNAM_R
   struct group gr_rec;
   char* buf = (char* )malloc(grsize * sizeof(char));
   ON_BLOCK_EXIT(free, buf);
   int rc = getgrnam_r(name, &gr_rec, buf, grsize, &gr);
   if (!rc)
      gid = gr_rec.gr_gid;
   return rc;
#else
   AutoLocker al(&lck_group);
   gr = getgrnam(name);
   if (!gr)
      return errno;
   gid = gr->gr_gid;
   return 0;
#endif
}
#endif // HAVE_PWD_H

int qore_check_user_group_id(const char* err, const char* what, int64 id, ExceptionSink* xsink) {
    if (qore_is_user_group_id(id)) {
        return 0;
    }
    xsink->raiseException(err, "%s " QLLD " does not fit in 32 bits", what, id);
    return -1;
}

qore_license_t qore_get_license() {
   return qore_license;
}

long long q_atoll(const char* str) {
   return atoll(str);
}

#ifdef DEBUG
// the offset that debug builds add to the system clock, to test code under a step of the system clock (see
// dbg_set_realtime_offset()); the monotonic clock is not affected
std::atomic<int64> qore_dbg_realtime_offset_us{0};

// adds the offset of the system clock to a time in seconds and the given number of units per second
static void q_dbg_apply_realtime_offset(int64& seconds, int& frac, int64 units_per_sec) {
    int64 off_us = qore_dbg_realtime_offset_us.load(std::memory_order_relaxed);
    if (!off_us) {
        return;
    }
    int64 total = seconds * units_per_sec + frac + off_us * (units_per_sec / 1000000);
    seconds = total / units_per_sec;
    int64 rem = total % units_per_sec;
    if (rem < 0) {
        rem += units_per_sec;
        --seconds;
    }
    frac = static_cast<int>(rem);
}
#endif

// returns seconds since epoch
int64 q_epoch() {
#ifdef HAVE_CLOCK_GETTIME
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts)) {
        printd(0, "clock_gettime() failed: %s\n", strerror(errno));
        return 0;
    }
#else
    struct timeval ts;
    if (gettimeofday(&ts, 0)) {
        printd(0, "gettimeofday() failed: %s\n", strerror(errno));
        return 0;
    }
#endif
    int64 seconds = ts.tv_sec;
#ifdef DEBUG
    int frac = 0;
    q_dbg_apply_realtime_offset(seconds, frac, 1000000);
#endif
    return seconds;
}

// returns seconds since epoch and gets microseconds
int64 q_epoch_us(int &us) {
#ifdef HAVE_CLOCK_GETTIME
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts)) {
        printd(0, "clock_gettime() failed: %s\n", strerror(errno));
        us = 0;
        return 0;
    }
    us = ts.tv_nsec / 1000;
#else
    struct timeval ts;
    if (gettimeofday(&ts, 0)) {
        printd(0, "gettimeofday() failed: %s\n", strerror(errno));
        us = 0;
        return 0;
    }
    us = ts.tv_usec;
#endif
    int64 seconds = ts.tv_sec;
#ifdef DEBUG
    q_dbg_apply_realtime_offset(seconds, us, 1000000);
#endif
    return seconds;
}

// returns a monotonic-clock timestamp in microseconds (immune to realtime clock adjustments).
// Used for deadline arithmetic and elapsed-time measurements where CLOCK_REALTIME would be
// fragile under NTP slewing / VM time sync / chronyd corrections.  Falls back to CLOCK_REALTIME
// only on systems that lack a monotonic clock (extremely rare modern systems).
int64 q_get_monotonic_us() {
#if (defined(DARWIN) && defined(CLOCK_UPTIME_RAW)) || defined(CLOCK_MONOTONIC)
    struct timespec ts;
#endif
#if defined(DARWIN) && defined(CLOCK_UPTIME_RAW)
    // CLOCK_UPTIME_RAW: monotonic, does not advance while sleeping (preferred for deadlines).
    // CLOCK_MONOTONIC on Darwin advances while suspended, which is fine for our use too -
    // either is correct here.
    if (clock_gettime(CLOCK_UPTIME_RAW, &ts) == 0) {
        return (int64)ts.tv_sec * 1000000LL + (int64)(ts.tv_nsec / 1000);
    }
#endif
#if defined(CLOCK_MONOTONIC)
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (int64)ts.tv_sec * 1000000LL + (int64)(ts.tv_nsec / 1000);
    }
#endif
    // Fallback: realtime clock (vulnerable to adjustments, but better than nothing).
    int us;
    int64 secs = q_epoch_us(us);
    return secs * 1000000LL + us;
}

// returns seconds since epoch and gets nanoseconds
int64 q_epoch_ns(int &ns) {
#ifdef HAVE_CLOCK_GETTIME
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts)) {
        printd(0, "clock_gettime() failed: %s\n", strerror(errno));
        ns = 0;
        return 0;
    }
    ns = ts.tv_nsec;
#else
    struct timeval ts;
    if (gettimeofday(&ts, 0)) {
        printd(0, "gettimeofday() failed: %s\n", strerror(errno));
        ns = 0;
        return 0;
    }
    ns = ts.tv_usec * 1000;
#endif
    int64 seconds = ts.tv_sec;
#ifdef DEBUG
    q_dbg_apply_realtime_offset(seconds, ns, 1000000000);
#endif
    return seconds;
}

QoreParseListNode* make_args(const QoreProgramLocation* loc, QoreValue arg) {
    // a lone literal NOTHING argument is parsed as no argument, so f(NOTHING) is the same call as f(); this is the only
    // case where an argument with no value does not count toward the number of arguments of a call: a literal NOTHING
    // among other arguments, and a variable holding no value, are arguments for variant matching at parse time and at
    // run time (issue #1897, see QoreFunction::runtimeFindVariant() and the "Arguments With No Value And Overloading"
    // section of the language reference); it matters only for variants taking variable arguments or no parameters
    if (!arg) {
        return nullptr;
    }

    QoreParseListNode* l;
    if (arg.getType() == NT_PARSE_LIST) {
        l = arg.get<QoreParseListNode>();
        if (!l->isFinalized())
            return l;
    }

    l = new QoreParseListNode(loc);
    l->add(arg, loc);
    return l;
}

bool check_hash_key(const QoreHashNode* h, const char* key, const char* err, std::string& value,
        ExceptionSink* xsink, bool secret) {
    value.clear();
    QoreValue p = h->getKeyValue(key);
    if (p.isNothing()) {
        return false;
    }

    if (p.getType() != NT_STRING) {
        xsink->raiseException(err, "'%s' key is not type 'string' but is type '%s'", key, p.getTypeName());
        return false;
    }
    QoreStringMaker what("'%s' value", key);
    // the value is kept in the default encoding
    QoreStringValueHelper given(p);
    TempEncodingHelper str;
    if (q_ds_value_to_default(str, *given, what.c_str(), xsink)) {
        return false;
    }
    // the value is passed on as a C string, which would be cut at a NUL character
    if (secret ? q_check_secret_no_nul(str->c_str(), str->size(), what.c_str(), "datasource values", err, xsink)
            : q_check_no_nul(str->c_str(), str->size(), what.c_str(), "datasource values", err, xsink)) {
        return false;
    }
    value.assign(str->c_str(), str->size());
    return true;
}

int q_ds_value_to_default(TempEncodingHelper& value, const QoreString* str, const char* what,
        ExceptionSink* xsink) {
    assert(str);
    assert(xsink);
    ExceptionSink conv_xsink;
    if (value.set(str, QCS_DEFAULT, &conv_xsink)) {
        return 0;
    }
    // an exception that is not a conversion error (ex: the cancellation of the thread) is raised as it is
    // (a string value can be held without a QoreStringNode)
    QoreStringDataHelper err(conv_xsink.getExceptionErr());
    if (!err || strcmp(err.c_str(), "ENCODING-CONVERSION-ERROR")) {
        xsink->assimilate(conv_xsink);
        return -1;
    }
    // a conversion error is replaced with one that says which value cannot be converted without showing it or the
    // offset of the character that cannot be converted
    conv_xsink.clear();
    xsink->raiseException("ENCODING-CONVERSION-ERROR", "the %s cannot be converted from \"%s\" to the default "
        "encoding \"%s\", in which datasource values are kept", what, str->getEncoding()->getCode(),
        QCS_DEFAULT->getCode());
    return -1;
}

QoreHashNode* q_parse_datasource_string(const QoreString& ds, ExceptionSink* xsink) {
    TempEncodingHelper str;
    if (q_ds_value_to_default(str, &ds, "datasource string", xsink)) {
        return nullptr;
    }
    // the string would be parsed cut at a NUL character; it is not shown, as it can contain a password
    if (q_check_secret_no_nul(str->c_str(), str->size(), "datasource string", "datasource strings",
            "DATASOURCE-PARSE-ERROR", xsink)) {
        return nullptr;
    }
    return parseDatasource(str->c_str(), xsink);
}

int q_check_secret_no_nul(const char* str, size_t len, const char* what, const char* what_plural,
        const char* err, ExceptionSink* xsink) {
    assert(str || !len);
    assert(xsink);
    if (!len || !memchr(str, '\0', len)) {
        return 0;
    }
    xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("%s contains a NUL character; %s cannot contain "
        "NUL characters", what, what_plural));
    return -1;
}

// true for a character that cannot be in a line or field of an HTTP message: NUL, CR, LF and every other control
// character than horizontal tab (RFC 9110 section 5.5, RFC 9112 sections 3 and 4)
static bool q_http_bad_char(char ch) {
    unsigned char c = static_cast<unsigned char>(ch);
    return (c < 0x20 && c != '\t') || c == 0x7f;
}

// returns true if a string of an HTTP message is accepted by q_check_http_string() as it is, by a single pass over its
// bytes: a string in UTF-8 without a NUL, another control character than horizontal tab, DEL or a NEL character
// ("\xc2\x85"), or a string in an encoding whose ASCII characters are ASCII bytes with only printable ASCII
// characters and horizontal tab; false if q_check_http_string() must check it (it is then not necessarily refused)
static bool q_http_text_clean(const char* str, size_t len, const QoreEncoding* enc) {
    bool utf8 = enc == QCS_UTF8;
    if (!utf8 && !qore_encoding_private::get(*enc)->isAsciiIdentical()) {
        return false;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(str);
    const unsigned char* end = p + len;
    for (; p < end; ++p) {
        unsigned char c = *p;
        if (c >= 0x20 && c < 0x7f) {
            continue;
        }
        if (c == '\t') {
            continue;
        }
        // in UTF-8, a byte that is not ASCII is part of a character other than U+0085 unless it is the 0xc2 lead
        // byte followed by 0x85; in another encoding, it is a character whose code point in UTF-8 needs the
        // conversion
        if (c < 0x80 || !utf8 || (c == 0xc2 && p + 1 < end && p[1] == 0x85)) {
            return false;
        }
    }
    return true;
}

// makes the label of a header field value for an error: the field is named only if its name is an ASCII HTTP token
// (or a pseudo-header field name: ":" and a token), as a name that is not one can carry a value or a secret (a field
// given as "name: value"), or a NEL or bytes that are not valid text; then only its length and the offset of its
// first byte that is not allowed are given.  The label can be made before the name is checked (ex: for a value that
// cannot be converted to UTF-8), so it applies the strictest rule itself
static void q_http_value_label(QoreString& what, const char* name, size_t name_len) {
    assert(name || !name_len);
    size_t start = name_len && name[0] == ':' ? 1 : 0;
    size_t end = start + q_http_token_end(name + start, name_len - start);
    if (name_len > start && end == name_len) {
        what.sprintf("HTTP header '%.*s' value", static_cast<int>(name_len), name);
        return;
    }
    if (!name_len) {
        what.concat("the value of an HTTP header with an empty name");
        return;
    }
    // a name of only ':' has no byte after the colon, so no offset is given
    if (name_len == start) {
        what.concat("the value of an HTTP header whose name is a colon with no name after it (1 byte)");
        return;
    }
    what.sprintf("the value of an HTTP header whose name is not an HTTP token (%zu bytes, first byte that is not "
        "allowed at offset %zu)", name_len, end);
}

void q_http_header_text_error(std::string& desc, const char* name, size_t name_len, const QoreEncoding* enc) {
    assert(enc);
    QoreString what;
    q_http_value_label(what, name, name_len);
    QoreStringMaker msg("%s is not valid in its encoding \"%s\"; HTTP header values must be text", what.c_str(),
        enc->getCode());
    desc.assign(msg.c_str(), msg.size());
}

// checks a string of an HTTP/2 or HTTP/3 header block or trailer section, which is sent as UTF-8 text (see
// qore_get_http_header_pairs()), by the text rule of q_check_http_string(), which the single pass applies to most
// strings without a copy
static int q_check_http_utf8(const char* str, size_t len, const char* what, const char* what_plural, const char* err,
        bool secret, ExceptionSink* xsink) {
    assert(str || !len);
    if (q_http_text_clean(str, len, QCS_UTF8)) {
        return 0;
    }
    QoreString text(str, len, QCS_UTF8);
    return q_check_http_string(text, what, what_plural, err, secret, xsink);
}

int q_check_http_field_name(const char* name, size_t name_len, bool pseudo_ok, const char* err,
        ExceptionSink* xsink) {
    assert(err);
    assert(xsink);
    // the text is made only for a name that is refused, so a valid name costs no allocation
    std::string desc;
    if (q_http_field_name_desc(name, name_len, pseudo_ok, desc)) {
        xsink->raiseExceptionArg(err, EINVAL, new QoreStringNode(desc));
        return -1;
    }
    return 0;
}

int q_check_http_field(const char* name, size_t name_len, const char* value, size_t value_len, bool request,
        const char* err, ExceptionSink* xsink) {
    assert(name || !name_len);
    assert(err);
    assert(xsink);
    // a name is a token, which has no control or NEL character, or a pseudo-header field that is valid here
    if (q_check_http_field_name(name, name_len, request, err, xsink)) {
        return -1;
    }
    // the label of the value is made only for a value that the single pass does not accept
    if (q_http_text_clean(value, value_len, QCS_UTF8)) {
        return 0;
    }
    QoreString what;
    q_http_value_label(what, name, name_len);
    return q_check_http_utf8(value, value_len, what.c_str(), "HTTP header values", err, true, xsink);
}

int q_check_http_header_values(const QoreHashNode* headers, const char* err, ExceptionSink* xsink,
        q_http_name_rule_e name_rule) {
    if (!headers) {
        return 0;
    }
    // a header value is sent cut at a NUL character, or written to the message with it, which corrupts the message;
    // a CR or LF would end the header and start another one
    auto check = [&](const char* name, const QoreValue& v) -> int {
        if (v.getType() != NT_STRING) {
            return 0;
        }
        // a string can be held in inline short string storage, which has no QoreStringNode; it is checked as text, as
        // it is converted before it is sent (qore#9022)
        QoreStringValueHelper str(v);
        // the label of the error is made only for a string that the single pass does not accept
        if (q_http_text_clean(str->c_str(), str->size(), str->getEncoding())) {
            return 0;
        }
        QoreString what;
        q_http_value_label(what, name, strlen(name));
        return q_check_http_string(**str, what.c_str(), "HTTP header values", err, true, xsink);
    };
    ConstHashIterator hi(headers);
    while (hi.next()) {
        // the name is a hash key, which has no NUL character; a CR or LF in it would start another header; no
        // character of it is given, only its length and the offset of its first byte that is not allowed, as a value
        // or a secret can be in it (a field given as "name: value"), as over HTTP/2 and HTTP/3
        const char* key = hi.getKey();
        size_t key_len = strlen(key);
        if (!q_http_text_clean(key, key_len, QCS_DEFAULT)) {
            QoreString name(key, QCS_DEFAULT);
            ExceptionSink name_xsink;
            if (q_check_http_string(name, "HTTP header name", "HTTP header names", err, true, &name_xsink)) {
                // an exception other than the error of the name (ex: the cancellation of the thread) is raised as it
                // is
                QoreStringDataHelper name_err(name_xsink.getExceptionErr());
                if (!name_err || strcmp(name_err.c_str(), err)) {
                    xsink->assimilate(name_xsink);
                    return -1;
                }
                // the first control character, DEL or NEL
                const char* end = key + key_len;
                const char* p = key;
                for (; p < end; ++p) {
                    if (q_http_bad_char(*p) || (*p == '\xc2' && p + 1 < end && p[1] == '\x85')) {
                        break;
                    }
                }
                name_xsink.clear();
                if (p == end) {
                    // no byte of the name is a control or NEL character: the name is not text in its encoding (it
                    // cannot be converted to UTF-8), and no offset is given
                    xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP header field name is not "
                        "text in its encoding \"%s\" (%zu bytes)", QCS_DEFAULT->getCode(), key_len));
                    return -1;
                }
                xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP header field name contains "
                    "a control character or a NEL character (%zu bytes, first byte that is not allowed at offset "
                    "%zu)", key_len, static_cast<size_t>(p - key)));
                return -1;
            }
        }
        const QoreValue v = hi.get();
        if (v.getType() == NT_LIST) {
            ConstListIterator li(v.get<const QoreListNode>());
            while (li.next()) {
                if (check(hi.getKey(), li.getValue())) {
                    return -1;
                }
            }
        } else if (check(hi.getKey(), v)) {
            return -1;
        }
        // a name that is not a token is checked in the same pass, after its values, so that the error of a header is
        // that of its value as with the text rule
        if (name_rule == QHNR_TOKEN && key[0] == ':') {
            // QHNR_TOKEN is the rule of the HTTP/1.1 writers of Socket, which write every field as given: a
            // pseudo-header field exists only in HTTP/2 and HTTP/3 (RFC 9113 section 8.3, RFC 9114 section 4.3); no
            // character of the name is given
            xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP header field name (%zu bytes) is a "
                "pseudo-header field, which an HTTP/1.1 message cannot have", key_len));
            return -1;
        }
        if (name_rule == QHNR_TOKEN_NO_PSEUDO && key[0] == ':') {
            // QHNR_TOKEN_NO_PSEUDO is the rule of HTTPClient, which sets every pseudo-header field of a request
            // itself, on every protocol, so that a header hash cannot change the method, target, authority, scheme
            // or extended CONNECT protocol of a request (qore#9195); no character of the name is given, as for any
            // other name that is refused
            xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP header field name (%zu bytes) "
                "starts with \":\" (a pseudo-header field), which the client sets itself from the request", key_len));
            return -1;
        }
        if (name_rule != QHNR_TEXT && q_check_http_field_name(key, key_len, false, err, xsink)) {
            return -1;
        }
    }
    return 0;
}

// the fields that a trailer section cannot have: a sender cannot generate a trailer field unless the definition of
// the field allows it (RFC 9110 section 6.5.1), and these are processed before the content, so that a recipient that
// merges a trailer section into the header section (RFC 9110 section 6.5.2) would act on one only there:
// - framing and routing (RFC 9110 sections 6.6.2, 7.2 and 8.6, RFC 9112 section 6.1): content-length, host,
//   trailer, transfer-encoding
// - fields specific to the connection (RFC 9110 sections 7.6.1, 7.8 and 10.1.4, RFC 9112 appendix C.2.2):
//   connection, keep-alive, proxy-connection, te, upgrade
// - authentication (RFC 9110 sections 11.6 and 11.7, RFC 6265 sections 4.1 and 4.2): authorization, cookie,
//   proxy-authenticate, proxy-authorization, set-cookie, www-authenticate
// - request modifiers (RFC 9110 sections 7.6.2, 10.1.1, 13.1 and 14.2, RFC 9111 section 5.2): cache-control, expect,
//   if-match, if-modified-since, if-none-match, if-range, if-unmodified-since, max-forwards, range
// - content metadata (RFC 9110 sections 8.3, 8.4 and 14.4): content-encoding, content-range, content-type
// in lower case and sorted; a name is compared with the fold of q_http_field_name_folds_to()
static constexpr const char* q_http_trailer_refused_fields[] = {
    "authorization", "cache-control", "connection", "content-encoding", "content-length", "content-range",
    "content-type", "cookie", "expect", "host", "if-match", "if-modified-since", "if-none-match", "if-range",
    "if-unmodified-since", "keep-alive", "max-forwards", "proxy-authenticate", "proxy-authorization",
    "proxy-connection", "range", "set-cookie", "te", "trailer", "transfer-encoding", "upgrade", "www-authenticate",
};

// true if a field name is the given lower-case field name, without regard to case and with every character other
// than a letter or a digit read as "-", as a server that maps them to "-" (as CGI and WSGI map "_") reads it
static bool q_http_field_name_folds_to(const char* name, size_t name_len, const char* field) {
    assert(name || !name_len);
    assert(field);
    size_t i = 0;
    for (; i < name_len; ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        char f = field[i];
        if (!f) {
            return false;
        }
        bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        // lowered as ASCII: the C library's tolower() depends on the locale of the process (LC_CTYPE), in which 'I'
        // can lower to another byte (ex: tr_TR.ISO-8859-9), so that a field would not be found
        if (alnum ? (qore_ascii_tolower(c) != f) : (f != '-')) {
            return false;
        }
    }
    return !field[i];
}

// checks the name of a field of an HTTP trailer section; see q_check_http_trailer_field()
static int q_check_http_trailer_name(const char* name, size_t name_len, const char* err, ExceptionSink* xsink) {
    assert(name || !name_len);
    assert(err);
    assert(xsink);
    // a name that is not a token (RFC 9110 section 5.6.2) could end the field and start another one, or a message;
    // no character of it is given, as a value or a secret can be in it (a field given as "name: value")
    if (!name_len) {
        xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP trailer field name is empty (0 "
            "bytes); a name is an HTTP token"));
        return -1;
    }
    size_t end = q_http_token_end(name, name_len);
    if (end != name_len) {
        xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP trailer field name is not an HTTP "
            "token (%zu bytes, first byte that is not allowed at offset %zu)", name_len, end));
        return -1;
    }
    for (const char* field : q_http_trailer_refused_fields) {
        if (q_http_field_name_folds_to(name, name_len, field)) {
            // the field is named as listed, as the name is that field or a variant of it
            xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("HTTP trailer field '%s' (or a variant "
                "of its name) cannot be sent in a trailer section, as it frames or routes the message, is specific "
                "to the connection, or is processed before the content (RFC 9110 section 6.5.1)", field));
            return -1;
        }
    }
    return 0;
}

bool q_http_is_proxy_authorization(const char* name, size_t name_len) {
    return q_http_field_name_folds_to(name, name_len, "proxy-authorization");
}

bool q_http_caller_field_not_sent(const char* name, size_t name_len, QoreHttpHop hop) {
    assert(name || !name_len);
    if (hop == QoreHttpHop::Proxy || !q_http_is_proxy_authorization(name, name_len)) {
        return false;
    }
    printd(5, "q_http_caller_field_not_sent() the caller's field '%s' is not sent to a server that is not a proxy\n",
        name);
    return true;
}

QoreHashNode* q_http_caller_fields_for(const QoreHashNode* headers, QoreHttpHop hop, ExceptionSink* xsink) {
    if (!headers || hop == QoreHttpHop::Proxy) {
        return nullptr;
    }
    bool found = false;
    {
        ConstHashIterator hi(headers);
        while (hi.next()) {
            if (q_http_caller_field_not_sent(hi.getKey(), strlen(hi.getKey()), hop)) {
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    ConstHashIterator hi(headers);
    while (hi.next()) {
        const char* key = hi.getKey();
        if (q_http_is_proxy_authorization(key, strlen(key))) {
            continue;
        }
        rv->setKeyValue(key, hi.get().refSelf(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

int q_check_http_trailer_field(const char* name, size_t name_len, const char* value, size_t value_len,
        const char* err, ExceptionSink* xsink) {
    assert(value || !value_len);
    // the value is not given, as a trailer can carry credentials or a checksum of the content
    if (q_check_http_trailer_name(name, name_len, err, xsink)) {
        return -1;
    }
    return q_check_http_utf8(value, value_len, "HTTP trailer field value", "HTTP trailer field values", err, true,
        xsink);
}

int q_check_http_trailers(const QoreHashNode* trailers, const char* err, ExceptionSink* xsink) {
    if (!trailers) {
        return 0;
    }
    // a value is checked as text in its encoding, as it is written (the text rule of q_check_http_string()); a list
    // gives one field for each element
    auto check = [&](const QoreValue& v) -> int {
        QoreStringValueHelper sv(v);
        return q_check_http_string(**sv, "HTTP trailer field value", "HTTP trailer field values", err, true, xsink);
    };
    ConstHashIterator hi(trailers);
    while (hi.next()) {
        const char* key = hi.getKey();
        if (q_check_http_trailer_name(key, strlen(key), err, xsink)) {
            return -1;
        }
        const QoreValue v = hi.get();
        if (v.getType() == NT_LIST) {
            ConstListIterator li(v.get<const QoreListNode>());
            while (li.next()) {
                if (check(li.getValue())) {
                    return -1;
                }
            }
        } else if (check(v)) {
            return -1;
        }
    }
    return 0;
}

// checks that an HTTP method is a token (RFC 9110 sections 5.6.2 and 9.1), as its bytes and as its text in UTF-8;
// called after q_check_http_string(), so the string has no control character and can be converted to UTF-8
// a method with a space or another character that is not in a token would be read as more than one field of the
// request line, so that a lenient proxy could take a URL in it as the target (qore#9089)
static int q_check_http_method_bytes(const char* str, size_t len, const char* err, ExceptionSink* xsink) {
    // the token characters of the token table (q_http_token_end()), as for field names
    const char* end = str + len;
    const char* p = str + q_http_token_end(str, len);
    if (len && p == end) {
        return 0;
    }
    QoreStringNode* desc = new QoreStringNode("HTTP method \"");
    q_append_escaped(*desc, str, len);
    if (!len) {
        desc->concat("\" is empty; an HTTP method is an HTTP token");
    } else {
        desc->sprintf("\" contains a character that cannot be in an HTTP token (\\x%02x) at byte offset %zu; "
            "an HTTP method is an HTTP token, so that it cannot be read as more than one field of the request "
            "line", static_cast<unsigned>(static_cast<unsigned char>(*p)), static_cast<size_t>(p - str));
    }
    xsink->raiseExceptionArg(err, EINVAL, desc);
    return -1;
}

static int q_check_http_method_token(const QoreString& method, const char* err, ExceptionSink* xsink) {
    if (q_check_http_method_bytes(method.c_str(), method.size(), err, xsink)) {
        return -1;
    }
    if (method.getEncoding() == QCS_UTF8) {
        return 0;
    }
    TempEncodingHelper utf8(&method, QCS_UTF8, xsink);
    if (!utf8) {
        return -1;
    }
    return q_check_http_method_bytes(utf8->c_str(), utf8->size(), err, xsink);
}

// whitespace in a target written as it is would end it in the request line, and a parser that splits the line at any
// whitespace (RFC 9112 section 3) or from the right would take what follows it as the target (RFC 9112 section 3.2;
// qore#9089); a control character would end the line or a field; the target is not given, as a query can carry
// credentials
static int q_check_http_target_bytes(const char* str, size_t len, const char* err, ExceptionSink* xsink) {
    const char* end = str + len;
    // a space, a horizontal tab, another control character, DEL, or NEL in UTF-8 (U+0085: C2 85), which some
    // parsers read as a line end
    const char* p = str;
    for (; p < end; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c <= ' ' || c == 0x7f || (c == 0xc2 && (p + 1) < end && static_cast<unsigned char>(p[1]) == 0x85)) {
            break;
        }
    }
    if (p == end) {
        return 0;
    }
    unsigned char c = static_cast<unsigned char>(*p);
    xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("an HTTP request target that is sent as it is "
        "contains %s (byte offset %zu); it must be percent-encoded in a request target",
        c == ' ' ? "a space" : (c == '\t' ? "a horizontal tab"
            : (c == 0xc2 ? "the bytes C2 85 (NEL in UTF-8)" : "a control character")),
        static_cast<size_t>(p - str)));
    return -1;
}

int q_check_http_request_line_parts(const char* method, size_t method_len, const char* target, size_t target_len,
        const char* err, ExceptionSink* xsink) {
    return q_check_http_method_bytes(method, method_len, err, xsink)
        || q_check_http_target_bytes(target, target_len, err, xsink) ? -1 : 0;
}

int q_check_http_request(const QoreString* method, const QoreString* path, const QoreHashNode* headers,
        const char* method_err, const char* path_err, const char* header_err, ExceptionSink* xsink,
        bool path_sent_as_is, q_http_name_rule_e name_rule) {
    // the method and request target are written to the request line or HTTP/2 and HTTP/3 pseudo-headers as C strings,
    // which would be cut at a NUL character, and a CR or LF would end the request line and start a header or another
    // request
    if (method && q_check_http_string(*method, "HTTP method", "HTTP methods", method_err, false, xsink)) {
        return -1;
    }
    if (method && q_check_http_method_token(*method, method_err, xsink)) {
        return -1;
    }
    if (path && (path_sent_as_is
            ? q_check_http_string(*path, "HTTP request target", "HTTP request targets", path_err, true, xsink)
            : q_check_secret_no_nul(path->c_str(), path->size(), "HTTP request target", "HTTP request targets",
                path_err, xsink))) {
        return -1;
    }
    // the other control characters, DEL and NEL were refused above, so for a UTF-8 target this refuses a space or a
    // horizontal tab; a target in another encoding is sent as its bytes, so the bytes C2 85 are refused in it too
    if (path && path_sent_as_is && q_check_http_target_bytes(path->c_str(), path->size(), path_err, xsink)) {
        return -1;
    }
    return q_check_http_header_values(headers, header_err, xsink, name_rule);
}

int q_check_host_service(const QoreString* host, const QoreString* service, const char* err,
        ExceptionSink* xsink) {
    // a host name would be resolved, and a service name looked up, cut at the NUL character
    if (host && q_check_no_nul(host->c_str(), host->size(), "hostname", "hostnames", err, xsink)) {
        return -1;
    }
    if (service && q_check_no_nul(service->c_str(), service->size(), "service name", "service names", err, xsink)) {
        return -1;
    }
    return 0;
}

// raises err for the character at offset in a string that cannot hold it; a secret is not shown in the exception
static int q_raise_bad_char(const char* str, size_t len, size_t offset, const char* what, const char* what_plural,
        const char* char_desc, const char* rule, const char* err, bool secret, ExceptionSink* xsink) {
    if (secret) {
        xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("%s contains %s; %s cannot contain %s", what,
            char_desc, what_plural, rule));
        return -1;
    }
    QoreStringNode* desc = new QoreStringNodeMaker("%s \"", what);
    q_append_escaped(*desc, str, len);
    desc->sprintf("\" contains %s (\\x%02x) at byte offset %zu; %s cannot contain %s", char_desc,
        static_cast<unsigned>(static_cast<unsigned char>(str[offset])), offset, what_plural, rule);
    xsink->raiseExceptionArg(err, EINVAL, desc);
    return -1;
}

int q_check_http_text(const char* str, size_t len, const char* what, const char* what_plural, const char* err,
        bool secret, ExceptionSink* xsink) {
    assert(str || !len);
    // a NUL character is reported as for every other string passed on as a C string
    if (secret ? q_check_secret_no_nul(str, len, what, what_plural, err, xsink)
            : q_check_no_nul(str, len, what, what_plural, err, xsink)) {
        return -1;
    }
    // CR and LF would end the line or field and start another one in the message (request splitting, header
    // injection); no other control character than horizontal tab can be in a line or field either (RFC 9110 section
    // 5.5, RFC 9112 sections 3 and 4)
    const char* end = str + len;
    const char* p = std::find_if(str, end, q_http_bad_char);
    if (p == end) {
        return 0;
    }
    return q_raise_bad_char(str, len, p - str, what, what_plural, "a control character",
        "control characters other than horizontal tab", err, secret, xsink);
}

// sets utf8 to the text of a string of an HTTP message in UTF-8, if it is in another encoding; a string that cannot be
// converted is refused without its text
static int q_http_utf8_text(const QoreString& str, TempEncodingHelper& utf8, const char* what,
        const char* what_plural, const char* err, ExceptionSink* xsink) {
    if (str.getEncoding() == QCS_UTF8) {
        return 0;
    }
    ExceptionSink conv_xsink;
    if (utf8.set(&str, QCS_UTF8, &conv_xsink)) {
        return 0;
    }
    // an exception that is not a conversion error (ex: the cancellation of the thread) is raised as it is
    QoreStringDataHelper conv_err(conv_xsink.getExceptionErr());
    if (!conv_err || strcmp(conv_err.c_str(), "ENCODING-CONVERSION-ERROR")) {
        xsink->assimilate(conv_xsink);
        return -1;
    }
    conv_xsink.clear();
    xsink->raiseExceptionArg(err, EINVAL, new QoreStringNodeMaker("%s is not valid in its encoding \"%s\"; %s must be "
        "text", what, str.getEncoding()->getCode(), what_plural));
    return -1;
}

int q_check_http_string(const QoreString& str, const char* what, const char* what_plural, const char* err,
        bool secret, ExceptionSink* xsink, bool check_bytes) {
    // most strings are accepted by a single pass, which gives the same result as the checks below
    if (q_http_text_clean(str.c_str(), str.size(), str.getEncoding())) {
        return 0;
    }
    // the bytes are checked, as some paths write the string as it is (and a string in UTF-16 has NUL bytes) ...
    if (check_bytes && str.getEncoding() != QCS_UTF8
        && q_check_http_text(str.c_str(), str.size(), what, what_plural, err, secret, xsink)) {
        return -1;
    }
    // ... and the text in UTF-8: in an encoding whose bytes are not those of its characters in UTF-8 (EBCDIC, UTF-7),
    // a CR, LF or NEL character is another byte, and the string is converted from it before it is sent by others
    // (qore#9022)
    TempEncodingHelper utf8;
    if (q_http_utf8_text(str, utf8, what, what_plural, err, xsink)) {
        return -1;
    }
    const char* p = utf8 ? utf8->c_str() : str.c_str();
    size_t len = utf8 ? utf8->size() : str.size();
    if (q_check_http_text(p, len, what, what_plural, err, secret, xsink)) {
        return -1;
    }
    // a NEL character (U+0085, "\xc2\x85" in UTF-8) is read as a line end by some parsers
    std::string_view text(p, len);
    size_t i = text.find("\xc2\x85");
    if (i == std::string_view::npos) {
        return 0;
    }
    return q_raise_bad_char(p, len, i, what, what_plural, "a NEL character", "NEL characters", err, secret, xsink);
}

//! Percent-decodes the user name or the password of a URL (RFC 3986 section 3.2.1; qore#9200)
/** User information without a '%' character is kept as it is, byte for byte, as before.  Otherwise it is decoded
    as decode_url() decodes it: the text is converted from the encoding of the URL to UTF-8, then each '%' with
    two hexadecimal digits gives the byte that they give ("%25" gives '%'), and a '%' without two hexadecimal
    digits after it is kept; the result must be valid UTF-8.  The
    credentials go into HTTP authorization headers or FTP login commands.  A line break, NUL or NEL character
    in them, as given or decoded, could add lines or cut the credentials (qore#9093).  No
    error gives the text of the credentials: the user name is treated as secret as the password is.

    @param str the user name or the password as given in the URL, if any
    @param enc the encoding of the text of the URL
    @param out the decoded value
    @param is_password true for the password, false for the user name
    @param err the protocol-specific URL exception name
    @param xsink for exceptions

    @return 0 for OK, -1 if an exception was raised
*/
int q_decode_url_userinfo(const QoreString* str, const QoreEncoding* enc, std::string& out,
        bool is_password, const char* err, ExceptionSink* xsink) {
    out.clear();
    if (!str || str->empty()) {
        return 0;
    }
    const char* what = is_password ? "URL password" : "URL user name";
    const char* whats = is_password ? "URL passwords" : "URL user names";
    if (!memchr(str->c_str(), '%', str->size())) {
        if (q_check_http_string(*str, what, whats, err, true, xsink)) {
            return -1;
        }
        out.assign(str->c_str(), str->size());
        return 0;
    }
    QoreString decoded(QCS_UTF8);
    {
        // the decoder's message is not given: it can say where an invalid byte is in the credentials
        ExceptionSink decode_sink;
        // the text is taken in the encoding of the URL (QoreURL gives its parts in the default encoding), and
        // converted to UTF-8 before it is decoded
        QoreString src(str->c_str(), str->size(), enc);
        if (decoded.concatDecodeUrl(src, &decode_sink)) {
            decode_sink.clear();
            xsink->raiseException(err, "invalid %s: percent-decoding it does not give "
                "valid UTF-8 text (RFC 3986 section 3.2.1)", what);
            return -1;
        }
    }
    if (q_check_http_string(decoded, what, whats, err, true, xsink)) {
        return -1;
    }
    out.assign(decoded.c_str(), decoded.size());
    return 0;
}

//! Appends a user name or a password to a URL, percent-encoding the characters that would end it or be decoded
/** The user information of a URL is percent-decoded when it is set (see q_decode_url_userinfo()), so it is encoded when
    a URL is made from it, which then gives the same credentials (qore#9200)
*/
void q_concat_url_userinfo(QoreString& url, const std::string& str, bool is_password) {
    for (unsigned char c : str) {
        // characters that are not ASCII are kept: a URL in another encoding than UTF-8 can give them
        if (c == '%' || c == '@' || c == '/' || c == '?' || c == '#' || c == '[' || c == ']' || c == '\\'
                || c <= ' ' || c == 0x7f || (!is_password && c == ':')) {
            url.sprintf("%%%02X", (unsigned)c);
        } else {
            url.concat((char)c);
        }
    }
}

int q_check_line_text(const char* str, size_t len, const char* what, const char* what_plural, const char* err,
        bool secret, ExceptionSink* xsink) {
    assert(str || !len);
    // a NUL character is reported as for every other string passed on as a C string
    if (secret ? q_check_secret_no_nul(str, len, what, what_plural, err, xsink)
            : q_check_no_nul(str, len, what, what_plural, err, xsink)) {
        return -1;
    }
    // CR or LF would end the command line and start another command
    const char* end = str + len;
    const char* p = std::find_if(str, end, [](char c) { return c == '\r' || c == '\n'; });
    if (p == end) {
        return 0;
    }
    return q_raise_bad_char(str, len, p - str, what, what_plural, "a line break", "CR or LF characters", err,
        secret, xsink);
}

// Handle GNU strerror_r() which returns char*
static inline void q_strerror_handle_result(QoreString& str, char* result, int) {
   str.concat(result);
}

// Handle XSI strerror_r() which returns int
static inline void q_strerror_handle_result(QoreString& str, int result, int err) {
   if (result && result != EINVAL && result != ERANGE) {
      str.sprintf("unable to retrieve error code %d: strerror() returned unexpected error code %d", err, result);
   } else {
      str.terminate(str.strlen() + strlen(str.getBuffer() + str.strlen()));
   }
}

void q_strerror(QoreString &str, int err) {
#ifdef HAVE_STRERROR_R

#ifndef STRERR_BUFSIZE
#define STRERR_BUFSIZE 256
#endif

   str.allocate(str.strlen() + STRERR_BUFSIZE);
   // Use overload resolution to handle both GNU (char*) and XSI (int) strerror_r() variants
   // at compile time, since cmake detection is unreliable when system headers define _GNU_SOURCE
   q_strerror_handle_result(str, strerror_r(err, (char*)(str.getBuffer() + str.strlen()), STRERR_BUFSIZE), err);

#else
   // global static lock for strerror() access
   // never destroyed: code run at exit can still format errors (qore#8450)
   static QoreNeverDestroyedLocal<QoreThreadLock> strerror_m;

   AutoLocker al(strerror_m.get());
   str.concat(strerror(err));
#endif
}

QoreStringNode* q_strerror(int err) {
   QoreStringNode* rv = new QoreStringNode;
   q_strerror(*rv, err);
   return rv;
}

QoreStringNode* qore_reassign_signal(int sig, const char* name) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.reassignSignal(sig, name, false);
#else
    return nullptr;
#endif
}

QoreStringNode* qore_reassign_signal(int sig, const char* name, bool reuse_sys) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.reassignSignal(sig, name, reuse_sys);
#else
    return nullptr;
#endif
}

QoreStringNode* qore_reassign_signals(const sig_vec_t& sig_vec, const char* name) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.reassignSignals(sig_vec, name, false);
#else
    return nullptr;
#endif
}

QoreStringNode* qore_reassign_signals(const sig_vec_t& sig_vec, const char* name, bool reuse_sys) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.reassignSignals(sig_vec, name, reuse_sys);
#else
    return nullptr;
#endif
}

int qore_release_signal(int sig, const char* name) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.releaseSignal(sig, name);
#else
    return 0;
#endif
}

int qore_release_signals(const sig_vec_t& sig_vec, const char* name) {
#ifdef HAVE_SIGNAL_HANDLING
    return QSM.releaseSignals(sig_vec, name);
#else
    return 0;
#endif
}

// returns 0 for OK, -1 for error
int check_lvalue(QoreValue n, bool assignment, qore_lvalue_use_e use) {
    if (n.isNothing()) {
        return 0;
    }

    if (!n.hasNode()) {
        return -1;
    }

    return check_lvalue(n.getInternalNode(), assignment, use);
}

static int check_lvalue_intern(QoreValue n, bool assignment, bool direct, qore_lvalue_use_e use);

//! checks the lvalue that an element, member, slice or cast of an lvalue is taken of
/** NOTHING is an lvalue by itself (an operator on it changes nothing), but it has no elements or members, and a
    path from it is refused (issue #6480); a cast of NOTHING is folded to NOTHING when it is initialized, so the cast
    case is reached only by a cast that is not folded
*/
static int check_lvalue_base(const QoreProgramLocation* loc, QoreValue n, bool assignment, qore_lvalue_use_e use) {
    if (n.isNothing()) {
        parse_error(*loc, "the value NOTHING cannot be the base of an lvalue (an element, member, slice or cast of "
            "it)");
        return -2;
    }
    return check_lvalue_intern(n, assignment, false, use);
}

//! Raises a parse error for a slice used as an lvalue and returns -2, as the error is reported
static int check_lvalue_slice(const QoreProgramLocation* loc) {
    parse_error(*loc, "a slice cannot be used as an lvalue except by the remove and delete operators; a slice is "
        "a new container and not a part of the lvalue");
    return -2;
}

static int check_lvalue_intern(AbstractQoreNode* node, bool assignment, bool direct, qore_lvalue_use_e use) {
    qore_type_t ntype = node->getType();
    //printd(5, "type: %s\n", node->getTypeName());
    if (ntype == NT_VARREF) {
        VarRefNode* vrn = reinterpret_cast<VarRefNode*>(node);
        if (vrn->parseIsReadOnly() && !(direct && assignment && vrn->isDecl())) {
            parseException(*vrn->loc, "READONLY-VARIABLE-ASSIGNMENT-ERROR",
                "cannot modify read-only local variable '%s'", vrn->getName());
            return -2;
        }
        if (assignment) {
            vrn->parseAssigned();
        } else {
            // code that changes the lvalue, or a reference to it, can give the variable a value (qore#5937)
            vrn->parseMayBeAssigned();
        }
        return 0;
    }

    if (ntype == NT_SELF_VARREF)
        return 0;

    if (ntype == NT_CLASS_VARREF)
        return 0;

    if (ntype == NT_OPERATOR) {
        // remove and delete remove the elements of a slice of their lvalue; any other use of a slice, including a
        // slice inside a remove or delete lvalue, would modify a member named after the slice's selector
        bool slice_ok = use == qore_lvalue_use_e::REMOVE && direct;
        {
            QoreSquareBracketsOperatorNode* op = dynamic_cast<QoreSquareBracketsOperatorNode*>(node);
            if (op) {
                if (op->isSlice() && !slice_ok) {
                    return check_lvalue_slice(op->loc);
                }
                return check_lvalue_base(op->loc, op->getLeft(), assignment, use);
            }
        }
        {
            QoreSquareBracketsRangeOperatorNode* op = dynamic_cast<QoreSquareBracketsRangeOperatorNode*>(node);
            if (op) {
                if (!slice_ok) {
                    return check_lvalue_slice(op->loc);
                }
                return check_lvalue_base(op->loc, op->get(0), assignment, use);
            }
        }
        {
            QoreHashObjectDereferenceOperatorNode* op = dynamic_cast<QoreHashObjectDereferenceOperatorNode*>(node);
            if (op) {
                if (op->isSlice() && !slice_ok) {
                    return check_lvalue_slice(op->loc);
                }
                return check_lvalue_base(op->loc, op->getLeft(), assignment, use);
            }
        }
        {
            QoreCastOperatorNode* op = dynamic_cast<QoreCastOperatorNode*>(node);
            if (op) {
                // a cast checks the value of its lvalue when the lvalue is modified in place or when the cast is a step
                // of a remove or delete lvalue (as in "remove cast<C>(o).m"), but a cast is a converted value and not
                // storage that can be removed (issue #5640); a reference to an lvalue evaluates the variables and
                // the selectors of the lvalue when it is made and has no means to do so for a cast, so a cast cannot
                // be in its lvalue at all
                if (use == qore_lvalue_use_e::REFERENCE) {
                    parse_error(*op->loc, "a cast cannot be in the lvalue of a reference; refer to the lvalue inside "
                        "the cast instead");
                    return -2;
                }
                if (direct && use == qore_lvalue_use_e::REMOVE) {
                    parse_error(*op->loc, "a cast cannot be the lvalue of the remove or delete operators; a cast is "
                        "a converted value and not storage that can be removed; remove or delete the lvalue inside "
                        "the cast instead");
                    return -2;
                }
                return check_lvalue_base(op->loc, op->getExp(), assignment, use);
            }
        }
    }

    return -1;
}

static int check_lvalue_intern(QoreValue n, bool assignment, bool direct, qore_lvalue_use_e use) {
    if (n.isNothing()) {
        return 0;
    }

    if (!n.hasNode()) {
        return -1;
    }

    return check_lvalue_intern(n.getInternalNode(), assignment, direct, use);
}

// returns 0 for OK, -1 for error, -2 for an error already reported
int check_lvalue(AbstractQoreNode* node, bool assignment, qore_lvalue_use_e use) {
    return check_lvalue_intern(node, assignment, true, use);
}

static bool parse_is_readonly_receiver_node(AbstractQoreNode* node, int pflag) {
    if (!node) {
        return false;
    }

    qore_type_t ntype = node->getType();
    if (ntype == NT_SELF_VARREF) {
        return pflag & PF_CONST_METHOD;
    }

    if (ntype == NT_VARREF) {
        VarRefNode* vrn = reinterpret_cast<VarRefNode*>(node);
        return vrn->parseIsReadOnly()
            || ((pflag & PF_CONST_METHOD) && vrn->getType() == VT_LOCAL && vrn->ref.id && vrn->ref.id->isSelf());
    }

    if (ntype == NT_OPERATOR) {
        {
            QoreSquareBracketsOperatorNode* op = dynamic_cast<QoreSquareBracketsOperatorNode*>(node);
            if (op) {
                return parse_is_readonly_receiver_expression(op->getLeft(), pflag);
            }
        }
        {
            QoreSquareBracketsRangeOperatorNode* op = dynamic_cast<QoreSquareBracketsRangeOperatorNode*>(node);
            if (op) {
                return parse_is_readonly_receiver_expression(op->get(0), pflag);
            }
        }
        {
            QoreHashObjectDereferenceOperatorNode* op = dynamic_cast<QoreHashObjectDereferenceOperatorNode*>(node);
            if (op) {
                return parse_is_readonly_receiver_expression(op->getLeft(), pflag);
            }
        }
        {
            QoreCastOperatorNode* op = dynamic_cast<QoreCastOperatorNode*>(node);
            if (op) {
                return parse_is_readonly_receiver_expression(op->getExp(), pflag);
            }
        }
        {
            QoreQuestionMarkOperatorNode* op = dynamic_cast<QoreQuestionMarkOperatorNode*>(node);
            if (op) {
                return parse_is_readonly_receiver_expression(op->get(1), pflag)
                    && parse_is_readonly_receiver_expression(op->get(2), pflag);
            }
        }
    }

    return false;
}

bool parse_is_readonly_receiver_expression(QoreValue n, int pflag) {
    return n.hasNode() && parse_is_readonly_receiver_node(n.getInternalNode(), pflag);
}

//! true if a value of the type is an object (or no value: an element or key that the path names may be missing)
static bool qore_background_is_object_type(const QoreTypeInfo* ti) {
    return QoreTypeInfo::hasType(ti) && (QoreTypeInfo::isType(ti, NT_OBJECT)
        || QoreTypeInfo::getUniqueReturnClassOrNothing(ti) || ti == objectOrNothingTypeInfo);
}

//! true if a value of the type can never be an object: a list, a hash, a string or another value container
static bool qore_background_is_value_type(const QoreTypeInfo* ti) {
    return QoreTypeInfo::hasType(ti) && QoreTypeInfo::parseReturns(ti, NT_OBJECT) == QTI_NOT_EQUAL;
}

//! returns the constant member name of a dereference, or nullptr
static const char* qore_background_member_name(QoreValue right, QoreString& buf) {
    QoreStringDataHelper name(right);
    if (!name) {
        return nullptr;
    }
    buf.concat(name.c_str());
    return buf.c_str();
}

//! returns the declared type of a member of a class, or nullptr if it is not known
static const QoreTypeInfo* qore_background_class_member_type(const QoreTypeInfo* class_ti, const char* mem) {
    const QoreClass* qc = QoreTypeInfo::getReturnClass(class_ti);
    if (!qc || !mem) {
        return nullptr;
    }
    const qore_class_private* member_class = nullptr;
    ClassAccess access;
    const QoreMemberInfo* mi = qore_class_private::get(*qc)->parseFindMember(mem, member_class, access);
    return mi ? mi->parseGetTypeInfo() : nullptr;
}

//! returns the type of the value of a key of a hash of the given type, or nullptr if it is not known
static const QoreTypeInfo* qore_background_hash_value_type(const QoreTypeInfo* hash_ti, const char* key) {
    if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(hash_ti)) {
        if (!key) {
            return nullptr;
        }
        const HashDeclMemberInfo* mi = typed_hash_decl_private::get(*hd)->findMember(key);
        return mi ? mi->parseGetTypeInfo() : nullptr;
    }
    const QoreTypeInfo* vti = QoreTypeInfo::getReturnComplexHashOrNothing(hash_ti);
    return vti ? get_or_nothing_type_check(vti) : nullptr;
}

//! returns the type of an element of a list of the given type, or nullptr if it is not known
static const QoreTypeInfo* qore_background_element_type(const QoreTypeInfo* container_ti) {
    const QoreTypeInfo* eti = QoreTypeInfo::getReturnComplexListOrNothing(container_ti);
    return eti ? get_or_nothing_type_check(eti) : nullptr;
}

//! returns true if the expression is the local variable self
static bool qore_background_is_self(QoreValue n) {
    if (n.getType() != NT_VARREF) {
        return false;
    }
    const VarRefNode* vrn = n.get<const VarRefNode>();
    return vrn->getType() == VT_LOCAL && vrn->ref.id && vrn->ref.id->isSelf();
}

//! walks the access path of an lvalue from its root: returns what it modifies and sets the type of its value
/** The types are derived from the declared type of the root along the path, as the nodes of an lvalue do not keep the
    types of their values (they are parsed for assignment).
*/
static qore_background_lvalue_e qore_background_lvalue_walk(QoreValue n, const QoreTypeInfo*& ti) {
    ti = nullptr;
    switch (n.getType()) {
        case NT_VARREF: {
            const VarRefNode* vrn = n.get<const VarRefNode>();
            // the background operator takes the value of every variable but a global one when the thread starts (a
            // local, closure-bound or thread-local variable; see copy_value_and_resolve_lvar_refs())
            if (vrn->getType() == VT_GLOBAL) {
                return qore_background_lvalue_e::SHARED;
            }
            ti = vrn->getParseTypeInfo();
            return qore_background_is_self(n) ? qore_background_lvalue_e::MEMBER : qore_background_lvalue_e::LOCAL;
        }
        case NT_SELF_VARREF: {
            const SelfVarrefNode* svn = n.get<const SelfVarrefNode>();
            ti = svn->getParseTypeInfo();
            return qore_background_lvalue_e::MEMBER;
        }
        case NT_OPERATOR:
            break;
        default:
            return qore_background_lvalue_e::SHARED;
    }
    const AbstractQoreNode* node = n.getInternalNode();
    if (const QoreCastOperatorNode* cast = dynamic_cast<const QoreCastOperatorNode*>(node)) {
        const QoreTypeInfo* inner_ti;
        qore_background_lvalue_e kind = qore_background_lvalue_walk(cast->getExp(), inner_ti);
        ti = cast->getParseTypeInfo();
        return kind;
    }

    QoreValue container;
    bool element = false;
    bool range = false;
    const char* key = nullptr;
    QoreString key_buf;
    if (const QoreSquareBracketsOperatorNode* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)) {
        container = op->getLeft();
        element = true;
    } else if (const QoreHashObjectDereferenceOperatorNode* op =
            dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(node)) {
        container = op->getLeft();
        key = qore_background_member_name(op->getRight(), key_buf);
    } else if (const QoreSquareBracketsRangeOperatorNode* op =
            dynamic_cast<const QoreSquareBracketsRangeOperatorNode*>(node)) {
        container = op->get(0);
        range = true;
    } else {
        return qore_background_lvalue_e::SHARED;
    }

    const QoreTypeInfo* cti;
    qore_background_lvalue_e kind = qore_background_lvalue_walk(container, cti);
    if (kind == qore_background_lvalue_e::SHARED || kind == qore_background_lvalue_e::UNKNOWN) {
        return kind;
    }
    // a member of the object of the code that starts the thread named through self (self.x): the thread takes its value
    if (!element && !range && qore_background_is_self(container)) {
        ti = qore_background_class_member_type(cti, key);
        return qore_background_lvalue_e::MEMBER;
    }
    // a step through an object: the rest of the path is part of the object, which the thread shares
    if (qore_background_is_object_type(cti)) {
        return qore_background_lvalue_e::SHARED;
    }
    // a value container that cannot hold an object only changes the thread's copy of the local or member
    if (!qore_background_is_value_type(cti)) {
        return qore_background_lvalue_e::UNKNOWN;
    }
    if (range) {
        ti = cti;
    } else if (element) {
        ti = qore_background_element_type(cti);
    } else {
        ti = qore_background_hash_value_type(cti, key);
    }
    return kind;
}

qore_background_lvalue_e parse_check_background_lvalue(QoreValue n) {
    const QoreTypeInfo* ti;
    return qore_background_lvalue_walk(n, ti);
}

void parse_raise_background_lvalue_error(const QoreProgramLocation* loc, qore_background_lvalue_e kind,
        const char* what) {
    switch (kind) {
        case qore_background_lvalue_e::LOCAL:
            parse_error(*loc, "illegal local variable modification with the background operator in %s", what);
            break;
        case qore_background_lvalue_e::MEMBER:
            // the expression takes the member's value when the thread starts, as it does for local variables
            parse_error(*loc, "illegal member modification with the background operator in %s", what);
            break;
        case qore_background_lvalue_e::UNKNOWN:
            parse_error(*loc, "illegal modification with the background operator in %s: a value of a local "
                "variable or member whose type is not known: the thread modifies its own copy of a container, but "
                "an object's member in the object; declare the variable with an object type, or call a method of "
                "the object", what);
            break;
        default:
            assert(false);
            break;
    }
}

int check_const_method_lvalue(const QoreProgramLocation* loc, QoreValue n) {
    if (!parse_is_readonly_receiver_expression(n, PF_CONST_METHOD)) {
        return 0;
    }

    parseException(*loc, "READONLY-VARIABLE-ASSIGNMENT-ERROR",
        "cannot modify self-rooted lvalue in const method");
    return -2;
}

const QoreTypeInfo* qore_get_read_inferred_type(const QoreValue& expr) {
    if (!expr.hasNode()) {
        return nullptr;
    }
    const AbstractQoreNode* node = expr.getInternalNode();
    if (node->getType() == NT_VARREF) {
        const VarRefNode* vrn = static_cast<const VarRefNode*>(node);
        qore_var_t vtype = vrn->getType();
        if ((vtype == VT_LOCAL || vtype == VT_CLOSURE || vtype == VT_LOCAL_TS) && vrn->ref.id) {
            return vrn->ref.id->parseGetEffectiveNarrowedType();
        }
        return nullptr;
    }
    if (const auto* qm = dynamic_cast<const QoreQuestionMarkOperatorNode*>(node)) {
        const QoreTypeInfo* l = qore_get_read_inferred_type(qm->getExpression(1));
        const QoreTypeInfo* r = qore_get_read_inferred_type(qm->getExpression(2));
        if (!l || !r) {
            return nullptr;
        }
        if (l == r) {
            return l;
        }
        const QoreTypeInfo* common = l;
        return QoreTypeInfo::matchCommonType(common, r) ? common : nullptr;
    }
    return nullptr;
}

int check_readonly_receiver_method_call(const QoreProgramLocation* loc, const char* name,
        const MethodVariantBase* variant, const QoreFunction* func,
        const type_vec_t* arg_types, const name_vec_t* arg_names,
        const std::vector<bool>* args_with_value, const qore_class_private* class_ctx) {
    if (variant) {
        if (variant->isConstMethod()) {
            const MethodVariantBase* mv = func && arg_types
                ? func->parseFindMutableRetryVariant(variant, *arg_types, arg_names, args_with_value, class_ctx,
                    parse_get_parse_options())
                : nullptr;
            if (!mv) {
                return 0;
            }
            parseException(*loc, "READONLY-RECEIVER-ERROR",
                "cannot call non-const method '%s(%s)' on read-only receiver: it is called instead of '%s(%s)' if an "
                "argument has no value or is a deleted object; declare '%s(%s)' const too",
                name, mv->getSignature()->getSignatureText(), name, variant->getSignature()->getSignatureText(),
                name, mv->getSignature()->getSignatureText());
            return -1;
        }

        parseException(*loc, "READONLY-RECEIVER-ERROR",
            "cannot call non-const method '%s(%s)' on read-only receiver",
            name, variant->getSignature()->getSignatureText());
        return -1;
    }

    if (!func) {
        return 0;
    }

    if (arg_types) {
        // Check only accessible variants (including inherited ones) that can match the call's declared argument types
        // (accounting for arguments that may have no value or may be deleted objects at run time, qore#10455)
        QoreParseOptions po = parse_get_parse_options();
        std::vector<const MethodVariantBase*> possible;
        func->parseCollectMatchingMethodVariants(*arg_types, arg_names, args_with_value, class_ctx, po, possible);
        const MethodVariantBase* first_non_const = nullptr;
        for (const MethodVariantBase* mv : possible) {
            if (!mv->isConstMethod()) {
                first_non_const = mv;
                break;
            }
        }
        if (!first_non_const) {
            return 0;
        }
        const AbstractFunctionSignature* first_sig = first_non_const->getSignature();
        if (possible.size() > 1) {
            QoreStringNode* desc = new QoreStringNodeMaker(
                "cannot call non-const method '%s(%s)' on read-only receiver: with argument type%s (",
                name, first_sig ? first_sig->getSignatureText() : "",
                arg_types->size() == 1 ? "" : "s");
            for (size_t i = 0; i < arg_types->size(); ++i) {
                if (i) {
                    desc->concat(", ");
                }
                desc->concat(QoreTypeInfo::getName((*arg_types)[i]));
            }
            desc->concat("), the possible variants are ");
            for (size_t i = 0; i < possible.size(); ++i) {
                if (i) {
                    desc->concat(", ");
                }
                const AbstractFunctionSignature* psig = possible[i]->getSignature();
                desc->sprintf("%s(%s)", name, psig ? psig->getSignatureText() : "");
            }
            desc->concat("; declare all possible variants const, or use arguments whose types only a const variant "
                "accepts");
            qore_program_private::makeParseException(getProgram(), *loc, "READONLY-RECEIVER-ERROR", desc);
            return -1;
        }
        parseException(*loc, "READONLY-RECEIVER-ERROR",
            "cannot call non-const method '%s(%s)' on read-only receiver",
            name, first_sig ? first_sig->getSignatureText() : "");
        return -1;
    }

    // every variant is checked; the time is proportional to their number (qore#9787)
    QoreFunctionIterator vi(*func);
    while (vi.next()) {
        const MethodVariantBase* mv = dynamic_cast<const MethodVariantBase*>(vi.getVariant());
        if (!mv || mv->isConstMethod()) {
            continue;
        }

        const AbstractFunctionSignature* sig = mv->getSignature();
        parseException(*loc, "READONLY-RECEIVER-ERROR",
            "cannot call non-const method '%s(%s)' on read-only receiver",
            name, sig ? sig->getSignatureText() : "");
        return -1;
    }

    return 0;
}

static void stat_get_blocks(const struct stat& sbuf, int64& blksize, int64& blocks) {
#ifdef HAVE_STRUCT_STAT_ST_BLKSIZE
    blksize = sbuf.st_blksize;
#else
    blksize = 0;
#endif
#ifdef HAVE_STRUCT_STAT_ST_BLOCKS
    blocks = sbuf.st_blocks;
#else
    blocks = 0;
#endif
}

static void stat_get_microseconds(const struct stat& sbuf, int& atime_us,
        int& mtime_us, int& ctime_us) {
#ifdef HAVE_STRUCT_STAT_ST_TIM
    atime_us = static_cast<int>(sbuf.st_atim.tv_nsec / 1000);
    mtime_us = static_cast<int>(sbuf.st_mtim.tv_nsec / 1000);
    ctime_us = static_cast<int>(sbuf.st_ctim.tv_nsec / 1000);
#elif defined(HAVE_STRUCT_STAT_ST_TIMESPEC)
    atime_us = static_cast<int>(sbuf.st_atimespec.tv_nsec / 1000);
    mtime_us = static_cast<int>(sbuf.st_mtimespec.tv_nsec / 1000);
    ctime_us = static_cast<int>(sbuf.st_ctimespec.tv_nsec / 1000);
#else
    atime_us = 0;
    mtime_us = 0;
    ctime_us = 0;
#endif
}

QoreListNode* stat_to_list(const struct stat& sbuf) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);

    // note that dev_t on Linux is an unsigned 64-bit integer, so we could lose precision here
    l->push(((int64)sbuf.st_dev), nullptr);
    l->push(sbuf.st_ino, nullptr);
    l->push(sbuf.st_mode, nullptr);
    l->push(sbuf.st_nlink, nullptr);
    l->push(sbuf.st_uid, nullptr);
    l->push(sbuf.st_gid, nullptr);
    // note that dev_t on Linux is an unsigned 64-bit integer, so we could lose precision here
    l->push((int64)sbuf.st_rdev, nullptr);
    l->push(sbuf.st_size, nullptr);

    int atime_us, mtime_us, ctime_us;
    stat_get_microseconds(sbuf, atime_us, mtime_us, ctime_us);
    l->push(DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_atime, atime_us), nullptr);
    l->push(DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_mtime, mtime_us), nullptr);
    l->push(DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_ctime, ctime_us), nullptr);

    int64 blksize, blocks;
    stat_get_blocks(sbuf, blksize, blocks);
    l->push(blksize, nullptr);
    l->push(blocks, nullptr);

    return l.release();
}

TypedHashDecl* qore_get_hashdecl(const char* name) {
    TypedHashDecl* rv = qore_ns_private::get(*staticSystemNamespace->rootGetQoreNamespace())->hashDeclList.find(name);
    assert(rv);
    return rv;
}

QoreHashNode* stat_to_hash(const struct stat& sbuf, const TypedHashDecl* hd) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hd, nullptr), nullptr);

    // note that dev_t on Linux is an unsigned 64-bit integer, so we could lose precision here
    qore_hash_private* ph = qore_hash_private::get(**h);
    ph->setKeyValueIntern("dev",     (int64)sbuf.st_dev);
    ph->setKeyValueIntern("inode",   (int64)sbuf.st_ino);
    ph->setKeyValueIntern("mode",    (int64)sbuf.st_mode);
    ph->setKeyValueIntern("nlink",   (int64)sbuf.st_nlink);
    ph->setKeyValueIntern("uid",     (int64)sbuf.st_uid);
    ph->setKeyValueIntern("gid",     (int64)sbuf.st_gid);
    // note that dev_t on Linux is an unsigned 64-bit integer, so we could lose precision here
    ph->setKeyValueIntern("rdev",    (int64)sbuf.st_rdev);
    ph->setKeyValueIntern("size",    (int64)sbuf.st_size);

    int atime_us, mtime_us, ctime_us;
    stat_get_microseconds(sbuf, atime_us, mtime_us, ctime_us);
    ph->setKeyValueIntern("atime",
        DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_atime, atime_us));
    ph->setKeyValueIntern("mtime",
        DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_mtime, mtime_us));
    ph->setKeyValueIntern("ctime",
        DateTimeNode::makeAbsolute(currentTZ(), (int64)sbuf.st_ctime, ctime_us));

    int64 blksize, blocks;
    stat_get_blocks(sbuf, blksize, blocks);
    ph->setKeyValueIntern("blksize", (int64)blksize);
    ph->setKeyValueIntern("blocks",  (int64)blocks);

    // process permissions
    // held until it is stored: memory that cannot be allocated for it or for the type (std::bad_alloc) frees it
    // (qore#8772)
    SimpleRefHolder<QoreStringNode> perm(new QoreStringNode);
    const char* type = q_mode_to_perm(sbuf.st_mode, **perm);

    ph->setKeyValueIntern("type", new QoreStringNode(type));
    ph->setKeyValueIntern("perm", perm.release());

    return h.release();
}

#ifdef Q_HAVE_STATVFS
QoreHashNode* statvfs_to_hash(const struct statvfs& vfs) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclFilesystemInfo, nullptr), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);

    ph->setKeyValueIntern("namemax", vfs.f_namemax);
    ph->setKeyValueIntern("fsid", vfs.f_fsid);
    ph->setKeyValueIntern("frsize", vfs.f_frsize);
    ph->setKeyValueIntern("bsize", vfs.f_bsize);
    ph->setKeyValueIntern("flag", vfs.f_flag);
    ph->setKeyValueIntern("blocks", vfs.f_blocks);
    ph->setKeyValueIntern("bfree", vfs.f_bfree);
    ph->setKeyValueIntern("bavail", vfs.f_bavail);
    ph->setKeyValueIntern("files", vfs.f_files);
    ph->setKeyValueIntern("ffree", vfs.f_ffree);
    ph->setKeyValueIntern("favail", vfs.f_favail);

    return h.release();
}
#endif

#if defined(DEBUG) && defined(HAVE_BACKTRACE)
#define _QORE_BT_SIZE 20
void qore_machine_backtrace() {
    void *array[_QORE_BT_SIZE];
    // get void*'s for all entries on the stack
    size_t size = backtrace(array, _QORE_BT_SIZE);

    // print out all the frames to stderr
    backtrace_symbols_fd(array, size, 2);
}
#else
void qore_machine_backtrace() {
}
#endif

#ifdef HAVE_NANOSLEEP
int qore_nanosleep_with(int64 ns, int (*sleep_func)(const struct timespec*, struct timespec*)) {
    struct timespec ts;
    ts.tv_sec = ns / 1000000000ll;
    ts.tv_nsec = (ns - ts.tv_sec * 1000000000);
    while (true) {
        struct timespec rem;
        int rc = sleep_func(&ts, &rem);
        if (rc && errno == EINTR) {
            // a signal interrupted the sleep: the time that was left is slept, not the whole time again, which
            // made each signal extend the sleep by up to its full length (issue #6364)
            ts = rem;
            continue;
        }
        return rc;
    }
}

static int qore_nanosleep(int64 ns) {
    return qore_nanosleep_with(ns, ::nanosleep);
}
#endif

int qore_usleep(int64 usecs) {
#ifdef HAVE_NANOSLEEP
    return qore_nanosleep(usecs * 1000);
#else
#ifdef _Q_WINDOWS
    LARGE_INTEGER ft;
    ft.QuadPart = -(10 * usecs); // Convert to 100 nanosecond interval, negative value indicates relative time

    HANDLE timer = CreateWaitableTimer(0, TRUE, 0);
    SetWaitableTimer(timer, &ft, 0, 0, 0, 0);
    WaitForSingleObject(timer, INFINITE);
    CloseHandle(timer);
    return 0;
#else
    return ::usleep(usecs);
#endif
#endif
}

bool q_path_is_readable(const char* path) {
#if defined HAVE_PWD_H
    struct stat sbuf;
    int rc;

    if ((rc = stat(path, &sbuf)))
        return false;

    // the descriptors of the checks never take a standard descriptor number (qore#8540)
    if (S_ISDIR(sbuf.st_mode)) { // If path is a directory.
        DIR* dp = qore_opendir_internal(path);
        if (dp != NULL) {
            closedir(dp);
            return true;
        }
        return false;
    }

    rc = qore_move_internal_descriptor(open(path, O_RDONLY | O_CLOEXEC));
    if (rc != -1) {
        close(rc);
        return true;
    }
    return false;

#elif defined(HAVE_ACCESS) && defined(_Q_WINDOWS)
    // only use access(2) on Windows
    return !access(path, R_OK);
#else
    // check if it's a directory
    struct stat sbuf;
    int rc;
    if ((rc = stat(path, &sbuf)))
        return false;

    // just return true on windows if it's a directory
    if ((sbuf.st_mode & S_IFMT) == S_IFDIR)
        return true;

    // otherwise try to open file, if successful, then the file is readable
    // close-on-exec: a program that another thread starts meanwhile does not inherit the probe (qore#8641); never on
    // a standard descriptor number (qore#8540)
    rc = qore_move_internal_descriptor(open(path, O_RDONLY | O_CLOEXEC));
    if (rc != -1) {
        close(rc);
        return true;
    }
    return false;
#endif
}

QoreProgramLocation::QoreProgramLocation(int sline, int eline) : QoreProgramLineLocation(sline, eline) {
    set_parse_file_info(*this);
}

QoreProgramLocation::QoreProgramLocation(int sline, int eline, int scol, int ecol)
        : QoreProgramLineLocation(sline, eline, scol, ecol) {
    set_parse_file_info(*this);
}

void QoreProgramLocation::toString(QoreString& str) const {
    str.concat(file ? file : "<unknown>");
    if (start_line > 0) {
        str.sprintf(":%d", start_line);
        if (end_line > 0 && end_line != start_line)
            str.sprintf("-%d", end_line);
    }

    if (source)
        str.sprintf(" (source \"%s\":%d)", source, start_line + offset);
}

void LVarSet::add(LocalVar* var) {
    if (!needs_scan && var->needsScan())
        needs_scan = true;
    // insert var into the set
    insert(var);
}

bool q_parse_bool(QoreValue n) {
    if (n.getType() == NT_STRING) {
        QoreStringValueHelper str(n);
        QoreAsciiCompatStringHelper text(**str);
        return q_parse_bool(text.c_str());
    }
    return n.getAsBool();
}

bool q_parse_bool(const char* str) {
    if (!strcasecmp(str, "true") || !strcasecmp(str, "on") || !strcasecmp(str, "yes") || !strncasecmp(str, "enable", 6) || !strcasecmp(str, "y"))
        return true;

    return (bool)atoi(str);
}

int qore_get_library_init_options() {
    return qore_library_options;
}

int qore_set_library_cleanup_options(int options) {
    return (qore_library_options |= (options & QLO_CLEANUP_MASK));
}

bool qore_check_option(int opt) {
    return (qore_library_options & opt) == opt;
}

const char* q_mode_to_perm(mode_t mode, QoreString& perm) {
    const char* type;
    if (S_ISBLK(mode)) {
        type = "BLOCK-DEVICE";
        perm.concat('b');
    }
    else if (S_ISDIR(mode)) {
        type = "DIRECTORY";
        perm.concat('d');
    }
    else if (S_ISCHR(mode)) {
        type = "CHARACTER-DEVICE";
        perm.concat('c');
    }
    else if (S_ISFIFO(mode)) {
        type = "FIFO";
        perm.concat('p');
    }
#ifdef S_ISLNK
    else if (S_ISLNK(mode)) {
        type = "SYMBOLIC-LINK";
        perm.concat('l');
    }
#endif
#ifdef S_ISSOCK
    else if (S_ISSOCK(mode)) {
        type = "SOCKET";
        perm.concat('s');
    }
#endif
    else if (S_ISREG(mode)) {
        type = "REGULAR";
        perm.concat('-');
    }
    else {
        type = "UNKNOWN";
        perm.concat('?');
    }

    // add user permission flags
    perm.concat(mode & S_IRUSR ? 'r' : '-');
    perm.concat(mode & S_IWUSR ? 'w' : '-');
#ifdef S_ISUID
    if (mode & S_ISUID)
        perm.concat(mode & S_IXUSR ? 's' : 'S');
    else
        perm.concat(mode & S_IXUSR ? 'x' : '-');
#else
    // Windows
    perm.concat('-');
#endif

    // add group permission flags
#ifdef S_IRGRP
    perm.concat(mode & S_IRGRP ? 'r' : '-');
    perm.concat(mode & S_IWGRP ? 'w' : '-');
#else
    // Windows
    perm.concat("--");
#endif
#ifdef S_ISGID
    if (mode & S_ISGID)
        perm.concat(mode & S_IXGRP ? 's' : 'S');
    else
        perm.concat(mode & S_IXGRP ? 'x' : '-');
#else
    // Windows
    perm.concat('-');
#endif

#ifdef S_IROTH
    // add other permission flags
    perm.concat(mode & S_IROTH ? 'r' : '-');
    perm.concat(mode & S_IWOTH ? 'w' : '-');
#ifdef S_ISVTX
    if (mode & S_ISVTX)
        perm.concat(mode & S_IXOTH ? 't' : 'T');
    else
#endif
        perm.concat(mode & S_IXOTH ? 'x' : '-');
#else
    // Windows
    perm.concat("---");
#endif

    return type;
}

int64 q_clock_getmillis() {
    int us;
    int64 seconds = q_epoch_us(us);
    return seconds * 1000 + us / 1000;
}

int64 q_clock_getmicros() {
    int us;
    int64 seconds = q_epoch_us(us);
    return seconds * 1000000ll + us;
}

int64 q_clock_getmicros_monotonic() {
    return q_get_monotonic_us();
}

int64 q_clock_getnanos() {
    int ns;
    int64 seconds = q_epoch_ns(ns);
    return seconds * 1000000000ll + ns;
}

#ifndef HAVE_STRCASESTR
#ifdef HAVE_STRNCASECMP
char* strcasestr(const char* s1, const char* s2) {
    if (!s2 || !s1) return 0;

    size_t len1 = strlen(s1);
    size_t len2 = strlen(s2);
    if (len2 > len1)
        return 0;

    for (size_t i = 0, end = len1 - len2; i <= end; ++i) {
        if (!strncasecmp(s2, s1 + i, len2)) {
            return ((char*)s1 + i);
        }
    }

    return 0;
}
#else
#error no strcasestr implementation
#endif
#endif

bool q_absolute_path_unix(const char* path) {
    return path && path[0] == '/';
}

// returns true if the path is not relative; may not be strictly-speaking an absolute path
bool q_absolute_path_windows(const char* path) {
    if (!path)
        return false;
    // note that '\' and '/' are both accepted as path separator characters on Windows
    if (path[0] == '\\' || path[0] == '/')
        return true;
    if (qore_isalpha(path[0]) && path[1] == ':' && (path[2] == '\\' || path[2] == '/'))
        return true;
    return false;
}

bool q_absolute_path(const char* path) {
#ifdef _Q_WINDOWS
    return q_absolute_path_windows(path);
#else
    return q_absolute_path_unix(path);
#endif
}

#ifdef _Q_WINDOWS
// this appends the root path
int q_get_root_path(QoreString& root, const char* cwd = 0) {
    QoreString Cwd;
    if (cwd) {
        Cwd.set(cwd);
        q_realpath(Cwd, Cwd);
    } else
        q_getcwd(Cwd);

    // return without making any changes in case of an error
    if (Cwd.empty())
        return -1;

    // see if we have a drive letter + ':'
    if (qore_isalpha(Cwd[0])) {
        root.concat(Cwd[0]);
        root.concat(':');
        return 0;
    }

    // see if we have a UNC path, so we need to find the end of the \\server\share\ component
    if (Cwd[0] == '\\' && Cwd[1] == '\\') {
        char* c = strchr(Cwd.c_str() + 2, '\\');
        if (c) {
            c = strchr(c + 1, '\\');
            root.concat(Cwd.c_str(), c ? c - Cwd.c_str() : Cwd.size());
            return 0;
        }
    }
    return -1;
}
#endif

static void add_cwd(QoreString& path) {
    QoreString cwd_str;
    if (!q_getcwd(cwd_str))
        path.prepend(cwd_str.getBuffer(), cwd_str.size());
}

void q_normalize_path(QoreString& path, const char* cwd) {
    //printd(5, "q_normalize_path(path: '%s', cwd: '%s')\n", path.getBuffer(), cwd);
    if (!path.empty()) {
        if (!q_absolute_path(path.getBuffer())) {
            path.insertch(QORE_DIR_SEP, 0, 1);
            if (cwd) {
                QoreString Cwd(cwd);
                q_realpath(Cwd, Cwd);
                path.prepend(Cwd.getBuffer());
                if (path[0] == '.') {
                    path.insertch(QORE_DIR_SEP, 0, 1);
                    add_cwd(path);
                }
            }
            else
                add_cwd(path);
        }
#ifdef _Q_WINDOWS
        // prepend drive or UNC path root to path if the path begins with a single slash or backslash
        else if ((path[0] == '/' || path[0] == '\\')
                && (path[1] != '/' && path[1] != '\\')) {
            QoreString root;
            q_get_root_path(root, cwd);
            path.prepend(root.c_str());
            //printd(5, "normalized root: '%s' path: '%s'\n", root.c_str(), path.c_str());
        }
#endif
    }
    std::string str = path.getBuffer();
    str = qore_qd_private::normalizePath(str);
    //printd(5, "q_normalize_path() '%s' -> '%s' (cwd: '%s')\n", path.getBuffer(), str.c_str(), cwd);
    path = str;
}

int q_getcwd(QoreString& cwd) {
    int bs = 512;
    cwd.reserve(bs);

    while (true) {
        char* b = getcwd((char*)cwd.getBuffer(), bs);
        if (!b) {
            if (errno == ERANGE) {
                bs *= 2;
                cwd.reserve(bs);
                continue;
            }
            //printd(5, "q_getcwd() failed: errno: %d\n", errno);
            return -1;
        }
        break;
    }

    cwd.terminate(strlen(cwd.getBuffer()));
    //printd(5, "q_getcwd() succeeded: '%s'\n", cwd.getBuffer());
    return 0;
}

int q_get_mode(const QoreString& path) {
    struct stat sbuf;

    if (stat(path.getBuffer(), &sbuf))
        return 0;

    return sbuf.st_mode;
}

void q_append_escaped(QoreString& desc, const char* str, size_t len) {
    // the string is shown with at most its first 64 characters, with control characters, quotes and backslashes
    // escaped, so that a NUL or other control character and where it is can be seen; a C1 control character in
    // UTF-8 ("\xc2\x80" - "\xc2\x9f", among them NEL, which some readers take as a line end) is escaped as its two
    // bytes; a string that is not valid in the default encoding is shown with at most its first 64 bytes, with the
    // bytes that are not ASCII escaped as well, so that the description is valid in the default encoding
    static constexpr size_t max_chars = 64;
    bool invalid = false;
    size_t show = QCS_DEFAULT->getByteLen(str, str + len, max_chars, invalid);
    if (invalid || show > len) {
        invalid = true;
        show = len < max_chars ? len : max_chars;
    }
    for (size_t i = 0; i < show; ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if (c < 0x20 || c == 0x7f || (invalid && c >= 0x80)) {
            desc.sprintf("\\x%02x", c);
        } else if (c == 0xc2 && i + 1 < len && (static_cast<unsigned char>(str[i + 1]) & 0xe0) == 0x80) {
            desc.sprintf("\\xc2\\x%02x", static_cast<unsigned char>(str[i + 1]));
            ++i;
        } else if (c == '"' || c == '\\') {
            desc.concat('\\');
            desc.concat(static_cast<char>(c));
        } else {
            desc.concat(static_cast<char>(c));
        }
    }
    if (show < len) {
        desc.concat("...");
    }
}

//! checks that \a str has no NUL character; \a is_path: \a str is a file-system path
/** The description of a path's error is masked (it gives neither the path nor the offset of the NUL character) for
    the code that the messages of a file-system policy do not name host directories to (qore_fs_policy_msg_restricted()),
    as every message about a path is for that code; the other strings (host names, function names, ...) are shown
*/
static int q_check_no_nul_intern(const char* str, size_t len, const char* what, const char* what_plural,
        const char* err, bool is_path, ExceptionSink* xsink) {
    assert(str || !len);
    assert(what);
    assert(what_plural);
    assert(err);
    assert(xsink);
    const char* nul = len ? static_cast<const char*>(memchr(str, '\0', len)) : nullptr;
    if (!nul) {
        return 0;
    }
    if (is_path && qore_fs_policy_msg_restricted()) {
        // neither the refused path nor the offset of its NUL character (the length of its directories) is given
        xsink->raiseExceptionArg(err, EINVAL, "%s contains a NUL character; %s cannot contain NUL characters",
            what, what_plural);
        return -1;
    }
    size_t offset = nul - str;
    QoreStringNode* desc = new QoreStringNodeMaker("%s \"", what);
    q_append_escaped(*desc, str, len);
    desc->sprintf("\" contains a NUL character at byte offset %zu; %s cannot contain NUL characters", offset,
        what_plural);
    xsink->raiseExceptionArg(err, EINVAL, desc);
    return -1;
}

int q_check_no_nul(const char* str, size_t len, const char* what, const char* what_plural, const char* err,
        ExceptionSink* xsink) {
    return q_check_no_nul_intern(str, len, what, what_plural, err, false, xsink);
}

int q_check_path(const char* path, size_t len, const char* err, ExceptionSink* xsink) {
    return q_check_no_nul_intern(path, len, "path", "paths", err, true, xsink);
}

int q_check_path(const QoreString& path, const char* err, ExceptionSink* xsink) {
    return q_check_path(path.c_str(), path.size(), err, xsink);
}

int q_check_no_nul(const char* str, size_t len) {
    assert(str || !len);
    if (len && memchr(str, '\0', len)) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int q_check_path(const QoreString& path) {
    return q_check_no_nul(path.c_str(), path.size());
}

int q_realpath(const QoreString& path, QoreString& rv, ExceptionSink* xsink) {
    // a path with a NUL character would be cut at the NUL character by realpath()
    if (xsink ? q_check_path(path, "REALPATH-ERROR", xsink) : q_check_path(path)) {
        return -1;
    }
#ifdef HAVE_REALPATH
#if defined(SOLARIS) || (defined(__NetBSD_Version__) && (__NetBSD_Version__ < 601000000))
    char buf[PATH_MAX];
    char* p = realpath(path.getBuffer(), buf);
#else
    char* p = realpath(path.getBuffer(), 0);
#endif
    if (!p) {
        if (xsink)
            xsink->raiseErrnoException("REALPATH-ERROR", errno, "error calling realpath()");
        return -1;
    }
#if defined(SOLARIS) || (defined(__NetBSD_Version__) && (__NetBSD_Version__ < 601000000))
    rv.set(buf);
#else
    rv.takeAndTerminate(p, strlen(p));
#endif
#else
#ifndef _Q_WINDOWS
#error must implement an alternative to realpath on UNIX systems
#endif
    if (&rv != &path)
        rv = path;
    q_normalize_path(rv);
    // verify that the path exists
    if (!q_get_mode(rv)) {
        if (xsink)
            // the path can include the current directory: named in the form for the caller (qore#7662)
            xsink->raiseException("REALPATH-ERROR", "path '%s' does not exist", qore_msg_path(rv.getBuffer()).c_str());
        return -1;
    }
    return 0;
#endif
    return 0;
}

void qore_disable_gc() {
    q_disable_gc = true;
}

bool qore_is_gc_enabled() {
    return !q_disable_gc;
}

int qore_set_library_options(int opts) {
    if (opts & QLO_MINIMUM_TLS_13) {
        opts &= ~QLO_DISABLE_TLS_13;
    }
    int val = opts & QLO_RUNTIME_OPTS;
    qore_library_options |= val;
    return val;
}

int qore_get_library_options() {
    return qore_library_options;
}

void qore_init_random_salt() {
   random_salt.sprintf(QLLD, q_clock_getmicros());
}

int qore_get_ptr_hash(QoreString& str, const void* ptr) {
   assert(!random_salt.empty());
   QoreString tmp(random_salt);
   tmp.sprintf("%p", ptr);
   DigestHelper dh(tmp);
   int rc = dh.doDigest(SHA1_ERR, EVP_sha1());
   if (!rc)
      dh.getString(str);
   else
      printd(0, "qore_get_ptr_hash() digest calculation failed for ptr %p\n", ptr);
   return rc;
}

static std::atomic<uint64_t> io_obj_id_seq{0};

AbstractPollableIoObjectBase::AbstractPollableIoObjectBase() {
    // the identity is unique for the life of the process (the sequence number), whatever the object's address, and it
    // contains no address, so it reveals none where it is shown (a key or an owner of the async I/O controller); it
    // needs no digest, which cost about 18,000 instructions for every pollable object (every Socket object, every
    // accepted socket, every controller wrapper)
    uint64_t oid = io_obj_id_seq.fetch_add(1, std::memory_order_relaxed);
    char buf[32];
    snprintf(buf, sizeof buf, "io-%" PRIx64, oid);
    io_unique_hash = buf;
}

int AbstractPollableIoObjectBase::holdPollableDescriptor(int fd, std::shared_ptr<void>& hold) const {
    // the object's descriptor cannot be closed while an asynchronous operation uses it
    return 0;
}

int qore_get_object_hash(QoreString& str, const void* ptr, uint64_t id) {
   assert(!random_salt.empty());
   QoreString tmp(random_salt);
   tmp.sprintf("%p-" QLLD, ptr, (long long)id);
   DigestHelper dh(tmp);
   int rc = dh.doDigest(SHA1_ERR, EVP_sha1());
   if (!rc)
      dh.getString(str);
   else
      printd(0, "qore_get_object_hash() digest calculation failed for ptr %p id " QLLD "\n", ptr, (long long)id);
   return rc;
}

namespace {
//! a byte sequence that is read from its start, or from its end if REVERSE is true
template <bool REVERSE>
class ByteSequence {
public:
    ByteSequence(const void* ptr, size_t len) : ptr(static_cast<const unsigned char*>(ptr)), len(len) {
    }

    unsigned char operator[](size_t i) const {
        return REVERSE ? ptr[len - 1 - i] : ptr[i];
    }

private:
    const unsigned char* ptr;
    size_t len;
};

//! returns the length of the part before the maximal suffix, for the order of the bytes or the inverted order
template <bool REVERSE>
size_t get_maximal_suffix(const ByteSequence<REVERSE>& x, size_t len, bool inverted, size_t& period) {
    // the start of the suffix - 1: SIZE_MAX, so that ms + k is the index before the first byte + k
    size_t ms = static_cast<size_t>(-1);
    size_t j = 0;
    size_t k = 1;
    period = 1;
    while (j + k < len) {
        unsigned char a = x[j + k];
        unsigned char b = x[ms + k];
        if (a == b) {
            if (k == period) {
                j += period;
                k = 1;
            } else {
                ++k;
            }
        } else if (inverted ? a > b : a < b) {
            j += k;
            k = 1;
            period = j - ms;
        } else {
            ms = j++;
            k = period = 1;
        }
    }
    return ms + 1;
}

//! finds the occurrences of a sequence in a time that only depends on the sum of both lengths, with no memory
/** This is the two-way algorithm (Crochemore, Perrin: "Two-way string-matching", J. ACM 38, 1991): the sequence is
    compared from a position where its two parts share no period, first to its end and then to its start.

    @param accept called with each occurrence, in the order of the search; returns true to end the search

    @return the accepted occurrence, or nullptr
*/
template <bool REVERSE>
const char* find_two_way(const char* big, size_t big_len, const char* little, size_t little_len,
        qore_match_accept_t accept, void* ctx) {
    assert(little_len);
    if (little_len > big_len) {
        return nullptr;
    }
    const ByteSequence<REVERSE> x(little, little_len);
    const ByteSequence<REVERSE> y(big, big_len);

    size_t period;
    size_t inverted_period;
    size_t crit = get_maximal_suffix(x, little_len, false, period);
    size_t inverted_crit = get_maximal_suffix(x, little_len, true, inverted_period);
    if (inverted_crit > crit) {
        crit = inverted_crit;
        period = inverted_period;
    }

    // is this the period of the whole sequence?
    bool periodic = crit + period <= little_len;
    for (size_t i = 0; periodic && i < crit; ++i) {
        periodic = x[i] == x[i + period];
    }
    if (!periodic) {
        period = std::max(crit, little_len - crit) + 1;
    }

    // the bytes at the start of the sequence that are known to match
    size_t known = 0;
    size_t pos = 0;
    while (pos <= big_len - little_len) {
        size_t i = std::max(crit, known);
        while (i < little_len && x[i] == y[pos + i]) {
            ++i;
        }
        if (i < little_len) {
            pos += i - crit + 1;
            known = 0;
            continue;
        }
        i = crit;
        while (i > known && x[i - 1] == y[pos + i - 1]) {
            --i;
        }
        if (i <= known) {
            const char* match = REVERSE ? big + (big_len - pos - little_len) : big + pos;
            if (!accept || accept(ctx, match)) {
                return match;
            }
        }
        pos += period;
        known = periodic ? little_len - period : 0;
    }
    return nullptr;
}
}

const char* qore_find_sequence(const char* big, size_t big_len, const char* little, size_t little_len, bool reverse,
        qore_match_accept_t accept, void* ctx) {
    return reverse
        ? find_two_way<true>(big, big_len, little, little_len, accept, ctx)
        : find_two_way<false>(big, big_len, little, little_len, accept, ctx);
}

void* q_memmem(const void* big, size_t big_len, const void* little, size_t little_len) {
    assert(big && little);
    // an empty sequence is found at the start; memmem(3) does not return the same on every platform
    if (!little_len) {
        return const_cast<void*>(big);
    }
#ifdef HAVE_MEMMEM
    return memmem(big, big_len, little, little_len);
#else
    return const_cast<char*>(qore_find_sequence(static_cast<const char*>(big), big_len,
        static_cast<const char*>(little), little_len, false));
#endif
}

void* q_memrmem(const void* big, size_t big_len, const void* little, size_t little_len) {
    assert(big && little);
    // the last occurrence of an empty sequence is at the end
    if (!little_len) {
        return const_cast<char*>(static_cast<const char*>(big)) + big_len;
    }
    if (!big_len || little_len > big_len) {
        return nullptr;
    }
    const char* lt = static_cast<const char*>(little);
    const char* bg = static_cast<const char*>(big);
    // compare from the end of the sequence; the number of bytes that are compared is limited, as each position can
    // take little_len of them
    const char lt_last = lt[little_len - 1];
    size_t compares = big_len + 1000;
    for (size_t end = big_len; end >= little_len; --end) {
        if (bg[end - 1] != lt_last) {
            continue;
        }
        const char* p = bg + end - little_len;
        size_t i = little_len - 1;
        while (i && p[i - 1] == lt[i - 1]) {
            --i;
        }
        if (!i) {
            return const_cast<char*>(p);
        }
        size_t compared = little_len - i;
        if (compared > compares) {
            return const_cast<char*>(qore_find_sequence(bg, end - 1, lt, little_len, true));
        }
        compares -= compared;
    }
    return nullptr;
}

#ifdef HAVE_USELOCALE
//! Returns the process-wide classic locale used for locale-independent numeric parsing.
/** Created once and deliberately never freed: q_strtod() is reachable from static destructors and
    from teardown paths that run after any destructible singleton would already be gone, and using
    a freed locale_t is undefined behavior.  The operating system reclaims it at process exit.
*/
static locale_t q_get_classic_locale() {
    static locale_t classic = newlocale(LC_ALL_MASK, "C", (locale_t)0);
    return classic;
}
#endif

QoreClassicLocaleHelper::QoreClassicLocaleHelper() {
#ifdef HAVE_USELOCALE
    locale_t classic = q_get_classic_locale();
    if (classic != (locale_t)0) {
        prev = static_cast<void*>(uselocale(classic));
    }
#endif
}

QoreClassicLocaleHelper::~QoreClassicLocaleHelper() {
#ifdef HAVE_USELOCALE
    if (prev) {
        uselocale(static_cast<locale_t>(prev));
    }
#endif
}

QoreString& q_concat_float_g(QoreString& str, double f, int precision) {
    if (std::isnan(f)) [[unlikely]] {
        // written here so that the text of a NaN does not depend on the C++ library
        str.concat(std::signbit(f) ? "-nan" : "nan");
        return str;
    }
    if (precision < 0) {
        precision = 6;
    }
    // "%.*g" writes at most the significant digits, a sign, a decimal point and an exponent ("e-308")
    size_t size = static_cast<size_t>(precision) + 16;
    char small[64];
    std::unique_ptr<char[]> large;
    char* buf = small;
    if (size > sizeof(small)) {
        large.reset(new char[size]);
        buf = large.get();
    }
    std::to_chars_result rv = std::to_chars(buf, buf + size, f, std::chars_format::general, precision);
    assert(rv.ec == std::errc());
    str.concat(buf, rv.ptr - buf);
    return str;
}

double q_strtod(const char* str) {
    if (!str) {
        return 0.0;
    }
    // an external module or embedding application that called setlocale() must not be able to
    // change the decimal point character this conversion accepts (issue 1556)
    QoreClassicLocaleHelper classic;
    // strtod() is used rather than a std::istringstream extraction because the set of characters
    // the stream's num_get facet accumulates before conversion is implementation-defined, and
    // libstdc++ and libc++ disagree on it: "1x" converted to 1.0 on one and 0.0 on the other,
    // "0x10" to 0.0 and 16.0, so the same program produced different numbers per platform.
    // strtod() converts the longest valid prefix and returns 0.0 when there is none, which also
    // covers empty and whitespace-only input.
    return strtod(str, nullptr);
}

// documented in QoreLibIntern.h
double q_parse_float_g(const char* str) noexcept {
    if (!str) {
        return 0.0;
    }
    const char* p = str;
    double sign = 1.0;
    if (*p == '-') {
        sign = -1.0;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    // the C library is not asked for the non-finite values: musl's strtod() drops the sign of "-nan"
    if (!strcmp(p, "nan")) {
        return std::copysign(std::numeric_limits<double>::quiet_NaN(), sign);
    }
    if (!strcmp(p, "inf")) {
        return std::copysign(std::numeric_limits<double>::infinity(), sign);
    }
    return q_strtod(str);
}

#ifdef _Q_WINDOWS
int statvfs(const char* path, struct statvfs* buf) {
    ULARGE_INTEGER avail;
    ULARGE_INTEGER total;
    ULARGE_INTEGER free;

    if (!GetDiskFreeSpaceEx(path, &avail, &total, &free)) {
        return -1;
    }

    buf->set(avail.QuadPart, total.QuadPart, free.QuadPart);
    return 0;
}

int q_fstatvfs(const char* filepath, struct statvfs* buf) {
    char* dir = q_dirname(filepath);
    if (!dir)
        return -1;
    ON_BLOCK_EXIT(free, dir);

    return statvfs(dir, buf);
}
#endif

// call to get a node with reference count 1 (copy on write)
void ensure_unique(AbstractQoreNode* *v, ExceptionSink* xsink) {
    assert(*v);
    if (!(*v)->is_unique()) {
        AbstractQoreNode* old = *v;
        (*v) = old->realCopy();
        old->deref(xsink);
        assert(!*xsink);
    }
}

QoreValue qore_enum_value_copy_for_write(const QoreValue& v) {
    assert(v.isEnum());
    QoreValue base = v.getEnumBaseValue();
    if (base.isShortString()) {
        char buf[7];
        base.getShortString(buf);
        return new QoreStringNode(buf, base.shortStringLen(), QCS_UTF8);
    }
    const AbstractQoreNode* n = base.getInternalNode();
    if (n) {
        return n->realCopy();
    }
    // a base value held inline is not shared
    return base;
}

//! Returns true if \a ti is an enum type that cannot hold a plain string (ex: a string enum type)
/** Only an enum type can be the type of a slot that holds an enum value and refuses a plain string
*/
static bool qore_type_refuses_plain_string(const QoreTypeInfo* ti) {
    return ti && ti != autoTypeInfo && QoreTypeInfo::getReturnEnum(ti)
        && !QoreTypeInfo::parseAccepts(ti, stringTypeInfo);
}

// documented in QoreLibIntern.h
int qore_check_in_place_container_strings(const QoreValue& container, const char* desc, ExceptionSink* xsink) {
    if (container.getType() == NT_LIST) {
        const QoreListNode* l = container.get<const QoreListNode>();
        const QoreTypeInfo* vti = qore_list_private::get(*l)->getValueTypeInfo();
        if (!qore_type_refuses_plain_string(vti)) {
            return 0;
        }
        ConstListIterator li(l);
        while (li.next()) {
            const QoreValue v = li.getValue();
            if (v.isEnum() && v.getType() == NT_STRING) {
                vti->doTypeException("lvalue", 0, desc, v.getEnumBaseValue(), xsink);
                return -1;
            }
        }
        return 0;
    }
    assert(container.getType() == NT_HASH);
    const QoreHashNode* h = container.get<const QoreHashNode>();
    const qore_hash_private* hp = qore_hash_private::get(*h);
    // a hashdecl gives each member a type of its own
    const TypedHashDecl* hd = hp->getHashDecl();
    const QoreTypeInfo* vti = hd ? nullptr : hp->getValueTypeInfo();
    if (!hd && !qore_type_refuses_plain_string(vti)) {
        return 0;
    }
    ConstHashIterator hi(h);
    while (hi.next()) {
        const QoreValue v = hi.get();
        if (!v.isEnum() || v.getType() != NT_STRING) {
            continue;
        }
        const QoreTypeInfo* ti = vti;
        if (hd) {
            const HashDeclMemberInfo* mem = typed_hash_decl_private::get(*hd)->findMember(hi.getKey());
            ti = mem ? mem->getTypeInfo() : nullptr;
        }
        if (qore_type_refuses_plain_string(ti)) {
            ti->doTypeException("lvalue", 0, desc, v.getEnumBaseValue(), xsink);
            return -1;
        }
    }
    return 0;
}

//! Replaces the enum value \a v with an owned copy of its base value and returns the enum value replaced
static QORE_INTERN_NOINLINE QoreValue replace_enum_value_for_write(QoreValue& v) {
    QoreValue copy = qore_enum_value_copy_for_write(v);
    QoreValue old = v;
    v = copy;
    return old;
}

void ensure_unique(QoreValue& v, ExceptionSink* xsink) {
    if (v.isEnum()) [[unlikely]] {
        // replaces the enum value with an owned copy of its base value and releases the enum value
        replace_enum_value_for_write(v).discard(xsink);
        return;
    }

    if (v.isShortString()) {
        char buf[7];
        v.getShortString(buf);
        size_t len = v.shortStringLen();
        v = new QoreStringNode(buf, len, QCS_UTF8);
        return;
    }

    if (!v.hasNode()) {
        return;
    }
    qore_value_copy_on_write(v).discard(xsink);
    assert(!xsink || !*xsink);
}

QoreValue qore_value_with_copy(const QoreValue& v, AbstractQoreNode* copy) {
    assert(copy);
    if (v.isOpaque()) {
        // an object is never copied
        assert(!v.isOpaqueObject());
        // the Program responsible for the registration that the copy replaces, if any
        QoreProgram* owner = qore_program_private::getOpaqueTargetProgram(v.getInternalNode());
        // registers the copy with the current Program, if any
        QoreValue rv = v.isOpaqueHash()
            ? QoreValue::makeOpaqueHash(static_cast<QoreHashNode*>(copy))
            : QoreValue::makeOpaqueList(static_cast<QoreListNode*>(copy));
        // the copy keeps the registration's Program: the teardown that breaks a cycle through the reference must not
        // depend on whether the change copied the container, and a change made by another Program's code would
        // otherwise give the copy to a Program whose teardown never reaches the cycle
        if (owner) {
            try {
                qore_program_private::setOpaqueTargetProgram(copy, owner);
            } catch (...) {
                // not the last reference: the caller holds the copy
                rv.discard(nullptr);
                throw;
            }
        }
        // the opaque value took a reference of its own; the copy is not shared, so this does not release it
        copy->deref(nullptr);
        return rv;
    }
    return QoreValue(copy);
}

QoreValue qore_weak_assignment_source(QoreValue v, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_HASH: {
            // the lvalue holds the container: releasing the reference read does not free it
            ValueHolder strong(v, xsink);
            return new WeakHashReferenceNode(v.get<QoreHashNode>());
        }
        case NT_LIST: {
            ValueHolder strong(v, xsink);
            return new WeakListReferenceNode(v.get<QoreListNode>());
        }
        case NT_WEAKREF: {
            // a weak reference to an object that the source holds reads as its target, as in the other modes
            ValueHolder weak(v, xsink);
            return QoreValue(v.get<const WeakReferenceNode>()->get()).refSelf();
        }
        default:
            return v;
    }
}

QoreValue qore_weak_assignment_source_read(QoreValue v, ExceptionSink* xsink) {
    qore_type_t t = v.getType();
    if ((t != NT_HASH && t != NT_LIST) || v.getInternalNode()->is_unique()) {
        return v;
    }
    ValueHolder strong(v, xsink);
    {
        // held until the weak reference is made; released before the value is
        QoreWeakSourceHold hold;
        if (hold.takeCounted(v.getInternalNode())) {
            return qore_weak_assignment_source_borrowed(v, xsink);
        }
    }
    return qore_weak_share_copy(strong.release(), xsink);
}

QoreValue qore_value_copy_on_write(QoreValue& v) {
    // an enum value does not own its base value's node: its callers replace it with an owned copy instead
    assert(!v.isEnum());
    AbstractQoreNode* n = v.getInternalNode();
    assert(n && n->getType() != NT_OBJECT);
    if (n->is_unique()) {
        return QoreValue();
    }
    QoreValue old = v;
    ReferenceHolder<AbstractQoreNode> copy(n->realCopy(), nullptr);
    v = qore_value_with_copy(old, *copy);
    copy.release();
    return old;
}

// checks for illegal "self" assignments in an object context
int check_self_assignment(const QoreProgramLocation* loc, QoreValue n, LocalVar* selfid) {
    qore_type_t ntype = n.getType();

    // if it's a variable reference
    if (ntype == NT_VARREF) {
        VarRefNode* v = n.get<VarRefNode>();
        if (v->getType() == VT_LOCAL && v->ref.id == selfid) {
            parse_error(*loc, "illegal assignment to 'self' in an object context");
            return -1;
        }
    }
    return 0;
}

//! returns true if an assignment of a value of the given type to an lvalue of the given type may succeed
/** the value is assigned to the target of a reference lvalue (ex: a member declared \c reference<int>)
*/
static bool lvalue_parse_accepts(const QoreTypeInfo* typeInfo, const QoreTypeInfo* valueTypeInfo) {
    if (QoreTypeInfo::isReference(typeInfo)) {
        typeInfo = QoreTypeInfo::getReferenceTarget(typeInfo);
    }
    return QoreTypeInfo::parseAccepts(typeInfo, valueTypeInfo) != QTI_NOT_EQUAL;
}

bool qore_lvalue_converts_result(const QoreTypeInfo* typeInfo, qore_type_t t) {
    if (QoreTypeInfo::parseAcceptsReturns(typeInfo, t)) {
        return false;
    }
    const QoreTypeInfo* result;
    switch (t) {
        case NT_INT: result = bigIntTypeInfo; break;
        case NT_FLOAT: result = floatTypeInfo; break;
        case NT_NUMBER: result = numberTypeInfo; break;
        default: return false;
    }
    // only a soft type (ex: softstring, softbool, softfloat), which converts values of other types, also a string,
    // is meant: a float or number lvalue, which an integer can also be assigned, keeps refusing the integer operators
    return lvalue_parse_accepts(typeInfo, result) && lvalue_parse_accepts(typeInfo, stringTypeInfo);
}

int check_lvalue_int(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name) {
    // make sure the lvalue can be assigned an integer value: as for an assignment, a soft type that converts it
    // (ex: softstring, softbool) is accepted (qore#6304); the operator then follows the lvalue's type
    // (qore_lvalue_converts_result())
    // raise a parse exception only if parse exceptions are not suppressed
    if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_INT) && !qore_lvalue_converts_result(typeInfo, NT_INT)) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator will "
                "assign it an integer value", QoreTypeInfo::getName(typeInfo), name);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }
    return 0;
}

int check_lvalue_string(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name) {
    // make sure the lvalue can be assigned a string value (a softchar lvalue converts a one-character string)
    // raise a parse exception only if parse exceptions are not suppressed
    if (!QoreTypeInfo::parseAccepts(typeInfo, stringTypeInfo)) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator will "
                "assign it a string value", QoreTypeInfo::getName(typeInfo), name);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }
    return 0;
}

QoreStringNode* qore_plus_equals_char_string(const QoreValue v) {
    assert(v.isChar());
    // a char holds a valid codepoint, which UTF-8 always represents; a string that cannot be made is empty
    QoreStringNode* rv = QoreValue::makeCharString(v.getChar(), QCS_UTF8, nullptr);
    return rv ? rv : new QoreStringNode;
}

int64 qore_plus_equals_char_int_operand(const QoreValue v) {
    assert(v.isChar());
    SimpleRefHolder<QoreStringNode> str(qore_plus_equals_char_string(v));
    return str->getAsBigInt();
}

double qore_plus_equals_char_float_operand(const QoreValue v) {
    assert(v.isChar());
    SimpleRefHolder<QoreStringNode> str(qore_plus_equals_char_string(v));
    return str->getAsFloat();
}

//! the steps of QoreValue::getAsBigInt(), with a char converted as its string; \a CheckInt is false for a value that
//! the caller knows is not an inline integer
/** A copy of QoreValue::getAsBigInt() (lib/QoreValue.cpp), so that a non-char operand costs no more than that
    conversion: keep both in step when a value tag is added or a step changes.
*/
template <bool CheckInt>
static QORE_INTERN_ALWAYS_INLINE int64 qore_plus_equals_int_operand_steps(const QoreValue v) {
    if constexpr (CheckInt) {
        if (v.isInt()) {
            return v.getInt();
        }
    }
    if (v.isFloat()) {
        return q_float_to_int64(v.getDouble());
    }
    if (v.isBool()) {
        return v.getBool() ? 1 : 0;
    }
    if (v.isChar()) {
        return qore_plus_equals_char_int_operand(v);
    }
    if (v.isEnum()) {
        return qore_plus_equals_int_operand(v.getEnumMember()->getValue());
    }
    if (v.isPointer()) {
        const AbstractQoreNode* n = v.get<const AbstractQoreNode>();
        return n ? n->getAsBigInt() : 0;
    }
    if (v.isShortString()) {
        char buf[8];
        v.getShortString(buf);
        return strtoll(buf, nullptr, 10);
    }
    if constexpr (!CheckInt) {
        if (v.isInt()) {
            return v.getInt();
        }
    }
    return 0;
}

int64 qore_plus_equals_int_operand(const QoreValue v) {
    return qore_plus_equals_int_operand_steps<true>(v);
}

int64 qore_plus_equals_boxed_int_operand(const QoreValue v) {
    return qore_plus_equals_int_operand_steps<false>(v);
}

// the steps of QoreValue::getAsFloat() after its test for a float, with a char converted as its string: a copy of
// QoreValue::getAsFloat() (lib/QoreValue.cpp), so that a non-char operand costs no more than that conversion; keep
// both in step when a value tag is added or a step changes
double qore_plus_equals_nonfloat_float_operand(const QoreValue v) {
    if (v.isInt()) {
        return static_cast<double>(v.getInt());
    }
    if (v.isBool()) {
        return v.getBool() ? 1.0 : 0.0;
    }
    if (v.isChar()) {
        return qore_plus_equals_char_float_operand(v);
    }
    if (v.isEnum()) {
        return qore_plus_equals_float_operand(v.getEnumMember()->getValue());
    }
    if (v.isPointer()) {
        const AbstractQoreNode* n = v.get<const AbstractQoreNode>();
        return n ? n->getAsFloat() : 0.0;
    }
    if (v.isShortString()) {
        char buf[8];
        v.getShortString(buf);
        // as for a string node: the decimal point does not depend on the locale (qore#8421)
        return q_strtod(buf);
    }
    if (v.isFloat()) {
        return v.getDouble();
    }
    return 0.0;
}

int check_lvalue_number(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name) {
    // make sure the lvalue can be assigned a number value, also by a conversion of its soft type (qore#6304)
    // raise a parse exception only if parse exceptions are not suppressed
    if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_NUMBER)
            && !qore_lvalue_converts_result(typeInfo, NT_NUMBER)) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator will "
                "assign it a number value", QoreTypeInfo::getName(typeInfo), name);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }
    return 0;
}

int check_lvalue_float(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name) {
    // make sure the lvalue can be assigned a floating-point value, also by a conversion of its soft type (qore#6304)
    // raise a parse exception only if parse exceptions are not suppressed
    if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_FLOAT)
            && !qore_lvalue_converts_result(typeInfo, NT_FLOAT)) {
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator will "
                "assign it a float value", QoreTypeInfo::getName(typeInfo), name);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }
    return 0;
}

int check_lvalue_accepts_result(const QoreProgramLocation* loc, const QoreTypeInfo* typeInfo, const char* name,
        std::initializer_list<const QoreTypeInfo*> results, const char* value_desc) {
    // the lvalue's type is checked as for an assignment of each result type: a soft type converts the value (ex: a
    // softint lvalue accepts a date), and a type that may accept it (ex: auto, a union) is checked at runtime
    for (const QoreTypeInfo* result : results) {
        if (lvalue_parse_accepts(typeInfo, result)) {
            return 0;
        }
    }
    // raise a parse exception only if parse exceptions are not suppressed
    if (qore_program_ops(getProgram()).getParseExceptionSink()) {
        QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator will assign it "
            "%s", QoreTypeInfo::getName(typeInfo), name, value_desc);
        qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
    }
    return -1;
}

int check_lvalue_int_float_number(const QoreProgramLocation* loc, const QoreTypeInfo*& typeInfo, const char* name) {
    // make sure the lvalue can be assigned an integer value
    // raise a parse exception only if parse exceptions are not suppressed
    if (!QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_INT)
            && !QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_FLOAT)
            && !QoreTypeInfo::parseAcceptsReturns(typeInfo, NT_NUMBER)) {
        // a soft type that converts the integer that the operator assigns (ex: softstring, softbool) is accepted, as
        // for an assignment; the operator's value is then an integer computed from the converted value, but its type
        // is not known at parse time (qore#6304)
        if (qore_lvalue_converts_result(typeInfo, NT_INT)) {
            typeInfo = nullptr;
            return 0;
        }
        if (qore_program_ops(getProgram()).getParseExceptionSink()) {
            QoreStringNode* desc = new QoreStringNodeMaker("lvalue has type '%s', but the %s operator only works "
                "with integer, floating-point, or numeric lvalues", QoreTypeInfo::getName(typeInfo), name);
            qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        }
        return -1;
    }
    if (QoreTypeInfo::parseReturns(typeInfo, NT_INT)) {
        if (QoreTypeInfo::parseReturns(typeInfo, NT_FLOAT)) {
            if (QoreTypeInfo::parseReturns(typeInfo, NT_NUMBER))
                typeInfo = bigIntFloatOrNumberTypeInfo;
            else
                typeInfo = bigIntOrFloatTypeInfo;
        } else
            typeInfo = bigIntTypeInfo;
    } else {
        if (QoreTypeInfo::parseReturns(typeInfo, NT_FLOAT))
            if (QoreTypeInfo::parseReturns(typeInfo, NT_NUMBER))
                typeInfo = floatOrNumberTypeInfo;
            else
                typeInfo = floatTypeInfo;
        else
            typeInfo = numberTypeInfo;
    }

    return 0;
}

static void do_subst(QoreString& str, const char* i, const char* ep, int offset) {
    assert(i < ep);
    QoreString var(i + 1 + offset, ep - i - 1 - offset, str.getEncoding());
    QoreString val;
    SystemEnvironment::get(var.c_str(), val);

    //printd(5, "do_subst() '%s': '%s'\n", var.c_str(), val.c_str());

    str.replace(i - str.c_str(), ep - i + offset, val.c_str());
}

static int do_bracket_subst(QoreString& str, const char* i, char c) {
    const char* ep = strchr(i + 2, c);
    if (!ep)
        return -1;

    do_subst(str, i, ep, 1);
    return 0;
}

int q_env_subst(QoreString& str) {
    const char* i;
    while ((i = strchr(str.c_str(), '$'))) {
        const char* ep = i + 1;
        if (!*ep)
            return -1;
        if (*ep == '(') {
            if (do_bracket_subst(str, i, ')'))
                return -1;
            continue;
        }
        if (*ep == '{') {
            if (do_bracket_subst(str, i, '}'))
                return -1;
            continue;
        }
        while (*ep && (*ep == '_' || qore_isalnum(*ep)))
            ++ep;
        do_subst(str, i, ep, 0);
    }

    return 0;
}

const QoreEncoding* q_get_start_bom(const QoreEncoding* enc, const char* p, size_t len, size_t& bom_len) {
    if (enc == QCS_UTF16 || enc == QCS_UTF16BE || enc == QCS_UTF16LE) {
        if (len < 2) {
            return nullptr;
        }
        unsigned char b0 = static_cast<unsigned char>(p[0]);
        unsigned char b1 = static_cast<unsigned char>(p[1]);
        if ((enc == QCS_UTF16 || enc == QCS_UTF16BE) && b0 == 0xfe && b1 == 0xff) {
            bom_len = 2;
            return QCS_UTF16BE;
        }
        if ((enc == QCS_UTF16 || enc == QCS_UTF16LE) && b0 == 0xff && b1 == 0xfe) {
            bom_len = 2;
            return QCS_UTF16LE;
        }
        return nullptr;
    }
    // a Unicode encoding created on the fly (ex: UTF-32): the byte order mark of the encoding, and for an encoding
    // with a byte order mark (ex: "UTF-32"), the mark in either byte order
    return qore_encoding_private::get(*enc)->getBomEncoding(enc, p, len, bom_len);
}

size_t q_get_bom_max_len(const QoreEncoding* enc) {
    if (enc == QCS_UTF16 || enc == QCS_UTF16BE || enc == QCS_UTF16LE) {
        return 2;
    }
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    return QORE_MAX(ep->bom.size(), ep->swapped_bom.size());
}

void q_remove_utf8_line_bom(QoreString& str) {
    if (str.getEncoding() == QCS_UTF8 && str.size() >= 3 && !memcmp(str.c_str(), "\xef\xbb\xbf", 3)) {
        str.replace(0, 3, static_cast<const char*>(nullptr));
    }
}

static void q_remove_bom_intern(QoreString* str, const QoreEncoding*& enc) {
    assert(str->getEncoding() == enc);
    size_t bom_len;
    const QoreEncoding* bom_enc = q_get_start_bom(enc, str->c_str(), str->size(), bom_len);
    if (bom_enc) {
        str->replace(0, bom_len, static_cast<const char*>(nullptr));
        if (bom_enc != enc) {
            str->setEncoding(bom_enc);
            enc = bom_enc;
        }
    }
}

// returns the number of bytes needed to check text in the given multi-byte encoding for a byte order mark
static size_t q_bom_check_size(const QoreEncoding* enc) {
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    return ep->bom.empty() ? 2 : ep->bom.size();
}

QoreString* q_remove_bom(QoreString* str, const QoreEncoding*& enc) {
    q_remove_bom_intern(str, enc);
    return str;
}

QoreStringNode* q_remove_bom(QoreStringNode* str, const QoreEncoding*& enc) {
    q_remove_bom_intern(str, enc);
    return str;
}

QoreStringNode* q_read_string_all(ExceptionSink* xsink, const QoreEncoding* enc, f_read_t my_read,
        qore_encoding_errors_t mode, const char* cls, const char* meth, const QoreEncoding** text_enc,
        bool remove_bom, const QoreEncoding* name_enc) {
    const QoreEncoding* const read_enc = enc;
    size_t size = 0;
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));
    while (true) {
        // ensure there is space in the buffer
        str->reserve(size + DefaultStreamReaderHelperBufferSize);

        int64 rc = my_read((void*)(str->c_str() + size), DefaultStreamReaderHelperBufferSize, xsink);

        if (*xsink)
            return 0;
        if (!rc)
            break;

        size += rc;
    }
    if (!size)
        return 0;
    str->terminate(size);
    // resolve any UTF-16 byte order mark, as in q_read_string(); without
    // this the mark would be decoded as a character and, with the byte-order-neutral "UTF-16"
    // encoding, little-endian data would be decoded as big-endian
    if (remove_bom) {
        q_remove_bom(*str, enc);
    }
    if (text_enc) {
        *text_enc = enc;
    }
    // the text is checked in the encoding of the byte order found, without the byte order mark
    if (q_check_read_text(**str, enc == read_enc ? name_enc : nullptr, mode, cls, meth, "text read", xsink)) {
        return nullptr;
    }
    return str.release();
}

int q_get_encoding_errors(const QoreString* name, qore_encoding_errors_t& rv, ExceptionSink* xsink) {
    if (!name) {
        rv = qore_encoding_errors_t::RAISE;
        return 0;
    }
    TempEncodingHelper n(name, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    auto is = [&n](const char* v) -> bool {
        size_t len = strlen(v);
        return n->size() == len && !memcmp(n->c_str(), v, len);
    };
    if (is("raise")) {
        rv = qore_encoding_errors_t::RAISE;
        return 0;
    }
    if (is("latin1")) {
        rv = qore_encoding_errors_t::LATIN1;
        return 0;
    }
    if (is("keep")) {
        rv = qore_encoding_errors_t::KEEP;
        return 0;
    }
    xsink->raiseException("ENCODING-ERRORS-ERROR", new QoreStringNodeMaker("unknown encoding_errors value '%s'; "
        "expecting one of: 'raise', 'latin1', 'keep'", n->c_str()));
    return -1;
}

const char* q_encoding_errors_name(qore_encoding_errors_t mode) {
    switch (mode) {
        case qore_encoding_errors_t::RAISE: return "raise";
        case qore_encoding_errors_t::LATIN1: return "latin1";
        case qore_encoding_errors_t::KEEP: return "keep";
    }
    assert(false);
    return "raise";
}

bool q_encoding_checks_text(const QoreEncoding* enc) {
    return enc->isMultiByte() || enc == QCS_USASCII || qore_encoding_private::isStateful(enc);
}

// returns the byte offset of the first byte sequence that cannot be converted from a stateful encoding, or -1
static qore_offset_t q_stateful_invalid_offset(const char* p, size_t len, const QoreEncoding* enc,
        bool allow_cut_end) {
    // the conversion is opened with a local exception sink, so that it raises nothing
    ExceptionSink lx;
    IconvHelper c(QCS_UTF8, enc, &lx);
    if (lx) {
        // the conversion is not available, so the text cannot be checked
        lx.clear();
        return -1;
    }
    char* in = const_cast<char*>(p);
    size_t in_left = len;
    while (in_left) {
        char obuf[1024];
        char* op = obuf;
        size_t out_left = sizeof obuf;
        size_t rc = c.iconv(&in, &in_left, &op, &out_left);
        if (rc != static_cast<size_t>(-1)) {
            continue;
        }
        int err = errno;
        if (err == E2BIG) {
            continue;
        }
        if (err == EINVAL && allow_cut_end) {
            return -1;
        }
        return static_cast<qore_offset_t>(in - p);
    }
    return -1;
}

qore_offset_t q_text_invalid_offset(const char* p, size_t len, const QoreEncoding* enc, bool allow_cut_end,
        size_t ascii_prefix) {
    assert(ascii_prefix <= len);
    if (enc == QCS_UTF8) {
        // the one definition of a valid UTF-8 character (qore#6604)
        bool incomplete = false;
        size_t valid = ascii_prefix + IconvHelper::validUtf8Prefix(p + ascii_prefix, len - ascii_prefix,
            incomplete);
        if (valid == len || (incomplete && allow_cut_end)) {
            return -1;
        }
        return static_cast<qore_offset_t>(valid);
    }
    if (enc == QCS_USASCII) {
        for (size_t i = ascii_prefix; i < len; ++i) {
            if (static_cast<unsigned char>(p[i]) >= 0x80) {
                return static_cast<qore_offset_t>(i);
            }
        }
        return -1;
    }
    if (enc->isMultiByte()) {
        // the encoding's own character function, so that a stricter one is used as soon as it has one
        size_t i = enc->isAsciiCompat() ? ascii_prefix : 0;
        while (i < len) {
            qore_offset_t l = enc->getCharLen(p + i, len - i);
            if (l > 0) {
                i += l;
                continue;
            }
            if (l < 0 && allow_cut_end) {
                return -1;
            }
            return static_cast<qore_offset_t>(i);
        }
        return -1;
    }
    if (qore_encoding_private::isStateful(enc)) {
        return q_stateful_invalid_offset(p, len, enc, allow_cut_end);
    }
    // every byte is a character in a single-byte encoding
    return -1;
}

void q_raise_invalid_read_text(ExceptionSink* xsink, const char* cls, const char* meth, const char* what,
        const QoreEncoding* enc, size_t offset, int64 line) {
    QoreStringNode* desc = new QoreStringNodeMaker("%s%s%s(): the %s is not valid %s: invalid byte sequence at byte "
        "offset " QLLD, cls ? cls : "", cls ? "::" : "", meth, what, enc->getCode(), (int64)offset);
    if (line > 0) {
        desc->sprintf(" (line " QLLD ")", line);
    }
    xsink->raiseException("INVALID-ENCODING", desc);
}

qore_offset_t q_get_invalid_text_offset(const QoreEncoding* enc, const char* p, size_t len) {
    // in an encoding without a byte order (the generic UTF-16, or a Unicode encoding created on the fly such as
    // UTF-32), a byte order mark gives the byte order of the text, as when it is converted; the offset is in the text
    const QoreEncoding* bo = q_get_bom_byte_order(enc, p, len);
    if (bo) {
        size_t bom = bo->getMinCharWidth();
        qore_offset_t offset = q_text_invalid_offset(p + bom, len - bom, bo);
        return offset < 0 ? -1 : offset + static_cast<qore_offset_t>(bom);
    }
    return q_text_invalid_offset(p, len, enc);
}

int q_check_text_encoding(const QoreEncoding* enc, const char* p, size_t len, const char* where, const char* what,
        ExceptionSink* xsink) {
    qore_offset_t offset = q_get_invalid_text_offset(enc, p, len);
    if (offset < 0) {
        return 0;
    }
    xsink->raiseException("INVALID-ENCODING", new QoreStringNodeMaker("%s: the %s is not valid %s: invalid byte "
        "sequence at byte offset " QLLD, where, what, enc->getCode(), (int64)offset));
    return -1;
}

const QoreEncoding* q_get_bom_byte_order(const QoreEncoding* enc, const char* p, size_t len) {
    if (enc == QCS_UTF16) {
        if (len < 2) {
            return nullptr;
        }
        unsigned char b0 = static_cast<unsigned char>(p[0]);
        unsigned char b1 = static_cast<unsigned char>(p[1]);
        if (b0 == 0xfe && b1 == 0xff) {
            return QCS_UTF16BE;
        }
        if (b0 == 0xff && b1 == 0xfe) {
            return QCS_UTF16LE;
        }
        return nullptr;
    }
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    if (ep->swapped_bom.empty()) {
        return nullptr;
    }
    size_t bom_len;
    const QoreEncoding* bom_enc = ep->getBomEncoding(enc, p, len, bom_len);
    return bom_enc != enc ? bom_enc : nullptr;
}

qore_offset_t q_string_invalid_offset(const QoreString& str, bool allow_cut_end) {
    if (str.empty()) {
        return -1;
    }
    const QoreEncoding* enc = str.getEncoding();
    if (!q_encoding_checks_text(enc)) {
        return -1;
    }
    size_t ascii = 0;
    if (enc->isAsciiCompat() && !qore_encoding_private::isStateful(enc)) {
        // the ASCII prefix is found a word at a time and is kept with the string, so that its character offsets are
        // then found without a scan
        const qore_string_private* p = qore_string_private::get(str);
        ascii = p->getAsciiPrefix(p->effective_buf(), str.size());
        if (ascii >= str.size()) {
            return -1;
        }
    }
    return q_text_invalid_offset(str.c_str(), str.size(), enc, allow_cut_end, ascii);
}

int q_check_read_text(QoreString& str, qore_encoding_errors_t mode, const char* cls, const char* meth,
        const char* what, ExceptionSink* xsink, int64 line, bool allow_cut_end) {
    return q_check_read_text(str, nullptr, mode, cls, meth, what, xsink, line, allow_cut_end);
}

int q_check_read_text(QoreString& str, const QoreEncoding* name_enc, qore_encoding_errors_t mode, const char* cls,
        const char* meth, const char* what, ExceptionSink* xsink, int64 line, bool allow_cut_end) {
    if (mode == qore_encoding_errors_t::KEEP) {
        return 0;
    }
    qore_offset_t off = q_string_invalid_offset(str, allow_cut_end);
    if (off < 0) {
        return 0;
    }
    if (mode == qore_encoding_errors_t::LATIN1) {
        str.setEncoding(QCS_ISO_8859_1);
        return 0;
    }
    q_raise_invalid_read_text(xsink, cls, meth, what, name_enc ? name_enc : str.getEncoding(), off, line);
    return -1;
}

int q_check_char_read_encoding(const QoreEncoding* enc, ExceptionSink* xsink) {
    if (!qore_encoding_private::isStateful(enc)) {
        return 0;
    }
    xsink->raiseException("UNSUPPORTED-ENCODING", "cannot read a number of characters of text in the stateful "
        "encoding \"%s\" without keeping the shift state between reads, as the bytes of a character depend on the "
        "shift state left by the characters before it", enc->getCode());
    return -1;
}

// returns the byte length of the UTF-8 character starting with the given lead byte, for UTF-8 text from iconv,
// which is valid (for a check of UTF-8, see q_utf8_char_len())
static size_t q_utf8_lead_len(unsigned char c) {
    if (c < 0x80) {
        return 1;
    }
    if ((c & 0xe0) == 0xc0) {
        return 2;
    }
    if ((c & 0xf0) == 0xe0) {
        return 3;
    }
    return 4;
}

// returns the number of characters in the given UTF-8 text from iconv
static size_t q_utf8_char_count(const std::string& utf8) {
    size_t count = 0;
    for (size_t i = 0; i < utf8.size(); i += q_utf8_lead_len(static_cast<unsigned char>(utf8[i]))) {
        ++count;
    }
    return count;
}

// returns the byte length of the first n characters of the given UTF-8 text from iconv
static size_t q_utf8_prefix_len(const std::string& utf8, size_t n) {
    size_t i = 0;
    while (n-- && i < utf8.size()) {
        i += q_utf8_lead_len(static_cast<unsigned char>(utf8[i]));
    }
    return QORE_MIN(i, utf8.size());
}

int QoreStatefulTextDecoder::open(const QoreEncoding* enc, ExceptionSink* xsink) {
    assert(qore_encoding_private::isStateful(enc));
    if (cd && cd_enc == enc) {
        return 0;
    }
    // text in another encoding starts in the initial shift state
    reset();
    std::unique_ptr<IconvHelper> c(new IconvHelper(QCS_UTF8, enc, xsink));
    if (*xsink) {
        return -1;
    }
    cd = std::move(c);
    cd_enc = enc;
    return 0;
}

int QoreStatefulTextDecoder::decode(const char* buf, size_t len, std::string& out, ExceptionSink* xsink) {
    // the bytes are given to iconv one at a time after the pending bytes, so that its input never ends with a
    // character cut off after complete characters: Apple's libiconv then decodes the bytes of the incomplete
    // character as characters of their own and reports success (UTF-7 "+ZeVnL" gives "日nL", ISO-2022-JP
    // "ESC $ B F | K" gives "日K") instead of failing with EINVAL, as it does when they are its only input
    for (size_t i = 0; i < len; ++i) {
        pending.push_back(buf[i]);
        ++call_bytes;
        char* in = &pending[0];
        size_t in_left = pending.size();
        while (in_left) {
            char obuf[64];
            char* op = obuf;
            size_t out_left = sizeof(obuf);
            size_t rc = cd->iconv(&in, &in_left, &op, &out_left, xsink);
            int err = errno;
            out.append(obuf, op - obuf);
            if (rc != static_cast<size_t>(-1)) {
                continue;
            }
            if (err == E2BIG) {
                continue;
            }
            if (err == EINVAL) {
                // the start of a character or shift sequence: it is decoded with its next byte
                break;
            }
            if (err != ECANCELED) {
                // the invalid sequence starts at the first byte not converted; the bytes after it are discarded
                raiseInvalid(cd_enc, call_bytes - in_left, false, xsink);
                pending.clear();
            }
            assert(*xsink);
            return -1;
        }
        pending.erase(0, pending.size() - in_left);
    }
    return 0;
}

int QoreStatefulTextDecoder::checkEnd(const QoreEncoding* enc, ExceptionSink* xsink) {
    if (pending.empty()) {
        return 0;
    }
    raiseInvalid(enc, call_bytes - pending.size(), true, xsink);
    pending.clear();
    return -1;
}

int QoreStatefulTextDecoder::nextChar(const QoreEncoding* enc, std::string& c, f_read_t& my_read,
        ExceptionSink* xsink) {
    c.clear();
    if (ahead.empty()) {
        // bytes are read one at a time so that no bytes after the character are read
        while (ahead.empty()) {
            char b;
            qore_offset_t rc = my_read(&b, 1, xsink);
            if (*xsink) {
                return -1;
            }
            if (!rc) {
                return checkEnd(enc, xsink) ? -1 : 0;
            }
            if (decode(&b, 1, ahead, xsink)) {
                return -1;
            }
        }
    }
    size_t len = q_utf8_prefix_len(ahead, 1);
    c.assign(ahead, 0, len);
    ahead.erase(0, len);
    return 1;
}

QoreStringNode* QoreStatefulTextDecoder::encode(const std::string& utf8, const QoreEncoding* enc,
        ExceptionSink* xsink) {
    // the text is converted from the initial shift state, and the conversion ends in the initial shift state
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(utf8.data(), utf8.size(), QCS_UTF8));
    return str->convertEncoding(enc, xsink);
}

QoreStringNode* QoreStatefulTextDecoder::readChars(const QoreEncoding* enc, int64 size, f_read_t my_read,
        ExceptionSink* xsink) {
    if (!size || open(enc, xsink)) {
        return nullptr;
    }
    const size_t want = size < 0 ? SIZE_MAX : static_cast<size_t>(size);
    std::string utf8;
    // characters decoded ahead are returned first
    size_t count = q_utf8_char_count(ahead);
    if (count >= want) {
        size_t len = q_utf8_prefix_len(ahead, want);
        utf8.assign(ahead, 0, len);
        ahead.erase(0, len);
        return encode(utf8, enc, xsink);
    }
    utf8.swap(ahead);

    char buf[DefaultStreamReaderHelperBufferSize];
    for (size_t i = 1; count < want; ++i) {
        // all of the text of a stream can be read, so the read can be cancelled
        if (!(i % 100) && qore_check_cancel(xsink, "stateful text read")) {
            return nullptr;
        }
        // every character has at least one byte, so no more bytes are read than characters are missing; the bytes
        // of the characters after the ones returned are not read
        size_t bs = QORE_MIN(want - count, sizeof(buf));
        qore_offset_t rc = my_read(buf, bs, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (!rc) {
            if (checkEnd(enc, xsink)) {
                return nullptr;
            }
            break;
        }
        std::string out;
        if (decode(buf, rc, out, xsink)) {
            return nullptr;
        }
        size_t n = q_utf8_char_count(out);
        if (count + n > want) {
            // a decoder that gives more characters than bytes: the rest is kept for the next read
            size_t len = q_utf8_prefix_len(out, want - count);
            ahead.assign(out, len, std::string::npos);
            out.resize(len);
            n = want - count;
        }
        utf8.append(out);
        count += n;
    }

    return utf8.empty() ? nullptr : encode(utf8, enc, xsink);
}

void QoreStatefulTextDecoder::raiseInvalid(const QoreEncoding* enc, size_t offset, bool cut, ExceptionSink* xsink) {
    invalid = true;
    if (ctx) {
        q_raise_invalid_read_text(xsink, ctx->cls, ctx->meth, ctx->what, enc, offset, ctx->line);
        return;
    }
    if (cut) {
        xsink->raiseException("INVALID-ENCODING", "the end of the data was reached after an incomplete character or "
            "shift sequence according to the input encoding: '%s'", enc->getCode());
    } else {
        xsink->raiseException("INVALID-ENCODING", "invalid byte sequence read according to the input encoding: '%s'",
            enc->getCode());
    }
}

// returns the bytes of the given UTF-8 text in the given stateful encoding as they are in the middle of text in it
// (without the bytes that iconv writes at the start of text in it); empty if it cannot be represented in it
static std::string q_stateful_text_bytes(const QoreEncoding* enc, const std::string& utf8) {
    ExceptionSink lx;
    QoreString s(utf8.data(), utf8.size(), QCS_UTF8);
    TempEncodingHelper t(&s, enc, &lx);
    if (lx || !t) {
        lx.clear();
        return std::string();
    }
    // the helper's own copy is changed
    t.makeTemp();
    qore_string_private::get(const_cast<QoreString&>(**t))->removeStatefulPrefix();
    return std::string(t->c_str(), t->size());
}

// reads bytes one at a time and appends them to the given string until it ends with the given marker or the end of the
// data is reached; returns 0 for OK, -1 if an exception was raised
static int q_read_to_marker(f_read_t& my_read, const std::string& marker, std::string& raw, ExceptionSink* xsink) {
    auto ends_with_marker = [&raw, &marker]() -> bool {
        return raw.size() >= marker.size() && !raw.compare(raw.size() - marker.size(), marker.size(), marker);
    };
    if (marker.empty()) {
        return 0;
    }
    for (size_t i = 1; !ends_with_marker(); ++i) {
        // a line can be arbitrarily long, so the read can be cancelled
        if (!(i % 1024) && qore_check_cancel(xsink, "stateful text read")) {
            return -1;
        }
        char b;
        qore_offset_t rc = my_read(&b, 1, xsink);
        if (*xsink) {
            return -1;
        }
        if (!rc) {
            break;
        }
        raw.push_back(b);
    }
    return 0;
}

QoreStringNode* QoreStatefulTextDecoder::readMode(const QoreEncoding* enc, f_read_t& my_read,
        qore_encoding_errors_t mode, const ReadContext& c, ExceptionSink* xsink, const std::string& marker_utf8,
        bool trim, std::string* found_eol, const std::function<QoreStringNode*(f_read_t&, ExceptionSink*)>& read) {
    // the input that was read before the call and has not been returned: the characters decoded ahead, in the
    // encoding, and the bytes of an incomplete character; the byte offsets of the call start with it
    std::string raw;
    if (!ahead.empty()) {
        ExceptionSink lx;
        SimpleRefHolder<QoreStringNode> a(encode(ahead, enc, &lx));
        if (a) {
            raw.assign(a->c_str(), a->size());
        }
        lx.clear();
    }
    raw.append(pending);
    // the context is used by the exception raised by decode() and checkEnd() during the call
    struct ContextHelper {
        QoreStatefulTextDecoder& d;
        ContextHelper(QoreStatefulTextDecoder& d, const ReadContext& c, size_t start) : d(d) {
            d.ctx = &c;
            d.call_bytes = start;
            d.invalid = false;
        }
        ~ContextHelper() {
            d.ctx = nullptr;
        }
    } ch(*this, c, raw.size());

    // with qore_encoding_errors_t::LATIN1, the bytes read are kept, to be returned if the text is not valid
    f_read_t rec = [&raw, &my_read](void* dest, size_t limit, ExceptionSink* read_xsink) -> qore_offset_t {
        qore_offset_t rc = my_read(dest, limit, read_xsink);
        if (rc > 0) {
            raw.append(static_cast<const char*>(dest), rc);
        }
        return rc;
    };
    const bool latin1 = mode == qore_encoding_errors_t::LATIN1;
    ExceptionSink lx;
    SimpleRefHolder<QoreStringNode> rv(read(latin1 ? rec : my_read, &lx));
    if (!lx) {
        return rv.release();
    }
    if (!invalid) {
        xsink->assimilate(lx);
        return nullptr;
    }
    // the text is not valid in the encoding: its shift state is not known until the end of its line, so the rest of
    // the line is read up to and including its end-of-line marker, and the text after it is read from the initial
    // shift state
    reset();
    invalid = false;
    const std::string marker = q_stateful_text_bytes(enc, marker_utf8);
    if (!latin1) {
        // the rest of the line is skipped, and the exception is raised, with any exception raised by the skip
        std::string skipped;
        ExceptionSink skip_xsink;
        q_read_to_marker(my_read, marker, skipped, &skip_xsink);
        xsink->assimilate(lx);
        xsink->assimilate(skip_xsink);
        return nullptr;
    }
    // the bytes of the whole line are returned
    lx.clear();
    if (q_read_to_marker(my_read, marker, raw, xsink)) {
        return nullptr;
    }
    bool ended = !marker.empty() && raw.size() >= marker.size()
        && !raw.compare(raw.size() - marker.size(), marker.size(), marker);
    if (found_eol) {
        if (ended) {
            *found_eol = marker_utf8;
        } else {
            found_eol->clear();
        }
    }
    if (ended && trim) {
        raw.resize(raw.size() - marker.size());
    } else if (raw.empty()) {
        return nullptr;
    }
    return new QoreStringNode(raw.data(), raw.size(), QCS_ISO_8859_1);
}

QoreStringNode* QoreStatefulTextDecoder::readChars(const QoreEncoding* enc, int64 size, f_read_t my_read,
        qore_encoding_errors_t mode, const ReadContext& c, ExceptionSink* xsink) {
    return readMode(enc, my_read, mode, c, xsink, "\n", false, nullptr,
        [this, enc, size](f_read_t& r, ExceptionSink* x) -> QoreStringNode* {
            return readChars(enc, size, r, x);
        });
}

QoreStringNode* QoreStatefulTextDecoder::readLine(const QoreEncoding* enc, const std::string& eol, bool trim,
        bool cr_lookahead, f_read_t my_read, qore_encoding_errors_t mode, const ReadContext& c, ExceptionSink* xsink,
        std::string* found_eol) {
    // a line that is not valid ends with the marker, or with a line feed
    return readMode(enc, my_read, mode, c, xsink, eol.empty() ? std::string("\n") : eol, trim, found_eol,
        [this, enc, &eol, trim, cr_lookahead, found_eol](f_read_t& r, ExceptionSink* x) -> QoreStringNode* {
            return readLine(enc, eol, trim, cr_lookahead, r, x, found_eol);
        });
}

QoreStringNode* QoreStatefulTextDecoder::readLine(const QoreEncoding* enc, const std::string& eol, bool trim,
        bool cr_lookahead, f_read_t my_read, ExceptionSink* xsink, std::string* found_eol) {
    if (found_eol) {
        found_eol->clear();
    }
    if (open(enc, xsink)) {
        return nullptr;
    }
    std::string line;
    std::string c;
    for (size_t i = 1; true; ++i) {
        // a line can be arbitrarily long, so the read can be cancelled
        if (!(i % 100) && qore_check_cancel(xsink, "stateful text line read")) {
            return nullptr;
        }
        int rc = nextChar(enc, c, my_read, xsink);
        if (rc < 0) {
            return nullptr;
        }
        if (!rc) {
            break;
        }
        line.append(c);
        size_t eol_len = 0;
        if (!eol.empty()) {
            // UTF-8 text ends with the marker at a character boundary
            if (line.size() < eol.size() || line.compare(line.size() - eol.size(), eol.size(), eol)) {
                continue;
            }
            eol_len = eol.size();
        } else if (c == "\n") {
            eol_len = 1;
        } else if (c == "\r") {
            eol_len = 1;
            if (cr_lookahead) {
                std::string next;
                rc = nextChar(enc, next, my_read, xsink);
                if (rc < 0) {
                    return nullptr;
                }
                if (rc) {
                    if (next == "\n") {
                        line.append(next);
                        eol_len = 2;
                    } else {
                        // the character is the start of the next line
                        ahead.insert(0, next);
                    }
                }
            }
        } else {
            continue;
        }
        if (found_eol) {
            found_eol->assign(line, line.size() - eol_len, eol_len);
        }
        if (trim) {
            line.resize(line.size() - eol_len);
        }
        return encode(line, enc, xsink);
    }
    return line.empty() ? nullptr : encode(line, enc, xsink);
}

// returns a * b, or SIZE_MAX if the product does not fit
static size_t q_sat_mul(size_t a, size_t b) {
    return (b && a > SIZE_MAX / b) ? SIZE_MAX : a * b;
}

// returns a + b, or SIZE_MAX if the sum does not fit
static size_t q_sat_add(size_t a, size_t b) {
    return a > SIZE_MAX - b ? SIZE_MAX : a + b;
}

QoreStringNode* q_read_string(ExceptionSink* xsink, int64 size, const QoreEncoding* enc, f_read_t my_read,
        qore_encoding_errors_t mode, const char* cls, const char* meth, const QoreEncoding** text_enc,
        bool remove_bom, std::string* leftover, const QoreEncoding* name_enc) {
    if (!size)
        return nullptr;
    if (size < 0)
        return q_read_string_all(xsink, enc, my_read, mode, cls, meth, text_enc, remove_bom, name_enc);
    if (q_check_char_read_encoding(enc, xsink)) {
        return nullptr;
    }
    if (text_enc) {
        *text_enc = enc;
    }
    // the encoding that an exception names: name_enc while the text is read in the encoding given (qore#8779)
    const QoreEncoding* const read_enc = enc;
    auto name = [&]() -> const QoreEncoding* {
        return name_enc && enc == read_enc ? name_enc : enc;
    };

    // the number of characters requested
    const size_t want = size;
    // the width of a code unit: the smallest width of a character
    const unsigned mw = enc->getMinCharWidth();
    const bool multi = enc->isMultiByte();

    // the byte offset after the last character scanned, and the number of characters scanned
    size_t last_char = 0;
    size_t char_len = 0;
    // the byte length of a character that is not complete at last_char, or 0
    size_t incomplete_len = 0;

    bool check_bom = !remove_bom || !multi;
    // true if an invalid code unit was read as a character of its own (qore_encoding_errors_t::LATIN1 and KEEP)
    bool invalid = false;
    // true if the end of the data was reached
    bool eof = false;

    // gives back the bytes read after the given offset, if they can be given back
    auto give_back = [&](QoreStringNode& s, size_t offset) {
        if (leftover && offset < s.size()) {
            leftover->assign(s.c_str() + offset, s.size() - offset);
            s.terminate(offset);
        }
    };

    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));
    while (char_len < want) {
        // the bytes still needed at least: a code unit for each character missing, and the rest of a character that
        // is not complete; they are read in blocks, so that the number of characters requested is never trusted
        // for an allocation (and the arithmetic saturates for a very large number)
        size_t remaining = want - char_len;
        size_t need = incomplete_len
            ? q_sat_add(incomplete_len, q_sat_mul(remaining - 1, mw))
            : q_sat_mul(remaining, mw);
        size_t avail = str->size() - last_char;
        assert(need > avail);
        size_t bs = QORE_MIN(need - avail, (size_t)DefaultStreamReaderHelperBufferSize);
        str->reserve(str->size() + bs);
        qore_offset_t rc = my_read((void*)(str->c_str() + str->size()), bs, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (!rc) {
            eof = true;
            break;
        }
        str->terminate(str->size() + rc);

        if (!multi) {
            // a single-byte encoding: each byte is a character
            char_len = last_char = str->size();
            continue;
        }

        if (!check_bom && str->size() >= q_bom_check_size(enc)) {
            check_bom = true;
            q_remove_bom(*str, enc);
            if (text_enc) {
                *text_enc = enc;
            }
        }

        // scan the bytes read for whole characters
        incomplete_len = 0;
        while (char_len < want && last_char < str->size()) {
            const char* p = str->c_str() + last_char;
            qore_offset_t cc = enc->getCharLen(p, str->size() - last_char);
            if (cc > 0) {
                ++char_len;
                last_char += cc;
                continue;
            }
            if (cc < 0) {
                // a valid start of a character, which needs at least -cc bytes
                incomplete_len = -cc;
                break;
            }
            // an invalid code unit
            if (mode == qore_encoding_errors_t::RAISE) {
                // the bytes after the invalid code unit are given back for the next read
                give_back(**str, last_char + QORE_MIN((size_t)mw, str->size() - last_char));
                q_raise_invalid_read_text(xsink, cls, meth, "text read", name(), last_char);
                return nullptr;
            }
            // it is read as a character of its own, so that the characters after it are found at code unit
            // boundaries (ex: an unpaired surrogate in UTF-16)
            invalid = true;
            ++char_len;
            last_char += QORE_MIN((size_t)mw, str->size() - last_char);
        }
    }

    if (str->empty()) {
        return nullptr;
    }

    if (!multi) {
        // a single-byte encoding: only US-ASCII has bytes that are not characters; with "raise", the bytes after the
        // invalid byte are given back, as in a multi-byte encoding
        if (mode == qore_encoding_errors_t::RAISE && q_encoding_checks_text(enc)) {
            qore_offset_t off = q_text_invalid_offset(str->c_str(), str->size(), enc);
            if (off >= 0) {
                give_back(**str, off + 1);
                q_raise_invalid_read_text(xsink, cls, meth, "text read", name(), off);
                return nullptr;
            }
        }
        if (q_check_read_text(**str, name(), mode, cls, meth, "text read", xsink)) {
            return nullptr;
        }
        return str.release();
    }

    if (last_char < str->size()) {
        if (eof) {
            // the bytes of a character cut off by the end of the data, which are read as one character
            if (mode == qore_encoding_errors_t::RAISE) {
                q_raise_invalid_read_text(xsink, cls, meth, "text read", name(), last_char);
                return nullptr;
            }
            invalid = true;
        } else {
            // bytes read after the characters returned (the start of a character that turned out to be invalid):
            // they are given back for the next read if possible, otherwise they stay with the text
            give_back(**str, last_char);
        }
    }

    if (invalid && mode == qore_encoding_errors_t::LATIN1) {
        str->setEncoding(QCS_ISO_8859_1);
    }
    return str.release();
}

template <typename T>
T* q_fix_decimal_tmpl(T* str, size_t offset) {
    q_normalize_decimal_point(*str, offset);
    // concatenate ".0" to floating-point strings without a decimal point or an exponent
    if (!strchrs(str->c_str() + offset, ".e")) {
        str->concat(".0");
    }
    return str;
}

QoreString* q_fix_decimal(QoreString* str, size_t offset) {
    return q_fix_decimal_tmpl<QoreString>(str, offset);
}

QoreStringNode* q_fix_decimal(QoreStringNode* str, size_t offset) {
    return q_fix_decimal_tmpl<QoreStringNode>(str, offset);
}

QoreString& q_concat_float_printf(QoreString& str, const char* fmt, double f) {
    // the NaN below is written in lowercase: only a lowercase floating-point conversion is allowed
    assert(*fmt && strchr("fgea", fmt[strlen(fmt) - 1]));
    size_t offset = str.size();
    str.sprintf(fmt, f);
    if (std::isnan(f)) [[unlikely]] {
        // the C library of macOS writes a negative NaN without its sign; glibc writes it
        str.terminate(offset);
        str.concat(std::signbit(f) ? "-nan" : "nan");
    }
    return str;
}

QoreString& q_concat_float(QoreString& str, double f) {
    size_t offset = str.size();
    // the decimal point does not depend on the locale (issue 1556, qore#8421)
    q_concat_float_g(str, f, 9);
    // concatenate ".0" to a value without a decimal point or an exponent, as q_fix_decimal() does
    if (!strchrs(str.c_str() + offset, ".e")) {
        str.concat(".0");
    }
    return str;
}

QoreStringNode* q_float_to_string_node(double f) {
    QoreStringNodeHolder rv(new QoreStringNode);
    q_concat_float(**rv, f);
    return rv.release();
}

bool q_yaml_empty_container(const QoreValue v) {
    qore_type_t vtype = v.getType();
    if (vtype == NT_HASH) {
        const QoreHashNode* h = v.get<const QoreHashNode>();
        return h && !h->size();
    }
    if (vtype == NT_LIST) {
        const QoreListNode* l = v.get<const QoreListNode>();
        return l && !l->size();
    }
    return false;
}

int q_yaml_block_entry_value(QoreString& str, const QoreValue v, int value_foff, ExceptionSink* xsink) {
    qore_type_t vtype = v.getType();
    if (q_yaml_block_value(vtype)) {
        // empty containers are rendered inline; objects render their own inline form for an empty member mapping
        if (q_yaml_empty_container(v)) {
            // Empty container: inline in YAML long format
            str.concat(' ');
            return v.getAsString(str, FMT_YAML_SHORT, xsink);
        }
        // Complex value: newline then indented content
        str.concat('\n');
        return v.getAsString(str, value_foff, xsink);
    }
    // Simple value: space then value in YAML short format
    str.concat(' ');
    return v.getAsString(str, FMT_YAML_SHORT, xsink);
}

bool q_libqore_shutdown() {
    return qore_shutdown.load(std::memory_order_relaxed);
}

bool q_libqore_initalized() {
    return qore_initialized.load(std::memory_order_relaxed);
}

bool q_libqore_exiting() {
    return qore_exiting.load(std::memory_order_relaxed);
}

QoreHashNode* q_get_thread_local_vars(int frame, ExceptionSink* xsink) {
    return thread_get_local_vars(frame, xsink);
}

int q_set_thread_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink) {
    int rc = thread_set_local_var_value(frame, name, val, xsink);

    if (rc == 1) {
        rc = thread_set_closure_var_value(frame, name, val, xsink);

        if (rc == 1) {
            xsink->raiseException("UNKNOWN-VARIABLE", "cannot find local variable '%s' in the current stack frame", name);
            rc = -1;
        }
    }

    return rc;
}

template<>
bool ThreadBlock<LocalVarValue>::frameBoundary(int p) {
    return var[p].frame_boundary;
}

template<>
bool ThreadBlock<ClosureStackEntry>::frameBoundary(int p) {
    return var[p].isFrameBoundary();
}

int q_get_data(const QoreValue& data, const char*& ptr, size_t& len, std::string& string_storage) {
    switch (data.getType()) {
        case NT_STRING: {
            QoreStringValueHelper str(data);
            if (str.is_temp()) {
                string_storage.assign(str->c_str(), str->size());
                ptr = string_storage.data();
                len = string_storage.size();
            } else {
                ptr = str->getBuffer();
                len = str->size();
            }
            return 0;
        }
        case NT_BINARY: {
            const BinaryNode* b = data.get<const BinaryNode>();
            ptr = (const char*)b->getPtr();
            len = b->size();
            return 0;
        }
    }
    return -1;
}

int q_get_data(const QoreValue& data, const char*& ptr, size_t& len) {
    thread_local std::string string_storage;
    return q_get_data(data, ptr, len, string_storage);
}

static const char* get_full_type_name(const AbstractQoreNode* n, bool with_namespaces, QoreString* scratch) {
    switch (get_node_type(n)) {
        case NT_HASH: {
            const qore_hash_private* h = qore_hash_private::get(*static_cast<const QoreHashNode*>(n));
            if (h->hashdecl) {
                return with_namespaces
                    ? QoreTypeInfo::getPath(h->hashdecl->getTypeInfo())
                    : QoreTypeInfo::getName(h->hashdecl->getTypeInfo());
            }
            if (h->complexTypeInfo) {
                return with_namespaces
                    ? QoreTypeInfo::getPath(h->complexTypeInfo)
                    : QoreTypeInfo::getName(h->complexTypeInfo);
            }
            break;
        }
        case NT_LIST: {
            const qore_list_private* l = qore_list_private::get(*static_cast<const QoreListNode*>(n));
            if (l->complexTypeInfo) {
                return with_namespaces
                    ? QoreTypeInfo::getPath(l->complexTypeInfo)
                    : QoreTypeInfo::getName(l->complexTypeInfo);
            }
            break;
        }
        case NT_BUFFER: {
            const QoreTypeInfo* ti = static_cast<const QoreBufferNode*>(n)->getTypeInfo();
            return with_namespaces ? QoreTypeInfo::getPath(ti) : QoreTypeInfo::getName(ti);
        }
        case NT_OBJECT: {
            const char* clsname = with_namespaces
                ? QoreTypeInfo::getPath(static_cast<const QoreObject*>(n)->getClass()->getTypeInfo())
                : QoreTypeInfo::getName(static_cast<const QoreObject*>(n)->getClass()->getTypeInfo());
            if (!((QoreObject*)n)->isValid()) {
                if (scratch) {
                    scratch->sprintf("NOTHING (deleted object of class %s)", clsname);
                    return scratch->c_str();
                }
                return "NOTHING (deleted object)";
            }
            return clsname;
        }
        default:
            break;
    }
    return get_type_name(n);
}

const char* get_full_type_name(const AbstractQoreNode* n) {
    return get_full_type_name(n, false);
}

const char* get_full_type_name(const AbstractQoreNode* n, bool with_namespaces) {
    return get_full_type_name(n, with_namespaces, nullptr);
}

const char* get_full_type_name(const AbstractQoreNode* n, bool with_namespaces, QoreString& scratch) {
    return get_full_type_name(n, with_namespaces, &scratch);
}

void QorePossibleListNodeParseInitHelper::parseInit(QoreParseContext& parse_context) {
    //printd(5, "QoreListNodeParseInitHelper::parseInit() this: %p %d/%d (l: %p pl: %p)\n", this, l || pl ? pos : 0,
    //    (int)size(), l, pl);

    parse_context.typeInfo = nullptr;
    if (!l && !pl) {
        assert(finished);
        // FIXME: return list type info when list elements can be typed
        if (!pos) {
            if (singleTypeInfo) {
                parse_context.typeInfo = singleTypeInfo;
            }
        } else {
            // no argument available
            if (singleTypeInfo) {
                parse_context.typeInfo = nothingTypeInfo;
            }
        }
        return;
    }

    if (finished) {
        // no argument available
        parse_context.typeInfo = nothingTypeInfo;
    } else if (l) {
        assert(!pl);
        // return element type
        parse_context.typeInfo = qore_list_private::get(*l)->getEntryReference(pos).getFullTypeInfo();
    } else {
        assert(pl);
        assert(!l);
        // return element type
        parse_context.typeInfo = pl->get(pos).getFullTypeInfo();
    }
}

void qore_process_params(unsigned num_params, type_vec_t &typeList, arg_vec_t &defaultArgList, va_list args) {
    typeList.reserve(num_params);
    defaultArgList.reserve(num_params);
    for (unsigned i = 0; i < num_params; ++i) {
        typeList.push_back(va_arg(args, const QoreTypeInfo*));
        defaultArgList.push_back(va_arg(args, QoreSimpleValue));
    }
}

void qore_process_params(unsigned num_params, type_vec_t &typeList, arg_vec_t &defaultArgList, name_vec_t& nameList, va_list args) {
    typeList.reserve(num_params);
    defaultArgList.reserve(num_params);
    nameList.reserve(num_params);
    for (unsigned i = 0; i < num_params; ++i) {
        typeList.push_back(va_arg(args, const QoreTypeInfo*));
        defaultArgList.push_back(va_arg(args, QoreSimpleValue));
        nameList.push_back(va_arg(args, const char*));
    }
}

QoreHashNode* get_source_location(const QoreProgramLocation* loc) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclSourceLocationInfo, nullptr), nullptr);
    auto ph = qore_hash_private::get(**h);

    if (!loc) {
        loc = &loc_builtin;
        ph->setKeyValueIntern("builtin", true);
    }
    else {
        ph->setKeyValueIntern("builtin", false);
    }

    {
        const char* file = loc->getFile();
        if (file) {
            ph->setKeyValueIntern("file", new QoreStringNode(file));
        }
    }

    ph->setKeyValueIntern("line", loc->start_line);
    ph->setKeyValueIntern("endline", loc->end_line);
    ph->setKeyValueIntern("column", (int64)loc->start_column);
    ph->setKeyValueIntern("endcolumn", (int64)loc->end_column);

    {
        const char* source = loc->getSource();
        if (source) {
            ph->setKeyValueIntern("source", new QoreStringNode(source));
        }
    }

    ph->setKeyValueIntern("offset", loc->offset);

    // the directories of the sources are external information: code restricted from it gets the file names (qore#7507)
    if (runtime_no_external_info()) {
        qore_restrict_location_paths(**h);
    }

    return h.release();
}

const char* type_get_name(const QoreTypeInfo* t) {
    return QoreTypeInfo::getName(t);
}

void qore_delete_module_options() {
    if (mod_opt_map.empty()) {
        return;
    }
    ExceptionSink xsink;
    for (auto& i : mod_opt_map) {
        for (auto& vi : i.second) {
            vi.second.discard(&xsink);
        }
    }
}

void qore_delete_app_registry() {
    if (app_reg_map.empty()) {
        return;
    }
    ExceptionSink xsink;
    for (auto& i : app_reg_map) {
        i.second.discard(&xsink);
    }
}

//! Returns true if releasing the value can run a destructor: it is an object, or it can hold one
/** An object that a container holds only with an opaque reference does not count: the Program that made the reference
    releases it before the stored objects (see qore_program_private::clearOpaqueTargets())
*/
static bool qore_can_hold_object(const QoreValue& v) {
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
        case NT_BOOLEAN:
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_STRING:
        case NT_DATE:
        case NT_BINARY:
            return false;
        // the count that the container keeps for the garbage collector: no search, whatever its size and depth is
        case NT_LIST:
        case NT_HASH:
            return needs_scan(v);
        default:
            return true;
    }
}

//! Takes a value that can hold an object from the module options; returns false if there is none
static bool qore_take_module_option_with_object(QoreValue& val) {
    AutoLocker al(mod_opt_lock);
    for (auto& i : mod_opt_map) {
        for (auto vi = i.second.begin(), ve = i.second.end(); vi != ve; ++vi) {
            if (qore_can_hold_object(vi->second)) {
                val = vi->second;
                i.second.erase(vi);
                return true;
            }
        }
    }
    return false;
}

//! Takes a value that can hold an object from the application registry; returns false if there is none
static bool qore_take_app_registry_entry_with_object(QoreValue& val) {
    AutoLocker al(app_reg_lock);
    for (auto i = app_reg_map.begin(), e = app_reg_map.end(); i != e; ++i) {
        if (qore_can_hold_object(i->second)) {
            val = i->second;
            app_reg_map.erase(i);
            return true;
        }
    }
    return false;
}

void qore_release_stored_objects(ExceptionSink* xsink) {
    // each value is taken alone and released without the lock: its destructor can read the other entries, and can store
    // values again, which are released as well, up to a limit, so that a destructor that always stores a new object
    // does not keep the process from ending
    size_t left = QORE_MAX_TEARDOWN_ADDITIONS;
    {
        AutoLocker al(mod_opt_lock);
        for (auto& i : mod_opt_map) {
            left += i.second.size();
        }
    }
    {
        AutoLocker al(app_reg_lock);
        left += app_reg_map.size();
    }
    QoreValue val;
    while (left && (qore_take_module_option_with_object(val) || qore_take_app_registry_entry_with_object(val))) {
        val.discard(xsink);
        --left;
    }
}

void qore_set_module_option(std::string mod, std::string opt, QoreValue val) {
    // the replaced value is dereferenced after the lock is released: it can be an object whose destructor runs user
    // code, which must not run with the lock held (see QoreForkHandlers.h)
    QoreValue old;
    {
        AutoLocker al(mod_opt_lock);
        qore_set_module_option_intern(std::move(mod), std::move(opt), val, old);
    }
    ExceptionSink xsink;
    old.discard(&xsink);
}

static void qore_set_module_option_intern(std::string mod, std::string opt, QoreValue val, QoreValue& old) {
    mod_opt_val_map_t::iterator vi;
    mod_opt_map_t::iterator i = mod_opt_map.lower_bound(mod);
    if (i == mod_opt_map.end() || i->first != mod) {
        i = mod_opt_map.insert(i, mod_opt_map_t::value_type(std::move(mod), mod_opt_val_map_t()));
        vi = i->second.end();
    } else {
        vi = i->second.lower_bound(opt);
    }

    if (vi == i->second.end() || vi->first != opt) {
        if (!val) {
            // do nothing; deleting a value that's not set
        } else {
            // set the new option value
            vi = i->second.insert(vi, mod_opt_val_map_t::value_type(std::move(opt), val));
        }
    } else {
        // the existing value is dereferenced by the caller
        old = vi->second;
        if (!val) {
            // delete the option
            i->second.erase(vi);
        } else {
            // set the new value
            vi->second = val;
        }
    }
}

// process-wide registry getter (qore#8245)
QoreValue qore_get_module_option(std::string mod, std::string opt) {
    AutoLocker al(mod_opt_lock);
    mod_opt_map_t::const_iterator i = mod_opt_map.find(mod);
    if (i == mod_opt_map.end()) {
        return QoreValue();
    }
    mod_opt_val_map_t::const_iterator vi = i->second.find(opt);
    return vi == i->second.end() ? QoreValue() : vi->second.refSelf();
}

void qore_set_app_registry(std::string key, QoreValue val) {
    // the replaced value is dereferenced after the lock is released: it can be an object whose destructor runs user
    // code, which must not run with the lock held (see QoreForkHandlers.h)
    QoreValue old;
    {
        AutoLocker al(app_reg_lock);
        app_reg_map_t::iterator i = app_reg_map.lower_bound(key);
        if (i == app_reg_map.end() || i->first != key) {
            if (val) {
                app_reg_map.insert(i, app_reg_map_t::value_type(std::move(key), val));
            }
        } else {
            old = i->second;
            if (!val) {
                app_reg_map.erase(i);
            } else {
                i->second = val;
            }
        }
    }
    ExceptionSink xsink;
    old.discard(&xsink);
}

// process-wide registry getter (qore#8245)
QoreValue qore_get_app_registry(std::string key) {
    AutoLocker al(app_reg_lock);
    app_reg_map_t::const_iterator i = app_reg_map.find(key);
    return i == app_reg_map.end() ? QoreValue() : i->second.refSelf();
}

const QoreTypeInfo* qore_get_type_from_string(const char* str, QoreProgram* pgm, ExceptionSink& xsink) {
    // an empty name, also after the "*" of a type that takes no value, names no type; the lookup needs a name
    if (!str[0] || (str[0] == '*' && !str[1])) {
        xsink.raiseException("UNKNOWN-TYPE", "cannot resolve '%s' to any known type", str);
        return nullptr;
    }
    ProgramRuntimeParseAccessHelper pah(&xsink, pgm ? pgm : getProgram());
    if (xsink) {
        return nullptr;
    }
    const QoreTypeInfo* rv = qore_get_type_from_string_intern(str);
    if (!rv) {
        // the text can come from outside, so a long one is shortened
        xsink.raiseException("UNKNOWN-TYPE", "cannot resolve '%s' to any known type%s",
            qore_get_type_text_shown(str).c_str(), qore_get_type_text_reason(str).c_str());
    }
    return rv;
}

const QoreTypeInfo* qore_get_type_from_string(const char* str, ExceptionSink& xsink) {
    return qore_get_type_from_string(str, getProgram(), xsink);
}

void qore_apply_rounding_heuristic(QoreString& str, int round_threshold_1, int round_threshold_2) {
    return qore_number_private::applyRoundingHeuristicToString(str, round_threshold_1, round_threshold_2);
}

void qore_throw_bad_alloc() {
    throw std::bad_alloc();
}

//! the size of the memory held back for the exception of an allocation that failed: address space only, as it is not
//! written; without memory, each allocation of a thread whose malloc() arena cannot grow takes a page of its own
static constexpr size_t QORE_ALLOC_FAILURE_RESERVE = 8 * 1024 * 1024;

//! memory held back for the exception of an allocation that failed (qore#7466)
/** When the memory is used up by the operation that failed, the exception that reports the failure cannot be allocated
    either; the reserve is released then, and taken again when an allocation fails later and the memory is there
*/
static std::atomic<void*> qore_alloc_failure_reserve{nullptr};

//! raises the exception; returns false if it could not be allocated
static bool qore_raise_allocation_failure_intern(ExceptionSink* xsink, const char* context) noexcept {
    try {
        xsink->raiseException(QORE_ALLOCATION_FAILURE_ERR, "%s could not allocate the memory that it needed", context);
        return true;
    } catch (...) {
        // the exception could not be allocated
        return false;
    }
}

//! true while the reserve is released
static std::atomic<bool> qore_alloc_failure_reserve_released{false};

static void qore_init_allocation_failure_reserve() {
    if (!qore_alloc_failure_reserve.load(std::memory_order_relaxed)) {
        void* p = malloc(QORE_ALLOC_FAILURE_RESERVE);
        if (!p) {
            return;
        }
        void* expected = nullptr;
        if (!qore_alloc_failure_reserve.compare_exchange_strong(expected, p)) {
            free(p);
        }
    }
    qore_alloc_failure_reserve_released.store(false, std::memory_order_relaxed);
}

void qore_check_allocation_failure_reserve() {
    if (qore_alloc_failure_reserve_released.load(std::memory_order_relaxed)) {
        qore_init_allocation_failure_reserve();
    }
}

void qore_raise_allocation_failure(ExceptionSink* xsink, const char* context) noexcept {
    if (qore_raise_allocation_failure_intern(xsink, context)) {
        return;
    }
    // the memory held back is released for the exception
    if (void* p = qore_alloc_failure_reserve.exchange(nullptr)) {
        // taken again when an exception is deleted after the memory is there again (see
        // qore_check_allocation_failure_reserve())
        qore_alloc_failure_reserve_released.store(true, std::memory_order_relaxed);
        free(p);
        if (qore_raise_allocation_failure_intern(xsink, context)) {
            return;
        }
    }
    static const char msg[] = "qore: MEMORY-ALLOCATION-ERROR: no memory is left, not even for the exception of an "
        "allocation that failed; the process ends\n";
    ssize_t rc = write(STDERR_FILENO, msg, sizeof(msg) - 1);
    (void)rc;
    abort();
}

void qore_native_allocation_failure() noexcept {
    // called while the std::bad_alloc is handled: the terminate handler reports it
    std::terminate();
}

//! the terminate handler that was installed before qore_terminate_handler()
static std::terminate_handler qore_prev_terminate_handler = nullptr;

//! Reports a std::bad_alloc that no code could handle before the process ends (qore#7466)
/** Called by std::terminate() where the exception has found no handler, before the stack is unwound, so that a core
    dump shows where the allocation failed; the handler that was installed before it then ends the process
*/
[[noreturn]] static void qore_terminate_handler() {
    if (std::exception_ptr ep = std::current_exception()) {
        try {
            std::rethrow_exception(ep);
        } catch (const std::bad_alloc&) {
            // no memory is allocated: the message is written as it is
            static const char msg[] = "qore: MEMORY-ALLOCATION-ERROR: memory could not be allocated in code that "
                "cannot fail with a Qore exception (std::bad_alloc); the process ends\n";
            ssize_t rc = write(STDERR_FILENO, msg, sizeof(msg) - 1);
            (void)rc;
        } catch (...) {
        }
    }
    if (qore_prev_terminate_handler) {
        qore_prev_terminate_handler();
    }
    abort();
}

void qore_install_terminate_handler() {
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;
    qore_prev_terminate_handler = std::set_terminate(qore_terminate_handler);
    qore_init_allocation_failure_reserve();
}

#ifdef DEBUG
//! the allocations of a string's or a list's storage left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_alloc_fail_countdown = 0;
//! the size from which an allocation counts for qore_dbg_alloc_fail_countdown
static thread_local size_t qore_dbg_alloc_fail_min_size = 0;

std::atomic<int64> qore_aot_stack_bound_calls{0};

//! true if only the allocations made while an exception is constructed count for qore_dbg_alloc_fail_countdown
//! (qore#8452)
static thread_local bool qore_dbg_alloc_fail_in_exception_construction = false;
//! the constructions of exceptions in progress in this thread (see QoreDbgExceptionConstructionScope)
static thread_local int qore_dbg_exception_construction_depth = 0;

void qore_dbg_fail_allocation(int64 n, size_t min_size) {
    qore_dbg_alloc_fail_countdown = n > 0 ? n : 0;
    qore_dbg_alloc_fail_min_size = min_size;
    qore_dbg_alloc_fail_in_exception_construction = false;
}

void qore_dbg_fail_allocation_in_exception_construction(int64 n) {
    qore_dbg_alloc_fail_countdown = n > 0 ? n : 0;
    qore_dbg_alloc_fail_min_size = 0;
    qore_dbg_alloc_fail_in_exception_construction = n > 0;
}

QoreDbgExceptionConstructionScope::QoreDbgExceptionConstructionScope() {
    ++qore_dbg_exception_construction_depth;
}

QoreDbgExceptionConstructionScope::~QoreDbgExceptionConstructionScope() {
    --qore_dbg_exception_construction_depth;
}

bool qore_dbg_allocation_fails(size_t size) {
    return qore_dbg_alloc_fail_countdown && size >= qore_dbg_alloc_fail_min_size
        && (!qore_dbg_alloc_fail_in_exception_construction || qore_dbg_exception_construction_depth)
        && !--qore_dbg_alloc_fail_countdown;
}

//! the creations of hash members left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_hash_member_fail_countdown = 0;

void qore_dbg_fail_hash_member(int64 n) {
    qore_dbg_hash_member_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_hash_member_fails() {
    return qore_dbg_hash_member_fail_countdown && !--qore_dbg_hash_member_fail_countdown;
}

//! the values saved by lvalue helpers left in this thread before a save fails; 0: none fails
static thread_local int64 qore_dbg_lvalue_temp_save_fail_countdown = 0;

void qore_dbg_fail_lvalue_temp_save(int64 n) {
    qore_dbg_lvalue_temp_save_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_lvalue_temp_save_fails() {
    return qore_dbg_lvalue_temp_save_fail_countdown && !--qore_dbg_lvalue_temp_save_fail_countdown;
}

//! the allocations of the setup of calls left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_call_setup_fail_countdown = 0;

void qore_dbg_fail_call_setup(int64 n) {
    qore_dbg_call_setup_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_call_setup_fails() {
    return qore_dbg_call_setup_fail_countdown && !--qore_dbg_call_setup_fail_countdown;
}

//! the allocations of blocks of the thread's local and closure variable stacks left before one fails; 0: none fails
static thread_local int64 qore_dbg_stack_block_fail_countdown = 0;
//! the stack block allocations that failed in this thread
static thread_local int64 qore_dbg_stack_block_failures = 0;
//! the frame boundaries whose push failed in this thread, by qore_dbg_stack_block_failure_site
static thread_local int64 qore_dbg_stack_block_failure_sites[2] = {0, 0};

void qore_dbg_fail_stack_block(int64 n) {
    qore_dbg_stack_block_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_stack_block_fails() {
    if (qore_dbg_stack_block_fail_countdown && !--qore_dbg_stack_block_fail_countdown) {
        ++qore_dbg_stack_block_failures;
        return true;
    }
    return false;
}

void qore_dbg_note_stack_block_failure(qore_dbg_stack_block_failure_site site) {
    assert(site == QDSBF_LOCAL_FRAME_BOUNDARY || site == QDSBF_CLOSURE_FRAME_BOUNDARY);
    ++qore_dbg_stack_block_failure_sites[site];
}

void qore_dbg_take_stack_block_failures(int64& all, int64& local_frame_boundary, int64& closure_frame_boundary) {
    all = qore_dbg_stack_block_failures;
    local_frame_boundary = qore_dbg_stack_block_failure_sites[QDSBF_LOCAL_FRAME_BOUNDARY];
    closure_frame_boundary = qore_dbg_stack_block_failure_sites[QDSBF_CLOSURE_FRAME_BOUNDARY];
    qore_dbg_stack_block_failures = 0;
    qore_dbg_stack_block_failure_sites[0] = qore_dbg_stack_block_failure_sites[1] = 0;
}

//! the AOT PARSE_REF allocations left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_aot_parse_ref_alloc_fail_countdown = 0;

void qore_dbg_fail_aot_parse_ref_alloc(int64 n) {
    qore_dbg_aot_parse_ref_alloc_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_aot_parse_ref_alloc_fails() {
    return qore_dbg_aot_parse_ref_alloc_fail_countdown && !--qore_dbg_aot_parse_ref_alloc_fail_countdown;
}

//! the allocations of the construction of an exception left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_exception_construction_fail_countdown = 0;

void qore_dbg_fail_exception_construction(int64 n) {
    qore_dbg_exception_construction_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_exception_construction_fails() {
    return qore_dbg_exception_construction_fail_countdown && !--qore_dbg_exception_construction_fail_countdown;
}

//! the allocations of the state of a copy of a RuntimeConfig left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_runtime_config_copy_fail_countdown = 0;

void qore_dbg_fail_runtime_config_copy(int64 n) {
    qore_dbg_runtime_config_copy_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_runtime_config_copy_fails() {
    return qore_dbg_runtime_config_copy_fail_countdown && !--qore_dbg_runtime_config_copy_fail_countdown;
}

//! the steps of the creation of closures and call references left in this thread before one fails; 0: none fails
static thread_local int64 qore_dbg_closure_creation_fail_countdown = 0;

void qore_dbg_fail_closure_creation(int64 n) {
    qore_dbg_closure_creation_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_closure_creation_fails() {
    return qore_dbg_closure_creation_fail_countdown && !--qore_dbg_closure_creation_fail_countdown;
}

static thread_local int64 qore_dbg_rt_helper_creation_fail_countdown = 0;

void qore_dbg_fail_rt_helper_creation(int64 n) {
    qore_dbg_rt_helper_creation_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_rt_helper_creation_fails() {
    return qore_dbg_rt_helper_creation_fail_countdown && !--qore_dbg_rt_helper_creation_fail_countdown;
}

static thread_local int64 qore_dbg_rt_helper_unhandled_countdown = 0;

void qore_dbg_fail_rt_helper_unhandled(int64 n) {
    qore_dbg_rt_helper_unhandled_countdown = n > 0 ? n : 0;
}

bool qore_dbg_rt_helper_unhandled_fails() {
    return qore_dbg_rt_helper_unhandled_countdown && !--qore_dbg_rt_helper_unhandled_countdown;
}

static thread_local int64 qore_dbg_dgc_alloc_fail_countdown = 0;

void qore_dbg_fail_dgc_allocation(int64 n) {
    qore_dbg_dgc_alloc_fail_countdown = n > 0 ? n : 0;
}

bool qore_dbg_dgc_allocation_fails() {
    return qore_dbg_dgc_alloc_fail_countdown && !--qore_dbg_dgc_alloc_fail_countdown;
}
#endif

void qore_stderr_write(const char* buf, size_t len) noexcept {
    if (!len) {
        return;
    }
    const int saved_errno = errno;
    {
        QoreStdStreamLocker lock(stderr);
        if (lock.isLost()) {
            lock.writeLost(buf, len);
        } else {
            // one fwrite() of an unbuffered stream is one write(); a program that embeds the library can have given the
            // stream a buffer, which is written here, as no caller may call fflush() (see QoreStdStreamLocker)
            fwrite(buf, 1, len, stderr);
            fflush(stderr);
        }
    }
    errno = saved_errno;
}

void qore_stderr_vprintf(const char* fmt, va_list args) noexcept {
    const int saved_errno = errno;
    char sbuf[512];
    va_list args2;
    va_copy(args2, args);
    int n = vsnprintf(sbuf, sizeof(sbuf), fmt, args);
    if (n >= 0 && static_cast<size_t>(n) < sizeof(sbuf)) {
        qore_stderr_write(sbuf, static_cast<size_t>(n));
    } else if (n >= 0) {
        std::unique_ptr<char, QoreFreeDeleter> big(static_cast<char*>(malloc(static_cast<size_t>(n) + 1)));
        if (big) {
            n = vsnprintf(big.get(), static_cast<size_t>(n) + 1, fmt, args2);
            if (n > 0) {
                qore_stderr_write(big.get(), static_cast<size_t>(n));
            }
        } else {
            // the line is still written, if not in one write
            QoreStdStreamLocker lock(stderr);
            if (!lock.isLost()) {
                vfprintf(stderr, fmt, args2);
                fflush(stderr);
#ifndef _Q_WINDOWS
            } else {
                vdprintf(lock.getDescriptor(), fmt, args2);
#endif
            }
        }
    }
    va_end(args2);
    errno = saved_errno;
}

void qore_stderr_printf(const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    qore_stderr_vprintf(fmt, args);
    va_end(args);
}

void QoreDiagnosticLine::printf(const char* fmt, ...) noexcept {
    if (truncated) {
        return;
    }
    const int saved_errno = errno;
    char sbuf[256];
    va_list args;
    va_start(args, fmt);
    va_list args2;
    va_copy(args2, args);
    int n = vsnprintf(sbuf, sizeof(sbuf), fmt, args);
    va_end(args);
    try {
        if (n >= 0 && static_cast<size_t>(n) < sizeof(sbuf)) {
            line.append(sbuf, static_cast<size_t>(n));
        } else if (n >= 0) {
            size_t start = line.size();
            line.resize(start + static_cast<size_t>(n) + 1);
            n = vsnprintf(&line[start], static_cast<size_t>(n) + 1, fmt, args2);
            line.resize(start + (n > 0 ? static_cast<size_t>(n) : 0));
        }
    } catch (std::exception&) {
        // the memory for the part cannot be allocated: the line is written as it is, marked as truncated
        truncated = true;
    }
    va_end(args2);
    errno = saved_errno;
}

void QoreDiagnosticLine::write() noexcept {
    // no call below allocates: the line only shrinks or grows within its capacity
    if (truncated) {
        static const char t[] = " <truncated>";
        // the room for the marker and the newline is made by replacing the end of the line if needed
        size_t keep = line.capacity() >= sizeof(t) ? std::min(line.size(), line.capacity() - sizeof(t)) : 0;
        line.resize(keep);
        if (line.capacity() - line.size() >= sizeof(t)) {
            line.append(t, sizeof(t) - 1);
        }
    }
    if (line.size() < line.capacity()) {
        line.push_back('\n');
        qore_stderr_write(line.data(), line.size());
    } else {
        // no room for the newline: it is written in a write of its own
        qore_stderr_write(line.data(), line.size());
        qore_stderr_write("\n", 1);
    }
    line.clear();
    truncated = false;
}
