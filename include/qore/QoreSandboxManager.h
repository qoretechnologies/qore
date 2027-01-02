/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxManager.h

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

#ifndef _QORE_QORE_SANDBOX_MANAGER_H
#define _QORE_QORE_SANDBOX_MANAGER_H

/** @file QoreSandboxManager.h
    Defines security and sandboxing classes for controlled code execution
*/

#include <qore/common.h>
#include <qore/AbstractPrivateData.h>

#include <sys/socket.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>
#include <utility>

// Forward declarations
class ExceptionSink;
class QoreString;
class QoreHashNode;
class QoreProgram;
class QoreSandboxManager;
class ResolvedCallReferenceNode;
class QoreSandboxMemoryAccount;

//! The kinds of access that a sandbox refuses; see qore_raise_access_refusal()
/** @since %Qore 3.0
*/
enum class QoreAccessKind : unsigned char {
    //! \c FILESYSTEM-ACCESS-DENIED
    Filesystem = 0,
    //! \c NETWORK-ACCESS-DENIED
    Network = 1,
    //! \c PROCESS-ACCESS-DENIED
    Process = 2,
    //! \c DATASOURCE-ACCESS-DENIED
    Datasource = 3,
};

//! defined if QoreAccessKind, qore_raise_access_refusal(), qore_raise_access_refusal_errno(),
//! qore_count_access_refusal(), QoreAccessProbe, QoreAccessDeciderHelper and QoreSandboxManager::getAccessRefusals() are
//! available
/** @since %Qore 3.0
*/
#define _QORE_HAS_ACCESS_REFUSALS 1

//! Refuses an access to code that a sandbox governs: counts the refusal and raises its exception
/** Every refusal of an access to a file, an address, a process or a datasource must be raised with this function:
    the host reads the numbers with SandboxManager::getAccessRefusals() and SandboxManager::getThreadAccessRefusals().
    A refusal is counted because it is raised here, never because of the text of its error code, which a program can
    choose for its own exceptions.  Code that passes on the exception of a refusal, also with another text, raises it
    with ExceptionSink::raiseException(), so that it is counted once.

    It is counted once for each sandbox that governs the calling code, also for those of the calls that enclose it, for
    the sandbox whose check method made the decision, and once for the calling thread.  On the async I/O thread, it is
    counted for the thread that submitted the operation instead.  No refusal is counted for the sink of a
    @ref QoreAccessProbe.

    @param xsink the exception is raised here, also if it holds one already; nullptr = the refusal is only counted (for
    code that reports it in another way, such as with an error number)
    @param kind the kind of access, which gives the code of the exception
    @param fmt the format of the description, as for ExceptionSink::raiseException()

    @return always nullptr, as ExceptionSink::raiseException()

    @since %Qore 3.0
*/
DLLEXPORT AbstractQoreNode* qore_raise_access_refusal(ExceptionSink* xsink, QoreAccessKind kind, const char* fmt, ...)
    QORE_PRINTF_FORMAT(3, 4);

//! As qore_raise_access_refusal() for an error of the system, as ExceptionSink::raiseErrnoException()
/** @since %Qore 3.0
*/
DLLEXPORT AbstractQoreNode* qore_raise_access_refusal_errno(ExceptionSink* xsink, QoreAccessKind kind, int en,
    const char* fmt, ...) QORE_PRINTF_FORMAT(4, 5);

//! Counts a refusal whose exception other code raises; see qore_raise_access_refusal()
/** @since %Qore 3.0
*/
DLLEXPORT void qore_count_access_refusal(QoreAccessKind kind);

//! Asks a policy with an exception sink of its own whose refusals are not counted, while the object exists
/** For code that asks if an access is allowed and does something else if it is not, or that raises the refusal again
    with a text of its own: refusals raised in the given sink are not counted (see qore_raise_access_refusal()).
    Refusals in any other sink are, also those of code that runs meanwhile.  To be created and destroyed on one
    thread, the last one first

    @since %Qore 3.0
*/
class QoreAccessProbe {
public:
    DLLEXPORT explicit QoreAccessProbe(ExceptionSink& xsink);

    DLLEXPORT ~QoreAccessProbe();

    QoreAccessProbe(const QoreAccessProbe&) = delete;
    QoreAccessProbe& operator=(const QoreAccessProbe&) = delete;

    //! Returns true if a refusal was raised in the sink since the object was created
    DLLEXPORT bool isRefused() const;

private:
    friend struct QoreAccessProbeOps;

    const ExceptionSink* xsink;
    QoreAccessProbe* prev;
    bool refused = false;
};

//! Names the sandbox whose policy is asked, while the object exists: a refusal counts for it, too
/** Needed only where a sandbox that does not govern the calling code decides, such as that of the code that created an
    object which other code uses, and the refusal is not raised in a check method of the sandbox, which does this
    itself; see qore_raise_access_refusal().  To be created and destroyed on one thread, the last one first

    @since %Qore 3.0
*/
class QoreAccessDeciderHelper {
public:
    //! \a sm must exist as long as the object
    DLLEXPORT explicit QoreAccessDeciderHelper(QoreSandboxManager& sm);

    DLLEXPORT ~QoreAccessDeciderHelper();

    QoreAccessDeciderHelper(const QoreAccessDeciderHelper&) = delete;
    QoreAccessDeciderHelper& operator=(const QoreAccessDeciderHelper&) = delete;

private:
    QoreSandboxManager* prev;
};

//! @defgroup sandbox_fs_access_modes Filesystem Access Mode Constants
//! Constants for specifying filesystem access modes in sandboxing
//@{
//! Read access to files
#define QSEC_READ    (1 << 0)
//! Write access to files
#define QSEC_WRITE   (1 << 1)
//! Execute access to files
#define QSEC_EXECUTE (1 << 2)
//! Delete access to files
#define QSEC_DELETE  (1 << 3)
//! Create new files
#define QSEC_CREATE  (1 << 4)
//! All filesystem access modes
#define QSEC_ALL     (QSEC_READ|QSEC_WRITE|QSEC_EXECUTE|QSEC_DELETE|QSEC_CREATE)
//@}

//! @defgroup sandbox_net_protocol_modes Network Protocol Constants
//! Constants for specifying network protocols in sandboxing
//@{
//! TCP protocol
#define QSEC_NET_TCP   (1 << 0)
//! UDP protocol
#define QSEC_NET_UDP   (1 << 1)
//! Unix domain sockets
#define QSEC_NET_UNIX  (1 << 2)
//! All network protocols
#define QSEC_NET_ALL   (QSEC_NET_TCP|QSEC_NET_UDP|QSEC_NET_UNIX)
//@}

//! Manages filesystem access restrictions for sandboxed programs
/** The QoreFilesystemSecurityManager class provides fine-grained control over
    which filesystem paths a sandboxed program can access. It supports:

    - Allow/deny lists with path patterns
    - Sandbox root directories (chroot-like behavior)
    - Access mode control (read, write, execute, delete, create)
    - Automatic path canonicalization and escape prevention

    @section fsm_security Security Features

    The security manager automatically:
    - Resolves all paths to canonical absolute form using realpath()
    - Follows and validates symlinks to prevent escapes
    - Blocks path traversal attacks (../)
    - Validates paths after environment variable expansion

    @par Example:
    @code{.cpp}
    QoreFilesystemSecurityManager fsm;
    fsm.setSandboxRoot("/home/sandbox", xsink);
    fsm.addAllowedPath("/home/sandbox/data", QSEC_READ | QSEC_WRITE, xsink);
    fsm.addDeniedPath("/home/sandbox/secrets", xsink);
    @endcode

    @section fsm_live_rules Changing the Rules of a Policy in Use

    The rules can be changed while the policy is in use, also while other threads check access against it: a rule
    added to a policy in use governs the next check of every object and thread that the policy governs, including
    objects created before the change; a check that is in progress completes against the rules that it began with.
    Each check applies one consistent set of rules: a change, such as setSandboxRoot(), which replaces the root and
    its rule together, is seen entirely or not at all.  Checks read the rules without taking a lock (see
    @ref QORE_HAVE_SANDBOX_LIVE_RULE_UPDATE).

    A change copies the rule set and publishes the copy, so every method that changes the rules, including
    setDefaultPolicy(), clearSandboxRoot(), reset() and copyFrom(), can throw \c std::bad_alloc if the copy cannot be
    allocated; the rules are then left unchanged.

    @since Qore 3.0
*/
class QoreFilesystemSecurityManager : public AbstractPrivateData {
public:
    //! Creates a new filesystem security manager with default deny policy
    DLLEXPORT QoreFilesystemSecurityManager();

    //! Destroys the filesystem security manager
    DLLEXPORT virtual ~QoreFilesystemSecurityManager();

    //! Adds an allowed path with specific access modes
    /** @param path The filesystem path to allow (will be canonicalized)
        @param mode Bitmask of QSEC_* flags specifying allowed access modes
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)

        @par Example:
        @code{.cpp}
        fsm.addAllowedPath("/data/uploads", QSEC_READ | QSEC_WRITE, xsink);
        @endcode

        @note The path is canonicalized using realpath(). The path must exist
        for canonicalization to succeed, unless it's being created.
    */
    DLLEXPORT int addAllowedPath(const char* path, int mode, ExceptionSink* xsink);

    //! Adds a denied path (takes precedence over allowed paths)
    /** @param path The filesystem path to deny (will be canonicalized)
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)

        @note Denied paths always take precedence over allowed paths.
        This allows for fine-grained "allow all except" patterns.
    */
    DLLEXPORT int addDeniedPath(const char* path, ExceptionSink* xsink);

    //! Sets a sandbox root directory (chroot-like restriction)
    /** All path access will be restricted to within this directory.
        Symlinks pointing outside the sandbox root will be blocked.

        @param path The root directory for the sandbox
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)

        @par Example:
        @code{.cpp}
        fsm.setSandboxRoot("/home/user/sandbox", xsink);
        @endcode

        @note When a sandbox root is set, all allowed paths must be within
        this root, and the root itself is implicitly allowed with QSEC_ALL.

        @note Replacing a root removes the allowed path rule that setting the previous root added, and adds the rule
        for the new one; on failure, the old root and the old rules are unchanged
    */
    DLLEXPORT int setSandboxRoot(const char* path, ExceptionSink* xsink);

    //! Clears the sandbox root directory
    /** Removes the sandbox root and only the allowed path rule that setSandboxRoot() added for it, so that the
        configuration is the one from before the root was set; allowed path rules that were added after the root
        remain.  If an allowed path rule equal to the root's (the same path with QSEC_ALL) was added separately, one
        of the two remains.  Does nothing if no root is set
    */
    DLLEXPORT void clearSandboxRoot();

    //! Sets whether paths not explicitly listed are allowed or denied
    /** @param allow If true, unlisted paths are allowed; if false (default), denied

        @note The default policy is "deny" for maximum security. Setting this
        to "allow" means only explicitly denied paths will be blocked, and files of procfs, which only an allowed path
        on procfs allows.
    */
    DLLEXPORT void setDefaultPolicy(bool allow);

    //! Gets the current default policy
    /** @return true if default is allow, false if default is deny
    */
    DLLEXPORT bool getDefaultPolicy() const;

    //! Returns @ref true if the manager restricts filesystem access
    /** @return @ref true if the default policy denies access, or if there is any allowed or denied path rule;
        @ref false if the default policy allows access and there are no path rules.  The sandbox root of this class is
        a path rule, so it counts too

        @note
        - for the filesystem manager of a composition of sandbox managers, the result is the OR over the members
        - there is no unreadable state in this predicate; callers that obtain the state another way (for example a
          configuration hash with a missing or mistyped key) must treat it as restricting (fail closed)
        - the result is a snapshot of the current configuration: concurrent reconfiguration of a shared manager is
          not synchronized (as for the other readers of the manager)

        @since Qore 3.0
    */
    DLLEXPORT bool isRestricting() const;

    //! Checks if access is allowed for the given path and mode
    /** This is the main enforcement method called from QoreFile, QoreDir, etc.

        @param path The path to check (will be canonicalized)
        @param mode The access mode requested (bitmask of QSEC_* flags)
        @param xsink Exception sink - raises FILESYSTEM-ACCESS-DENIED if denied by policy, or
        SANDBOX-PATH-ERROR if the path cannot be resolved

        @return true if access is allowed, false if denied (exception raised)

        @note This method:
        - Canonicalizes the path (see below)
        - Checks denied paths first (they take precedence)
        - Checks sandbox root containment
        - Checks allowed paths
        - Falls back to default policy

        @note The path does not have to exist; the deepest existing ancestor is resolved with
        realpath() and the remaining components are appended, with \c "." and \c ".." folded, so
        that paths naming files that have not been created yet can be checked.  Symbolic links
        are always resolved before the containment checks, including links whose target does not
        exist.  A path that cannot be resolved for any other reason (for example a component that
        cannot be searched) raises SANDBOX-PATH-ERROR if the policy allows the place where the error is met; this is
        a resolution failure and not an access denial.  The error tells what is there, so that in any other place, or
        if the place is not known, the access is denied as for a path that can be resolved.
    */
    DLLEXPORT bool checkAccess(const char* path, int mode, ExceptionSink* xsink);

    //! Returns the current configuration as a hash
    /** @return A hash containing:
        - \c "sandbox_root": The sandbox root path or NOTHING
        - \c "default_policy": "allow" or "deny"
        - \c "allowed_paths": List of hashes with "path" and "mode" keys
        - \c "denied_paths": List of denied path strings
    */
    DLLEXPORT QoreHashNode* getConfiguration(ExceptionSink* xsink) const;

    //! Creates a copy with the same restrictions (for child programs)
    /** @return A new QoreFilesystemSecurityManager with the same configuration

        @note Child programs can only make restrictions stricter, not looser.
    */
    DLLEXPORT QoreFilesystemSecurityManager* copy() const;

    //! Clears all rules and resets to default state
    DLLEXPORT void reset();

    //! Copies configuration from another security manager
    /** @param other The security manager to copy from

        @note The rules are replaced in one change, but the composition of a manager is copied as well, which may
        only be set before the manager is shared: call this only on a manager that no other thread uses yet
    */
    DLLEXPORT void copyFrom(const QoreFilesystemSecurityManager& other);

private:
    //! Private implementation
    struct qore_fs_security_private* priv;

    friend class QoreSandboxComposition;
    friend class QoreSandboxManager;

    //! Disallow copying via assignment
    QoreFilesystemSecurityManager& operator=(const QoreFilesystemSecurityManager&) = delete;
};

//! Manages network access restrictions for sandboxed programs
/** The QoreNetworkSecurityManager class provides network access control
    for sandboxed programs including:

    - Host pattern matching with wildcards
    - CIDR-based IP range allow/deny lists
    - Port restrictions
    - Built-in private network blocking for SSRF prevention

    @section nsm_security Security Features

    The security manager:
    - Checks IP addresses AFTER DNS resolution to prevent SSRF
    - Supports both IPv4 and IPv6 addresses
    - Can block RFC 1918 private networks and cloud metadata endpoints
    - Prevents DNS rebinding attacks by checking resolved addresses

    @par Example:
    @code{.cpp}
    QoreNetworkSecurityManager nsm;
    nsm.blockPrivateNetworks();
    nsm.addAllowedHost("api.example.com", xsink);
    nsm.addAllowedPort(443, QSEC_NET_TCP);
    @endcode

    @section nsm_live_rules Changing the Rules of a Policy in Use

    The rules can be changed while the policy is in use, also while other threads check connections and binds against
    it: a rule added to a policy in use governs the next check of every socket, network client and other object that
    the policy governs, including objects created before the change; a check that is in progress completes against the
    rules that it began with.  Each check applies one consistent set of rules: the ranges that blockPrivateNetworks()
    or blockLocalhost() add are seen all together or not at all.  Checks read the rules without taking a lock (see
    @ref QORE_HAVE_SANDBOX_LIVE_RULE_UPDATE).

    A change copies the rule set and publishes the copy, so every method that changes the rules, including
    setDefaultPolicy(), addAllowedPort(), addAllowedPortRange(), the presets, reset() and copyFrom(), can throw
    \c std::bad_alloc if the copy cannot be allocated; the rules are then left unchanged.

    @since Qore 3.0
*/
class QoreNetworkSecurityManager : public AbstractPrivateData {
    friend class qore_network_security_manager_ops;
    friend class QoreSandboxManager;
public:
    //! Creates a new network security manager with default deny policy
    DLLEXPORT QoreNetworkSecurityManager();

    //! Destroys the network security manager
    DLLEXPORT virtual ~QoreNetworkSecurityManager();

    //! Adds an allowed hostname pattern
    /** @param pattern Hostname pattern with optional wildcards (e.g., "*.example.com")
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)

        @par Example:
        @code{.cpp}
        nsm.addAllowedHost("api.example.com", xsink);
        nsm.addAllowedHost("*.trusted-domain.org", xsink);
        @endcode

        @note Wildcards only match single domain components.
        "*.example.com" matches "api.example.com" but not "api.sub.example.com".
    */
    DLLEXPORT int addAllowedHost(const char* pattern, ExceptionSink* xsink);

    //! Adds an allowed IP range in CIDR notation
    /** @param cidr IP range in CIDR notation (e.g., "10.0.0.0/8" or "2001:db8::/32")
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)

        @par Example:
        @code{.cpp}
        nsm.addAllowedIPRange("203.0.113.0/24", xsink);   // IPv4
        nsm.addAllowedIPRange("2001:db8::/32", xsink);    // IPv6
        @endcode
    */
    DLLEXPORT int addAllowedIPRange(const char* cidr, ExceptionSink* xsink);

    //! Adds a denied IP range (takes precedence over allowed)
    /** @param cidr IP range in CIDR notation
        @param xsink Exception sink for errors

        @return 0 on success, -1 on error (exception raised)
    */
    DLLEXPORT int addDeniedIPRange(const char* cidr, ExceptionSink* xsink);

    //! Adds an allowed port
    /** @param port Port number to allow (1-65535)
        @param proto Protocol flags (QSEC_NET_TCP, QSEC_NET_UDP, QSEC_NET_ALL)
    */
    DLLEXPORT void addAllowedPort(int port, int proto = QSEC_NET_ALL);

    //! Adds an allowed port range
    /** @param low Lower bound of port range (inclusive)
        @param high Upper bound of port range (inclusive)
        @param proto Protocol flags
    */
    DLLEXPORT void addAllowedPortRange(int low, int high, int proto = QSEC_NET_ALL);

    //! Preset: Blocks every address that is not a public unicast destination
    /** Blocks every IPv4 and IPv6 range that is not a public unicast destination (see
        SandboxManager::blockPrivateNetworks() in the language reference for the list); an IPv6 address that embeds an
        IPv4 address is judged by the IPv4 address

        @note This is essential for SSRF prevention in web applications.
    */
    DLLEXPORT void blockPrivateNetworks();

    //! Preset: Blocks localhost only
    /** Blocks 127.0.0.0/8 and ::1/128
    */
    DLLEXPORT void blockLocalhost();

    //! Preset: Allows only HTTPS connections (port 443)
    DLLEXPORT void allowHTTPSOnly();

    //! Sets default policy for unlisted destinations
    /** @param allow If true, unlisted destinations are allowed; if false (default), denied
    */
    DLLEXPORT void setDefaultPolicy(bool allow);

    //! Gets the current default policy
    DLLEXPORT bool getDefaultPolicy() const;

    //! Sets the default policy for binding and listening, separate from the default policy for connections
    /** @param allow if true, a bind is allowed unless a denied range or a denied port denies it (the allowed IP
        ranges, which describe destinations, do not apply to it); if false, every bind is denied

        Until it is set, the policy for binds of a manager at the enforcement level @ref QSEL_TENANT_ISOLATION is deny,
        and that of a manager at @ref QSEL_CODE_SAFETY follows the rules of connections (see checkBind()).  A wildcard
        bind (\c 0.0.0.0 or <tt>::</tt>) is refused when the rules hold a denied range, unless the bind policy has been
        set to allow explicitly.

        @since Qore 3.0
    */
    DLLEXPORT void setBindDefaultPolicy(bool allow);

    //! Returns the bind default policy that was set, or the default policy for connections if none was set
    /** @note a manager of the enforcement level @ref QSEL_TENANT_ISOLATION denies binds when none was set; see
        QoreSandboxManager::getNetworkBindDefaultPolicy() for the effective value

        @since Qore 3.0
    */
    DLLEXPORT bool getBindDefaultPolicy() const;

    //! Returns true if the bind default policy was set
    DLLEXPORT bool isBindDefaultPolicySet() const;

    //! Returns @ref true if the manager restricts network access
    /** @return @ref true if the default policy denies access, or if there are allowed IP ranges, denied IP ranges
        (blockPrivateNetworks() and blockLocalhost() add denied ranges), or allowed port rules; @ref false otherwise.
        Allowed host patterns alone do not count: with the default policy "allow" they restrict nothing, and with
        "deny" the default policy already counts.  The bind policy is not part of it (a bind policy of deny is
        reported by QoreSandboxManager::networkRestricts(), which knows the enforcement level that decides what an
        unset bind policy means)

        @note
        - for the network manager of a composition of sandbox managers, the result is the OR over the members
        - there is no unreadable state in this predicate; callers that obtain the state another way must treat it as
          restricting (fail closed)
        - the result is a snapshot of the current configuration: concurrent reconfiguration of a shared manager is
          not synchronized (as for the other readers of the manager)

        @since Qore 3.0
    */
    DLLEXPORT bool isRestricting() const;

