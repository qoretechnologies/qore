/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  SystemEnvironment.h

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

#ifndef _QORE_SYSTEMENVIRONMENT_H

#define _QORE_SYSTEMENVIRONMENT_H

#include <qore/common.h>

#include <cstddef>
#include <string>

class QoreString;
class QoreStringNode;

//! class used to safely read and change the process environment from several threads
/** The C library's environment functions (\c getenv(), \c setenv(), \c unsetenv(), \c putenv()) and the \c environ
    array cannot be used safely from several threads at once while one of them changes the environment:
    \c setenv() may free the value it replaces (musl's does) and may reallocate the \c environ array (every C
    library), so a thread reading the environment at the same time can read freed memory, and two threads changing
    it at the same time can free the same memory twice.

    %Qore therefore serializes every access to the process environment that it makes with process-wide
    read-write locks, on all platforms: reads hold them shared, so they run in parallel, and changes hold them
    exclusively.  This class reads and changes the environment under these locks; code that uses the environment in
    a module must use the same locks:
    - to read a variable: isSet(), get(), getAsStringNode() or QoreEnvironmentValue
    - to change a variable: set() or unset()
    - to read and change several variables atomically: AtomicEnvironmentSetter, which holds the locks exclusively for
      its lifetime
    - to read the environment with the C library directly (for example to iterate \c environ, to pass \c environ to
      \c posix_spawn() or \c execve(), or to call a third-party function that reads the environment): hold a
      QoreEnvironmentReadLock

    A thread may nest these calls: a thread that holds the locks, shared or exclusively, can call any of them again,
    except that a thread holding a QoreEnvironmentReadLock cannot change the environment: set() and unset() then
    return -1 with \c errno \c EDEADLK, as do the AtomicEnvironmentSetter functions that change the environment,
    since the thread cannot wait for the exclusive lock while it holds the lock itself.

    Before \c fork(), whoever calls it, the library waits until no other thread is changing the environment or
    copying a variable (SystemEnvironment, QoreEnvironmentValue, AtomicEnvironmentSetter), so the child gets a
    consistent copy of the environment, and the child starts with the locks released, whatever other threads held
    them.  \c fork() does not wait for the holders of a QoreEnvironmentReadLock, which can call libraries that wait
    for locks that \c fork() holds (on macOS, \c fork() holds the lock of the dynamic linker while the fork
    handlers run, and \c dlopen() and \c dlclose() wait for it).  Code that creates a child process with \c fork()
    therefore does not need to hold a lock; it must not call \c fork() inside an AtomicEnvironmentSetter.  A process
    created with \c posix_spawn(), which runs no fork handlers, gets the environment that the caller passes, so the
    caller holds a QoreEnvironmentReadLock while it passes \c environ.

    @note Only code that takes the lock is serialized with %Qore: native code that reads or changes the environment
    without it, for example a third-party library calling \c getenv() or \c setenv() internally, or a language
    runtime embedded in a module, is not covered.  Such code must not change the environment while other threads may
    use it, and reads it at its own risk while %Qore code may change it.

    There is only one of these objects; the constructor and destructor are not exported in the public interface of
    the library and therefore can only be instantiated internally anyway.

    @see AtomicEnvironmentSetter
    @see QoreEnvironmentReadLock
    @see QoreEnvironmentValue
 */
class SystemEnvironment {
    friend class qore_system_environment_ops;
    friend class AtomicEnvironmentSetter;

private:
    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL SystemEnvironment(const SystemEnvironment&);

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL SystemEnvironment& operator=(const SystemEnvironment&);

protected:






public:
    DLLLOCAL SystemEnvironment();
    DLLLOCAL ~SystemEnvironment();

    //! sets the given environment variable to the value passed, respecting the overwrite flag
    /**
        @param name the name of the environment variable to set
        @param value the value of the environment variable
        @param overwrite the overwrite flag

        @return 0 for OK, -1 for error (with \c errno set); \c errno is \c EDEADLK if the current thread holds the
        environment lock shared only (a QoreEnvironmentReadLock)
     */
    DLLEXPORT static int set(const char* name, const char* value, bool overwrite = 1);

