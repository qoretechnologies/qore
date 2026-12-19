/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Qore.h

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

#ifndef _QORE_QORE_H

#define _QORE_QORE_H

/** @file Qore.h
    the main header file for the Qore library.  All code using any part of the Qore library's functionality should include this file
*/

// include configuration first if compiling the library
#ifdef _QORE_LIB_INTERN
#include "qore/intern/config.h"
#endif

#include <qore/common.h>
#include <qore/AbstractException.h>
#include <qore/QoreStandardException.h>
#include <qore/QoreXSinkException.h>
#include <qore/QoreCounter.h>

//! global background thread counter (for threads started explicitly by Qore)
DLLEXPORT extern QoreCounter thread_counter;

//! global counter for threads with external lifecycle management (e.g. ThreadPool)
/** These threads are not counted in thread_counter and don't block QoreProgramHelper
    shutdown. They are waited on after program data destruction.
    @since %Qore 3.0
*/
DLLEXPORT extern QoreCounter tp_thread_counter;

#include <qore/QoreEncoding.h>
#include <qore/ReferenceHolder.h>
#include <qore/RuntimeConfig.h>
#include <qore/QoreValue.h>
#include <qore/AbstractQoreNode.h>
#include <qore/QoreListNode.h>
#include <qore/TypedHashDecl.h>
#include <qore/QoreEnumDecl.h>
#include <qore/QoreHashNode.h>
#include <qore/AbstractPrivateData.h>
#include <qore/QoreIteratorBase.h>
#include <qore/QoreObject.h>
#include <qore/QoreProgram.h>
#include <qore/QoreDebugProgram.h>
#include <qore/ModuleManager.h>
#include <qore/QoreLib.h>
#include <qore/QoreStringNode.h>
#include <qore/DateTimeNode.h>
#include <qore/QoreNumberNode.h>
#include <qore/QoreNothingNode.h>
#include <qore/QoreNullNode.h>
#include <qore/QoreBufferNode.h>
#include <qore/QoreNet.h>
#include <qore/QoreURL.h>
#include <qore/QoreFile.h>
#include <qore/QoreQueueHelper.h>
#include <qore/QoreRWLock.h>
#include <qore/QoreBuiltinSrcLoc.h>
#include <qore/QoreNamespace.h>
#include <qore/ExceptionSink.h>
#include <qore/BinaryNode.h>
#include <qore/QoreString.h>
#include <qore/DateTime.h>
#include <qore/QoreType.h>
#include <qore/qore_thread.h>
#include <qore/QoreThreadLock.h>
#include <qore/QoreThreadLocalStorage.h>
#include <qore/QoreCondition.h>
#include <qore/QoreFuture.h>
#include <qore/QoreQueue.h>
#include <qore/DBI.h>
#include <qore/Datasource.h>
#include <qore/SQLStatement.h>
#include <qore/QoreClass.h>
#include <qore/QoreReflection.h>
#include <qore/QorePendingClass.h>
#include <qore/ScopeGuard.h>
#include <qore/SystemEnvironment.h>
#include <qore/QoreForkHandler.h>
#include <qore/AutoVLock.h>
#include <qore/CallReferenceNode.h>
#include <qore/ReferenceNode.h>
#include <qore/params.h>
#include <qore/QoreTypeSafeReferenceHelper.h>
#include <qore/QoreEvents.h>
#include <qore/UnicodeCharacterIterator.h>
#include <qore/QoreRegexInterface.h>
#include <qore/Sequence.h>
#include <qore/QoreSharedObject.h>
#include <qore/qore-version.h>

//! the complete version string of the qore library
DLLEXPORT extern const char* qore_version_string;

//! the major version number of the qore library
DLLEXPORT extern int qore_version_major;

//! the minor version number of the qore library
DLLEXPORT extern int qore_version_minor;

//! the version number below the minor version number of the qore library
DLLEXPORT extern int qore_version_sub;

//! the version number below the sub version number of the qore library
DLLEXPORT extern int qore_version_patch;

//! the build number of the qore library
/** @deprecated always assigned to 0 - no longer relevant with git
 */