    //! Checks if a connection is allowed - called AFTER DNS resolution
    /** @param addr The resolved socket address
        @param len Length of the address structure
        @param proto Protocol being used (QSEC_NET_TCP, QSEC_NET_UDP, QSEC_NET_UNIX)
        @param xsink Exception sink - raises NETWORK-ACCESS-DENIED if denied

        @return true if allowed, false if denied (exception raised)

        @note CRITICAL: This method should be called AFTER DNS resolution to
        prevent SSRF attacks where hostnames resolve to internal IP addresses.

        @see checkConnect(const char*, const struct sockaddr*, socklen_t, int, ExceptionSink*) for the rules
    */
    DLLEXPORT bool checkConnect(const struct sockaddr* addr, socklen_t len,
                                int proto, ExceptionSink* xsink);

    //! Checks if a connection to a named host is allowed - called AFTER DNS resolution for each resolved address
    /** @param hostname The host name or address literal that was resolved; may be null
        @param addr The resolved socket address
        @param len Length of the address structure
        @param proto Protocol being used (QSEC_NET_TCP, QSEC_NET_UDP, QSEC_NET_UNIX)
        @param xsink Exception sink - raises NETWORK-ACCESS-DENIED if denied; the message names \a hostname if it is
        given and is no address, and not the address that it was resolved to

        @return true if allowed, false if denied (exception raised)

        The rules are applied in this order:
        - an IPv6 address that embeds an IPv4 address (IPv4-mapped, IPv4-compatible, NAT64 64:%ff9b::/96, 6to4 or
          Teredo) is checked as the IPv4 address it carries (a denied or allowed range also applies to the address as
          given), and an
          unspecified destination address (\c 0.0.0.0 or <tt>::</tt>), which the system connects to the local host, is
          checked as the loopback address
        - a denied IP range containing the address denies the connection, also for an allowed host name, so a host
          name that resolves to a blocked network (DNS rebinding) is denied
        - a port outside the allowed ports for the protocol denies the connection
        - a host name matching an allowed host pattern allows the connection
        - an allowed IP range containing the address allows the connection; if allowed IP ranges are configured, an
          address outside all of them denies the connection
        - otherwise the default policy decides
    */
    DLLEXPORT bool checkConnect(const char* hostname, const struct sockaddr* addr, socklen_t len,
                                int proto, ExceptionSink* xsink);

    //! Checks if binding a local address is allowed
    /** @param addr The address to bind to
        @param len Length of the address structure
        @param proto Protocol being used
        @param xsink Exception sink - raises NETWORK-ACCESS-DENIED if denied

        @return true if allowed, false if denied (exception raised)

        Binding is controlled like a connection to the local address, without host names: an IPv6 address that embeds
        an IPv4 address is checked as the IPv4 address it carries; a denied IP range containing the address denies the
        bind, unless the address is a loopback address (\c 127.0.0.0/8 or <tt>::1</tt>, also as an IPv4-mapped
        address, but not in another form that embeds it), because a socket bound there can only be
        reached from the local host, which is less than a bind on all interfaces exposes (denied ranges still deny
        connections to loopback addresses); a
        specific port outside the allowed ports for the protocol denies the bind (a system-assigned port, port 0, is
        not restricted); an address outside all configured allowed IP ranges denies the bind; otherwise the default
        policy decides.  A wildcard address (\c 0.0.0.0 or <tt>::</tt>) binds all interfaces, so it is allowed by an
        allowed IP range only if the range contains the wildcard address itself (\c 0.0.0.0/0 or <tt>::/0</tt>).

        The rules of a QoreSandboxManager (QoreSandboxManager::network()) apply the enforcement level of that manager:
        at @ref QSEL_TENANT_ISOLATION a bind policy that was not set denies the bind, as
        QoreSandboxManager::checkNetworkBind() does, whoever calls this method (a binary module that checks a listener
        with it gets the answer that the sandbox's own checks give); rules of their own, not owned by a manager, follow
        the rules of connections (see the overload that names the kind of bind).
    */
    DLLEXPORT bool checkBind(const struct sockaddr* addr, socklen_t len,
                             int proto, ExceptionSink* xsink);

    //! What a bind is for, which decides the bind policy that applies to it (qore#9158)
    enum BindKind {
        //! a listener, at an enforcement level where a bind policy that was not set follows the rules of connections
        BK_LISTENER = 0,
        //! a listener, at the enforcement level @ref QSEL_TENANT_ISOLATION: a bind policy that was not set denies
        BK_LISTENER_TENANT = 1,
    };

    //! Checks if binding a local address is allowed, for a given kind of bind
    /** @param addr The address to bind
        @param len Length of the address structure
        @param proto Protocol (QSEC_NET_TCP, QSEC_NET_UDP, QSEC_NET_UNIX)
        @param kind what the bind is for; the rules of a QoreSandboxManager at the enforcement level
        @ref QSEL_TENANT_ISOLATION apply @ref BK_LISTENER_TENANT whatever kind is passed (the stricter of the kind and
        the level of the owner applies, so a caller cannot skip the default of a tenant manager)
        @param xsink Exception sink for error reporting

        @return true if the bind is allowed, false if denied (exception raised)

        @since Qore 3.0
    */
    DLLEXPORT bool checkBind(const struct sockaddr* addr, socklen_t len, int proto, BindKind kind,
                             ExceptionSink* xsink);

    //! Checks if a host name can be allowed before it is resolved
    /** @param hostname The hostname to check
        @param port The port number
        @param proto Protocol being used

        @return false if a connection to @a hostname is denied whatever address it resolves to: the port is not
        allowed for the protocol, or the host name matches no allowed host pattern while no allowed IP range and no
        default allow policy could allow its addresses; true otherwise.  A numeric IPv4 or IPv6 address (as
        \c inet_pton() reads it) is also allowed when an active network fixture lease allows a connection to it with
        @a port and @a proto, as checkConnect() decides; a host name is never allowed by a lease here, as a lease names
        an address: its resolved addresses are compared with the leases by checkConnect().  The other numeric forms
        that a resolver accepts (octal or shortened IPv4 forms such as \c "0177.0.0.1" or \c "127.1", a decimal
        number, an IPv6 zone or brackets) are not numeric addresses here, so a lease never allows them here, which
        fails closed: the address that they resolve to is still checked by checkConnect()

        @note This is a preliminary check. The final check using checkConnect(const char*, const struct sockaddr*,
        socklen_t, int, ExceptionSink*) MUST still be performed on every resolved address.

        @note The host is read up to its first NUL character: a caller that gets the host name from a string that can
        contain one (a Java or Qore string, for example) must refuse such a host name instead of checking it, as the
        check would decide for its prefix

        @note A manager that is the composition of other managers (an intersection) is not checked member by member
        here, unlike by checkConnect(): call this method on each member manager
    */
    DLLEXPORT bool checkHostname(const char* hostname, int port, int proto) const;

    //! Returns true if the host name matches an allowed host pattern
    /** Host names are compared without regard to case and without a trailing dot; \c "*.example.com" matches
        \c "example.com" and a name with a single label before it, such as \c "api.example.com", but not
        \c "api.sub.example.com"; \c "*" matches every host name.
    */
    DLLEXPORT bool isHostAllowed(const char* hostname) const;

    //! Returns the current configuration as a hash
    DLLEXPORT QoreHashNode* getConfiguration(ExceptionSink* xsink) const;

    //! Creates a copy with the same restrictions
    DLLEXPORT QoreNetworkSecurityManager* copy() const;

    //! Clears all rules and resets to default state
    /** Revokes the network fixture leases granted on this manager (also in the copies that share them); the leases of
        another manager that this one shares as its copy are not revoked, only no longer honored by this manager
        (unless the change of the rules that drops them cannot be allocated: then they are revoked, so that this
        manager does not go on honoring them; \c std::bad_alloc is thrown if the change of the rules still cannot be
        made)
    */
    DLLEXPORT void reset();

    //! Copies configuration from another security manager
    /** @param other The security manager to copy from

        Revokes the network fixture leases granted on this manager, as reset() does; this manager then shares the
        active leases of \a other until they end

        @note The rules are replaced in one change, but the composition of a manager is copied as well, which may
        only be set before the manager is shared: call this only on a manager that no other thread uses yet
    */
    DLLEXPORT void copyFrom(const QoreNetworkSecurityManager& other);

private:
    //! Private implementation
    struct qore_net_security_private* priv;

    friend class QoreSandboxComposition;

    //! Disallow copying via assignment
    QoreNetworkSecurityManager& operator=(const QoreNetworkSecurityManager&) = delete;
};

// ---- sandbox enforcement level (QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL): enum ----
//! The enforcement level of a sandbox: what the sandbox keeps apart besides the functional domains of its code
/** See QoreSandboxManager::setEnforcementLevel()

    @since Qore 3.0
*/
enum QoreSandboxEnforcementLevel : int {
    //! Code safety: the sandbox applies its policy, limits and functional-domain checks to the code that it governs,
    //! and nothing more; the code is not isolated from the objects of other code
    QSEL_CODE_SAFETY = 0,
    //! Tenant isolation (the default): as for @ref QSEL_CODE_SAFETY, and the owner rules keep the code that the
    //! sandbox governs from changing or reading the state of objects that its sandbox did not create
    QSEL_TENANT_ISOLATION = 1,
};
// ---- end of sandbox enforcement level: enum ----

//! Unified sandbox manager combining filesystem, network, and resource controls
/** The QoreSandboxManager class provides a unified interface for all
    sandboxing features including:

    - Filesystem access control via QoreFilesystemSecurityManager
    - Network access control via QoreNetworkSecurityManager
    - Resource limits (memory, CPU time, wall time, threads)
    - Safe interruption of sandboxed code

    @par Example:
    @code{.cpp}
    QoreSandboxManager sm;
    sm.filesystem().setSandboxRoot("/sandbox", xsink);
    sm.network().blockPrivateNetworks();
    sm.setMaxThreads(4);

    QoreProgram* pgm = new QoreProgram(PO_NEW_STYLE);
    // reports an error (and sets no manager) if a closed standard descriptor cannot be reopened on the null device
    if (pgm->setSandboxManager(&sm, xsink)) {
        // the exception is in xsink; do not run the Program's code
    }
    @endcode

    @since Qore 3.0
*/
class QoreSandboxManager : public AbstractPrivateData {
    friend class qore_sandbox_manager_ops;
public:
    //! Creates a new sandbox manager with default settings
    DLLEXPORT QoreSandboxManager();

    //! Destroys the sandbox manager
    DLLEXPORT virtual ~QoreSandboxManager();

    //! Gets the filesystem security manager
    /** @return Reference to the filesystem security manager
    */
    DLLEXPORT QoreFilesystemSecurityManager& filesystem();

    //! Gets the filesystem security manager (const version)
    DLLEXPORT const QoreFilesystemSecurityManager& filesystem() const;

    //! Gets the network security manager
    /** @return Reference to the network security manager
    */
    DLLEXPORT QoreNetworkSecurityManager& network();

    //! Gets the network security manager (const version)
    DLLEXPORT const QoreNetworkSecurityManager& network() const;

    //! Sets maximum number of threads
    /** @param count Maximum number of threads (0 = unlimited)

        The limit is the number of threads that code governed by this sandbox may have running at the same time:
        threads started with the \c background operator, \c call_async(), the workers of \c parallel_map() and
        \c parallel_foreach(), and threads that modules start with q_start_thread() on the sandboxed code's
        behalf; these are exactly the threads that inherit this sandbox (see @ref QTF_NO_SANDBOX_INHERIT).  The
        thread that enters the sandboxed Program from outside is not counted, nor are shared threads that run work
        for many callers (for example the workers of a @ref Qore::Thread::ThreadPool "ThreadPool" and the I/O and
        callback threads of an async I/O controller).

        Starting a thread at the limit raises \c THREAD-CREATION-FAILURE in the starting code; a counted thread
        stops counting when it ends.  Lowering the limit does not affect threads that are already running.
    */
    DLLEXPORT void setMaxThreads(int count);

    //! Gets the max threads limit
    DLLEXPORT int getMaxThreads() const;

    //! Sets the isolation domain (tenant) of the sandbox; see SandboxManager::setIsolationDomain()
    /** Only trusted code may set it, only once, and only before the manager governs code (a %Program uses it or it is
        a part of a composite sandbox)

        @param domain the domain; must not be empty
        @param xsink for the exceptions: \c SANDBOX-ACCESS-ERROR (sandboxed caller) or \c SANDBOX-CONFIG-ERROR

        @return 0 for success, -1 if an exception was raised
    */
    DLLEXPORT int setIsolationDomain(const char* domain, ExceptionSink* xsink);

    //! Returns the isolation domain (tenant) of the sandbox, or an empty string if it has none
    /** For a composite sandbox, the domain that its members with a domain have; if they have different domains, the
        mixed value (see qore_isolation_domain_is_mixed()), which is no tenant's domain: such a sandbox belongs to no
        tenant, and nothing that is kept for a tenant may be given to its code
    */
    DLLEXPORT std::string getIsolationDomain() const;


    //! Sets the wall-clock time limit of each call into the sandbox in milliseconds
    /** @param ms the limit in milliseconds; 0 (or a negative value) = unlimited

        A call starts when a thread enters code governed by this sandbox from code it does not govern: when a Program
        with this manager attached becomes current (QoreProgram::run(), QoreProgram::callFunction(), callbacks and
        method calls into the Program) or when code created under this sandbox (objects and call references with
        sandbox provenance) is run from outside it.  A thread that is already running a call of this sandbox does not
        start a new one when it re-enters it.  Work that the call continues on other threads (threads it starts,
        thread pool tasks, async I/O operations) shares the call's deadline.

        When the deadline passes, the threads of the call raise \c SANDBOX-TIMEOUT at their next cancellation point;
        a thread blocked in a cancellable wait wakes at once.  The exception is raised again at every cancellation
        point until the thread leaves the call, and clearing the thread's cancellation request does not clear it.
        Other calls into the same sandbox are not affected.

        Changing the limit affects calls that start afterwards.

        @see design/sandbox-resource-limits.md

        @since Qore 3.0
    */
    DLLEXPORT void setWallTimeLimit(int64 ms);

    //! Gets the wall-clock time limit of each call into the sandbox in milliseconds; 0 = unlimited
    DLLEXPORT int64 getWallTimeLimit() const;

    //! Sets the CPU time limit of each call into the sandbox in milliseconds
    /** @param ms the limit in milliseconds; 0 (or a negative value) = unlimited

        The limit applies to the CPU time used by all threads of a call together (see setWallTimeLimit() for what a
        call is and which threads continue it): the thread that entered the sandbox, threads the call starts, and
        thread pool tasks and async I/O operations that run for it, each from the moment it starts working for the
        call.  Time spent waiting (sleeping, blocked on a lock or on I/O) does not count.

        When the CPU time is used up, the threads of the call raise \c SANDBOX-TIMEOUT at their next cancellation
        point, as with the wall-time limit; the exception names the CPU time limit.  The CPU time is measured by the
        sandbox watchdog at the earliest point it could be used up (the remaining time divided by the number of the
        call's threads, at least 1 ms apart), so the call can exceed its limit by up to about 1 ms per thread plus
        the time to the next cancellation point.

        Where the platform has no per-thread CPU clock (\c pthread_getcpuclockid() or the Mach thread API), a call
        with a CPU time limit fails with \c SANDBOX-ERROR instead of running without it.  Changing the limit affects
        calls that start afterwards.

        @since Qore 3.0
    */
    DLLEXPORT void setCPUTimeLimit(int64 ms);

    //! Gets the CPU time limit of each call into the sandbox in milliseconds; 0 = unlimited
    DLLEXPORT int64 getCPUTimeLimit() const;

    //! Sets the CPU time that each call into the sandbox may use in each period
    /** @param limit_ms the CPU time in milliseconds; 0 (or a negative value) = no such limit
        @param period_ms the length of the periods in milliseconds; at least 1 with a limit

        For a call that runs for a long time, which a limit of its whole CPU time (setCPUTimeLimit()) would end in the
        end: the call may use \a limit_ms of CPU time in each period of \a period_ms.  The first period starts with the
        call, and the time not used in a period is not added to the next one.  The CPU time is measured as for
        setCPUTimeLimit(), and both limits can be set.  A call that exceeds the limit is ended in the same way: its
        threads raise \c SANDBOX-TIMEOUT at their next cancellation point, also after the period has ended.

        Both values are set together.  Values above 4294967295 are set to it.  Changing the limit affects calls that
        start afterwards.

        @see _QORE_HAS_SANDBOX_CPU_PERIOD_LIMIT

        @since Qore 3.0
    */
    DLLEXPORT void setCPUPeriodLimit(int64 limit_ms, int64 period_ms);

    //! Gets the CPU time that each call into the sandbox may use in each period
    /** @param limit_ms set to the CPU time in milliseconds; 0 = no such limit
        @param period_ms set to the length of the periods in milliseconds; 0 = no such limit

        For a composition of sandboxes, each of which limits a call on its own, the values are those of the sandbox that
        allows the smallest share of the time.

        @return true if there is such a limit

        @since Qore 3.0
    */
    DLLEXPORT bool getCPUPeriodLimit(int64& limit_ms, int64& period_ms) const;

    //! Sets the stack size that each call into the sandbox may use, in bytes
    /** @param bytes the limit in bytes; 0 (or a negative value) = unlimited

        The stack is measured from the stack position where the call starts (see setWallTimeLimit() for what a call
        is); a thread that continues the call (a thread it starts, a pool task) measures from where it starts the
        work.  A re-entry into the sandbox does not start a new measurement.  The thread's own stack guard still
        applies: the sandbox limit can only make it tighter.

        Exceeding the limit raises \c STACK-LIMIT-EXCEEDED at the next stack check (every function and method call in
        all execution modes), which bounds recursion in sandboxed code.  Changing the limit affects calls that start
        afterwards.

        @note Only enforced on platforms where %Qore checks the stack (\c QORE_MANAGE_STACK)

        @since Qore 3.0
    */
    DLLEXPORT void setMaxStackSize(int64 bytes);

    //! Gets the stack size that each call into the sandbox may use, in bytes; 0 = unlimited
    DLLEXPORT int64 getMaxStackSize() const;

    //! Sets the memory limit of the sandbox in bytes
    /** @param bytes the limit in bytes; 0 (or a negative value) = unlimited

        The limit applies to the memory held by %Qore values (strings, lists, hashes, objects, binary data, buffers,
        numbers, the entries of queues, channels and tree maps, and memory that modules allocate with q_sb_malloc())
        that code governed by the sandbox created and that are still alive, wherever they are now: data passed out of
        the sandbox stays charged to it until it is freed.  It does not count allocations made inside third-party
        libraries or by the interpreter itself.  With nested sandboxes, the memory is charged to every enclosing
        sandbox call with a memory limit as well.

        A call into the sandbox (see setWallTimeLimit()) charges the memory of the storage it creates if the sandbox
        has a memory limit when the call starts; a change of a non-zero limit takes effect at once.

        When the memory in use exceeds the limit, the thread that exceeded it and the other threads that are running
        calls in the sandbox raise \c SANDBOX-MEMORY-LIMIT, each at its next cancellation point, and again at every
        cancellation point until the memory in use is below the limit (code that catches the exception and frees memory
        can therefore go on).  An allocation never fails because of
        the limit; operations that know the size of a large allocation in advance check it first and raise
        \c SANDBOX-MEMORY-LIMIT instead of allocating.  The limit can be exceeded by at most one operation plus the
        memory that threads have reserved for their allocations (a small part of the limit near the limit).

        @since Qore 3.0
    */
    DLLEXPORT void setMemoryLimit(int64 bytes);

    //! Gets the memory limit of the sandbox in bytes; 0 = unlimited
    DLLEXPORT int64 getMemoryLimit() const;

    //! Returns the memory in bytes currently charged to the sandbox (see setMemoryLimit())
    /** Includes the memory that threads running calls into the sandbox have reserved for their allocations

        @since Qore 3.0
    */
    DLLEXPORT int64 getMemoryUsage() const;

    //! Returns how many times the memory limit of the sandbox refused an allocation or stopped code (see setMemoryLimit())
    /** The number counts each \c SANDBOX-MEMORY-LIMIT exception raised for this sandbox, whether code handled it or not,
        and never decreases; an exception raised for the limit of another sandbox, such as an enclosing one, is not
        counted; code over the limit gets the exception again at each cancellation point, so the number does not say how
        often the limit was exceeded

        @since Qore 3.0
    */
    DLLEXPORT int64 getMemoryRefusals() const;

    //! Returns how many accesses of a kind were refused to code that the sandbox governs
    /** The number counts each refusal made with qore_raise_access_refusal() while the sandbox governed the code, alone
        or with others: also a refusal of another sandbox, such as one that the code made itself.  It never decreases

        @since Qore 3.0
    */
    DLLEXPORT int64 getAccessRefusals(QoreAccessKind kind) const;