    //! returns the value of the environment variable as a new QoreString object, 0 if not present, caller owns the pointer returned
    /**
        @param name the name of the environment variable
        @return a QoreString pointer (or 0 if the variable does not exist), caller owns the pointer returned
     */
    DLLEXPORT static QoreString* get(const char* name);

    //! returns the value of the environment variable as a new QoreStringNode object, 0 if not present, caller owns the reference count of the pointer returned
    /**
        @param name the name of the environment variable
        @return a QoreStringNode pointer (or 0 if the variable does not exist), caller owns the reference count of the pointer returned
     */
    DLLEXPORT static QoreStringNode* getAsStringNode(const char* name);

    //! appends the value of the given environment variable to a QoreString, returns 0 for OK, -1 for not found
    /**
        @param name the name of the environment variable
        @param str a reference to a QoreString object where the value will be concatenated if the environment variable exists
        @return 0 for OK (environment variable found and value concatenated to string), or -1 for not found
     */
    DLLEXPORT static int get(const char* name, QoreString& str);

    //! unsets the given environment variable
    /**
        @param name the name of the environment variable to unset

        @return 0 for OK, -1 for error (with \c errno set); \c errno is \c EDEADLK if the current thread holds the
        environment lock shared only (a QoreEnvironmentReadLock)
     */
    DLLEXPORT static int unset(const char* name);

    //! returns true if the environment variable exists and has a value, false if not
    /**
        @param name the name of the environment variable to check
        @return true if the environment variable exists and has a value, false if not
     */
    DLLEXPORT static bool valueExists(const char* name); // true if exists and is not empty

    //! returns true if the environment variable is set, even if its value is empty
    /** The variable is looked up under the environment lock held shared; no memory is allocated.

        @param name the name of the environment variable to check

        @return true if the environment variable is set, false if not

        @since %Qore 3.0
     */
    DLLEXPORT static bool isSet(const char* name);
};

DLLEXPORT extern SystemEnvironment SysEnv;

//! holds the process environment locks exclusively for its lifetime to read and change the environment atomically; can only be used on the stack
/** While the object exists, no other thread can read or change the environment through %Qore's API, so several
    variables can be read and changed atomically.  The calling thread can also call SystemEnvironment functions, and
    it can change the environment with the C library directly (\c setenv(), \c unsetenv()).

    Keep the object only as long as necessary: every other thread that reads or changes the environment waits until
    it is destroyed, and so does \c fork(), whoever calls it.  While it exists, only read and change the environment:
    do not call code that can wait for other threads or load or unload libraries (\c dlopen(), \c dlclose()), and
    do not call \c fork().  Created by a thread that holds a QoreEnvironmentReadLock, the object holds the lock only
    shared (the thread cannot wait for the exclusive lock while it holds the lock itself): set() and unset() then
    return -1 with \c errno \c EDEADLK.

    @par Example:
    @code{.cpp}
// make two variables change together
{
    AtomicEnvironmentSetter aes;
    aes.set("APP_HOST", host);
    aes.set("APP_PORT", port);
}
    @endcode

    @see SystemEnvironment
    @see QoreEnvironmentReadLock
 */
class AtomicEnvironmentSetter {
private:
    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL AtomicEnvironmentSetter(const AtomicEnvironmentSetter&);

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL AtomicEnvironmentSetter& operator=(const AtomicEnvironmentSetter&);

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL void* operator new(size_t); // not implemented, make sure it is not new'ed

public:
    //! acquires the environment locks exclusively
    DLLEXPORT AtomicEnvironmentSetter();

    //! releases the environment locks
    DLLEXPORT ~AtomicEnvironmentSetter();

    //! sets the given environment variable to the value passed, respecting the overwrite flag
    /**
        @param name the name of the environment variable to set
        @param value the value of the environment variable
        @param overwrite the overwrite flag

        @return 0 for OK, -1 for error (with \c errno set); \c errno is \c EDEADLK if the object holds the
        environment lock only shared, because the thread that created it holds a QoreEnvironmentReadLock
     */
    DLLEXPORT int set(const char* name, const char* value, bool overwrite = 1);