DLLEXPORT extern int qore_build_number;

//! the build target machine word size in bits (32 or 64 normally)
DLLEXPORT extern int qore_target_bits;

//! the git hash of the sources
DLLEXPORT extern const char* qore_git_hash;

//! the build target Operating System name
DLLEXPORT extern const char* qore_target_os;

//! the build target machine architecture name
DLLEXPORT extern const char* qore_target_arch;

//! the qore module directory
DLLEXPORT extern const char* qore_module_dir;

//! the qore user module directory
DLLEXPORT extern const char* qore_user_module_dir;

//! the qore version-specific module directory
DLLEXPORT extern const char* qore_module_ver_dir;

//! the qore version-specific user module directory
DLLEXPORT extern const char* qore_user_module_ver_dir;

//! the c++ compiler used to build qore
DLLEXPORT extern const char* qore_cplusplus_compiler;

//! the compiler flags used to build qore
DLLEXPORT extern const char* qore_cflags;

//! the linker flags used to link qore
DLLEXPORT extern const char* qore_ldflags;

//! information about the build host
DLLEXPORT extern const char* qore_build_host;

//! information about the MPFR library used by the qore library
/** this pointer is null until after qore_init() has been called
 */
DLLEXPORT extern const char* qore_mpfr_info;

//! if the qore library includes debugging or not
DLLEXPORT bool qore_has_debug();

//! the recommended minimum module api major number to use
DLLEXPORT extern int qore_min_mod_api_major;

//! the recommended minimum module api minor number to use
DLLEXPORT extern int qore_min_mod_api_minor;

//! a string giving information about the MPFR library used by the qore library
DLLEXPORT extern const QoreStringMaker mpfrInfo;

#define QLO_NONE                             0   //!< no options (default)
#define QLO_DISABLE_SIGNAL_HANDLING    (1 << 0)  //!< disable qore signal handling entirely
#define QLO_DISABLE_OPENSSL_INIT       (1 << 1)  //!< do not initialize the openssl library (= is initialized before the qore library is initialized)
#define QLO_DISABLE_OPENSSL_CLEANUP    (1 << 2)  //!< do not perform cleanup on the openssl library (= is cleaned up manually)
#define QLO_DISABLE_GARBAGE_COLLECTION (1 << 3)  //!< disable garbage collection / recursive object reference detection
#define QLO_DO_NOT_SEED_RNG            (1 << 4)  //!< disable seeding the random number generator when the Qore library is initialized
#define QLO_DISABLE_TLS_13             (1 << 5)  //!< disable TLS v1.3 (may be set at runtime with qore_set_library_options())
#define QLO_MINIMUM_TLS_13             (1 << 6)  //!< minimum TLS v1.3; overrides QLO_DISABLE_TLS_13 (may be set at runtime with qore_set_library_options())
#define QLO_DISABLE_HTTP2              (1 << 7)  //!< disable HTTP/2 support globally (may be set at runtime with qore_set_library_options())

#define QLO_RUNTIME_OPTS (QLO_DISABLE_TLS_13|QLO_DISABLE_HTTP2)

//! do not perform any initialization or cleanup of the openssl library (= is performed outside of the qore library)
#define QLO_DISABLE_OPENSSL_INIT_CLEANUP (QLO_DISABLE_OPENSSL_INIT|QLO_DISABLE_OPENSSL_CLEANUP)

//! mask of qore library init options that affect qore library cleanup (ie settable with qore_set_library_cleanup_options())
#define QLO_CLEANUP_MASK (QLO_DISABLE_OPENSSL_CLEANUP)