    //! Sets whether code that the sandbox governs may use uncontrolled APIs
    /** @param allow true if the host trusts the code that the sandbox governs to use uncontrolled APIs (functions,
        methods and classes of the @ref QDOM_UNCONTROLLED_API functional domain); false (the default) if not

        Uncontrolled APIs (for example the Java classes of the \c jni module and the Python objects of the
        \c python module) do I/O and run code that %Qore does not see, so neither the filesystem and network policy
        nor the parse options of the sandbox apply to what they do.  A sandbox that refuses them (the default) refuses
        the code that it governs every call of them at run time, as \c PO_NO_UNCONTROLLED_APIS does
        (\c INVALID-FUNCTION-ACCESS); a system-policy capability of trusted code is not governed.  The policy is also
        the trust setting of the code that the sandbox governs: code whose sandbox refuses them counts as restricted for
        the rules that keep sandboxed code from such I/O (qore_sandbox_allows_uncontrolled_apis(), \c SandboxManager::isRestricted(),
        \c SandboxManager::isUncontrolledApiAllowed()), such as the \c external_io apps of the data provider
        catalog.  A host that uses a sandbox only for its resource limits, interrupts or I/O policy, and trusts the
        code to use uncontrolled APIs, allows them.  When more than one sandbox governs the code, the uncontrolled
        APIs are allowed only if every one of them allows them.

        A sandbox that allows them and whose filesystem or network policy restricts the code (filesystemRestricts(),
        networkRestricts(); a new sandbox restricts both until its default policies, with the one for binds, allow
        access) still refuses the uncontrolled APIs whose modules do not enforce that restriction class (see
        qore_sandbox_refuses_uncontrolled_api_classes() and @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS).

        @since %Qore 3.0
    */
    DLLEXPORT void setUncontrolledApiPolicy(bool allow);

    //! Returns true if code that the sandbox governs may use uncontrolled APIs; see setUncontrolledApiPolicy()
    /** For a composition of sandboxes, returns true only if every member allows them

        @since %Qore 3.0
    */
    DLLEXPORT bool getUncontrolledApiPolicy() const;

    //! Returns @ref true if the sandbox trusts the code it governs to use uncontrolled APIs
    /** @return @ref true if the policy allows uncontrolled APIs (setUncontrolledApiPolicy()); for a composition of
        sandbox managers, @ref true only if every member allows them (the AND over the members; the OR rule of
        restricts() is the opposite direction, because here one member that does not trust makes the composition not
        trust).  The default is @ref false

        A binary module that refuses an operation that only an unrestricted caller may use (for example an
        operation that runs code or does I/O that %Qore does not see) should refuse it unless trustsUncontrolledApis()
        is true on the governing manager resolved with QoreSandboxManagerHelper::Policy, whatever the sandbox
        restricts: a sandbox that allows all I/O but does not trust its code keeps that code from such operations (see
        setUncontrolledApiPolicy()).

        @note there is no unreadable state in this predicate; callers that obtain the state another way must treat
        it as not trusting (fail closed)

        @since Qore 3.0
    */
    DLLEXPORT bool trustsUncontrolledApis() const;

    //! Sets whether code that the sandbox governs may choose the connection target of a datasource
    /** @param allow true if the code may construct a \c Datasource or \c DatasourcePool from a driver and parameters,
        a connection string or an option hash, deserialize one, or change the target of one (a connection value or an
        option that chooses the target); false (the default) if it may only use the datasources and pools that trusted
        code created and lent it

        The policy is checked when a datasource connects: the connection is refused (\c DATASOURCE-ACCESS-DENIED) if
        any of the code that chose its target is governed by a sandbox that denies raw datasources
        (Datasource::getConnectChoosers()).  A sandbox that allows uncontrolled APIs and restricts no restriction class
        (neither files nor the network) allows raw datasources effectively (getRawDatasourcePolicy()), as uncontrolled
        APIs reach any database; one that restricts a class refuses the uncontrolled APIs that do not enforce it
        (qore#7832), so its setting applies, as it does for code that its parse options, or those of the code that it
        acts for, restrict from a class.

        @since %Qore 3.0 (qore#8320)
    */
    DLLEXPORT void setRawDatasourcePolicy(bool allow);

    //! Returns the effective raw datasource policy; see setRawDatasourcePolicy()
    /** @return true if the stored setting allows raw datasources (for a composition, every member's setting; an empty
        composition denies), or if the manager allows uncontrolled APIs and restricts neither files nor the network
        (for a composition, every member allows them and none restricts)

        @since %Qore 3.0 (qore#8320)
    */
    DLLEXPORT bool getRawDatasourcePolicy() const;

    //! Returns the stored raw datasource setting (setRawDatasourcePolicy()), without the uncontrolled-API policy
    /** For a composition, true only if every member's setting is true.  copy() and getConfiguration() carry this
        setting, not the effective policy

        @since %Qore 3.0 (qore#8320)
    */
    DLLEXPORT bool getRawDatasourcePolicySetting() const;

    //! Sets whether code that the sandbox governs may give SQL text (an SQL statement or query that the code gives,
    //! which the database runs as it is) to the library's SQL text paths
    /** @param allow true (the default) if the code may give SQL text where the rules of the library allow it (on a
        connection that it was given or owns), false if it may give none, also on a connection that it owns; the
        library's own SQL (the SQL that it writes for a structured operation) is not affected

        The library decides with qore_caller_program_allows_raw_sql(); only code that no sandbox governs allows it
        (see qore_sandbox_manager_check_change())

        @since %Qore 3.0 (qore#9135)
    */
    DLLEXPORT void setRawSqlPolicy(bool allow);

    //! Returns the raw SQL policy (setRawSqlPolicy()); for a composition, true only if every member's is true (an
    //! empty composition denies)
    /** copy() and getConfiguration() carry it

        @since %Qore 3.0 (qore#9135)
    */
    DLLEXPORT bool getRawSqlPolicy() const;

    //! @name Enforcement level (QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL)
    //@{
    //! Sets the enforcement level of the sandbox
    /** @param level @ref QSEL_TENANT_ISOLATION (the default of a new manager) or @ref QSEL_CODE_SAFETY
        @param xsink raises \c SANDBOX-ACCESS-ERROR if the change is refused, \c SANDBOX-ENFORCEMENT-LEVEL-ERROR for
        an invalid level or a composition of sandboxes

        At @ref QSEL_TENANT_ISOLATION, the owner rules apply to the code that the sandbox governs, in addition to the
        policy, limits and functional-domain checks of the sandbox: they keep that code from changing or reading the
        state of objects that its sandbox did not create.  At @ref QSEL_CODE_SAFETY, only the policy, limits and
        functional-domain checks apply: a host that uses a sandbox to keep code that it trusts from mistakes, or for
        interrupts and limits, and not to isolate one tenant from another, sets it.

        Raising the level to @ref QSEL_TENANT_ISOLATION is always allowed, and fixes it: the level of the manager can
        never be lowered again.  Lowering it to @ref QSEL_CODE_SAFETY is allowed only to the creator of the manager
        (trusted code, or the code of the %Program whose code created it, as for the other changes that lift a
        restriction; see \c SandboxManager), never to code that the manager governs, and only while the level has not
        been fixed.

        @return 0 if the level was set, -1 if an exception was raised

        @since Qore 3.0
    */
    DLLEXPORT int setEnforcementLevel(QoreSandboxEnforcementLevel level, ExceptionSink* xsink);

    //! Returns the enforcement level of the sandbox; see setEnforcementLevel()
    /** For a composition of sandboxes, the strictest level of its members: @ref QSEL_TENANT_ISOLATION if any member
        has it

        @since Qore 3.0
    */
    DLLEXPORT QoreSandboxEnforcementLevel getEnforcementLevel() const;

    //! Returns true if the enforcement level of the sandbox can no longer be lowered; see setEnforcementLevel()
    /** For a composition of sandboxes, true if any member's level is fixed

        @since Qore 3.0
    */
    DLLEXPORT bool isEnforcementLevelFixed() const;
    //@}

    //! Returns the memory account of the sandbox; for internal use
    DLLLOCAL QoreSandboxMemoryAccount* getMemoryAccount() const {
        return mem_account;
    }

    //! Requests graceful interruption of sandboxed code
    /** This sets an interrupt flag that is checked at various points
        during execution (statement boundaries, blocking operations).

        Interrupted code receives a PROGRAM-INTERRUPTED exception.

        When interrupt is requested, all registered cancel callbacks are invoked
        to cancel any ongoing blocking operations (e.g., database queries).

        @note This is the preferred way to stop runaway sandboxed code.
        It allows for clean shutdown without corrupting state.
    */
    DLLEXPORT void requestInterrupt();

    //! Clears the interrupt request
    DLLEXPORT void clearInterrupt();

    //! Cancel callback function type
    /** Cancel callbacks are called when requestInterrupt() is invoked.
        They should attempt to cancel any ongoing blocking operation.

        @return true if a cancel was attempted, false otherwise
    */
    typedef std::function<bool()> cancel_callback_t;

    //! Registers a cancel callback for interruptible operations
    /** Call this before starting a blocking operation that should be cancellable.
        The callback will be invoked when requestInterrupt() is called.

        The callback is registered also with each other sandbox that the calling thread runs in, so call this in the
        thread that makes the call that the operation belongs to.  With more than one sandbox, it is invoked at most
        once for a registration: not again if another one of them is interrupted, or the same one once more.

        @param context Unique context pointer (used to unregister)
        @param callback The callback function to invoke on interrupt

        @note Thread-safe. The callback may be invoked from any thread.
        @note The callback should be safe to call even if the operation
              has already completed.
    */
    DLLEXPORT void registerCancelCallback(void* context, cancel_callback_t callback);

    //! Unregisters a cancel callback
    /** Call this after the blocking operation completes; it can be called from any thread.

        A requestInterrupt() in another thread can have begun before this call: it can still invoke the callback after
        this method has returned, so what the callback uses must remain valid (ex: held by the callback itself).

        @param context The context pointer used during registration
    */
    DLLEXPORT void unregisterCancelCallback(void* context);

    //! Checks if interrupt has been requested
    /** @return true if an interrupt has been requested
    */
    DLLEXPORT bool isInterruptRequested() const;

    //! Checks if interrupt has been requested and raises exception if so
    /** This is a convenience method for I/O operations that need to check
        for interrupts and raise an exception if interrupted.

        It asks only this sandbox.  Code that can run inside of other sandboxes as well calls qore_check_cancel(),
        which asks each of them and checks for the cancellation of the thread, too.

        @param xsink Exception sink for error reporting
        @param operation Description of the operation being interrupted (e.g., "reading file")

        @return true if interrupted (exception raised), false otherwise
    */
    DLLEXPORT bool checkIOInterrupt(ExceptionSink* xsink, const char* operation = "I/O operation") const;

    //! Returns the full configuration as a hash
    /** @return A hash containing all sandbox configuration including
        filesystem, network, and resource limit settings
    */
    DLLEXPORT QoreHashNode* getConfiguration(ExceptionSink* xsink) const;

    //! Checks if filesystem access is allowed
    /** @param path The path to check
        @param mode The access mode (QSEC_READ, QSEC_WRITE, etc.)
        @param xsink Exception sink for error reporting

        @return true if access is allowed, false if denied (exception raised)
    */
    DLLEXPORT bool checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink);

    //! Checks if filesystem access is allowed for the path and if nothing below it is denied
    /** For an operation that gives everything below the path another path, such as a rename of a directory or a new
        link.  A link at the path is followed, as with checkFilesystemAccess(); for an operation with the entry itself,
        use qore_pin_path() with @ref QORE_PIN_ENTRY and @ref QORE_PIN_TREE, which needs the directory of the entry.

        @param path The path to check; it need not exist
        @param mode The access mode (QSEC_READ, QSEC_WRITE, etc.)
        @param xsink Exception sink for error reporting

        @return true if access is allowed, false if denied (exception raised)

        @note \c QORE_PIN_TREE is defined if this method is available

        @since %Qore 3.0
    */
    DLLEXPORT bool checkFilesystemTreeAccess(const char* path, int mode, ExceptionSink* xsink);

    //! Checks if network access is allowed
    /** @param addr The address to check
        @param len Length of the address structure
        @param proto Protocol (QSEC_NET_TCP, QSEC_NET_UDP, etc.)
        @param xsink Exception sink for error reporting

        @return true if access is allowed, false if denied (exception raised)
    */
    DLLEXPORT bool checkNetworkAccess(const struct sockaddr* addr, socklen_t len,
                                       int proto, ExceptionSink* xsink);

    //! Checks if a connection to a named host is allowed; called for each address the host name resolved to
    /** @param hostname The host name or address literal that was resolved; may be null
        @param addr The resolved address
        @param len Length of the address structure
        @param proto Protocol (QSEC_NET_TCP, QSEC_NET_UDP, etc.)
        @param xsink Exception sink for error reporting

        @return true if access is allowed, false if denied (exception raised)

        @see QoreNetworkSecurityManager::checkConnect(const char*, const struct sockaddr*, socklen_t, int,
        ExceptionSink*)
    */
    DLLEXPORT bool checkNetworkAccess(const char* hostname, const struct sockaddr* addr, socklen_t len,
                                       int proto, ExceptionSink* xsink);

    //! Checks if binding a local address is allowed
    /** @param addr The address to bind
        @param len Length of the address structure
        @param proto Protocol (QSEC_NET_TCP, QSEC_NET_UDP, QSEC_NET_UNIX)
        @param xsink Exception sink for error reporting

        @return true if the bind is allowed, false if denied (exception raised)

        @see QoreNetworkSecurityManager::checkBind()
    */
    DLLEXPORT bool checkNetworkBind(const struct sockaddr* addr, socklen_t len,
                                     int proto, ExceptionSink* xsink);

    //! Sets the default policy for binding and listening, separate from the default policy for connections
    /** @see QoreNetworkSecurityManager::setBindDefaultPolicy()

        @since Qore 3.0
    */
    DLLEXPORT void setNetworkBindDefaultPolicy(bool allow);

    //! Returns the effective default policy for binds
    /** the value that was set; otherwise @ref false at the enforcement level @ref QSEL_TENANT_ISOLATION, and the
        default policy for connections at @ref QSEL_CODE_SAFETY; for a composition, @ref true only if every member
        allows

        @since Qore 3.0
    */
    DLLEXPORT bool getNetworkBindDefaultPolicy() const;

    //! Returns @ref true if the sandbox restricts network access
    /** @return the result of QoreNetworkSecurityManager::isRestricting(), or @ref true if the effective bind policy
        denies binds (see getNetworkBindDefaultPolicy()); the OR over the members for a composition of sandbox
        managers

        @note this counts the bind policy, so a tenant sandbox that allows every connection but has not set it
        restricts; a check that is about outgoing connections only (the destinations of a datasource connection, for
        example) asks <tt>network().isRestricting()</tt> instead, which does not

        @since Qore 3.0
    */
    DLLEXPORT bool networkRestricts() const;

    //! Returns @ref true if the sandbox restricts filesystem access
    /** @return the result of QoreFilesystemSecurityManager::isRestricting(); the OR over the members for a
        composition of sandbox managers

        @since Qore 3.0
    */
    DLLEXPORT bool filesystemRestricts() const;

    //! Returns @ref true if the sandbox sets a resource limit
    /** @return @ref true if the maximum number of threads, the wall-clock time limit, the CPU time limit, the maximum
        stack size or the memory limit is greater than 0 (0 or negative means unlimited); for a composition of
        sandbox managers, if any member sets one

        @since Qore 3.0
    */
    DLLEXPORT bool limitsRestrict() const;

    //! Returns @ref true if the sandbox restricts anything
    /** @return networkRestricts() || filesystemRestricts() || limitsRestrict()

        Only the state of the manager is considered; the parse options and the functional domains of a Program are not
        part of it.  A binary module should use this method, or the one for the kind of access it provides, to decide
        whether a sandbox constrains the code it serves, and not whether a manager is attached or what
        network().getConfiguration() holds: a manager that allows everything restricts nothing, and the
        configuration of a composition of sandbox managers is empty.  There is no unreadable state in these
        predicates; when the state is obtained another way and cannot be determined (for example a configuration hash
        with a missing or mistyped key), treat the sandbox as restricting (fail closed).

        The result is a snapshot of the current configuration: concurrent reconfiguration of a shared manager is not
        synchronized (as for the other readers of the manager).  The interrupt state (requestInterrupt()) is not a
        policy and is not reported.

        @since Qore 3.0
    */
    DLLEXPORT bool restricts() const;

    //! Creates a copy with the same or stricter restrictions
    /** @return A new QoreSandboxManager with the same configuration

        @note Used when creating child programs. Children can only
        make restrictions stricter, never looser.
    */
    DLLEXPORT QoreSandboxManager* copy() const;

    //! Creates a preset for maximum restrictions ("lockdown" mode)
    /** @return A new QoreSandboxManager configured for maximum security

        Lockdown mode:
        - No filesystem access (empty allow list)
        - No network access (empty allow list), and no binds
        - Wall time limit per call: 5000ms
        - CPU time limit per call: 1000ms
        - Stack size limit per call: 1MB
        - Memory limit: 10MB
        - Max threads: 1
    */
    DLLEXPORT static QoreSandboxManager* createLockdown();

    //! Creates a preset safe for web application sandboxing
    /** @return A new QoreSandboxManager with web-safe defaults

        Web-safe mode:
        - No filesystem access
        - Network allowed but private networks blocked, and no binds
        - Wall time limit per call: 30000ms
        - CPU time limit per call: 10000ms
        - Stack size limit per call: 2MB
        - Memory limit: 100MB
        - Max threads: 4
    */
    DLLEXPORT static QoreSandboxManager* createWebSafe();

private:
    //! Filesystem security manager
    QoreFilesystemSecurityManager fs_mgr;

    friend class QoreSandboxComposition;

    //! Network security manager
    QoreNetworkSecurityManager net_mgr;

    //! Maximum threads (0 = unlimited)
    std::atomic<int> max_threads;

    //! Interrupt reason bit: requestInterrupt() was called; raises \c PROGRAM-INTERRUPTED
    static constexpr unsigned QSB_INTR_REQUESTED = (1u << 0);

    //! Interrupt reason bits (@ref QSB_INTR_REQUESTED); see "Reason codes" in design/sandbox-resource-limits.md
    std::atomic<unsigned> interrupt_flags;

    //! The wall-clock time limit of each call in milliseconds (0 = unlimited)
    std::atomic<int64> wall_time_limit;

    //! The CPU time limit of each call in milliseconds (0 = unlimited)
    std::atomic<int64> cpu_time_limit;

    //! The stack size limit of each call in bytes (0 = unlimited)
    std::atomic<int64> max_stack_size;

    //! The memory account of the sandbox, which holds its memory limit; referenced
    QoreSandboxMemoryAccount* mem_account;

    //! Mutex for cancel callbacks
    mutable std::mutex cancel_mutex;

    //! Registered cancel callbacks
    std::vector<std::pair<void*, cancel_callback_t>> cancel_callbacks;

    //! The number of running threads that this sandbox governs and counts against @ref max_threads
    std::atomic<int> active_threads;

    // calls the cancel callbacks
    friend class QoreInterruptCleanupTimer;

    //! Disallow copying via assignment
    QoreSandboxManager& operator=(const QoreSandboxManager&) = delete;

    // reserves and releases thread slots for the threads that inherit this sandbox
    friend class QoreInheritedSandbox;
    // reserves and releases thread slots for the workers of a ThreadPool created by a Program with this sandbox
    friend class ThreadPool;




    };

//! RAII helper that acquires a ref'd sandbox manager for the current running program
/** Acquires a strong reference under lock to prevent use-after-free
    when the sandbox manager is cleared during program cleanup.

    Every helper names its purpose, because the two purposes resolve differently inside a system-policy
    capability (@ref QoreSandboxPolicyBarrierHelper, \c SandboxManager::createSystemPolicyCall()):
    - @ref Policy for a filesystem, network or process policy check
      (QoreSandboxManager::checkFilesystemAccess(), QoreSandboxManager::checkNetworkAccess(),
      QoreSandboxManager::checkNetworkBind(), and the policy of filesystem() and network()): the capability is
      subject to the system policy, not to its sandboxed caller's;
    - @ref All for the governing sandbox: interrupts and force-termination, resource limits such as nesting depth,
      and whether a sandbox governs the thread at all, none of which a capability suppresses.

    @par Example:
    @code{.cpp}
    QoreSandboxManagerHelper policy(QoreSandboxManagerHelper::Policy);
    if (policy && !policy->checkFilesystemAccess(path, QSEC_READ, xsink)) {
        return -1;
    }
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::All);
    if (governing) {
        governing->registerCancelCallback(this, cancel);
    }
    @endcode

    @since Qore 3.0
*/
class DLLEXPORT QoreSandboxManagerHelper {
public:
    //! Selects which kind of check the resolved manager is for
    enum Purpose {
        //! the governing sandbox (interrupts, resource limits, whether a sandbox is active); resolution always
        //! walks out to enclosing callers, through any policy barrier
        All = 0,
        //! a filesystem, network or process POLICY check; honors an active policy barrier
        Policy = 1,
    };

    //! Acquires a ref'd sandbox manager for the current program for the governing sandbox (@ref All)
    /** @deprecated name the purpose: a policy check made through this constructor is made with the policy of a
        system-policy capability's sandboxed caller instead of with the system policy; use
        QoreSandboxManagerHelper(Purpose) with @ref Policy for filesystem, network and process policy checks and
        @ref All for everything else (interrupts, cancel callbacks, resource limits, whether a sandbox is active)
    */
    QoreSandboxManagerHelper();