    //! returns the value of the environment variable as a new QoreString object, 0 if not present, caller owns the pointer returned
    /**
        @param name the name of the environment variable
        @return a QoreString pointer (or 0 if the variable does not exist), caller owns the pointer returned
     */
    DLLEXPORT QoreString* get(const char* name);

    //! returns the value of the environment variable as a new QoreStringNode object, 0 if not present, caller owns the reference count of the pointer returned
    /**
        @param name the name of the environment variable
        @return a QoreStringNode pointer (or 0 if the variable does not exist), caller owns the reference count of the pointer returned
     */
    DLLEXPORT QoreStringNode* getAsStringNode(const char* name);

    //! appends the value of the given environment variable to a QoreString, returns 0 for OK, -1 for not found
    /**
        @param name the name of the environment variable
        @param str a reference to a QoreString object where the value will be concatenated if the environment variable exists
        @return 0 for OK (environment variable found and value concatenated to string), or -1 for not found
     */
    DLLEXPORT int get(const char* name, QoreString& str);

    //! unsets the given environment variable
    /**
        @param name the name of the environment variable to unset

        @return 0 for OK, -1 for error (with \c errno set); \c errno is \c EDEADLK if the object holds the
        environment lock only shared, because the thread that created it holds a QoreEnvironmentReadLock
     */
    DLLEXPORT int unset(const char* name);

    //! returns true if the environment variable exists and has a value, false if not
    /**
        @param name the name of the environment variable to check
        @return true if the environment variable exists and has a value, false if not
     */
    DLLEXPORT bool valueExists(const char* name); // true if exists and is not empty
};

//! holds the process environment change lock shared (for reading) for its lifetime; can only be used on the stack
/** While the object exists, the environment cannot be changed through %Qore's API, so the \c environ array and the
    strings that \c getenv() returns stay valid and unchanged, while other threads can still read the environment.
    Use it to read the environment with the C library directly, for example to iterate \c environ, to pass
    \c environ to \c posix_spawn() or \c execve(), or to call a third-party function that reads the environment.

    The object can be held across calls that take a long time, wait for other threads or load or unload libraries
    (a third-party library that reads the environment and calls \c dlopen() or \c dlclose(), as c-ares does on
    macOS when it creates a channel): \c fork() does not wait for it, and reading a variable through SystemEnvironment
    or QoreEnvironmentValue in another thread does not wait for it either; only changes to the environment do.

    Rules:
    - do not keep the object longer than necessary: changes to the environment wait until it is destroyed
    - do not change the environment while holding it: SystemEnvironment::set(), SystemEnvironment::unset() and the
      functions of an AtomicEnvironmentSetter that change the environment return -1 with \c errno \c EDEADLK;
      reading it through SystemEnvironment, QoreEnvironmentValue or another QoreEnvironmentReadLock is allowed
    - do not wait while holding it for a thread that may be changing the environment
    - pointers into the environment are valid only while the object exists; copy what is needed

    @par Example:
    @code{.cpp}
// pass a consistent copy of the environment to a child process
{
    QoreEnvironmentReadLock env_lock;
    rc = posix_spawn(&pid, path, &actions, &attr, argv, environ);
}
    @endcode

    @see SystemEnvironment
    @see AtomicEnvironmentSetter

    @since %Qore 3.0
 */
class QoreEnvironmentReadLock {
public:
    //! acquires the environment change lock shared
    DLLEXPORT QoreEnvironmentReadLock();

    //! releases the environment change lock
    DLLEXPORT ~QoreEnvironmentReadLock();

    QoreEnvironmentReadLock(const QoreEnvironmentReadLock&) = delete;
    QoreEnvironmentReadLock& operator=(const QoreEnvironmentReadLock&) = delete;
    void* operator new(size_t) = delete;
};