//! initializes the Qore library
/** @param license the license that the library will be used under; note that if the license type is QL_LGPL or
    QL_MIT, then modules tagged with QL_GPL cannot be loaded
    @param default_encoding the default character encoding for the library, if 0 then the environment variables
    QORE_CHARSET and LANG will be processed, in that order, to determine the default character encoding.  If no
    character encoding can be determined from either of these environment variables, UTF-8 will be used as the default
    @param show_module_errors if true then any errors loading qore modules will be output to stdout
    @param init_options a binary "or" sum of the qore library options

    @note The openssl library is also initialized in this function
    @note Missing standard file descriptors (0, 1, and 2) are opened on the null device before
    other initialization; existing descriptors and their flags are preserved. Failure to repair a
    descriptor terminates the process with status 1. Embedders must call this function before other
    file operations can occupy missing standard descriptors, and must serialize initialization
    against descriptor changes in other threads or signal handlers. This does not repair descriptors
    subsequently closed by the application.
    @note This function can only be called once and must be called before any other qore facilities are used
    @note The license value must be QL_LGPL or QL_MIT unless the program using Qore is a GPL program, in which case
    QL_GPL may be used (the default)

    @see qore_cleanup()
*/
DLLEXPORT void qore_init(qore_license_t license = QL_GPL, const char* default_encoding = 0,
        bool show_module_errors = false, int init_options = QLO_NONE);

//! frees all memory allocated by the library
/** @note The openssl library is cleaned up as well
    @note This function can only be called once and should be called when a program using the Qore library terminates
    @note The data of a Program that is still registered (one that still has a reference) once the modules have been
    deleted (ex: a Program that a module keeps in an object with static storage duration) is cleared here, so its
    objects are destroyed and their destructors run while the library can still run Qore code (but cannot start
    threads: \c THREAD-CREATION-FAILURE is raised then); the Program itself is freed once its owner has released it
    and nothing else depends on it, and no
    Qore code can be run after this function returns
    @note A Program whose last reference was already released with QoreProgram::deref() without an exception sink,
    without being cleared, is not cleared or freed here: its data's destructors do not run, and it stays allocated
    (see QoreProgram::deref())
    @note If the module cleanup stopped waiting for work that it handed over to other threads (once the grace period
    after its deadline had passed, see qore_set_module_cleanup_handover_grace()), or a Program was left to a
    foreign thread, this function leaves the library allocated, as those threads can still run in it, and
    qore_cleanup_left_library() returns true; the process must then end without running the static destructors of the
    library under those threads: call qore_fork_child_quick_exit() with the exit status right after this function,
    which ends the process with \c _exit() in that case (and returns otherwise)

    @see qore_init()
*/
DLLEXPORT void qore_cleanup();

//! returns the current library options
/** this function could be checked, for example, if performing external openssl cleanup, if a module has set
    QLO_DISABLE_OPENSSL_CLEANUP, for example, indicating that the openssl library has already been cleaned up, meaning
    that the cleanup should also not be performed externally.
*/
DLLEXPORT int qore_get_library_init_options();

//! the given options will be combined with binary or to the library init options
/** only options that affect library cleanup are settable; returns the new library init option mask
*/
DLLEXPORT int qore_set_library_cleanup_options(int options);

//! defined for qore_set_module_cleanup_timeout(), qore_get_module_cleanup_timeout() and
//! QORE_DEFAULT_MODULE_CLEANUP_TIMEOUT_MS (#7027)
#define _QORE_HAS_MODULE_CLEANUP_TIMEOUT 1

//! the default deadline of the module cleanup at the end of the process, in milliseconds
#define QORE_DEFAULT_MODULE_CLEANUP_TIMEOUT_MS 5000

//! sets the deadline of the module cleanup at the end of the process, in milliseconds from its start
/** The asynchronous I/O operations that the module cleanup submits are waited for until the deadline; then they are
    canceled.  Takes precedence over the \c QORE_MODULE_CLEANUP_TIMEOUT environment variable; must be called before the
    end of the process starts (qore_cleanup())

    @param timeout_ms the deadline in milliseconds; 0 cancels such operations at once

    @return 0 for success, -1 if \a timeout_ms is negative (the deadline is not changed)

    @since %Qore 3.0
*/
DLLEXPORT int qore_set_module_cleanup_timeout(int64 timeout_ms);