    //! Acquires a ref'd sandbox manager for the current program for the given purpose
    /** @param purpose @ref Policy for a filesystem/network policy check, which honors a
        policy barrier established by @ref QoreSandboxPolicyBarrierHelper; @ref All (the
        default behavior of the no-argument constructor) for anything else, notably
        interrupt/force-terminate checks, which must never be suppressed by a barrier

        A @ref Policy lookup fails closed: for the code of a Program that a policy governs (a sandbox manager of its
        own, or the policy manager of the code that created it), a lookup that resolves no policy gives a manager that
        denies every access instead of no manager, so that a check written as
        <tt>if (policy && !policy->checkFilesystemAccess(...))</tt> refuses the access; no manager is given only
        for code that no policy governs (and while library code is initialized), which a module can therefore
        treat as unrestricted (issue #6942)

        @since Qore 3.0
    */
    QoreSandboxManagerHelper(Purpose purpose);

    //! Acquires a ref'd sandbox manager for the given program
    /** The manager is the one set with QoreProgram::setSandboxManager().  A program that sandboxed code created, or
        changed, also keeps the sandbox of that code, which is not returned here: it adds to the sandbox of the code
        that calls the program, so a module must not install it as the manager of another program, which would govern
        that program's code alone

        @param pgm the program to get the sandbox manager from; if nullptr, no reference is acquired: a null Program
        gives no manager, which does not mean that no sandbox governs the code concerned, so a module must refuse a
        null Program (an unknown caller, see qore_get_builtin_call_site_program()) before it takes a helper without a
        manager as unrestricted
    */
    QoreSandboxManagerHelper(QoreProgram* pgm);

    //! Releases the reference if held
    ~QoreSandboxManagerHelper();

    //! Returns true if a valid reference is held
    operator bool() const {
        return ptr != nullptr;
    }

    //! Provides access to the sandbox manager
    QoreSandboxManager* operator->() const {
        return ptr;
    }

    //! Returns the raw pointer
    QoreSandboxManager* get() const {
        return ptr;
    }

private:
    QoreSandboxManager* ptr;

    // non-copyable
    QoreSandboxManagerHelper(const QoreSandboxManagerHelper&) = delete;
    QoreSandboxManagerHelper& operator=(const QoreSandboxManagerHelper&) = delete;
};

//! Returns true if the code running on the current thread may use uncontrolled APIs
/** The governing sandboxes are resolved as QoreSandboxManagerHelper resolves them for \a purpose: with
    QoreSandboxManagerHelper::Policy, a policy barrier and a system-policy capability of trusted code are honoured, as
    for a filesystem or network policy check; with QoreSandboxManagerHelper::All, the sandbox is seen through them, as
    for interrupts and as \c SandboxManager::isSandboxed() sees it.

    Uncontrolled APIs are allowed if no sandbox governs the code, or if every governing sandbox allows them
    (QoreSandboxManager::setUncontrolledApiPolicy(); a composition allows them only if every member does).  A sandbox
    that a host attaches only for resource limits, interrupts or I/O policy, and that allows uncontrolled APIs, therefore
    does not make its code count as restricted.

    With QoreSandboxManagerHelper::Policy, the check fails closed as the policy lookup does (issue #6942): the code of
    a Program that a policy governs whose policy cannot be resolved is refused uncontrolled APIs.

    @param purpose how the governing sandboxes are resolved

    @return true if the code may use uncontrolled APIs, false if a governing sandbox refuses them

    @since %Qore 3.0
*/
DLLEXPORT bool qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Purpose purpose);

//! Returns true if the code running on the current thread may choose the connection target of a datasource
/** Every sandbox that governs the code, resolved as for qore_sandbox_allows_uncontrolled_apis(), must allow raw
    datasources (QoreSandboxManager::getRawDatasourcePolicySetting()), or the code must be able to use uncontrolled APIs
    with no restriction class restricted, by a governing sandbox or by the parse options of the code or of the code
    that it acts for (qore#7832; the confinements of calls are not one, see
    QoreSandboxManager::getRawDatasourcePolicy()); fails closed as qore_sandbox_allows_uncontrolled_apis() does

    @since %Qore 3.0 (qore#8320)
*/
DLLEXPORT bool qore_sandbox_allows_raw_datasources(QoreSandboxManagerHelper::Purpose purpose);

//! Returns a number for each sandbox that governs the code running on the current thread
/** For library code that counts something for each sandbox, such as the programs that it started for it: if more than
    one sandbox governs the code, QoreSandboxManagerHelper gives a combination of them that is made for each lookup, so
    neither its address nor anything that is kept for it stands for a sandbox.  A module that counts must count for each
    number returned here, and apply its limit to each of them.

    The number of a sandbox is the same in each call and on each thread, and is never given to another sandbox in the
    process, also after the sandbox was deleted.  It has no other meaning; it is not one to show to sandboxed code.

    Keep the numbers with what was counted, and give it back for exactly these; do not call the function again for that:
    a destructor can run on another thread or in host code, for which the list is another one or empty.

    The sandboxes are those that QoreSandboxManagerHelper gives for QoreSandboxManagerHelper::All, and those of the
    calls that the code is in: a sandbox that calls a Program with a sandbox of its own is in the list as well, as it is
    for the limit on threads.  There is no list for a check of a policy, as library code can add a sandbox to the policy
    for one call.

    A copy of a SandboxManager object is another sandbox, with a number of its own.  A Program that sandboxed code has
    created keeps the sandbox of that code, so its code has the same numbers wherever it runs.  Whether code is
    sandboxed at all is a question for QoreModuleCommandRestrictions::isSandboxed(), not for this list.

    @return the numbers in ascending order, each once and none of them 0; empty if no sandbox governs the code, which
    does not mean that the code is not restricted (see qore_caller_restricts_domain())

    @throw std::bad_alloc if there is no memory for the list

    @see @ref QORE_HAVE_SANDBOX_MEMBER_IDS

    @since %Qore 3.0
*/
DLLEXPORT std::vector<uint64_t> qore_sandbox_member_ids();

//! defined if qore_sandbox_member_ids() is available
#define QORE_HAVE_SANDBOX_MEMBER_IDS 1

//! Returns true if the code that the library acts for may give SQL text, as the sandboxes that govern its %Program
//! decide (QoreSandboxManager::getRawSqlPolicy())
/** The code is decided as for the isolation domain of the caller's %Program (host code that sandboxed code calls is
    the host's); a %Program that several sandboxes govern may give SQL text only if every one of them allows it, and
    fails closed

    @since %Qore 3.0 (qore#9135)
*/
DLLEXPORT bool qore_caller_program_allows_raw_sql();

//! Returns true if the code that calls into library code on the current thread is restricted from a functional domain
/** A module is a capability: its code runs with its own Program's options, whatever the restrictions of the code that
    calls it.  Library code that performs an operation of a functional domain on behalf of its caller, such as opening a
    database connection from a connection string that the caller gives, uses this function to refuse a caller that is
    restricted from that domain.

    The calling code is the code of the nearest Program on the thread's call stack that is not the Program of a user
    module: the current Program if it is not a module's, else the Program that entered the module code, through any
    number of calls between modules; on a thread that module code started, where no such Program is on the stack,
    the calling code of the module code that started the thread.  The parse options of that Program decide (for example
    \c PO_NO_DATABASE for \c QDOM_DATABASE), as do the restrictions of a sandboxed caller that the module code runs
    with, and those of the modules on the way that are not library code (a module loaded by its path, which has the
    restrictions of the Program that loaded it first); the options of a library module's own Program do not.

    It reveals only whether the calling code is restricted, so it is not restricted itself.

    @param domain the functional domains (\c QDOM_*, as a bitmask) to check; only the domains that a parse option
    restricts are answered (the domains of the options that allow something, such as \c QDOM_INJECTION, never count as
    restricted)

    @return true if the calling code is restricted from any of the domains in \a domain

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_restricts_domain(int64 domain);

//! Returns the isolation domain (the tenant) of the code that calls the library, or an empty string
/** The domain of the sandbox that governs the calling code (see QoreSandboxManager::setIsolationDomain()), also when
    that code calls the library through other library code; empty if no sandbox governs it or its sandbox has no
    domain.  Library code that keeps process-wide state for its callers uses it to keep each tenant's entries apart.

    The sandboxes of different tenants govern code together when one tenant's code calls code or an object of another
    tenant: such code belongs to no tenant, and the function returns the mixed value (see
    qore_isolation_domain_is_mixed()), for which the caller must refuse what it keeps for tenants.

    @since %Qore 3.0
*/
DLLEXPORT std::string qore_caller_isolation_domain();

//! Returns true if \a domain is the mixed isolation domain value: the sandboxes of different tenants govern the code
/** Returned by qore_caller_isolation_domain() and QoreSandboxManager::getIsolationDomain() for code or a sandbox that
    belongs to no tenant because the sandboxes of more than one tenant govern it; it is never a domain that
    QoreSandboxManager::setIsolationDomain() can set (it starts with a NUL character), and nothing that is kept for a
    tenant may be given for it.

    @since %Qore 3.0
*/
static inline bool qore_isolation_domain_is_mixed(const std::string& domain) {
    return !domain.empty() && domain[0] == '\0';
}

//! defined if QoreSandboxManager::setIsolationDomain(), QoreSandboxManager::getIsolationDomain() and
//! qore_caller_isolation_domain() are available
#define QORE_HAVE_ISOLATION_DOMAINS 1

//! Returns the functional-domain restrictions that a callable value or an object runs with when other code calls it
/** A scheduler that runs a callback or task later, on another thread or for other code, can refuse a callable that
    restricted code created by these restrictions, independently of the code that hands it over: they are those
    recorded with the call reference, closure or object when it was created (the restrictions of the creating code,
    for code that is not the creating %Program's own: the code of a module or builtin code), combined with the parse
    options of the %Program whose code it runs, if that is not a module's %Program (a closure, function or method of
    a restricted %Program is restricted by that %Program, which records nothing), and with those of the %Program that
    created it, if that is not a module's %Program (an object of a class of the host that it imported, which records
    nothing).  For a method reference, the code is that of the method's class; for an object, that of its class.  An
    object of a builtin class (or of a class that inherits one) records the restrictions of the code that created it,
    also module code that created it for restricted code; a copy of such an object records those of the code that
    copied it as well (issue #7039).

    @param v a call reference, a closure or an object; any other value has no restrictions

    @return the restricting functional domains (\c QDOM_*, as a bitmask; the domains of the options that allow
    something, such as \c QDOM_INJECTION, never count), or 0 if there are none

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_callable_origin_restrictions(const QoreValue v);

//! defined if qore_caller_restricts_domain() is available
#define QORE_HAVE_CALLER_RESTRICTS_DOMAIN 1

//! Returns true if the code that a method of a lent object was lent to is restricted from any of the given domains
/** As qore_caller_restricts_domain(), but a method of an object that the host lent (a capability frame, qore#7052)
    lends nothing: the code below it, which the object was lent to, counts, so library code that binds what it does
    to the target that the object's creator gave (qore#7262) sees the restrictions of the borrower; the host's policy
    barriers and system-policy capabilities still lend what they lend.  Without a capability frame it answers as
    qore_caller_restricts_domain(); it never answers less restricted than that

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_lent_to_restricts_domain(int64 domain);

//! Returns true if the code that calls into the library could read the host's environment and other ambient
//! information itself (qore#6844)
/** False if the calling code is restricted from @ref QDOM_EXTERNAL_INFO, as qore_caller_lent_to_restricts_domain()
    resolves it: a method of an object that the host lent (a capability frame, qore#7052) lends nothing here, so the
    code that the object was lent to counts, while the host's policy barriers (SandboxManager::callWithSystemPolicy())
    and system-policy capabilities (SandboxManager::createSystemPolicyCall()) still lend what they lend.  Library code
    that resolves ambient host data for its caller (environment variables, instance metadata, application default
    credentials, the process's default credentials) asks it first; fails closed.  The host's own code (not a
    module's) that restricted code calls answers for itself, as a policy barrier does, so a host must not expose code
    of its own that resolves host credentials to restricted code unless it means to grant them

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_may_read_external_info();

//! Returns true if the code that calls into the library may receive secrets of the host (qore#6844)
/** True only if qore_caller_may_read_external_info() is true and the calling code is not sandboxed: no sandboxed
    %Program is on the way (also one that sandboxed code created, without a manager of its own), no sandbox governs
    the code, and no object or callback whose code runs was created by sandboxed code.  Under a host grant (the
    innermost policy barrier of SandboxManager::callWithSystemPolicy() or of a capability of
    SandboxManager::createSystemPolicyCall()) only the code that runs inside it counts, as for the restrictions of the
    calling code; a capability frame of a lent object lends nothing.  Fails closed: false if the governing sandbox
    cannot be resolved for lack of memory

    Library code that resolves a credential of the host for its caller (an ambient credential: from the environment,
    an instance metadata service, the process's default Kerberos credential or a host credential store) asks it first.
    The host's own code (not a module's) that restricted code calls answers for itself, as for
    qore_caller_may_read_external_info(); sandboxed callers are refused regardless.
    For sandboxed code that is not restricted from external information, the refusal protects only what such code
    cannot reach otherwise: it reads the host's environment itself, reaches a metadata endpoint if its network policy
    allows it, and reads a file-backed Kerberos store if its file system policy allows it.
    A sandbox or a restriction from @ref QDOM_EXTERNAL_INFO is the boundary for the host's secrets: code restricted
    only from other functional domains (ex: PO_NO_FILESYSTEM, PO_NO_NETWORK) may receive them, and this returns true
    for it

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_may_receive_host_secrets();

//! defined if qore_caller_lent_to_restricts_domain(), qore_caller_may_read_external_info() and
//! qore_caller_may_receive_host_secrets() are available
#define QORE_HAVE_CALLER_AMBIENT_PREDICATES 1

class QoreStackLocation;

//! Marks the code that runs on the current thread from its creation on, for library code that runs the code of
//! others for the host (qore#9613)
/** Library code that has decided that the code that calls it may receive the host's external information (for
    example an appender of the host that formats the host's name in a logging event that restricted code logs) and
    then runs code of others in the same call (the appender's layout, a message parameter's callback) creates a mark
    before it runs that code, and decides with mayReadExternalInfo() for the code that runs after the mark: the code
    that called the library (below the mark) does not count, as the library has decided for it, only the code
    entered after the mark does.  qore_caller_may_read_external_info() would answer for the code below the mark as
    well: module code that runs after the mark, such as a layout that the host defined in a user module, acts for
    the nearest Program on the stack that is not a module's, which can be the restricted code that called the
    library.

    Only sandboxed code is protected: mayReadExternalInfo() returns false if sandboxed code (the code of a sandboxed
    %Program: one with a sandbox manager, one that sandboxed code created, a module that sandboxed code loaded by a
    path) restricted from @ref QDOM_EXTERNAL_INFO (\c PO_NO_EXTERNAL_INFO) was entered after the mark: the code of a
    call-stack frame (also a frame of a module that records the %Program it runs in, such as a frame of foreign-language
    code), also one that has called module or library code since; code compiled in such a %Program that runs in
    another %Program (an imported class); an object or a callback that such code created (its provenance: also a call
    reference to the host's or a module's code, which runs no code of the sandboxed %Program); a context of a thread,
    task or continued operation that records such code; a lent %Program call for a borrower restricted from
    external information (also a borrower restricted only by its parse options: the lent %Program answers as its
    borrower would, qore#7678); or code of any kind that such a %Program was entered for, also if the code has no
    frame of its own, such as the evaluation of a default value or of an initializer.  Otherwise, code restricted only
    by its parse options does not count.  An object created while sandboxed code was on the stack has its provenance
    as well (such as an event that the host's code logged when sandboxed code called it), so the methods of such an
    object that run after the mark count (fails closed).  For mayReadExternalInfo(), a provenance counts with the
    restrictions that it records, as for qore_caller_may_read_external_info(): an object of a class of the host's code
    records that code's.  sandboxedCodeEntered() answers for any sandboxed code, as tenant and sandbox views of call
    stacks protect it.

    Code without a frame of its own is told only by the entry into its %Program.  Where the thread changes to a
    %Program without such an entry, or is in it already when the mark is made, this code does not count, unless a
    provenance or another state named above tells it.  stackMayReadExternalInfo() judges the current %Program in both
    cases.

    The mark keeps no state of the thread, so it needs no reset: it is a snapshot of the call stack, of the
    provenance frames, of the entries of code compiled in another %Program, of the entries of Programs, of the
    thread's sandbox contexts and of the lent %Program calls of the thread when it was created, which stay
    in place while the code that created it runs.  It must be used on the thread that created it, while the call that
    created it runs (as a local variable or a member of one); on another thread its predicates fail closed.  The
    frames are told by their addresses, as the call stack keeps no other identity for them: a mark kept after the call
    that created it returned fails closed while its frame is off the stack, but could take a later frame at the same
    address for its own.  Its members are private, but a module that holds one by value depends on its size: a change
    of its members requires a new module API version.

    @since %Qore 3.0
*/
class QoreCallerCodeMark {
public:
    //! Marks the code that runs on the current thread from now on
    DLLEXPORT QoreCallerCodeMark() noexcept;

    QoreCallerCodeMark(const QoreCallerCodeMark&) = delete;
    QoreCallerCodeMark& operator=(const QoreCallerCodeMark&) = delete;

    //! Returns true unless sandboxed code restricted from external information was entered after the mark
    /** Fails closed: false if the mark's frame is no longer on the thread's call stack, if the Program of a frame's
        code cannot be told, if the thread is not the one that created the mark, or if the state cannot be resolved
    */
    DLLEXPORT bool mayReadExternalInfo() const noexcept;

    //! Returns true if sandboxed code was entered after the mark
    /** As mayReadExternalInfo() for any sandboxed code, also code that may read external information; fails closed
        in the same cases as mayReadExternalInfo(); a lent %Program call does not count (it is not sandboxed code)
    */
    DLLEXPORT bool sandboxedCodeEntered() const noexcept;

    //! Returns true unless sandboxed code restricted from external information is anywhere on the thread's stack
    /** As mayReadExternalInfo() for a mark made at the bottom of the thread's call stack: the code below any mark
        counts as well, with the same rules (code restricted only by its parse options does not count, except as the
        borrower of a lent %Program call).  In addition,
        the code of a sandboxed %Program that runs now or that ran when another %Program's code was entered counts (such
        as the top-level code of a sandboxed %Program that called the library, which has no frame of its own).  Library
        code that renders a value that it keeps and gives to every later reader (such as the message of a logging event,
        which the first code that reads it renders) decides with it for the code that it runs to render it, so that
        what the host's code renders while sandboxed code is on the stack below never carries the host's information
        to that code (qore#9613).  Unlike qore_caller_may_read_external_info(), the host's code that sandboxed code
        called does not answer for itself here.  Fails closed: false if the state cannot be resolved

        @since %Qore 3.0
    */
    DLLEXPORT static bool stackMayReadExternalInfo() noexcept;

private:
    //! the thread's data, or nullptr if no Qore thread created the mark
    const void* td = nullptr;
    //! the innermost frame of the thread's call stack, or nullptr
    const QoreStackLocation* stack_loc = nullptr;
    //! the innermost provenance frame of the thread, or nullptr
    const void* provenance = nullptr;
    // the counts are bit-fields so that the size of the mark and the offsets of its other members do not depend on
    // their number, as modules hold marks by value; a count that does not fit is stored as the largest value, for
    // which the predicates fail closed
    //! the number of the thread's lent Program calls
    size_t lent : 16;
    //! the number of the thread's lent Program calls that could not be recorded
    size_t lent_failed : 16;
    size_t : 0;
    //! the number of the thread's Program entries that are recorded by a program context helper
    size_t pgm_contexts : 18;
    //! the number of the thread's Program switches that are recorded without a program context helper
    size_t pgm_switches : 14;
    size_t : 0;
    //! the number of the thread's entries of code compiled in another Program than the one it runs in
    size_t foreign_entries = 0;
    //! the Program that compiled the code that ran in another Program, or nullptr
    const QoreProgram* code_pgm = nullptr;
    //! the context of the thread's continued operation, or nullptr
    const void* sandbox_context = nullptr;
    //! the context that the thread or task inherited, or nullptr
    const void* inherited_sandbox_context = nullptr;
};

//! defined if QoreCallerCodeMark is available
#define QORE_HAVE_CALLER_CODE_MARK 1