//! a copy of the value of an environment variable, read under the process environment lock
/** The value is copied when the object is created, so it stays valid however the environment changes afterwards;
    use it instead of \c getenv(), whose result can be freed by a concurrent change to the environment.

    @par Example:
    @code{.cpp}
QoreEnvironmentValue threads("APP_THREADS");
int n = threads ? atoi(threads.c_str()) : 4;
    @endcode

    @see SystemEnvironment

    @since %Qore 3.0
 */
class QoreEnvironmentValue {
public:
    //! reads the given environment variable and keeps a copy of its value
    /** @param name the name of the environment variable
     */
    DLLEXPORT explicit QoreEnvironmentValue(const char* name);

    //! returns true if the variable was set when this object was created
    explicit operator bool() const {
        return is_set;
    }

    //! returns true if the variable was set when this object was created
    bool isSet() const {
        return is_set;
    }

    //! returns the value, or nullptr if the variable was not set; the pointer is valid while the object exists
    const char* c_str() const {
        return is_set ? value.c_str() : nullptr;
    }

    //! returns the value; empty if the variable was not set
    const std::string& str() const {
        return value;
    }

private:
    std::string value;
    bool is_set = false;
};

class QoreHashNode;

//! returns the read-only copy of the environment of the process that the library made when it was initialized
/** The copy holds the environment as it was when qore_init() initialized the library: before any module is loaded
    and before any %Qore code runs, so code that changes the environment later (\c setenv(), \c unsetenv(), also a
    module or %Qore code) does not change it.  In the \c qore program, in executables built by \c qcc and in an
    application that initializes the library first in \c main(), it is the environment that the process was started
    with, as far as no native code that ran before (a static initializer of the program or of a library loaded with
    it) changed it; an application that changes the environment before it calls qore_init() decides what the copy
    holds.

    Use it for settings that must not be changeable by code that runs after the library was initialized, for example
    security-relevant settings of a binary module that are read from the environment; use SystemEnvironment or
    QoreEnvironmentValue for the current environment.  It is available on every platform, including those where the
    environment of the process at startup cannot be read otherwise.

    The hash maps each variable name to its value (<tt>hash<string, string></tt>), with the bytes of the environment
    tagged with the default character encoding of the library (as in \c ENV); a name that the environment held more
    than once has the value of its first entry, which \c getenv() returns, and an entry without \c '=' is left out.

    The copy is made once and never changed: it can be read from any thread without a lock.  The library owns it: the
    caller must not change it or release its reference; it may take a reference of its own (QoreHashNode::ref()) or a
    copy (QoreHashNode::copy()), which it then releases.  The pointer is valid until qore_cleanup() releases the
    copy; before qore_init() and after qore_cleanup(), the function returns \c nullptr.

    @return the read-only copy of the environment at library initialization, owned by the library, or \c nullptr if
    the library is not initialized

    @par Example:
    @code{.cpp}
// the administrator's setting, as it was when the process started
std::string allow;
if (qore_get_startup_environment_value("APP_ALLOWED_CLASSES", allow)) {
    applyAllowList(allow);
}
    @endcode

    @note \c Qore::get_startup_environment() returns a copy of it to %Qore code

    @see qore_get_startup_environment_value()

    @since %Qore 3.0
*/
DLLEXPORT const QoreHashNode* qore_get_startup_environment();

//! copies the value of a variable of the read-only copy of the environment that the library made at initialization
/** See qore_get_startup_environment() for what the copy holds; the value is read without a lock.

    @param name the name of the variable
    @param value receives the bytes of the value if the variable was set; unchanged otherwise

    @return true if the variable was set (also to an empty value) in the environment at library initialization,
    false if not, or if the library is not initialized or \a name is \c nullptr

    @since %Qore 3.0
*/
DLLEXPORT bool qore_get_startup_environment_value(const char* name, std::string& value);

//! defined if qore_get_startup_environment() and qore_get_startup_environment_value() are available (qore#8215)
#define _QORE_HAS_STARTUP_ENVIRONMENT 1

#endif