//! returns the deadline of the module cleanup at the end of the process, in milliseconds
/** @see qore_set_module_cleanup_timeout()

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_get_module_cleanup_timeout();

//! defined for qore_set_module_cleanup_handover_grace(), qore_get_module_cleanup_handover_grace(),
//! qore_cleanup_left_library() and QORE_DEFAULT_MODULE_CLEANUP_HANDOVER_GRACE_MS (qore#7239)
#define _QORE_HAS_MODULE_CLEANUP_HANDOVER_GRACE 1

//! defined when every user function body (closures and plain functions) runs with its own Program's call program
//! context (qore_get_call_program_context()) in every execution mode, as a method runs with its class's (since qore
//! 3.0; qore#7394)
#define _QORE_HAS_FUNCTION_OWN_CALL_PROGRAM_CONTEXT 1

//! defined for the C++ API of the objects shared by every Program of the process in qore/QoreSharedObject.h:
//! qore_caller_creates_shared_objects(), qore_caller_can_share_objects(), qore_share_object(),
//! qore_object_is_shared(), qore_check_shared_object_change(), qore_check_shared_object_callback() and
//! qore_update_shared_object() (qore#7669)
#define _QORE_HAS_SHARED_OBJECT_API 1

//! defined when QoreClass::setReleasePrivateDataAfterDestructors() is available: the private data of a builtin class
//! without a destructor can stay with an object until all the destructors of the object have run (since %Qore 3.0;
//! qore#8753)
#define _QORE_HAS_RELEASE_PRIVATE_DATA_AFTER_DESTRUCTORS 1

//! defined when QoreClass::setConstructorRunsBaseClassConstructors() and QoreObject::execBaseClassConstructors() are
//! available: the builtin constructor of a class can run the constructors of its base classes itself, with arguments
//! (since %Qore 3.0; qore#8874)
#define _QORE_HAS_BUILTIN_BASE_CLASS_CONSTRUCTOR_ARGS 1

//! the least default grace period of the work that the module cleanup hands over to other threads, in milliseconds
#define QORE_DEFAULT_MODULE_CLEANUP_HANDOVER_GRACE_MS 5000

//! sets the time that the module cleanup waits after its deadline for the work handed over to other threads
/** Work of the module cleanup that hands itself over to another thread (Qore::AsyncIoController::holdModuleCleanupWork())
    is waited for until this time after the deadline of the cleanup (qore_set_module_cleanup_timeout()); then the
    cleanup writes a warning that names it, no longer waits for it, and leaves the modules and their Programs as they
    are.  Takes precedence over the \c QORE_MODULE_CLEANUP_HANDOVER_GRACE environment variable; must be called before
    the end of the process starts (qore_cleanup())

    @param grace_ms the time in milliseconds; the default is the deadline of the cleanup, but at least
    \c QORE_DEFAULT_MODULE_CLEANUP_HANDOVER_GRACE_MS

    @return 0 for success, -1 if \a grace_ms is negative (the time is not changed)

    @since %Qore 3.0
*/
DLLEXPORT int qore_set_module_cleanup_handover_grace(int64 grace_ms);

//! returns the time that the module cleanup waits after its deadline for the work handed over to other threads, in
//! milliseconds
/** @see qore_set_module_cleanup_handover_grace()

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_get_module_cleanup_handover_grace();

//! returns true if qore_cleanup() left the library allocated because the module cleanup stopped waiting for work
//! handed over to other threads or a Program was left to a foreign thread
/** Those threads can still run in the library: the process must then end without running the
    static destructors of the library under them, for example with qore_fork_child_quick_exit(), which does so in this
    case (see qore_cleanup())

    @since %Qore 3.0
*/
DLLEXPORT bool qore_cleanup_left_library();

//! returns true if all the bits set in the argument are also set in the qore library init option variable
DLLEXPORT bool qore_check_option(int opt);

//! set library options at runtime
/** @param opts options to set must be in QLO_RUNTIME_OPTS

    @return the options set (opts & QLO_RUNTIME_OPTS)
*/
DLLEXPORT int qore_set_library_options(int opts);

//! returns library options
/** @return library options
*/
DLLEXPORT int qore_get_library_options();

#include <qore/support.h>

// include private definitions if compiling the library
#ifdef _QORE_LIB_INTERN
#include "qore/intern/QoreLibIntern.h"
#endif

#endif  // _QORE_QORE_H