//! Refuses a change to a process-wide registry of callbacks, hooks, handlers or listeners by sandboxed code
/** A registry that a module or the library keeps for the whole process is shared by the code of every Program, and
    what it holds is run or used later for every caller, also for the code of other sandboxes and for trusted code.
    Such a registry therefore refuses registrations, replacements and removals by code that is sandboxed or acts for
    sandboxed code: the code of a sandboxed Program or of a Program that sandboxed code created, code that such a
    Program calls, and code that a sandbox governs, also through a policy barrier or a system-policy capability (as
    \c SandboxManager::isSandboxed() sees it).  Trusted code is not affected, nor is the initialization of library
    code (a module from the module path), whatever code loads the module first.

    It fails closed: a change is refused if the governing sandbox cannot be resolved for lack of memory.

    @param what what the caller tried to do, for the exception (ex: \c "set a signal handler")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_process_wide_registration(const char* what, ExceptionSink* xsink);

//! defined if qore_check_process_wide_registration() is available
#define QORE_HAVE_CHECK_PROCESS_WIDE_REGISTRATION 1

//! Refuses a change to a process-wide registry or setting by restricted code, or the registration of values that
//! bring a sandbox to every later user (qore#7745)
/** The value-aware form of qore_check_process_wide_registration(), for a registry or setting that the library or a
    module keeps for the whole process:
    - code that is restricted or acts for restricted code (see \c SandboxManager::isRestricted()) is refused, whatever
      it registers (also if the governing sandbox cannot be resolved: it fails closed)
    - code that a sandbox with an isolation domain governs (or a mixed one, or one that cannot be resolved) is refused,
      also a setting with no value: what it registers or changes would be shared with the code of other domains
    - code that a trusted (governed) sandbox governs (one that allows uncontrolled APIs) is allowed only if no value
      that it registers (also in lists and hashes, and in the members of objects at every access level, also of
      nested objects; a value that is nested too deeply or too large to be checked, or whose members cannot be read
      at the time of the call, is refused) records the provenance of a sandbox
      or the restrictions of the code that created it, or runs the code of a sandboxed %Program (an object of one of
      its classes, its closure, function or method): such a value would bring the interrupts, limits and accounting of
      the sandbox to every later user of the registry.  Such code creates the values that it registers in
      \c SandboxManager::callDetached()
    - code that no sandbox governs is not affected

    A registry or setting that stores no code or object (a flag, a number, a string) passes no values (\a count 0):
    then restricted code and code under an isolation domain are refused.  The no-value form qore_check_process_wide_registration() still refuses code
    that any sandbox governs, for registries that do not name the values they store.

    @param what what the caller tried to do, for the exception (ex: \c "set a signal handler")
    @param values the values that are registered, or nullptr if \a count is 0
    @param count the number of values
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_process_wide_registration_of(const char* what, const QoreValue* values, size_t count,
    ExceptionSink* xsink);

//! defined if qore_check_process_wide_registration_of() is available
#define QORE_HAVE_CHECK_PROCESS_WIDE_REGISTRATION_OF 1

//! Returns the class that an object describes (an object of a reflection class), or nullptr if it describes none
/** A function of this type cannot hold the %Program that declared the class while the caller reads it, which that
    %Program frees when it is deleted: the value-aware registration checks refuse every object of a class that is
    registered with it (qore#6948); a module registers a qore_sandbox_held_described_class_t with
    qore_register_sandbox_held_class_descriptor() instead.  The type and qore_register_sandbox_class_descriptor() are
    kept unchanged for the modules built for API 2.4 before that function was added.
*/
typedef const QoreClass* (*q_sandbox_described_class_t)(const QoreObject* obj);

//! Registers the function that returns the class that the objects of a class describe (qore#7745)
/** Since qore#6948, the value-aware registration checks (qore_check_process_wide_registration_of()) refuse every
    object of the class \a cid that is registered with this function, as such a function cannot hold the %Program that
    declared the class that it returns while the check reads it (fails closed); a module registers its function with
    qore_register_sandbox_held_class_descriptor().  One class can be registered with either function; a later
    registration replaces it.

    @param cid the class ID of the objects (also of subclasses)
    @param fn the function that returns the class that an object describes; nullptr is refused (fails closed)

    @since %Qore 3.0
*/
DLLEXPORT void qore_register_sandbox_class_descriptor(qore_classid_t cid, q_sandbox_described_class_t fn);

//! defined if qore_register_sandbox_class_descriptor() is available
#define QORE_HAVE_SANDBOX_CLASS_DESCRIPTOR 1

class QoreDeclarationValuesForCheck;

//! Returns the class that an object describes (an object of a reflection class), or nullptr if it describes none,
//! holding the %Program that declared it (qore#6948)
/** The function holds the %Program that declared the class with QoreDeclarationValuesForCheck::holdProgram() on
    \a dv, which keeps the class while the caller reads it, and returns nullptr if it cannot (the %Program has been
    deleted; the object is then refused)
*/
typedef const QoreClass* (*q_sandbox_held_described_class_t)(const QoreObject* obj, QoreDeclarationValuesForCheck& dv);

//! Registers the function that returns the class that the objects of a class describe, holding the %Program that
//! declared it (qore#6948)
/** For a module whose objects describe classes, such as the reflection module's \c Reflection::AbstractClass: the
    value-aware registration checks (qore_check_process_wide_registration_of()) refuse an object that describes a class
    that a sandboxed %Program declared (or one of its base classes), whose code that %Program's sandbox governs for
    every later user that creates objects of it, and one whose class the function does not return.  One class can be
    registered with this function or with qore_register_sandbox_class_descriptor(); a later registration replaces it.

    @param cid the class ID of the objects (also of subclasses)
    @param fn the function that returns the class that an object describes, holding its %Program on its
    QoreDeclarationValuesForCheck argument; nullptr is refused (fails closed)

    @since %Qore 3.0
*/
DLLEXPORT void qore_register_sandbox_held_class_descriptor(qore_classid_t cid, q_sandbox_held_described_class_t fn);

//! defined if qore_register_sandbox_held_class_descriptor() is available
#define QORE_HAVE_SANDBOX_HELD_CLASS_DESCRIPTOR 1

class TypedHashDecl;
class QoreExternalFunction;
class QoreMethod;
class QoreNamespace;

//! Gives the values that the declarations that an object of a reflection class designates hold, for its private-data
//! visitor (q_private_data_values_t; qore#6948)
/** A module whose objects designate declarations (the reflection module's \c Reflection::TypedHash,
    \c Reflection::Function or \c Reflection::Namespace, for example) gives these values to the value-aware
    registration checks (qore_check_process_wide_registration_of()), which apply their tests to each of them: for code
    that no sandbox governs always, and for code that a sandbox governs only if the class is registrable
    (qore_class_set_private_data_registrable(); \c Reflection::Class and \c Reflection::Type), otherwise it has no
    rule for such an object, which it refuses (see qore_class_set_private_data_visitor()).  The marking walk of a
    registration adds none of these values (the add methods add none then): they stay reachable only through the
    declarations, with the access checks of the language, so they are not marked as registered.

    Each add method adds the values that the declaration holds and that the object makes reachable: the values of the
    constants and of the static variables of a class and of its base classes, the default values of the members of a
    hashdecl and of the parameters of the variants of a function or method that are values (not code), the values of
    the constants and global variables of a namespace and those of the declarations in it and in its namespaces, and
    those of the classes and hashdecls that a type names.  It returns -1, after which the object must be refused (the
    visitor returns nullptr), if a declaration was declared by sandboxed code (its code runs under the sandbox of its
    %Program for every later user of the object), if the %Program that declared it has been deleted (its provenance
    cannot be decided; fails closed), or if a value cannot be read without running code (a static variable whose value
    is kept in the storage of a module).

    Each declaration is visited once, and a chain of declarations deeper than the walk goes is refused; the values
    are added to the list with a reference, and the visitor returns the list.

    @since %Qore 3.0
*/
class QoreDeclarationValuesForCheck {
public:
    //! Creates the object, which adds the values to \a values
    DLLEXPORT QoreDeclarationValuesForCheck(QoreListNode& values);

    DLLEXPORT ~QoreDeclarationValuesForCheck();

    DLLLOCAL QoreDeclarationValuesForCheck(const QoreDeclarationValuesForCheck&) = delete;
    DLLLOCAL QoreDeclarationValuesForCheck& operator=(const QoreDeclarationValuesForCheck&) = delete;

    //! Holds the declarations of \a pgm against their release until this object is destroyed; returns -1 if the
    //! Program has started releasing them (the object must be refused)
    /** A reflection object keeps only a dependency reference to its %Program, whose deletion releases its
        declarations: the visitor holds it before it adds any declaration of it; \a pgm may be null (no %Program)
    */
    DLLEXPORT int holdProgram(QoreProgram* pgm);

    //! Adds the values of a class and of its base classes; returns -1 if the object must be refused
    DLLEXPORT int addClass(const QoreClass* cls);

    //! Adds the values of a hashdecl and of the declarations that the types of its members name; returns -1 if the
    //! object must be refused
    DLLEXPORT int addTypedHashDecl(const TypedHashDecl* hd);

    //! Adds the values of the variants of a function; returns -1 if the object must be refused
    DLLEXPORT int addFunction(const QoreExternalFunction* f);

    //! Adds the values of a method and of its class; returns -1 if the object must be refused
    DLLEXPORT int addMethod(const QoreMethod* m);

    //! Adds the values of a namespace, of the declarations in it and of its namespaces; returns -1 if the object must
    //! be refused
    DLLEXPORT int addNamespace(const QoreNamespace* ns);

    //! Adds the values of the classes and hashdecls that a type names; returns -1 if the object must be refused
    DLLEXPORT int addType(const QoreTypeInfo* ti);

    //! Releases the values that a visitor read before it refused the object, when the walk that called it is released
    /** A value released while the walk runs could run a destructor while the caller of the visitor holds a lock (a
        walk that waits for none); called outside a walk, the values are released at once

        @param values the list (referenced; the reference is taken over); may be nullptr

        @since %Qore 3.0
    */
    DLLEXPORT static void releaseAfterWalk(QoreListNode* values);

private:
    class qore_declaration_values_private* priv;
};

//! defined if QoreDeclarationValuesForCheck is available
#define QORE_HAVE_DECLARATION_VALUES_FOR_CHECK 1


//! Returns the ID of the caller Program: the Program whose code called the running code (qore#6852)
/** The caller Program is the first Program, from the running code outward, that is not a module's Program: library
    module code that serves a call from a Program's code, also through more library code, returns that Program.  A
    builtin function or method runs in its caller's Program, so in C++ it returns the Program of the code that called
    the builtin, or of the code that that library code serves.

    The caller is recorded where the code of another Program is called, in every execution mode (also in JIT and AOT
    code), and where a thread is started or a task is submitted for the code that runs later; it costs nothing per
    call.  Code runs as its own Program's code: a closure or call reference that a Program created runs that Program's
    code wherever it is called, so library code that it calls sees that Program as its caller.

    A module's Program is a module's from its creation, also while the module is initialized: the initialization of a
    module that a Program loads by its own path serves that Program.  The initialization of library code (a module
    from a trusted module directory, see QoreModuleManager::isTrustedModulePath(), not one that a sandboxed Program
    loads into a container of its own) creates state that the whole process shares, whoever loads it first, so the
    code that loads it is not its caller, which would own that state.

    A trusted build (SandboxManager::createTrustedBuildCall()) runs its creator's code: entered by another Program's
    code, the code of the Program that created the capability is that Program's code, as a closure's is.  A Program
    that a build created is a Program like any other, whose code is its own; a module that a build loaded first serves
    the code that calls it, as any module does.  The code of a Program that several tenants can run code in (a shared
    Program that a build created, with an expression, for example) identifies no tenant: what it owns is shared by
    all of them.

    The caller is unknown, and the function fails, where the code that the running code serves cannot be identified:
    - the initialization of library code, and the threads and tasks that it starts, whoever loads it (qore#7077)
    - the module code of a trusted build that module code created, and the threads and tasks that it starts:
      a build creates shared state for whichever caller needs it first, so the code that entered it is not the caller
      (it would own that state); also a build that its creator's own code entered
    - work that started on a thread that no code submitted (an I/O callback, a signal handler), when no Program that
      is not a module's runs in it

    An unknown caller must be treated as not being any given Program (fail closed).  It does not replace the sandbox
    checks (see qore_check_process_wide_registration()), which consider every sandbox that governs the running code.

    @param id set to the ID of the caller Program (see QoreProgram::getProgramId()), or to the maximum value of
    \c qore_program_id_t if it is unknown

    @return 0 if the caller Program was found, -1 if it is unknown

    @since %Qore 3.0
*/
DLLEXPORT int qore_get_caller_program_id(qore_program_id_t& id);

//! Returns the caller Program: the Program whose code called the running code (qore#6852)
/** See qore_get_caller_program_id() for the caller Program and when it is unknown

    @return the caller Program, which is not referenced and is valid during the call only, or nullptr if it is unknown

    @since %Qore 3.0
*/
DLLEXPORT QoreProgram* qore_get_caller_program();

//! defined if qore_get_caller_program_id() and qore_get_caller_program() are available
#define QORE_HAVE_CALLER_PROGRAM 1

//! Returns the Program that compiled the code that made the innermost builtin call (qore#7028)
/** Called in the C++ code of a builtin function or method, this returns the Program whose code called it.  A binary
    module whose sandbox checks decide by the code that calls it uses it: neither the current Program
    (getProgram()) nor the Program context of the call (qore_get_call_program_context()) names that code when the call
    entered another Program, such as a method of a class or an object that another Program owns (a class that a
    module created for a Program with QoreBuiltinClass(QoreProgram*, ...), as language bridge modules do).

    The Program is the one that compiled the calling code, in every execution mode (also in JIT and AOT code):
    - the Program that the builtin call's frame records: the Program of the code that made the call
    - for code that runs in another Program than the one that compiled it, the Program that compiled it: such code is
      that Program's code wherever it runs

    A callback, closure or call reference reports the Program of the code that runs in it, not the Program of the
    code that called it: a closure that a Program created runs that Program's code, wherever it is called and whoever
    calls it, so the builtins that it calls report the closure's Program.  This holds for a call reference to a
    builtin too: the builtin's call is made by the code that created the reference, so a Program that gives others a
    call reference to a builtin gives them its own identity for the checks of the builtin's module.  A reference to a
    builtin that calls code by name (call_function(), call_function_args(), call_builtin_function() and similar) gives
    them that identity for every builtin of every module: host code that hands such a reference to sandboxed code hands
    it the host's identity for all module checks.

    Unlike qore_get_caller_program(), library code is not resolved to the code that it serves: a builtin that the
    code of a module calls reports the module's Program.

    The call site is that of the builtin call that runs, which is not always code that acts for the module: the call
    of a builtin destructor is made by the code that released the last reference to the object, whoever that is, so
    a destructor must not decide what may be done with the call site.

    The result is meaningful only in the C++ code of the builtin function or method that the library called (the body
    of its variant), before that code pushes a stack location of its own (QoreExternalRuntimeStackLocationHelper) or
    calls %Qore code.  Other C++ code of a module that runs while a builtin runs gets the call site of that outer
    builtin, which is not its caller: the C++ code of a call reference of the module that a builtin such as
    call_function() or sort() runs, or of a hook that the library calls for an object's private data.

    The function fails closed: it returns nullptr where the calling code cannot be identified, which the caller must
    treat as unknown code, and so as restricted code (it refuses what it would refuse a sandboxed caller):
    - on a thread that is not a %Qore thread (without %Qore thread data)
    - when the innermost frame of the thread's call stack is not the frame of a builtin call
    - when the builtin was not called by %Qore code, directly or through builtins that that code called that make
      their calls in the same Program (call_function() with a name, for example): a builtin that makes its calls in
      another Program (Program::callFunction() of a builtin) is not the code that the call is made for, and the
      Program that it makes the call in is not the calling code's
    - when the builtin, a builtin between it and the calling code, or the calling code itself was called through a
      call reference or closure whose sandbox provenance (the sandbox of the code that created it, see
      QoreSandboxProvenanceHelper) does not govern the Program that the frame records: a call reference or closure
      records the Program that its call enters, which is not the creating code's when it was obtained from another
      Program (Program::getCallReference(), a closure that an expression of another Program creates), and such a
      Program is not the code that made the call; a library module's Program is not judged by the code that it serves.
      This also holds for a call reference or closure that the Program's own code creates while sandboxed code called
      it, which records that sandbox; Program::callFunction() of the same user function by the sandboxed code still
      reports the Program, as the builtin calls of that function are the Program's code.  The call of a reference to a
      builtin method or static method runs in the Program that created the reference if that Program is sandboxed, and
      is its code; otherwise it is judged as a whole, as the builtin's frame records the calling code's Program.
      A builtin call in an argument expression of a call of a closure or of a reference to user code (a function or
      method with no builtin variant) is the calling code's own call (the Program that that code runs in) in every
      execution mode, as the calling code evaluates the arguments before the call, also when the call enters the
      calling code's own Program.  A default argument value is evaluated by the called code, and fails closed when the
      call enters the calling code's own Program, where it cannot be told from the calling code.  An argument of a call
      of a reference to a builtin, or to a function or method with builtin variants, fails closed when it is evaluated
      inside the call, which depends on the execution mode and the code path
    - while a call of a call reference or closure with sandbox provenance runs that the library could not record for
      lack of memory
    - when the frame records no Program

    A builtin call with no frame of Qore code below it (the first call of a thread, such as the builtin call of a
    \c background expression, also through call_function() with a name) reports the Program of its frame: for a
    \c background expression, the Program that the expression runs in, which is the Program of the code that holds it,
    unless the sandbox that the thread inherited from the code that started it does not govern that Program.

    @return the Program of the code that made the innermost builtin call, which is not referenced and is valid during
    the call only, or nullptr if that code cannot be identified; a caller that keeps it longer takes a reference of its
    own while the call runs (QoreProgram::depRef(), for example)

    @par Example:
    @code{.cpp}
// a builtin method of a class that the module created for a Program: refuses the call if the calling code is
// sandboxed or cannot be identified
QoreProgram* pgm = qore_get_builtin_call_site_program();
if (!pgm || my_module_program_is_sandboxed(pgm)) {
    xsink->raiseException("PERMISSION-DENIED", "...");
    return QoreValue();
}
    @endcode

    @see
    - _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM
    - qore_get_caller_program()

    @since %Qore 3.0
*/
DLLEXPORT QoreProgram* qore_get_builtin_call_site_program();

//! defined if qore_get_builtin_call_site_program() is available (qore#7028)
#define _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM 1

//! Returns the sandbox of the code that created a Program or added code to it (qore#7028)
/** A Program that sandboxed code created, or that sandboxed code added code to, keeps the sandbox of that code, which
    governs the Program's code together with the Program's own sandbox wherever its code runs: such a Program is
    sandboxed even when it has no sandbox manager of its own, or one that restricts nothing.  QoreSandboxManagerHelper
    with a Program returns only the Program's own manager (the one set with QoreProgram::setSandboxManager()); a binary
    module that decides whether code of a Program is sandboxed (code of the Program that the module runs outside the
    Program's calls, for example) checks both.

    The sandbox has two managers, read together:
    - the governing manager: the manager that governed the creating code (interrupts, limits, isolation domains, and
      the restrictions of the code)
    - the policy manager: the manager of the policy checks of the creating code (filesystem, network, process and
      uncontrolled-API policy), resolved as a policy check resolves it: for a Program that trusted code created for a
      sandboxed caller under a policy barrier or a system-policy capability, the caller's sandbox

    Either can be nullptr; both are nullptr for a Program that code that no sandbox governed created and changed.  The
    managers are never to be installed as the manager of another Program: they add to the sandbox of the code that
    calls the Program, and would govern that Program's code alone.

    In the teardown of the Program (when it is deleted, or cleared at the end of the process), the managers are
    returned until everything that can run code has been released: the code and the values of the Program, whose
    release can run destructors, and the data that modules keep in it (QoreProgram::setExternalData()), so a module
    that asks in a destructor, while its data is released, or on another thread meanwhile, gets them, and they govern
    the code of the Program until then.  After that, and for a Program that has been destroyed, nothing is returned,
    and qore_program_lost_sandbox() returns true: the caller must hold a reference to \a pgm (a strong or a dependency
    reference) for the call, which also keeps it from being destroyed.

    @param pgm the Program, which the caller holds a reference to; nullptr returns nullptr (and sets \a policy to
    nullptr): a null Program gives no manager, which does not mean that the code concerned is unrestricted, so a
    module must refuse a null Program (an unknown caller, see qore_get_builtin_call_site_program()) before it takes
    the result as unrestricted
    @param policy if not nullptr, set to the policy manager, referenced, or nullptr; the caller must call deref() on
    it if it is not nullptr

    @return the governing manager of the creating code, referenced, or nullptr; the caller must call deref() on it if
    it is not nullptr

    @par Example:
    @code{.cpp}
QoreSandboxManager* policy = nullptr;
SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(pgm, &policy));
SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
// the rule of the module for a Program's own manager, applied to both (here: any restriction, or no uncontrolled APIs)
auto restricts = [] (const QoreSandboxManager* sm) -> bool {
    return sm && (sm->restricts() || !sm->getUncontrolledApiPolicy());
};
bool sandboxed = restricts(*creator) || restricts(*creator_policy);
    @endcode

    @see
    - _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    - QoreSandboxManagerHelper

    @since %Qore 3.0
*/
DLLEXPORT QoreSandboxManager* qore_program_get_creator_sandbox(const QoreProgram* pgm,
        QoreSandboxManager** policy = nullptr);

//! defined if qore_program_get_creator_sandbox() is available (qore#7028)
#define _QORE_HAS_PROGRAM_CREATOR_SANDBOX 1

//! Returns true if a Program lost a sandbox manager: its own one, or that of its creator
/** The managers of a Program are its own one (QoreSandboxManagerHelper) and those of the sandbox of its creator
    (qore_program_get_creator_sandbox()).  The Program lost its own one if it had one and has none now, also while it
    has one of its creator: the deletion of the Program released it, or the host removed it with
    QoreProgram::setSandboxManager().  It lost those of its creator once its deletion released them.

    A module that decides from the managers whether it can trust the code of a Program asks this question <b>after</b>
    it has read the managers: a Program that lost one is not a Program that no sandbox restricts.  A living Program
    whose own manager the host removed counts as sandboxed with this question, until it gets another manager of its
    own.

    Each Program has its own answer.  A Program that is created by code of a Program from which the host has removed the
    sandbox never had a sandbox itself, so it did not lose one.

    A host that gives a Program another manager replaces it with one call of QoreProgram::setSandboxManager().  If it
    removes the manager first and sets the new one later, a module that asks in between can read no manager and then get
    false here, as the new manager has been set by then.

    @param pgm the Program, whose memory the caller keeps with a reference (a strong or a dependency reference);
    nullptr, an unknown Program, returns true

    @return true if the Program lost its own manager or its creator's, also one that restricted nothing; false if it
    has every manager that it had, or one that replaced it, or never had any

    @par Example:
    @code{.cpp}
QoreSandboxManagerHelper own(pgm);
QoreSandboxManager* policy = nullptr;
SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(pgm, &policy));
SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
bool refused = restricts(own.get()) || restricts(*creator) || restricts(*creator_policy)
    || qore_program_lost_sandbox(pgm);
    @endcode

    @see
    - _QORE_HAS_PROGRAM_LOST_SANDBOX
    - qore_program_get_creator_sandbox()

    @since %Qore 3.0
*/
DLLEXPORT bool qore_program_lost_sandbox(const QoreProgram* pgm);

//! defined if qore_program_lost_sandbox() is available
#define _QORE_HAS_PROGRAM_LOST_SANDBOX 1

//! defined if a deleted Program whose sandboxes trusted its code does not make the work that continues it restricted
//! (qore#9373)
/** A sandboxed %Program keeps, once it is deleted, the trust of the sandboxes that governed it as they were when it
    released them (qore#9373): if every one of them (its own, the sandbox of the code that created it or added code to
    it, and that code's policy sandbox) trusted its code with uncontrolled APIs, code that runs with the deleted
    %Program on its call stack (for example the host calling a method of a Program object that the code of the deleted
    %Program created, and parsing code in that %Program) is not restricted code for what it captures and marks: a
    thread, a closure or a parse context that it creates is not restricted by the rule that restricts the work that
    trusted code continues for restricted code, and so, for example, qore_sandbox_allows_uncontrolled_apis() allows
    uncontrolled APIs there as it did while the creator existed.  Before, such a %Program counted as restricted code (it
    could not be told trusted), and a binary module that refuses uncontrolled APIs to restricted code (a class handler
    that loads foreign classes, for example) refused code in a %Program whose creator %Program was deleted, also when
    the creator's sandbox trusted its code.

    The questions about the code of the deleted %Program itself still fail closed:
    SandboxManager::isFromRestrictedProgram() and SandboxManager::isCodeFromRestrictedProgram() report it restricted.
    A deleted %Program whose released sandboxes did not all trust its code is restricted code, as before.

    @since %Qore 3.0
*/
#define _QORE_HAS_SANDBOX_RELEASED_PROGRAM_TRUST 1

//! defined if the library withholds the non-public state of a lent object from code restricted from a lent domain
/** The formatting, serialization and deserialization of an object with lent state withhold the non-public state of
    the classes that trusted code declared from code that is restricted from the file system, the network or external
    information by its parse options, as from sandboxed code (qore#7983); before, only sandboxed code was refused it.
    An object has lent state if code that is not restricted from a lent domain created it for code that it lends to
    (see @ref sandbox_lent_objects): an object that the host lends, the objects that the methods of such an object
    create (also of another module's class), the objects created under a host grant, and copies of them.  The rule
    applies under the trusted serialization APIs as well: it is decided for the code that calls the API, so a module
    that calls them for a restricted caller still gets the state withheld.

    A binary module that relies on the rule (for example one that formats or serializes such objects for a restricted
    caller and leaves the decision to the library) checks this macro, which is defined in
    <tt>qore/QoreSandboxManager.h</tt> (not included by <tt>qore/Qore.h</tt>), not the macros of other features of
    the same release.

    @since %Qore 3.0
*/
#define _QORE_HAS_LENT_STATE_SERIALIZATION 1

//! defined if the uncontrolled-API policy of sandboxes is available
/** QoreSandboxManager::setUncontrolledApiPolicy(), QoreSandboxManager::getUncontrolledApiPolicy() and
    qore_sandbox_allows_uncontrolled_apis()

    @since %Qore 3.0
*/
#define _QORE_HAS_SANDBOX_UNCONTROLLED_API_POLICY 1

// ---- restriction classes of uncontrolled APIs (QORE_HAVE_UNCONTROLLED_API_ENFORCEMENT, qore#7832) ----
//! The restriction classes that the runtime of an uncontrolled API may enforce itself (qore#7832)
/** The builtins of the @ref QDOM_UNCONTROLLED_API functional domain (the JavaScript and TypeScript programs of the
    \c v8 module, the Python objects of the \c python module, the Java classes of the \c jni module) run code that
    %Qore's restrictions do not see.  Code that is restricted from one of these classes (by its parse options:
    \c PO_NO_FILESYSTEM, \c PO_NO_NETWORK, \c PO_NO_EXTERNAL_PROCESS) is refused such a builtin, exactly where and as
    \c PO_NO_UNCONTROLLED_APIS refuses it, unless the module that provides the builtin declares that its runtime
    enforces that class itself (qore_module_declare_enforced_domains(), QoreClass::setEnforcedDomains()).

    Process control (\c PO_NO_PROCESS_CONTROL) and thread control (\c PO_NO_THREAD_CONTROL) are not classes: code with
    those restrictions may still use uncontrolled APIs, whose runtimes do not apply them (a known gap).

    @since %Qore 3.0
*/
#define QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS (QDOM_FILESYSTEM | QDOM_NETWORK | QDOM_EXTERNAL_PROCESS)

//! Returns the restrictions that refuse an uncontrolled API whose runtime enforces the given classes
/** @param restrictions parse options or functional-domain restrictions (\c PO_* / \c QDOM_* bits, for example the
    parse options of a Program, or QoreModuleCommandRestrictions::getParseOptions())
    @param enforced the restriction classes that the runtime enforces (bits of
    @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS; other bits are ignored)

    @return the bits of \a restrictions that refuse the API: \c PO_NO_UNCONTROLLED_APIS, and the classes of
    @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that are restricted and not in \a enforced; 0 if the API is allowed

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_uncontrolled_api_refused_options(int64 restrictions, int64 enforced);

//! Returns true if the code of a Program is refused an uncontrolled API whose runtime enforces the given classes
/** Decided by the parse options of the Program as for the builtins of the domain at parse time: a library module's
    Program that its module header trusts with \c UNCONTROLLED_API is not refused for the classes (its module is
    trusted with what the APIs reach).  A module uses it where it runs foreign code for a Program outside the checks
    of the builtins, for example while it resolves a name in the Program's namespace (a class handler).

    @param pgm the Program; nullptr is refused (fail closed)
    @param enforced the restriction classes that the runtime enforces

    @since %Qore 3.0
*/
DLLEXPORT bool qore_program_refuses_uncontrolled_apis(const QoreProgram* pgm, int64 enforced);

//! Raises an exception and returns -1 if a handle to a function of \a fpgm may not be made by a lookup by name
/** In a call of a Program for code restricted from external information (see Program::callFunction()), the code of
    the Program answers for its borrower only while the call lasts.  A handle that a module makes of the Program's
    own code (a reflection API function object) cannot carry the record of the call, so that code would run as the
    code of the Program outside of it; the handle is refused (fails closed), as an object of a class of the Program
    that is made by name is.  A function of a builtin or a module, which is library code and acts for its caller, is
    not refused.

    @param fpgm the Program that owns the function, or nullptr if the function is builtin
    @param name the name of the function, for the exception text
    @param xsink the exception sink

    @return 0 if the handle may be made, -1 with a \c REFLECTION-ACCESS-ERROR exception raised if it may not

    @since %Qore 3.0
*/
DLLEXPORT int qore_lent_call_check_function_by_name(const QoreProgram* fpgm, const char* name, ExceptionSink* xsink);

//! Returns the restriction classes that the code running on the current thread is restricted from
/** The bits of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS in the effective run-time parse options of the running
    code and in the restrictions of its calling code (the qore_caller_restricts_domain() rule).  It allocates nothing,
    so a runtime can check it at each entry from %Qore code.  On a thread that %Qore does not know it returns every
    class (fail closed).

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_caller_uncontrolled_api_restricted_classes();

class QoreClass;
class QoreExternalVariant;

//! Returns the restriction classes that code restricted from them is refused a class for, in addition to its
//! functional domain (QoreClass::getDomain())
/** The classes of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that the runtime of a class of the
    @ref QDOM_UNCONTROLLED_API domain does not enforce, with those of its parent classes of the domain; 0 for a class
    without the domain.  Code that checks the functional domain of a class itself (reflection) checks these bits as
    well, as restricting domains.  The relief of library code is not applied: code that checks the domains itself for
    another caller (reflection) refuses library code these classes as well (fail closed).

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_class_uncontrolled_api_refused_classes(const QoreClass& cls);

//! Returns the restriction classes that code restricted from them is refused a function or method variant for, in
//! addition to its functional domain (QoreExternalVariant::getDomain())
/** The classes of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that the runtime of a builtin variant of the
    @ref QDOM_UNCONTROLLED_API domain does not enforce (for a method: its class's runtime); 0 for a user variant and
    for a variant without the domain; without the relief of library code, as
    qore_class_uncontrolled_api_refused_classes()

    @since %Qore 3.0
*/
DLLEXPORT int64 qore_variant_uncontrolled_api_refused_classes(const QoreExternalVariant& variant);

//! Returns true if the sandboxes that govern the calling code refuse an uncontrolled API whose runtime enforces the
//! given restriction classes
/** True if a governing sandbox refuses uncontrolled APIs (see qore_sandbox_allows_uncontrolled_apis()), or allows them
    but restricts a class that \a enforced does not have: its file-system policy restricts
    (QoreSandboxManager::filesystemRestricts(): \c FILESYSTEM) or its network policy does
    (QoreSandboxManager::networkRestricts(): \c NETWORK); a sandbox has no process policy.  The sandboxes are
    resolved as qore_sandbox_allows_uncontrolled_apis() resolves them for \a purpose.  Fails closed: true on a
    thread that %Qore does not know.

    A module uses it where it runs foreign code for its caller outside the checks of the builtins (the builtins of
    the \c UNCONTROLLED_API domain and the module commands are checked by %Qore), with the classes that its runtime
    enforces (qore_module_get_enforced_domains()).

    @param enforced the restriction classes that the runtime enforces (bits of
    @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)
    @param purpose how the governing sandboxes are resolved: QoreSandboxManagerHelper::Policy for the check of an
    operation (a policy barrier or system-policy capability of trusted code lifts the policy), as the builtins use

    @return true if an uncontrolled API whose runtime enforces \a enforced is refused to the calling code

    @since %Qore 3.0
*/
DLLEXPORT bool qore_sandbox_refuses_uncontrolled_api_classes(int64 enforced,
        QoreSandboxManagerHelper::Purpose purpose);

//! defined if qore_sandbox_refuses_uncontrolled_api_classes() and
//! QoreModuleCommandContext::getSandboxRestrictedClasses() are available
#define QORE_HAVE_SANDBOX_UNCONTROLLED_API_CLASSES 1

//! defined if @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS, qore_uncontrolled_api_refused_options(),
//! qore_program_refuses_uncontrolled_apis(), qore_caller_uncontrolled_api_restricted_classes(),
//! qore_class_uncontrolled_api_refused_classes(), qore_variant_uncontrolled_api_refused_classes(),
//! QoreCallerRestrictionSnapshot, qore_module_declare_enforced_domains(), qore_module_get_enforced_domains(),
//! QoreModuleEnforcementScope, QoreModuleCommandRestrictions::getCallerRestrictions(int64),
//! QoreClass::setEnforcedDomains() and QoreClass::getEnforcedDomains() are available
#define QORE_HAVE_UNCONTROLLED_API_ENFORCEMENT 1
// ---- end of restriction classes of uncontrolled APIs ----

//! defined if the raw datasource policy of sandboxes is available (qore#8320)
/** QoreSandboxManager::setRawDatasourcePolicy(), QoreSandboxManager::getRawDatasourcePolicy(),
    QoreSandboxManager::getRawDatasourcePolicySetting() and qore_sandbox_allows_raw_datasources()

    @since %Qore 3.0
*/
#define _QORE_HAS_SANDBOX_RAW_DATASOURCE_POLICY 1

//! defined if the raw SQL policy of sandboxes is available (qore#9135)
/** QoreSandboxManager::setRawSqlPolicy(), QoreSandboxManager::getRawSqlPolicy() and
    qore_caller_program_allows_raw_sql()

    @since %Qore 3.0
*/
#define _QORE_HAS_SANDBOX_RAW_SQL_POLICY 1

// ---- sandbox enforcement level (QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL): caller query ----
//! Returns true if the owner rules apply to the code running on the current thread
/** The owner rules keep the code of a sandbox at the enforcement level @ref QSEL_TENANT_ISOLATION from changing or
    reading the state of objects that its sandbox did not create (QoreSandboxManager::setEnforcementLevel()).  They
    apply if the calling code is sandboxed or acts for sandboxed code (decided as qore_check_process_wide_registration()
    decides it) and a sandbox that governs it, resolved as QoreSandboxManagerHelper::All resolves it (the sandboxes of
    the call stack, of the objects and callbacks that the code runs, of the thread's start and of a sandboxed caller
    that the code acts for), has the level @ref QSEL_TENANT_ISOLATION: the strictest level of the governing sandboxes
    decides.  Fails closed: sandboxed code that no sandbox manager governs is subject to them.

    It reveals only whether the calling code is isolated, so it is not restricted itself.

    @return true if the owner rules apply to the calling code, false if it is trusted or every sandbox that governs it
    has the level @ref QSEL_CODE_SAFETY

    @since Qore 3.0
*/
DLLEXPORT bool qore_caller_tenant_isolated();

//! defined if the enforcement level of sandboxes is available
/** QoreSandboxEnforcementLevel, QoreSandboxManager::setEnforcementLevel(),
    QoreSandboxManager::getEnforcementLevel(), QoreSandboxManager::isEnforcementLevelFixed() and
    qore_caller_tenant_isolated()

    @since %Qore 3.0
*/
#define QORE_HAVE_SANDBOX_ENFORCEMENT_LEVEL 1
// ---- end of sandbox enforcement level: caller query ----

// ---- sandbox object owner check (QORE_HAVE_SANDBOX_OBJECT_OWNER_CHECK) ----
class QoreObject;

//! Returns true if the calling code may change or read the state of an object as its owner
/** Trusted code may change any object.  Code that is sandboxed or acts for sandboxed code (as decided for
    qore_check_process_wide_registration()), at the enforcement level @ref QSEL_TENANT_ISOLATION, may change an object
    only if its sandbox created it: if every sandbox manager at that level that governs the code also governed the
    creation of the object; code that only sandboxes at the level @ref QSEL_CODE_SAFETY govern owns every object.
    It fails closed: sandboxed code that no sandbox manager governs, and code whose sandbox cannot be resolved, owns
    no object.  The provenance that the calls of the methods of \a obj applied for it does not count (unless code of
    another object of that provenance, such as a copy of \a obj, runs under it), nor that of the receiver of the
    builtin method that makes the check (in the builtin's own code, not in %Qore code that it calls back), so that
    trusted code may change an object that trusted code created while it served sandboxed code, as it may change any
    object.  The C++ counterpart of
    \c SandboxManager::isObjectOwnedByCaller().

    A binary module's setter of state that other code relies on (such as a logger of an object that can be shared)
    uses qore_check_caller_owns_object(); code that passes such state on to another object as a side effect of an
    operation for its caller uses this function to leave the change out.

    @param obj the object to check

    @return true if the calling code is trusted or its sandbox created \a obj, false if not

    @since Qore 3.0
*/
DLLEXPORT bool qore_caller_owns_object(const QoreObject& obj);

//! Refuses a change to an object by sandboxed code whose sandbox did not create it
/** Decides as qore_caller_owns_object() does.  The C++ counterpart of \c SandboxManager::checkObjectOwnedByCaller().

    @param obj the object to check
    @param what what the caller tried to do, for the exception (ex: \c "change the logger of")
    @param xsink raises \c SANDBOX-OBJECT-ACCESS-ERROR if the calling code does not own \a obj

    @return 0 if the calling code owns \a obj, -1 if an exception was raised

    @since Qore 3.0
*/
DLLEXPORT int qore_check_caller_owns_object(const QoreObject& obj, const char* what, ExceptionSink* xsink);

//! Refuses the explicit deletion of an object for the calling code that the calling code may not delete
/** For a binary module's API that deletes an object for its caller (such as a call of a destructor with the
    reflection API).  The checks are made in the order of the \c delete operator: a system constant object is never
    deleted (\c SYSTEM-OBJECT-ERROR); code that is restricted or acts for restricted code cannot delete a shared object
    (\c SHARED-OBJECT-ERROR, see \c SandboxManager::shareObject()), whoever created it; then the owner check of
    qore_check_caller_owns_object() (\c SANDBOX-OBJECT-ACCESS-ERROR); then the functional domains that deleting an
    object of its class needs, such as \c EMBEDDED_LOGIC for a \c Program (\c INVALID-FUNCTION-ACCESS)

    @param obj the object to delete
    @param xsink for the exception if the deletion is refused

    @return 0 if the calling code may delete \a obj, -1 if an exception was raised

    @since Qore 3.0
*/
DLLEXPORT int qore_check_caller_deletes_object(const QoreObject& obj, ExceptionSink* xsink);

//! defined if qore_caller_owns_object(), qore_check_caller_owns_object() and qore_check_caller_deletes_object() are
//! available
/** @since %Qore 3.0
*/
#define QORE_HAVE_SANDBOX_OBJECT_OWNER_CHECK 1
// ---- end of sandbox object owner check ----

// ---- sandbox governed object query (_QORE_HAS_SANDBOX_GOVERNED_OBJECT_QUERY) ----
//! Returns true if the object itself was created while a sandbox governed the code that created it
/** The C++ counterpart of \c SandboxManager::isGovernedObject(), which documents what counts.  Only what the object
    recorded when it was created (or copied) is read: not its members, the objects that it refers to, or the
    %Program of its class.  Fails closed: an object whose creation cannot be told to be the host's is governed.  It
    tells nothing about which sandbox governed the creation.

    @param obj the object

    @return true if a sandbox governed the creation of \a obj, or if that cannot be ruled out; false if the host's
    code that no sandbox governed created it

    @since Qore 3.0; check for \c _QORE_HAS_SANDBOX_GOVERNED_OBJECT_QUERY
*/
DLLEXPORT bool qore_object_is_sandbox_governed(const QoreObject& obj);

//! defined when qore_object_is_sandbox_governed() is available: whether an object itself was created while a sandbox
//! governed the code that created it, the C++ counterpart of \c SandboxManager::isGovernedObject()
/** @since %Qore 3.0 (qore#9328)
*/
#define _QORE_HAS_SANDBOX_GOVERNED_OBJECT_QUERY 1
// ---- end of sandbox governed object query ----

// ---- sandbox object transfer (QORE_HAVE_SANDBOX_OBJECT_TRANSFER) ----
//! Hands an object that trusted code created to the sandboxed code that it serves, which then owns it
/** An object is owned by a sandbox if sandboxed code created it (or trusted class code did directly in a method of an
    object that the sandbox owns); an object that trusted code creates while it serves sandboxed code is governed by
    that code's sandbox but owned by none, so that a shared object that trusted code creates lazily, for example, does
    not become the object of whichever sandboxed caller came first.  Trusted code that creates an object for the
    sandboxed code that it serves (a factory, or host code that configures the object for its caller) hands it to that
    code with this function; the transfer is one-way.

    It is refused (\c SANDBOX-ACCESS-ERROR) for sandboxed code, for an object that a sandbox owns already, when no
    sandboxed caller is served, and for an object that was not created while the caller was served (its provenance
    does not name the caller's sandbox): so that an object that exists already, such as a shared object, is never
    handed to a sandbox by mistake.  To give the caller such an object, create a new object while serving the caller
    and transfer that; a copy of such an object cannot be transferred either, as it keeps the provenance of the object
    that it copies.

    @param obj the object to hand over
    @param xsink raises \c SANDBOX-ACCESS-ERROR if the transfer is refused

    @return 0 if the caller owns \a obj now, -1 if an exception was raised

    @since Qore 3.0
*/
DLLEXPORT int qore_transfer_object_to_caller(QoreObject& obj, ExceptionSink* xsink);

//! defined if qore_transfer_object_to_caller() is available
/** @since %Qore 3.0
*/
#define QORE_HAVE_SANDBOX_OBJECT_TRANSFER 1
// ---- end of sandbox object transfer ----

//! defined if SandboxManager::callGoverned() is available (qore#7052)
#define _QORE_HAS_SANDBOX_CALL_GOVERNED 1

//! defined if the file-system and network rules of a sandbox manager can be changed while the manager is in use
/** A rule added to a manager in use governs the next check of every object and thread that recorded the manager; a
    check in progress completes against the rules that it began with, and every check applies one consistent set of
    rules (see @ref fsm_live_rules and @ref nsm_live_rules)

    @since %Qore 3.0
*/
#define QORE_HAVE_SANDBOX_LIVE_RULE_UPDATE 1


//! RAII barrier that stops a sandboxed CALLER's policy from being inherited
/** Sandbox policy normally propagates across program boundaries: code in a Qore-language
    module executes in the module's own QoreProgram, which has no manager of its own, so
    resolution walks out to the calling program and the module inherits the caller's sandbox.
    That is what stops a module from being used to bypass a sandbox, and it is the correct
    default.

    It is wrong, however, for trusted infrastructure that must use a SYSTEM resource while
    acting on a sandboxed caller's behalf -- reading a service-account credential to
    authenticate an outbound API call, for example.  There the caller must not be able to
    reach the resource, but the infrastructure must.

    Establishing this barrier around such a call stops policy resolution at the Program
    context that is current when the barrier is established, so the caller's policy is not
    inherited.  Two properties make it narrow:

    - it does not lift the managers of Programs entered inside the barrier, so if the barriered
      code calls back into sandboxed code (a callback), that code, and any module code it
      calls, is still checked against its sandbox
    - it applies to filesystem/network POLICY only.  Interrupt and force-terminate checks
      resolve unchanged, so a barriered call stays cancellable

    Object and callback provenance remains active through this barrier. Privileged operations that must mask
    provenance register a fixed capability during trusted startup with SandboxManager::createSystemPolicyCall().

    Scope it as tightly as possible: it is a sanctioned exception to sandbox inheritance, and
    everything executed inside it runs without the caller's policy.

    @par Example:
    @code{.cpp}
    {
        QoreSandboxPolicyBarrierHelper barrier;
        // system credential read on the caller's behalf; the caller cannot reach this path
        // except through this trusted entry point
        rv = read_system_credential(path, xsink);
    }
    @endcode

    @see design/module-sandboxing-audit-guide.md

    @since Qore 3.0
*/
class DLLEXPORT QoreSandboxPolicyBarrierHelper {
public:
    //! Establishes the barrier on the current thread
    DLLEXPORT QoreSandboxPolicyBarrierHelper();

    //! Releases the barrier
    DLLEXPORT ~QoreSandboxPolicyBarrierHelper();

    //! Returns true if the barrier is active
    DLLEXPORT operator bool() const {
        return active;
    }

private:
    bool active;

    // non-copyable
    QoreSandboxPolicyBarrierHelper(const QoreSandboxPolicyBarrierHelper&) = delete;
    QoreSandboxPolicyBarrierHelper& operator=(const QoreSandboxPolicyBarrierHelper&) = delete;
};

class QoreSandboxContext;

//! Applies the creation sandbox of an object or callback for the duration of a native invocation
/** Use this guard when a native bridge calls its implementation directly instead of
    ResolvedCallReferenceNode::invoke(). The object or callback must remain alive for construction of the guard.
    The context itself is retained until the guard is destroyed. No guard is needed around invoke().

    @par Example:
    @code{.cpp}
    QoreSandboxProvenanceHelper provenance(callback);
    return execute_native_callback(args, xsink);
    @endcode

    @since %Qore 3.0
*/
class DLLEXPORT QoreSandboxProvenanceHelper {
public:
    //! Creates an inactive guard
    QoreSandboxProvenanceHelper() = default;
    //! Applies an object's creation context; nullptr leaves the guard inactive
    /** @param object the receiver, or nullptr for no context */
    explicit QoreSandboxProvenanceHelper(const QoreObject* object);
    //! Applies a runtime call reference's creation context; nullptr leaves the guard inactive
    /** @param callback the runtime call reference, or nullptr for no context */
    explicit QoreSandboxProvenanceHelper(const ResolvedCallReferenceNode* callback);
    //! Restores the previous context and releases the retained creation context
    ~QoreSandboxProvenanceHelper();
    //! Applies an object's creation context to an inactive guard
    /** @param object the receiver, or nullptr for no context */
    void set(const QoreObject* object);

    QoreSandboxProvenanceHelper(const QoreSandboxProvenanceHelper&) = delete;
    QoreSandboxProvenanceHelper& operator=(const QoreSandboxProvenanceHelper&) = delete;

    //! Internal access to the immutable active context
    /** @return the retained context, or nullptr if inactive */
    const QoreSandboxContext* getContext() const { return context; }
    //! Internal access to the preceding active guard
    /** @return the preceding guard, or nullptr */
    const QoreSandboxProvenanceHelper* getPrevious() const { return previous; }
private:
    QoreSandboxContext* context = nullptr;
    const QoreSandboxProvenanceHelper* previous = nullptr;
    void apply(QoreSandboxContext* captured);

    // applies the sandbox of the caller of a parse or a module load in another Program
    friend class QoreCallerSandboxHelper;
    // applies the origin that an object records for the calls of its builtin methods (qore#7039)
    friend class QoreBuiltinOriginFrame;
};

//! The sandbox that governs the current thread, captured so that it can govern work run on another thread
/** A thread started with q_start_thread() or the \c background operator inherits the sandbox of the code that
    starts it.  A thread that runs work for many callers - a module's worker pool, or a thread that a native library
    owns and that runs callbacks registered by Qore code - must instead govern each piece of work by the sandbox of
    the code that submitted or registered it: capture a QoreSandboxCapture when the work is submitted (in the
    submitting thread) and apply it with QoreSandboxCaptureHelper around the work on the worker thread.

    Without this, the work of a sandboxed caller runs with no sandbox at all, or under the sandbox of whichever
    caller happened to start the worker.

    What the object captured does not change, and the object may be shared between threads.

    @par Example:
    @code{.cpp}
    // when the work is submitted, in the submitting thread
    task->sandbox.reset(new QoreSandboxCapture);
    // on the worker thread
    QoreSandboxCaptureHelper sch(*task->sandbox);
    task->callback->invoke(args, xsink);
    @endcode

    @see @ref QTF_NO_SANDBOX_INHERIT

    @since %Qore 3.0
*/
class DLLEXPORT QoreSandboxCapture {
public:
    //! Captures the sandbox that governs the current thread
    DLLEXPORT QoreSandboxCapture();

    //! Makes a capture of the same sandbox as another capture, without applying it
    /** The copy captures exactly what @p other captured, independently of the sandbox that governs the current
        thread, and it stays valid after @p other is destroyed.  A native bridge that derives a capture from one that
        it holds (for example a policy object captured in a sandbox and used later on any thread) uses this instead of
        applying @p other with QoreSandboxCaptureHelper and capturing again, which would capture the sandbox of the
        current thread when that thread has a %Qore context of its own.

        @since %Qore 3.0
    */
    DLLEXPORT QoreSandboxCapture(const QoreSandboxCapture& other);

    //! Releases the captured sandbox
    DLLEXPORT ~QoreSandboxCapture();

    //! Returns true if a sandbox governed the thread that captured the object
    DLLEXPORT bool isSandboxed() const;

    //! Returns the remaining time in microseconds of the tightest captured wall-time or CPU-time limit, or -1 if none
    /** Returns 0 if any captured time limit has expired, is used up, or could not be enforced.
        Memory-only and stack-only limits are not time limits and do not contribute, nor does the CPU-time limit for
        each period (setCPUPeriodLimit()), which starts again with each period.

        @since %Qore 3.0
    */
    DLLEXPORT int64 timeLimitRemainingUs() const;

    //! Returns true if both objects captured the same sandbox (or both captured none) for code with the same
    //! functional-domain restrictions
    /** Work captured under the same sandbox can be combined, for example into one batch, and run under either
        capture: the work of either then runs with the same restrictions (see QoreSandboxCaptureHelper), and the same
        interrupts end it: the sandboxes of the calls that enclose the capturing code must be the same as well.
    */
    DLLEXPORT bool sameSandbox(const QoreSandboxCapture& other) const;

    //! Returns the policy manager of the captured sandbox, referenced, or nullptr if no policy was captured
    /** The manager is the one that QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy) resolves on a thread
        with no %Qore context of its own while the capture is applied with QoreSandboxCaptureHelper: the captured
        policy manager combined with the policy managers of the captured provenance.  It does not depend on the thread
        that calls it.

        Use it to check an operation against the captured policy explicitly, wherever the check runs, in addition to
        the policy of the current thread (QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)), so that the
        stricter one wins and the capture never lowers the sandbox of the code that uses it.  Applying the capture with
        QoreSandboxCaptureHelper is right for running code on behalf of the capturing code, but it governs the thread
        only as its outermost caller: on a thread that runs a sandboxed Program of its own, that Program's sandbox
        decides, and inside a system-policy call
        (@ref Qore::SandboxManager::createSystemPolicyCall() "SandboxManager::createSystemPolicyCall()") no sandbox
        does, so a policy check made there would not apply the captured policy.  If the capture is also applied with
        QoreSandboxCaptureHelper (for its call budgets and interrupts), resolve the policy of the thread before applying
        it: the applied capture replaces the context that the thread inherited from the code that started it (an
        unsandboxed capture clears it), so a thread that only an inherited sandbox governs would otherwise lose that
        sandbox's policy.

        @return the referenced policy manager (the caller owns the reference), or nullptr if no sandbox governed the
        thread that captured the object, or if the object was captured in a system-policy call, which has the system
        policy (isSandboxed() returns true for such a capture)

        @par Example:
        @code{.cpp}
// a policy object captured when sandboxed code created it, used later on any thread
ReferenceHolder<QoreSandboxManager> policy(capture->getPolicyManagerRef(), xsink);
if (policy && !policy->checkFilesystemAccess(path, QSEC_READ, xsink)) {
    return;  // denied: the exception is raised in xsink
}
// the policy of the code that uses the object applies as well
QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
if (smh && !smh->checkFilesystemAccess(path, QSEC_READ, xsink)) {
    return;
}
        @endcode

        @since %Qore 3.0
    */
    DLLEXPORT QoreSandboxManager* getPolicyManagerRef() const;

private:
    QoreSandboxContext* ctx;

    friend class QoreSandboxCaptureHelper;
    friend class QoreCallContextScope;

    // not assignable
    QoreSandboxCapture& operator=(const QoreSandboxCapture&) = delete;
};

//! Governs the current thread by a captured sandbox while the object exists
/** The captured sandbox governs the work as its outermost caller, exactly as if the work ran on a thread that the
    capturing code had started: a Program that the work enters and that has a sandbox manager of its own is still
    governed by that manager.

    The work also runs for the capturing code: it has the functional-domain restrictions of that code (the
    restrictions of a restricted Program that made the capture, or of the restricted caller that library code made it
    for, see @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()") instead of those
    of the code that started the thread, also when no sandbox governed the capturing code.

    @since %Qore 3.0
*/
class DLLEXPORT QoreSandboxCaptureHelper {
public:
    //! Applies the captured sandbox; the capture must remain valid while the helper exists
    DLLEXPORT QoreSandboxCaptureHelper(const QoreSandboxCapture& capture);

    //! Restores the sandbox that governed the thread before
    DLLEXPORT ~QoreSandboxCaptureHelper();

private:
    const QoreSandboxContext* old_ctx = nullptr;
    bool active = false;

    // non-copyable
    QoreSandboxCaptureHelper(const QoreSandboxCaptureHelper&) = delete;
    QoreSandboxCaptureHelper& operator=(const QoreSandboxCaptureHelper&) = delete;
};

class QoreModuleCommandContext;
class qore_caller_restriction_snapshot_private;

//! The restriction classes and the sandbox of the code that creates something, for a runtime that enforces them later
/** The runtime of an uncontrolled API that enforces a restriction class itself (see
    @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) takes a snapshot when %Qore code creates its program, interpreter
    or object, and checks each foreign operation of a class against it; it also checks the code that enters it, with
    qore_caller_uncontrolled_api_restricted_classes() and QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy).
    The stricter answer wins.  Objects of a runtime that the creator gives to other code are capabilities of the
    creator: the snapshot keeps the creator's authority.

    The snapshot references the governing sandbox managers, not the Programs: it stays valid after the creating Program
    is deleted, and a manager's later reconfiguration applies to it.  It is immutable: it can be copied and used from
    any thread at the same time.

    It never throws: if it cannot be taken for lack of memory, or on a thread that %Qore does not know, it restricts
    every class and isSandboxed() is true (fail closed).

    @since %Qore 3.0
*/
class DLLEXPORT QoreCallerRestrictionSnapshot {
public:
    //! Takes a snapshot of the code that calls the running builtin
    DLLEXPORT QoreCallerRestrictionSnapshot();

    //! Takes a snapshot of the code that issued a module command
    /** A module command handler runs with the target Program current (QoreModuleCommandContext::getTargetProgram());
        the restriction classes are those of the code that issued the command (QoreModuleCommandContext's
        restrictions), and isSandboxed() is also true if the issuer is sandboxed
    */
    DLLEXPORT explicit QoreCallerRestrictionSnapshot(const QoreModuleCommandContext& ctx);

    //! Makes a snapshot that shares the state of another
    DLLEXPORT QoreCallerRestrictionSnapshot(const QoreCallerRestrictionSnapshot& old);

    //! Releases the snapshot
    DLLEXPORT ~QoreCallerRestrictionSnapshot();

    //! Returns the classes (@ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS bits) that the parse options of the code
    //! that took the snapshot restrict (the basis of the checks of the builtins of the domain; the code of a library
    //! module trusted with uncontrolled APIs is relieved of the file-system and network classes of its own Program)
    DLLEXPORT int64 getCodeRestrictedDomains() const;

    //! Returns the classes that the calling code is restricted from (the qore_caller_restricts_domain() rule)
    DLLEXPORT int64 getCallerRestrictedDomains() const;

    //! Returns the classes that the calling code is restricted from as qore_caller_lent_to_restricts_domain() sees it
    DLLEXPORT int64 getLentToRestrictedDomains() const;

    //! Returns the union of getCodeRestrictedDomains(), getCallerRestrictedDomains() and
    //! getLentToRestrictedDomains(): the fail-closed default
    DLLEXPORT int64 getRestrictedClasses() const;

    //! Returns true if getRestrictedClasses() has any of the bits of \a domains
    DLLEXPORT bool restricts(int64 domains) const;

    //! Returns true if a sandbox governed the code that took the snapshot (also a command issuer that is sandboxed)
    DLLEXPORT bool isSandboxed() const;

    //! Returns the captured policy manager, referenced, or nullptr; see QoreSandboxCapture::getPolicyManagerRef()
    /** nullptr also if the snapshot could not be taken or the manager cannot be resolved for lack of memory: check
        isSandboxed() first, and refuse a sandboxed snapshot without a manager (the check*() methods do)
    */
    DLLEXPORT QoreSandboxManager* getPolicyManagerRef() const;

    //! Returns the captured sandbox, for the call budgets and interrupts of work run on another thread
    /** @return the capture, valid as long as the snapshot, or nullptr if the snapshot could not be taken for lack of
        memory (the work must then be refused)
    */
    DLLEXPORT const QoreSandboxCapture* getSandboxCapture() const;

    //! Checks a file-system access against the snapshot: the restriction class, then the captured policy manager
    /** A snapshot of a sandboxed command issuer whose sandbox was not captured refuses every access (fail closed).

        @return true if the access is allowed; false if it is refused (\c FILESYSTEM-ACCESS-DENIED raised; a refusal
        by the restriction class names \c PO_NO_FILESYSTEM)

        @note must be called on a thread that %Qore knows
    */
    DLLEXPORT bool checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink) const;

    //! Checks a network connection against the snapshot: the restriction class, then the captured policy manager
    /** @return true if the connection is allowed; false if it is refused (\c NETWORK-ACCESS-DENIED raised)

        @note must be called on a thread that %Qore knows
    */
    DLLEXPORT bool checkNetworkAccess(const char* hostname, const struct sockaddr* addr, socklen_t len, int proto,
            ExceptionSink* xsink) const;

    //! Checks a network bind against the snapshot: the restriction class, then the captured policy manager
    /** @return true if the bind is allowed; false if it is refused (\c NETWORK-ACCESS-DENIED raised)

        @note must be called on a thread that %Qore knows
    */
    DLLEXPORT bool checkNetworkBind(const struct sockaddr* addr, socklen_t len, int proto, ExceptionSink* xsink) const;

    //! Checks an operation that starts an external process against the snapshot
    /** @param domain \c QDOM_EXTERNAL_PROCESS; other bits are refused (fail closed)
        @param what what the runtime tried to do, for the exception
        @param xsink raises \c INVALID-FUNCTION-ACCESS if it is refused

        @return 0 if it is allowed, -1 if it is refused
    */
    DLLEXPORT int checkProcess(int64 domain, const char* what, ExceptionSink* xsink) const;

    //! As checkProcess(), without an exception sink, for threads that %Qore does not know
    /** @param reason set to the reason of a refusal if not nullptr

        @return true if it is allowed
    */
    DLLEXPORT bool allowsProcess(int64 domain, std::string* reason) const;

private:
    qore_caller_restriction_snapshot_private* priv;

    QoreCallerRestrictionSnapshot& operator=(const QoreCallerRestrictionSnapshot&) = delete;
};

//! Polling interval for blocking I/O operations in milliseconds
/** The interval at which a blocking wait that cannot be woken directly checks for a cancellation request or program
    interrupt, for example a wait inside a third-party library that exposes neither its descriptors nor an event loop.

    @deprecated a wait on descriptors should use qore_cancellable_poll(), and a library event loop should watch the
    descriptor from qore_cancel_wakeup_register(); both end as soon as cancellation is requested, without polling.
    %Qore itself no longer uses this constant.
*/
#define QORE_IO_POLL_INTERVAL_MS 500

//! Allocates memory that counts against the memory limit of the sandbox the calling code runs in
/** For modules that allocate large buffers for sandboxed code (compression, parsers, machine learning, ...): the
    memory is charged to the sandbox call the current thread runs, like the memory of %Qore values (see
    QoreSandboxManager::setMemoryLimit()), and released when it is freed with q_sb_free(), on any thread.  Outside a
    sandbox call with a memory limit it is a plain allocation.

    The memory must be freed with q_sb_free() and resized with q_sb_realloc() (it has a 16-byte header; the pointer
    returned has the alignment of malloc()).

    @param size the number of bytes to allocate
    @param xsink if not null, the request is checked against the memory limit first, and \c SANDBOX-MEMORY-LIMIT is
    raised instead of allocating if it does not fit; an allocation failure raises an out-of-memory error

    @return the memory, or nullptr if the request does not fit the limit or cannot be allocated (or \a size is 0)

    @since Qore 3.0
*/
DLLEXPORT void* q_sb_malloc(size_t size, ExceptionSink* xsink);

//! Resizes memory allocated with q_sb_malloc(); the change in size is charged or released
/** @param ptr the memory, or nullptr to allocate
    @param size the new size; 0 frees the memory and returns nullptr
    @param xsink if not null, growth is checked against the memory limit first, and \c SANDBOX-MEMORY-LIMIT is raised
    (and \a ptr left unchanged) if it does not fit; an allocation failure raises an out-of-memory error

    @return the resized memory, or nullptr on error, in which case \a ptr is still valid

    @since Qore 3.0
*/
DLLEXPORT void* q_sb_realloc(void* ptr, size_t size, ExceptionSink* xsink);

//! Frees memory allocated with q_sb_malloc() or q_sb_realloc() and releases its charge; nullptr is ignored
/** @since Qore 3.0
*/
DLLEXPORT void q_sb_free(void* ptr);

//! Checks a request for memory against the memory limit of the sandbox the calling code runs in, before it is allocated
/** For a size that a caller gives, or that follows from one, when the memory is not allocated with q_sb_malloc():
    \c SANDBOX-MEMORY-LIMIT is raised if the request does not fit.  Nothing is charged.  Outside a sandbox call with a
    memory limit every request fits.

    @param size the number of bytes; a product that does not fit in a size_t must be given as \c SIZE_MAX
    @param xsink the exception is raised here; must not be null
    @param operation what needs the memory, for the text of the exception

    @return 0 if the request fits, -1 if not (an exception was raised)

    @since Qore 3.0
*/
DLLEXPORT int q_sb_check_alloc(size_t size, ExceptionSink* xsink, const char* operation);

//! The largest size in bytes that q_sb_check_large_alloc() does not check
/** @since %Qore 3.0
*/
constexpr size_t Q_SB_UNCHECKED_BYTES = 64 * 1024;

//! Checks a request for memory as q_sb_check_alloc() does if it is a large one
/** For memory that is charged when it is allocated or given to the caller, such as the data of a read.  A call that is
    over its limit has nothing left, so q_sb_check_alloc() refuses a few bytes there as well; trusted code can go on in
    such a call to finish its cleanup.  A small request is allowed, and the next cancellation point finds the limit.

    @param size the number of bytes; a product that does not fit in a size_t must be given as \c SIZE_MAX
    @param xsink the exception is raised here; must not be null
    @param operation what needs the memory, for the text of the exception

    @return 0 if the request is small or fits, -1 if not (an exception was raised)

    @since %Qore 3.0
*/
inline int q_sb_check_large_alloc(size_t size, ExceptionSink* xsink, const char* operation) {
    return size > Q_SB_UNCHECKED_BYTES ? q_sb_check_alloc(size, xsink, operation) : 0;
}

//! Returns true if a memory limit applies to the code that runs in the calling thread
/** For a size that takes time to determine: if false is returned, q_sb_check_alloc() allows every size.

    @since %Qore 3.0
*/
DLLEXPORT bool q_sb_has_memory_limit();

//! defined if qore_pin_path() and the qore_pinned_path_*() functions are available (qore#8548)
#define _QORE_HAS_PINNED_PATH 1

//! a path checked with the filesystem policy of the calling code and pinned with qore_pin_path(); opaque
struct QorePinnedPath;
struct stat;

//! a flag of qore_pin_path(): an existing link at the path is resolved when the path is pinned
/** The chain of links is followed once, and the directory that holds the file at its end (also a file that does not
    exist yet, at the end of a dangling link) and the name of the file in it are pinned and checked, as an open of
    the path that follows a link does; a link that replaces the file afterwards is not followed
*/
#define QORE_PIN_RESOLVE_LEAF_LINK (1 << 0)

//! a flag of qore_pin_path(): the policy must not deny anything below the path either
/** An operation that gives everything below a directory another path needs it: a rename of a directory, or a new link,
    which makes everything below its target available below the link.  Rules are compared with paths, so without the
    flag only the path itself is checked.  The symbolic links and the files below the path are not looked at.

    The flag applies to the path that is pinned: to the end of the links and to the path of the link itself with
    @ref QORE_PIN_RESOLVE_LEAF_LINK, otherwise to the entry itself.  For a link at the path, these are the rules for
    paths below the name of the link.  On Windows, where a path is not pinned, the question is asked for the path by
    its name, so a link at the path is followed and the rules for paths below its name are not looked at.

    The flag is defined together with @ref QORE_PIN_ENTRY and QoreSandboxManager::checkFilesystemTreeAccess(); a module
    can test with <tt>\#ifdef QORE_PIN_TREE</tt> if they are available.

    @since %Qore 3.0
*/
#define QORE_PIN_TREE (1 << 1)

//! a flag of qore_pin_path(): the operations are made with the entry itself, so a link at the path is not followed
/** Without it, the policy is asked for the path by its name first, which follows a link at the path, so that a link to
    a place that the policy does not allow cannot be replaced or removed through the pinned path.  With it, only the
    canonical path of the entry in the directory pinned is checked, with the access given, as needed by a module that
    creates, replaces, renames or removes a link.  No operation with the pinned path follows the link, with or without
    the flag, except for a path used by its name (see qore_pin_path()).

    A path pinned with the flag is only for operations with the entry: qore_pinned_path_open(), and
    qore_pinned_path_access() for more than \c F_OK, refuse the entry (\c FILESYSTEM-ACCESS-DENIED), whatever it is,
    also if it is given by its name; other files of the directory can be opened as usual.  On a volume that ignores
    the case of names, another spelling of its name counts as another file, which is checked with the policy.

    Where a new link leads is not checked: the module checks the target with
    QoreSandboxManager::checkFilesystemAccess(), for a hard link with the access to the content that the new name
    gives.

    If the directory of the entry cannot be resolved or opened, the error of the operating system is set in \c errno
    (ex: \c ELOOP for a loop of links) only if the policy allows the access at the place where the error was met, with
    the names after it; otherwise the access is denied, so that the error does not tell what is in a place that the
    policy does not allow.  It is also denied if that place cannot be found out (ex: the process has no descriptor
    left).

    The access given is asked for the entry itself, also if it is a directory; if the operation gives what is below the
    directory another path, @ref QORE_PIN_TREE is needed as well, which asks in addition if the policy denies anything
    below it.

    The flag cannot be combined with @ref QORE_PIN_RESOLVE_LEAF_LINK.  On Windows, where a path is not pinned, the
    policy is asked for the path by its name also with the flag, so a link at the path is followed by this question, as
    without the flag.

    @since %Qore 3.0
*/
#define QORE_PIN_ENTRY (1 << 2)

//! checks a path with the filesystem policy of the calling code and pins the directory that holds the file
/** A binary module that creates, writes, renames or removes files at a path given to it uses the pinned path for
    each of these operations instead of the name, so that a change of the filesystem after the check (a directory of
    the path replaced by a link, or the file replaced by one) cannot make it act on a file that the policy does not
    allow: the directory is opened along the canonical path without following any link, the policy is checked for
    the canonical path of the file in it, and each operation acts relative to the directory held, on a single name,
    without following a link.

    The path is checked with the policy of the code that calls the function (as
    <tt>QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)</tt> gives it, so that a policy barrier is
    honored and governed code with no policy is denied), first by its name (except with @ref QORE_PIN_ENTRY on
    systems where paths are pinned) and then by the canonical path pinned.
    The path is pinned also when no policy governs the code, so that the operations behave the same way with and
    without a sandbox.  The exception is a path that reaches a descriptor whose file has no path (a pipe or a socket,
    as \c /proc/self/fd/1 does when the output of the process is a pipe), which a directory cannot hold: with no
    policy, it is not pinned but used by its name, following links, as on Windows, so that a module writes to it as it
    does without a sandbox; with a policy, which cannot judge such a file, it is denied
    (\c FILESYSTEM-ACCESS-DENIED).  A link at the path, such as \c /dev/stdout, is followed only with
    @ref QORE_PIN_RESOLVE_LEAF_LINK, whatever it reaches: a module that replaces an open of a path by its name, which
    follows links, passes the flag, so that it writes to \c /dev/stdout whether the output is a pipe, a file or a
    terminal.

    A pinned path is made on the thread of the call whose policy applies: a module that does the work of a call on a
    thread of its own pins the path before it hands the work over (a pinned path is not made on a thread that only
    restored a captured sandbox, see QoreSandboxCapture, as such a thread is not governed by the captured policy
    alone).  The operations on the file of the path itself can then be made on any thread; the operations on another
    file of the directory (see qore_pinned_path_open()) check that file with the policy, and are made in the work that
    pinned the path: on its thread, or on a thread that runs a work item of the same code (a task of a thread pool
    that it started), but not on a pooled or reused thread that runs the work of other code, nor on a thread that
    %Qore does not know.

    @param path the path of the file (not of a directory: a path that ends with \c '/', \c "." or \c "..", or the
    root directory, is refused with \c EISDIR)
    @param mode the access that the operations need (a combination of \c QSEC_READ, \c QSEC_WRITE,
    \c QSEC_CREATE and \c QSEC_DELETE; 0 fails with \c EINVAL); an operation on the file of the path is refused if it
    needs an access not given here (the other files of the directory are checked with the policy for each
    operation)
    @param flags 0 or a combination of @ref QORE_PIN_RESOLVE_LEAF_LINK (without it, an existing link at the path is
    not followed by any operation; an open of it fails with \c ELOOP), @ref QORE_PIN_TREE and @ref QORE_PIN_ENTRY
    @param xsink a denial of the policy is raised here (\c FILESYSTEM-ACCESS-DENIED), as is an error resolving the
    path that the policy checks (\c SANDBOX-PATH-ERROR, ex: a loop of links; not with @ref QORE_PIN_ENTRY, which sets
    \c errno for it on systems where paths are pinned), as every check of the policy raises it;
    any other error of the operating system raises nothing and sets \c errno, so that the module raises its own
    error

    @return the pinned path, which the caller frees with qore_pinned_path_free() (or holds in a
    QorePinnedPathHolder), or nullptr if an exception was raised or \c errno is set (\c EINVAL for an invalid
    argument)

    @note on POSIX, neither the directory descriptor that the pinned path holds (see qore_pinned_path_dirfd()) nor a
    descriptor that qore_pinned_path_open() returns is ever 0, 1 or 2, so that the files of a module never become
    standard streams of the process while a standard descriptor is closed

    @note on Windows the path is checked but not pinned: the operations use it by its name, and another file of the
    directory is checked with the policy by its name (the directory part of the path as given, split at \c '/' and
    \c '\\', or after the drive of a drive-relative path such as \c "C:x.csv", and the name)

    @since %Qore 3.0
*/
DLLEXPORT QorePinnedPath* qore_pin_path(const char* path, int mode, int flags, ExceptionSink* xsink);

//! checks an access to the file of a pinned path, or to another file in the directory pinned, without using it
/** For the file of the path, the access must be one that the path was pinned for; another file (see
    qore_pinned_path_open()) is checked with the policy for the access.  A module checks the accesses of a file that it
    makes before it makes it, for example the deletion of a temporary file that it removes or renames afterwards.

    @param mode the access (\c QSEC_READ, \c QSEC_WRITE, \c QSEC_CREATE, \c QSEC_DELETE)

    @return 0 for OK, -1 for an error (an exception is raised, or \c errno is set; see qore_pinned_path_open())

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_check(const QorePinnedPath* pin, const char* name, int mode, ExceptionSink* xsink);

//! opens the file of a pinned path, or another file in the directory pinned, without following a link (except for a
//! path used by its name, see qore_pin_path())
/** @param pin the pinned path
    @param name nullptr for the file of the path, or the name of another file in the directory pinned (a single
    component: not empty, not \c "." or \c "..", without \c '/'; otherwise \c EINVAL), which is checked with the
    policy that the path was checked with for the access of the open (as a file in the canonical directory pinned)
    @param flags the flags of open(2): the access mode with \c O_CREAT, \c O_EXCL, \c O_TRUNC, \c O_APPEND,
    \c O_NONBLOCK, \c O_NOCTTY, \c O_CLOEXEC, \c O_NOFOLLOW, \c O_SYNC, \c O_DSYNC; any other flag fails with
    \c EINVAL; \c O_NOFOLLOW (except for a path used by its name, see qore_pin_path(), which follows links unless
    the caller passes \c O_NOFOLLOW), \c O_CLOEXEC and \c O_NOCTTY are always added.  A read (\c O_RDONLY or \c O_RDWR)
    needs \c QSEC_READ, a write, \c O_TRUNC or \c O_APPEND \c QSEC_WRITE, and \c O_CREAT \c QSEC_CREATE: for the
    file of the path, the path must have been pinned for the access; another file is checked with the policy for it
    @param mode the mode of a file created
    @param xsink if not nullptr, a denial is raised here (\c FILESYSTEM-ACCESS-DENIED: an access that the path was
    not pinned for or that the policy denies, or a file that is a link, such as one that replaced the file after it
    was checked); otherwise a denial sets \c errno to \c EACCES (\c ELOOP for a link)

    @return the descriptor, or -1 for an error (an exception is raised, or \c errno is set); on POSIX the descriptor is
    never 0, 1 or 2: one created on a closed standard descriptor number is moved above 2 with
    q_move_from_standard_descriptor(), so that the file never becomes a standard stream of the process

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_open(const QorePinnedPath* pin, const char* name, int flags, int mode,
        ExceptionSink* xsink);

//! removes the file of a pinned path, or another file in the directory pinned (see qore_pinned_path_open())
/** Needs \c QSEC_DELETE; a link is removed itself

    @return 0 for OK, -1 for an error (an exception is raised, or \c errno is set; see qore_pinned_path_open())

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_unlink(const QorePinnedPath* pin, const char* name, ExceptionSink* xsink);

//! renames a file in the directory pinned (see qore_pinned_path_open() for the names; nullptr is the file of the path)
/** The file renamed (\a from) needs \c QSEC_DELETE; the name that it gets (\a to) needs \c QSEC_WRITE and
    \c QSEC_CREATE, and \c QSEC_DELETE too if a file has it, which the rename replaces (a link with the name is
    replaced itself, not the file that it reaches).  When no file had the new name at the check, the rename does not
    replace a file that got it since (with the call of the system that refuses to replace a file, where the system
    and the file system have one) unless the policy allows its deletion too.  The policy must deny no path below either
    of them (the file renamed can be a directory).  For an atomic write, a module writes a
    new file under a temporary name and renames it to the file of the path.

    @return 0 for OK, -1 for an error (an exception is raised, or \c errno is set; see qore_pinned_path_open())

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_rename(const QorePinnedPath* pin, const char* from, const char* to,
        ExceptionSink* xsink);

//! checks the access of the file of a pinned path, or of another file in the directory pinned, without following a link
//! (except for a path used by its name, see qore_pin_path())
/** The file is not opened, so that a check has no side effect on a device or a FIFO (\c W_OK on a FIFO with no
    reader succeeds without blocking; an open of it for writing with \c O_NONBLOCK then fails with \c ENXIO, as
    open(2) does); a system without a check of access that does not follow a link opens the file with
    \c O_NONBLOCK instead, where \c W_OK fails with \c ENXIO for such a FIFO.

    @param amode \c F_OK, or a combination of \c R_OK (which needs \c QSEC_READ) and \c W_OK (which needs
    \c QSEC_WRITE), as for access(2); only \c F_OK for the entry of a path pinned with @ref QORE_PIN_ENTRY

    @return 0 for access, -1 otherwise (an exception is raised, or \c errno is set; see qore_pinned_path_open())

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_access(const QorePinnedPath* pin, const char* name, int amode, ExceptionSink* xsink);

//! gets the status of the file of a pinned path, or of another file in the directory pinned, without following a link
//! (except for a path used by its name, see qore_pin_path())
/** The status of the file of the path needs no access; that of another file is checked with the policy for
    \c QSEC_READ (see qore_pinned_path_open())

    @return 0 for OK, -1 for an error (an exception is raised, or \c errno is set; see qore_pinned_path_open())

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_stat(const QorePinnedPath* pin, const char* name, struct stat* buf,
        ExceptionSink* xsink);

//! returns the descriptor of the directory pinned, or -1 for a path used by its name (always on Windows)
/** For a library that opens a file itself relative to a directory: it uses the name that qore_pinned_path_leaf()
    returns with \c openat() and \c O_NOFOLLOW; with -1, it uses that name, which is then the path as given, by
    itself (see qore_pin_path()).  The descriptor belongs to the pinned path; on Linux it is an
    \c O_PATH descriptor, which cannot be synchronized itself (open \c "." relative to it to synchronize the
    directory)

    @since %Qore 3.0
*/
DLLEXPORT int qore_pinned_path_dirfd(const QorePinnedPath* pin);

//! returns the name of the file of a pinned path in the directory pinned
/** A single component if qore_pinned_path_dirfd() returns a descriptor; otherwise the path as given, which is used by
    its name (always on Windows; see qore_pin_path())

    @since %Qore 3.0
*/
DLLEXPORT const char* qore_pinned_path_leaf(const QorePinnedPath* pin);

//! frees a pinned path; nullptr is accepted, and \c errno is kept
/** @since %Qore 3.0
*/
DLLEXPORT void qore_pinned_path_free(QorePinnedPath* pin);

//! holds a pinned path and frees it when it goes out of scope
/** @since %Qore 3.0
*/
class QorePinnedPathHolder {
public:
    //! holds the pinned path given, or nothing
    explicit QorePinnedPathHolder(QorePinnedPath* pin = nullptr) : pin(pin) {
    }

    //! takes the pinned path of another holder, which then holds nothing
    QorePinnedPathHolder(QorePinnedPathHolder&& old) noexcept : pin(old.pin) {
        old.pin = nullptr;
    }

    //! frees the pinned path held
    ~QorePinnedPathHolder() noexcept {
        qore_pinned_path_free(pin);
    }

    //! frees the pinned path held and takes the one of another holder, which then holds nothing
    QorePinnedPathHolder& operator=(QorePinnedPathHolder&& old) noexcept {
        if (this != &old) {
            qore_pinned_path_free(pin);
            pin = old.pin;
            old.pin = nullptr;
        }
        return *this;
    }

    QorePinnedPathHolder(const QorePinnedPathHolder&) = delete;
    QorePinnedPathHolder& operator=(const QorePinnedPathHolder&) = delete;

    //! returns the pinned path held, or nullptr
    QorePinnedPath* get() const {
        return pin;
    }

    //! returns true if a pinned path is held
    explicit operator bool() const {
        return pin != nullptr;
    }

    //! releases the pinned path held to the caller, which then frees it
    QorePinnedPath* release() {
        QorePinnedPath* rv = pin;
        pin = nullptr;
        return rv;
    }

private:
    QorePinnedPath* pin;
};

//! defined if the host attestation API is available: QoreAttestationReason, qore_check_call_chain_trusted(),
//! qore_check_host_attestation(), qore_get_host_attestation() and QoreForeignRuntimeFrameHelper (qore#8257)
#define _QORE_HAS_HOST_ATTESTATION 1

//! @defgroup host_attestation_reasons Host Attestation Reason Codes
/** The reasons that qore_check_host_attestation() and qore_check_call_chain_trusted() give for a result (qore#8257);
    for the logs of the host only: a reason names no Program
    @{
*/
enum QoreAttestationReason : int {
    //! the chain is attested (or, for qore_check_call_chain_trusted(), free of untrusted code)
    QAR_OK = 0,
    //! code of a sandboxed or restricted Program (or a module whose Program has a restriction) is on the chain
    QAR_UNTRUSTED_FRAME = 1,
    //! code of a Program that is not in the attestation's allowed set (nor a library module's) is on the chain
    QAR_DISALLOWED_FRAME = 2,
    //! a call reference, closure or object that untrusted code created, or that has the provenance of a sandbox, was
    //! called on the chain
    QAR_TAINTED_PROVENANCE = 3,
    //! code compiled in an untrusted Program runs in another Program on the chain, or foreign-language code is on it
    QAR_FOREIGN_CODE = 4,
    //! the thread runs in a sandbox context inherited from or continued for other code, or with the restrictions of
    //! the code that started it
    QAR_INHERITED_CONTEXT = 5,
    //! the code that started the thread or submitted the work was not attested (the captured origin)
    QAR_STARTER_CHAIN = 6,
    //! the thread's root is not known to be clean (a thread or work item captured before the first attestation, a
    //! worker outside of a work item, a foreign thread, a thread that does not inherit its starter's context)
    QAR_UNKNOWN_ROOT = 7,
    //! a module initialization or trusted build barrier is active
    QAR_BARRIER = 8,
    //! the code that asks is not the code of the attestation's owner Program
    QAR_NOT_OWNER = 9,
    //! the thread's records of its Program switches are not consistent, or a record was lost
    QAR_BROKEN_NESTING = 10,
};
/** @} */

class QoreHostAttestation;

//! Returns 0 if the call chain of the current thread is known and free of untrusted code, -1 if not (qore#8257)
/** The C++ equivalent of @ref Qore::SandboxManager::isCallChainFreeOfRestrictedCode()
    "SandboxManager::isCallChainFreeOfRestrictedCode()".  It is not an authorization check: it tells only that no
    restricted or sandboxed code supplied any code that the chain runs, and it fails closed for any unknown context

    @param reason if not nullptr, set to the reason (see @ref host_attestation_reasons)

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_call_chain_trusted(QoreAttestationReason* reason = nullptr);

//! Returns 0 if the code that calls it is attested by the given host attestation, -1 if not (qore#8257)
/** The C++ equivalent of @ref Qore::HostAttestation::check() "HostAttestation::check()": the code of the current
    Program must be the owner's, and the chain must be clean for the attestation's allowed set

    @param a the attestation, the private data of a @ref Qore::HostAttestation "HostAttestation" object
    @param reason if not nullptr, set to the reason (see @ref host_attestation_reasons)

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_host_attestation(const QoreHostAttestation* a, QoreAttestationReason* reason = nullptr);

//! Returns the private data of a @ref Qore::HostAttestation "HostAttestation" object, or nullptr if it is not one
/** The data is not referenced: it is valid while the object is

    @since %Qore 3.0
*/
DLLEXPORT const QoreHostAttestation* qore_get_host_attestation(const QoreObject* obj);

//! Marks foreign-language code (Python, Java, JavaScript) on the current thread's stack while the object exists
//! (qore#8257)
/** A binary module that runs code of another language creates one on the thread's stack before it runs such code
    and destroys it when that code returns.  While one is on the stack, the host attestation counts the code as the
    code of \a defining_pgm, the Program that defined (imported) it, or fails closed if \a defining_pgm is nullptr.

    The library also fails closed while a stack location of an external module
    (@ref QoreExternalStackLocation) is on the thread's call stack, which the language modules push when their code
    calls Qore code.

    @since %Qore 3.0
*/
class DLLEXPORT QoreForeignRuntimeFrameHelper {
public:
    //! marks the foreign code of \a defining_pgm on the stack; nullptr: the defining Program is not known
    DLLEXPORT QoreForeignRuntimeFrameHelper(const QoreProgram* defining_pgm = nullptr);

    //! removes the mark
    DLLEXPORT ~QoreForeignRuntimeFrameHelper();

    //! returns the Program that defined the code, or nullptr
    DLLEXPORT const QoreProgram* getDefiningProgram() const {
        return pgm;
    }

    //! returns the next outer frame, or nullptr
    DLLEXPORT const QoreForeignRuntimeFrameHelper* getPrevious() const {
        return prev;
    }

private:
    const QoreProgram* pgm;
    const QoreForeignRuntimeFrameHelper* prev = nullptr;
    void* td = nullptr;
    void* reserved = nullptr;

    QoreForeignRuntimeFrameHelper(const QoreForeignRuntimeFrameHelper&) = delete;
    QoreForeignRuntimeFrameHelper& operator=(const QoreForeignRuntimeFrameHelper&) = delete;
};

#endif // _QORE_QORE_SANDBOX_MANAGER_H
