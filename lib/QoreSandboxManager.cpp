/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxManager.cpp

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
#include <qore/QoreSandboxManager.h>
#include <qore/TypedHashDecl.h>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/ThreadPool.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreSandboxPollOps.h"

#include <cassert>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#ifdef __linux__
#include <sys/vfs.h>
#endif
#include <map>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include <algorithm>
#include <type_traits>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

//------------------------------------------------------------------------------
// Filesystem Security Manager - Private Implementation
//------------------------------------------------------------------------------

struct PathRule {
    std::string path;
    int mode;

    PathRule(const std::string& p, int m) : path(p), mode(m) {}
};

//! the maximum number of symbolic links resolved when canonicalizing a path that does not exist
/** matches the traditional kernel limit (SYMLOOP_MAX / MAXSYMLINKS)
*/
static constexpr unsigned qore_sandbox_max_symlinks = 40;

struct QoreSandboxMembers {
    const std::vector<QoreSandboxManager*> managers;

    explicit QoreSandboxMembers(std::vector<QoreSandboxManager*> managers) : managers(std::move(managers)) {
        for (auto* manager : this->managers) {
            manager->ref();
        }
    }

    ~QoreSandboxMembers() {
        for (auto* manager : managers) {
            manager->deref(nullptr);
        }
    }
};

#ifdef __linux__
//! the f_type of a procfs file system (PROC_SUPER_MAGIC of <linux/magic.h>)
static constexpr unsigned long QORE_PROC_SUPER_MAGIC = 0x9fa0;
#endif

//! true if the messages of a file-system policy are for code that is not given the paths of the policy's configuration
/** The sandbox root is a directory of the host that the host configured: it is named neither to code restricted from
    external information (qore#7507) nor to sandboxed code, the code whose access the policy decides, also where the
    library checks for it on the async I/O thread (qore_code_origin_sandboxed(), which fails closed as
    qore_caller_is_sandboxed()); the unrestricted host, which configured it, gets it for its diagnostics
*/
static bool qore_fs_policy_msg_restricted() {
    return qore_msg_restricted() || qore_caller_no_external_info() || qore_code_origin_sandboxed(nullptr);
}

struct qore_fs_security_private {
    std::shared_ptr<const QoreSandboxMembers> composition;
    //! the uncontrolled-API policy of the QoreSandboxManager (see QoreSandboxManager::setUncontrolledApiPolicy());
    //! state of the whole manager, kept here as the composition is, so that the layout of QoreSandboxManager, which is
    //! part of the C++ API, does not change
    std::atomic<bool> uncontrolled_api_allowed{false};
    //! the raw datasource policy of the QoreSandboxManager (see QoreSandboxManager::setRawDatasourcePolicy()); kept
    //! here for the same reason (qore#8320)
    std::atomic<bool> raw_datasource_allowed{false};
    //! the enforcement level of the QoreSandboxManager (see QoreSandboxManager::setEnforcementLevel()); kept here for
    //! the same reason
    std::atomic<int> enforcement_level{QSEL_TENANT_ISOLATION};
    //! true once the enforcement level was raised explicitly: it can no longer be lowered
    std::atomic<bool> enforcement_level_fixed{false};
    //! the isolation domain (tenant) of the QoreSandboxManager, or empty; written only before the manager governs
    //! code (see QoreSandboxManager::setIsolationDomain(); manager state, kept here for the same reason; qore#6536)
    std::string isolation_domain;
    //! true once the manager governs code (see QoreSandboxManager::setGoverns()): the domain cannot be set any more
    std::atomic<bool> governs{false};
    //! serializes QoreSandboxManager::setIsolationDomain() and the reads of the domain by getIsolationDomain()
    std::mutex domain_lock;
    std::vector<PathRule> allowed_paths;
    std::vector<std::string> denied_paths;
    std::string sandbox_root;
    bool default_allow = false;

    //! Splits an absolute path into its parent directory and its final component
    /** The parent of a path directly below the root is the root itself; a trailing separator
        yields an empty final component.
    */
    static void splitPath(const std::string& path, std::string& parent, std::string& leaf) {
        size_t pos = path.rfind('/');
        assert(pos != std::string::npos);
        leaf = path.substr(pos + 1);
        parent = pos ? path.substr(0, pos) : "/";
    }

    //! Returns true if the directory holding the given path is on a procfs file system, wherever it is mounted
    static bool is_in_proc(const std::string& path) {
#ifdef __linux__
        std::string parent, leaf;
        splitPath(path, parent, leaf);
        struct statfs sfs;
        return !statfs(parent.c_str(), &sfs) && static_cast<unsigned long>(sfs.f_type) == QORE_PROC_SUPER_MAGIC;
#else
        return false;
#endif
    }

    //! Resolves a path to an absolute, symlink-free canonical path for security checks
    /** realpath() requires every component of the path to exist, but a path naming a file that
        has not been created yet is a legitimate target for stat(), open(O_CREAT), mkdir(), etc,
        so the deepest existing ancestor is resolved with realpath() and the remaining components
        are appended.

        Components below the deepest existing ancestor do not exist, so they cannot be symbolic
        links; "." and ".." in that unresolved tail are therefore folded lexically, which is
        exactly what the OS would do with them.  A ".." that pops past the resolved ancestor is
        applied to the ancestor with realpath() instead, so symbolic links in the existing prefix
        are always resolved by the OS.

        A dangling symbolic link - one that exists but whose target does not - makes realpath()
        fail with ENOENT, so it is resolved here with readlink(); otherwise the link path rather
        than the link target would be subjected to the containment checks, and a link inside the
        sandbox root pointing outside it could be used to create files outside the root.

        Only a missing component (ENOENT, ENOTDIR) is resolved this way; any other realpath()
        error means that the path cannot be resolved safely, and guessing at a canonical form
        that the containment checks would then trust could place a path outside the sandbox
        inside it.

        Errors name the path as given, in the form for the code that the messages are built for: without its
        directories in a scope of messages for code restricted from external information (qore_msg_path(), a module
        load or the parse of a source for such code, qore#7507)
    */
    std::string canonicalize(const char* path, ExceptionSink* xsink) {
        if (!path || !*path) {
            xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize an empty path");
            return "";
        }

        // make the path absolute the same way realpath() would
        std::string probe;
        if (*path == '/') {
            probe = path;
        } else {
            std::unique_ptr<char, decltype(&free)> cwd(realpath(".", nullptr), &free);
            if (!cwd) {
                int err = errno;
                xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize relative path "
                    "'%s': the current directory cannot be resolved: %s", qore_msg_path(path).c_str(), strerror(err));
                return "";
            }
            probe = cwd.get();
            if (probe != "/") {
                probe += '/';
            }
            probe += path;
        }

        // the components below the deepest existing ancestor, in path order
        std::vector<std::string> tail;
        // the deepest existing ancestor of the path
        std::string base;
        // the number of symbolic links resolved manually, to break symbolic link loops
        unsigned links = 0;

        while (true) {
            std::unique_ptr<char, decltype(&free)> real(realpath(probe.c_str(), nullptr), &free);
            if (real) {
                base = real.get();
                break;
            }
            // save errno before any other system call can overwrite it
            int err = errno;
            if (err != ENOENT && err != ENOTDIR) {
                // the message names the path as given only, never a link target or a directory reached while
                // resolving it (qore#7498)
                xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': %s",
                    qore_msg_path(path).c_str(), strerror(err));
                return "";
            }

#if defined(HAVE_LSTAT) && defined(HAVE_READLINK)
            // a dangling symbolic link exists but cannot be resolved by realpath(); resolve it
            // here so that its target is subject to the containment checks
            struct stat sb;
            if (!lstat(probe.c_str(), &sb) && S_ISLNK(sb.st_mode)) {
                if (++links > qore_sandbox_max_symlinks) {
                    xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': %s",
                        qore_msg_path(path).c_str(), strerror(ELOOP));
                    return "";
                }
                char buf[QORE_PATH_MAX + 1];
                ssize_t len = readlink(probe.c_str(), buf, QORE_PATH_MAX);
                if (len < 0) {
                    int link_err = errno;
                    xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': a link cannot be "
                        "read: %s", qore_msg_path(path).c_str(), strerror(link_err));
                    return "";
                }
                assert(len <= QORE_PATH_MAX);
                buf[len] = '\0';
                // a link in procfs that does not resolve is a link to an object without a path (ex: /proc/self/fd/N,
                // also reached as /dev/fd/N, to "pipe:[1234]" or "anon_inode:..."), to a removed file ("/path
                // (deleted)") or to a memfd ("/memfd:name (deleted)"): its target names no file, and it is not
                // resolved as a link, which would name another file (qore#7498)
                if (is_in_proc(probe)) {
                    xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: it refers to a "
                        "descriptor whose file cannot be identified by a path, so the security policy cannot be "
                        "applied to it", qore_msg_path(path).c_str());
                    return "";
                }
                if (*buf == '/') {
                    probe = buf;
                } else {
                    // a relative link target is resolved against the directory holding the link
                    std::string parent, leaf;
                    splitPath(probe, parent, leaf);
                    probe = parent == "/" ? parent + buf : parent + "/" + buf;
                }
                continue;
            }
#endif

            // realpath() cannot fail on the root, so the loop always terminates before the root
            // is consumed; this is defensive only
            if (probe == "/") {
                xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': %s",
                    qore_msg_path(path).c_str(), strerror(err));
                return "";
            }

            std::string parent, leaf;
            splitPath(probe, parent, leaf);
            // empty components (from "//" or a trailing separator) and "." are dropped
            if (!leaf.empty() && leaf != ".") {
                tail.insert(tail.begin(), leaf);
            }
            probe = parent;
        }

        // fold the unresolved components onto the resolved ancestor
        std::vector<std::string> comps;
        for (const std::string& c : tail) {
            if (c != "..") {
                comps.push_back(c);
                continue;
            }
            if (!comps.empty()) {
                comps.pop_back();
                continue;
            }
            // ".." at the root is the root
            if (base == "/") {
                continue;
            }
            // the tail has popped back into the existing prefix; let the OS resolve the parent so
            // that symbolic links in the prefix are followed
            std::string up = base + "/..";
            std::unique_ptr<char, decltype(&free)> real(realpath(up.c_str(), nullptr), &free);
            if (!real) {
                int err = errno;
                xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': a parent "
                    "directory cannot be resolved: %s", qore_msg_path(path).c_str(), strerror(err));
                return "";
            }
            base = real.get();
        }

        std::string result = base == "/" ? std::string() : base;
        for (const std::string& c : comps) {
            result += '/';
            result += c;
        }
        return result.empty() ? "/" : result;
    }

    // Check if path starts with prefix (for directory containment)
    bool pathStartsWith(const std::string& path, const std::string& prefix) const {
        if (prefix.empty()) return true;
        if (path.size() < prefix.size()) return false;

        // Must match prefix exactly
        if (path.compare(0, prefix.size(), prefix) != 0) return false;

        // If prefix is exactly the path, or prefix ends at a directory boundary
        if (path.size() == prefix.size()) return true;
        if (prefix.back() == '/') return true;
        return path[prefix.size()] == '/';
    }

    // Check if path is in denied list
    bool isDenied(const std::string& canon_path) const {
        for (const auto& denied : denied_paths) {
            if (pathStartsWith(canon_path, denied)) {
                return true;
            }
        }
        return false;
    }

    // Check if path is in allowed list with required mode
    bool isAllowed(const std::string& canon_path, int mode) const {
        for (const auto& rule : allowed_paths) {
            if (pathStartsWith(canon_path, rule.path)) {
                // Check if all required modes are allowed
                if ((rule.mode & mode) == mode) {
                    return true;
                }
            }
        }
        return false;
    }

    // Check sandbox root containment
    bool isInSandboxRoot(const std::string& canon_path) const {
        if (sandbox_root.empty()) return true;
        return pathStartsWith(canon_path, sandbox_root);
    }

    //! applies the rules of the policy to a canonical path; errors name the path as given (\a path), in the form for
    //! the code that the messages are built for (qore_msg_path(), see canonicalize())
    bool checkRules(const std::string& canon, const char* path, int mode, ExceptionSink* xsink) const {
        // Check denied paths first (they always take precedence)
        if (isDenied(canon)) {
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED",
                "Access to '%s' denied by security policy (path is in denied list)", qore_msg_path(path).c_str());
            return false;
        }

        // Check sandbox root containment
        if (!isInSandboxRoot(canon)) {
            if (qore_fs_policy_msg_restricted()) {
                xsink->raiseException("FILESYSTEM-ACCESS-DENIED",
                    "Access to '%s' denied: path is outside the sandbox root", qore_msg_path(path).c_str());
            } else {
                xsink->raiseException("FILESYSTEM-ACCESS-DENIED",
                    "Access to '%s' denied: path is outside sandbox root '%s'", path, sandbox_root.c_str());
            }
            return false;
        }

        // Check allowed paths
        if (isAllowed(canon, mode)) {
            return true;
        }

        // Fall back to default policy
        if (default_allow) {
            return true;
        }

        // Build mode string for error message
        std::string mode_str;
        if (mode & QSEC_READ) mode_str += "read,";
        if (mode & QSEC_WRITE) mode_str += "write,";
        if (mode & QSEC_EXECUTE) mode_str += "execute,";
        if (mode & QSEC_DELETE) mode_str += "delete,";
        if (mode & QSEC_CREATE) mode_str += "create,";
        if (!mode_str.empty()) mode_str.pop_back();  // Remove trailing comma

        xsink->raiseException("FILESYSTEM-ACCESS-DENIED",
            "Access to '%s' denied: %s access not permitted by security policy",
            qore_msg_path(path).c_str(), mode_str.c_str());
        return false;
    }
};

//------------------------------------------------------------------------------
// Filesystem Security Manager - Public Implementation
//------------------------------------------------------------------------------

QoreFilesystemSecurityManager::QoreFilesystemSecurityManager() {
    priv = new qore_fs_security_private;
}

QoreFilesystemSecurityManager::~QoreFilesystemSecurityManager() {
    delete priv;
}

int QoreFilesystemSecurityManager::addAllowedPath(const char* path, int mode, ExceptionSink* xsink) {
    std::string canon = priv->canonicalize(path, xsink);
    if (*xsink) return -1;

    // If sandbox root is set, verify path is within it
    if (!priv->sandbox_root.empty() && !priv->isInSandboxRoot(canon)) {
        // the canonical form of the path can name directories of the host (the current directory of a relative path,
        // the targets of links), so restricted code gets the path as it gave it
        if (qore_fs_policy_msg_restricted()) {
            xsink->raiseException("SANDBOX-CONFIG-ERROR", "Allowed path '%s' is outside the sandbox root",
                qore_msg_path(path).c_str());
        } else {
            xsink->raiseException("SANDBOX-CONFIG-ERROR", "Allowed path '%s' is outside sandbox root '%s'",
                canon.c_str(), priv->sandbox_root.c_str());
        }
        return -1;
    }

    priv->allowed_paths.emplace_back(canon, mode);
    return 0;
}

int QoreFilesystemSecurityManager::addDeniedPath(const char* path, ExceptionSink* xsink) {
    std::string canon = priv->canonicalize(path, xsink);
    if (*xsink) return -1;

    priv->denied_paths.push_back(canon);
    return 0;
}

// removes the allowed path rule that setSandboxRoot() added for the root; does not throw
static void remove_sandbox_root_rule(std::vector<PathRule>& rules, const std::string& root) noexcept {
    if (root.empty()) {
        return;
    }
    for (auto i = rules.rbegin(), e = rules.rend(); i != e; ++i) {
        if (i->mode == QSEC_ALL && i->path == root) {
            rules.erase(std::next(i).base());
            return;
        }
    }
}

int QoreFilesystemSecurityManager::setSandboxRoot(const char* path, ExceptionSink* xsink) {
    std::string canon = priv->canonicalize(path, xsink);
    if (*xsink) return -1;

    // everything that can throw is done first, so that a failure leaves the old root and the old rules untouched:
    // the rule that implicitly allows the sandbox root with all access, and room for it
    PathRule rule(canon, QSEC_ALL);
    priv->allowed_paths.reserve(priv->allowed_paths.size() + 1);

    // commit with operations that do not throw: replacing a root removes the rule of the previous one
    remove_sandbox_root_rule(priv->allowed_paths, priv->sandbox_root);
    priv->allowed_paths.push_back(std::move(rule));
    priv->sandbox_root = std::move(canon);
    return 0;
}

void QoreFilesystemSecurityManager::clearSandboxRoot() {
    // setSandboxRoot() adds exactly one allowed path rule for the root (and changes nothing else, in particular not
    // the default policy); remove that rule, so that the configuration is the one from before the root was set.  A
    // rule equal to it that was added separately is indistinguishable from it, and one of the two remains; rules
    // added after the root remain
    remove_sandbox_root_rule(priv->allowed_paths, priv->sandbox_root);
    priv->sandbox_root.clear();
}

void QoreFilesystemSecurityManager::setDefaultPolicy(bool allow) {
    priv->default_allow = allow;
}

bool QoreFilesystemSecurityManager::getDefaultPolicy() const {
    return priv->default_allow;
}

bool QoreFilesystemSecurityManager::isRestricting() const {
    // a composition holds no state of its own: it restricts if any member does
    if (priv->composition) {
        for (const auto* manager : priv->composition->managers) {
            if (manager->filesystem().isRestricting()) {
                return true;
            }
        }
        return false;
    }
    // the sandbox root confines every access to a subtree, so it restricts like a path rule
    return !priv->default_allow || !priv->allowed_paths.empty() || !priv->denied_paths.empty()
        || !priv->sandbox_root.empty();
}

//! returns true if a canonical path is a descriptor alias
/** /dev/fd/N reaches the file of descriptor N of the process; where /dev/fd is not a symbolic link (macOS, the BSDs),
    realpath() does not resolve it, and the path remains in /dev/fd, whatever file it reaches
*/
static bool is_descriptor_alias(const std::string& canon) {
    return !canon.compare(0, 8, "/dev/fd/");
}

//! gets the canonical path of the file that a descriptor alias reaches
/** @return 0 for OK, -1 if it reaches no file with a path (a pipe, a socket, a removed file, a closed descriptor) or
    the path cannot be determined
*/
static int resolve_descriptor_alias(const char* path, std::string& target) {
#ifdef _Q_WINDOWS
    return -1;
#else
    // opening a descriptor alias duplicates the descriptor: it opens no file, and it changes neither the file nor
    // the status flags of the descriptor; it fails with EACCES if the descriptor is not open for that access
    int fd;
    for (int flags : {O_RDONLY, O_WRONLY}) {
        do {
            fd = open(path, flags | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd >= 0 || errno != EACCES) {
            break;
        }
    }
    if (fd < 0) {
        return -1;
    }
    ON_BLOCK_EXIT(close, fd);
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        return -1;
    }
    return q_get_open_file_path(fd, sbuf, nullptr, target);
#endif
}

bool QoreFilesystemSecurityManager::checkAccess(const char* path, int mode, ExceptionSink* xsink) {
    if (priv->composition) {
        unsigned checked = 0;
        for (auto* manager : priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            if (!manager->filesystem().checkAccess(path, mode, xsink)) {
                return false;
            }
        }
        return true;
    }
    // Canonicalize the path; a path that cannot be resolved is a resolution failure and not a
    // policy decision, so SANDBOX-PATH-ERROR is propagated rather than reported as a denial
    std::string canon = priv->canonicalize(path, xsink);
    if (*xsink) {
        return false;
    }

    // a descriptor alias is checked as the file that it reaches
    if (is_descriptor_alias(canon)) {
        std::string target;
        // the name as given is opened: realpath() of a descriptor alias on macOS does not keep the descriptor number
        // (it gives "/dev/fd/<name of the file>"), and the file is identified by the descriptor that the open gives
        if (resolve_descriptor_alias(path, target)) {
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: it refers to a descriptor "
                "whose file cannot be identified by a path, so the security policy cannot be applied to it",
                qore_msg_path(path).c_str());
            return false;
        }
        // errors name the path as given, not the file reached
        ExceptionSink xsink2;
        canon = priv->canonicalize(target.c_str(), &xsink2);
        if (xsink2 || is_descriptor_alias(canon)) {
            xsink2.clear();
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the file it refers to "
                "cannot be resolved", qore_msg_path(path).c_str());
            return false;
        }
    }

#ifdef O_PATH
    // the object that the name reaches must be the one at its canonical path: a name through a procfs link (ex:
    // /proc/self/fd/N) reaches the object of the link, whatever a file at the path that the link shows is (ex: a file
    // named "/x (deleted)" made for the link of a removed file "/x"); O_PATH opens the object without opening the file
    // (no side effect), and a name that reaches nothing is not checked here (qore#7498)
    {
        int pfd;
        do {
            pfd = open(path, O_PATH | O_CLOEXEC);
        } while (pfd < 0 && errno == EINTR);
        if (pfd >= 0) {
            ON_BLOCK_EXIT(close, pfd);
            struct stat obuf, cbuf;
            if (fstat(pfd, &obuf) || stat(canon.c_str(), &cbuf) || obuf.st_dev != cbuf.st_dev
                    || obuf.st_ino != cbuf.st_ino) {
                xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the file it refers to "
                    "cannot be identified by a path, so the security policy cannot be applied to it",
                    qore_msg_path(path).c_str());
                return false;
            }
        }
    }
#endif

    return priv->checkRules(canon, path, mode, xsink);
}

bool QoreSandboxComposition::checkCanonicalAccess(QoreFilesystemSecurityManager& fs, const char* canon,
        const char* path, int mode, ExceptionSink* xsink) {
    if (fs.priv->composition) {
        unsigned checked = 0;
        for (auto* manager : fs.priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            if (!checkCanonicalAccess(manager->filesystem(), canon, path, mode, xsink)) {
                return false;
            }
        }
        return true;
    }
    return fs.priv->checkRules(canon, path, mode, xsink);
}

QoreHashNode* QoreFilesystemSecurityManager::getConfiguration(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> config(new QoreHashNode(hashdeclFilesystemSecurityConfigInfo, xsink), xsink);

    // Sandbox root
    if (!priv->sandbox_root.empty()) {
        config->setKeyValue("sandbox_root", new QoreStringNode(priv->sandbox_root.c_str()), xsink);
    }

    // Default policy
    config->setKeyValue("default_policy",
        new QoreStringNode(priv->default_allow ? "allow" : "deny"), xsink);

    // Allowed paths
    ReferenceHolder<QoreListNode> allowed(new QoreListNode(hashdeclFilesystemPathInfo->getTypeInfo()), xsink);
    for (const auto& rule : priv->allowed_paths) {
        ReferenceHolder<QoreHashNode> entry(new QoreHashNode(hashdeclFilesystemPathInfo, xsink), xsink);
        entry->setKeyValue("path", new QoreStringNode(rule.path.c_str()), xsink);
        entry->setKeyValue("mode", rule.mode, xsink);
        allowed->push(entry.release(), xsink);
    }
    config->setKeyValue("allowed_paths", allowed.release(), xsink);

    // Denied paths
    ReferenceHolder<QoreListNode> denied(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& path : priv->denied_paths) {
        denied->push(new QoreStringNode(path.c_str()), xsink);
    }
    config->setKeyValue("denied_paths", denied.release(), xsink);

    return config.release();
}

QoreFilesystemSecurityManager* QoreFilesystemSecurityManager::copy() const {
    QoreFilesystemSecurityManager* result = new QoreFilesystemSecurityManager();
    result->priv->composition = priv->composition;
    result->priv->allowed_paths = priv->allowed_paths;
    result->priv->denied_paths = priv->denied_paths;
    result->priv->sandbox_root = priv->sandbox_root;
    result->priv->default_allow = priv->default_allow;
    return result;
}

void QoreFilesystemSecurityManager::reset() {
    priv->allowed_paths.clear();
    priv->denied_paths.clear();
    priv->sandbox_root.clear();
    priv->default_allow = false;
}

void QoreFilesystemSecurityManager::copyFrom(const QoreFilesystemSecurityManager& other) {
    priv->composition = other.priv->composition;
    priv->allowed_paths = other.priv->allowed_paths;
    priv->denied_paths = other.priv->denied_paths;
    priv->sandbox_root = other.priv->sandbox_root;
    priv->default_allow = other.priv->default_allow;
}

//------------------------------------------------------------------------------
// Network Security Manager - Private Implementation
//------------------------------------------------------------------------------

struct CIDRRange {
    bool is_ipv6;
    union {
        struct {
            uint32_t network;
            uint32_t mask;
        } v4;
        struct {
            uint8_t network[16];
            uint8_t mask[16];
        } v6;
    };

    bool matches(const struct sockaddr* addr) const {
        if (addr->sa_family == AF_INET && !is_ipv6) {
            const struct sockaddr_in* sin = reinterpret_cast<const struct sockaddr_in*>(addr);
            uint32_t ip = ntohl(sin->sin_addr.s_addr);
            return (ip & v4.mask) == v4.network;
        } else if (addr->sa_family == AF_INET6 && is_ipv6) {
            const struct sockaddr_in6* sin6 = reinterpret_cast<const struct sockaddr_in6*>(addr);
            for (int i = 0; i < 16; ++i) {
                if ((sin6->sin6_addr.s6_addr[i] & v6.mask[i]) != v6.network[i]) {
                    return false;
                }
            }
            return true;
        }
        return false;
    }
};

struct PortRange {
    int low;
    int high;
    int proto;

    bool matches(int port, int p) const {
        return port >= low && port <= high && (proto & p);
    }
};

struct qore_net_security_private {
    std::shared_ptr<const QoreSandboxMembers> composition;
    std::vector<std::string> allowed_hosts;
    std::vector<CIDRRange> allowed_ranges;
    std::vector<CIDRRange> denied_ranges;
    std::vector<PortRange> allowed_ports;
    bool default_allow = false;
    //! set by blockPrivateNetworks(): an IPv6 address outside the global unicast range 2000::/3 that embeds no IPv4
    //! address is denied (issue #6858)
    bool block_non_global_ipv6 = false;

    // Parse CIDR notation into CIDRRange
    bool parseCIDR(const char* cidr, CIDRRange& range, ExceptionSink* xsink) {
        std::string str(cidr);
        size_t slash = str.find('/');

        std::string addr_str;
        int prefix_len;

        if (slash != std::string::npos) {
            addr_str = str.substr(0, slash);
            prefix_len = std::stoi(str.substr(slash + 1));
        } else {
            addr_str = str;
            prefix_len = -1;  // Will be set based on address type
        }

        // Try IPv4 first
        struct in_addr addr4;
        if (inet_pton(AF_INET, addr_str.c_str(), &addr4) == 1) {
            range.is_ipv6 = false;
            if (prefix_len < 0) prefix_len = 32;
            if (prefix_len > 32) {
                xsink->raiseException("SANDBOX-CONFIG-ERROR",
                    "Invalid CIDR prefix length %d for IPv4 address", prefix_len);
                return false;
            }

            range.v4.mask = prefix_len == 0 ? 0 : (0xFFFFFFFF << (32 - prefix_len));
            range.v4.network = ntohl(addr4.s_addr) & range.v4.mask;
            return true;
        }

        // Try IPv6
        struct in6_addr addr6;
        if (inet_pton(AF_INET6, addr_str.c_str(), &addr6) == 1) {
            range.is_ipv6 = true;
            if (prefix_len < 0) prefix_len = 128;
            if (prefix_len > 128) {
                xsink->raiseException("SANDBOX-CONFIG-ERROR",
                    "Invalid CIDR prefix length %d for IPv6 address", prefix_len);
                return false;
            }

            // Build mask
            memset(range.v6.mask, 0, 16);
            int full_bytes = prefix_len / 8;
            int remaining_bits = prefix_len % 8;

            for (int i = 0; i < full_bytes; ++i) {
                range.v6.mask[i] = 0xFF;
            }
            if (remaining_bits > 0 && full_bytes < 16) {
                range.v6.mask[full_bytes] = 0xFF << (8 - remaining_bits);
            }

            // Apply mask to get network
            for (int i = 0; i < 16; ++i) {
                range.v6.network[i] = addr6.s6_addr[i] & range.v6.mask[i];
            }
            return true;
        }

        xsink->raiseException("SANDBOX-CONFIG-ERROR",
            "Invalid IP address in CIDR notation: '%s'", cidr);
        return false;
    }

    // Returns the host name in the form that is compared: DNS names are case-insensitive (RFC 4343), and a
    // trailing dot only marks the name as fully qualified
    static std::string normalizeHostName(const char* hostname) {
        std::string host(hostname);
        if (!host.empty() && host.back() == '.') {
            host.pop_back();
        }
        for (char& c : host) {
            c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        }
        return host;
    }

    // Check if host pattern matches hostname
    bool hostMatches(const std::string& pattern, const char* hostname) const {
        // Simple wildcard matching
        if (pattern == "*") return true;

        std::string host = normalizeHostName(hostname);
        std::string pat = normalizeHostName(pattern.c_str());

        if (pat.size() > 2 && pat[0] == '*' && pat[1] == '.') {
            // *.example.com pattern: the domain itself or a name with one more label
            std::string domain = pat.substr(2);  // example.com
            if (host == domain) {
                return true;
            }
            size_t label_len = host.size() - domain.size() - 1;
            return host.size() > domain.size() + 1
                && host.compare(host.size() - domain.size(), domain.size(), domain) == 0
                && host[label_len] == '.'
                && host.find('.') == label_len;
        }

        // Exact match
        return pat == host;
    }

    // Check if the host name matches an allowed host pattern
    bool isHostAllowed(const char* hostname) const {
        if (!hostname || !*hostname) {
            return false;
        }
        for (const auto& pattern : allowed_hosts) {
            if (hostMatches(pattern, hostname)) {
                return true;
            }
        }
        return false;
    }

    //! returns the offset of the IPv4 address that an IPv6 address embeds, or -1 if it embeds none
    /** IPv4-mapped (::ffff:0:0/96) and IPv4-compatible (::/96, not :: and ::1) addresses, the well-known NAT64 prefix
        (64:ff9b::/96) and 6to4 (2002::/16) carry an IPv4 address that the address reaches or is routed by, and are
        judged by it (issue #6858); for Teredo (2001::/32), \a xor_bits is set: the client's address is stored inverted
    */
    static int embeddedIPv4Offset(const struct in6_addr& a, bool& xor_bits) {
        const uint8_t* b = a.s6_addr;
        xor_bits = false;
        if (IN6_IS_ADDR_V4MAPPED(&a)) {
            return 12;
        }
        // IPv4-compatible: the first 96 bits are zero, and the address is not :: or ::1 (compared by bytes: the macro
        // IN6_IS_ADDR_V4COMPAT() of some C libraries excludes more addresses)
        static const uint8_t zero12[12] = {};
        if (!memcmp(b, zero12, sizeof(zero12)) && !IN6_IS_ADDR_UNSPECIFIED(&a) && !IN6_IS_ADDR_LOOPBACK(&a)) {
            return 12;
        }
        static const uint8_t nat64[12] = {0x00, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
        if (!memcmp(b, nat64, sizeof(nat64))) {
            return 12;
        }
        if (b[0] == 0x20 && b[1] == 0x02) {
            return 2;
        }
        if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0 && b[3] == 0) {
            xor_bits = true;
            return 12;
        }
        return -1;
    }

    // Returns the address that the rules are applied to: an IPv6 address that embeds an IPv4 address carries it (see
    // embeddedIPv4Offset()), and a connection to an unspecified address (0.0.0.0 or ::) goes to the local host
    static const struct sockaddr* normalizeAddr(const struct sockaddr* addr, struct sockaddr_storage& storage,
            bool unspecified_as_loopback) {
        if (addr->sa_family == AF_INET6) {
            const struct sockaddr_in6* sin6 = reinterpret_cast<const struct sockaddr_in6*>(addr);
            bool xor_bits;
            int off = embeddedIPv4Offset(sin6->sin6_addr, xor_bits);
            if (off >= 0) {
                uint8_t v4[4];
                memcpy(v4, &sin6->sin6_addr.s6_addr[off], sizeof(v4));
                if (xor_bits) {
                    for (uint8_t& c : v4) {
                        c ^= 0xff;
                    }
                }
                in_port_t port = sin6->sin6_port;
                storage = {};
                struct sockaddr_in* sin = reinterpret_cast<struct sockaddr_in*>(&storage);
                sin->sin_family = AF_INET;
                sin->sin_port = port;
                memcpy(&sin->sin_addr, v4, sizeof(v4));
                addr = reinterpret_cast<const struct sockaddr*>(&storage);
            } else if (unspecified_as_loopback && IN6_IS_ADDR_UNSPECIFIED(&sin6->sin6_addr)) {
                storage = {};
                struct sockaddr_in6* out = reinterpret_cast<struct sockaddr_in6*>(&storage);
                out->sin6_family = AF_INET6;
                out->sin6_port = sin6->sin6_port;
                out->sin6_addr = in6addr_loopback;
                return reinterpret_cast<const struct sockaddr*>(&storage);
            }
        }
        if (unspecified_as_loopback && addr->sa_family == AF_INET) {
            const struct sockaddr_in* sin = reinterpret_cast<const struct sockaddr_in*>(addr);
            if (sin->sin_addr.s_addr == htonl(INADDR_ANY)) {
                struct sockaddr_in out = {};
                out.sin_family = AF_INET;
                out.sin_port = sin->sin_port;
                out.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                storage = {};
                memcpy(&storage, &out, sizeof(out));
                return reinterpret_cast<const struct sockaddr*>(&storage);
            }
        }
        return addr;
    }

    // Returns true if the address is in an allowed range
    bool inAllowedRange(const struct sockaddr* addr) const {
        for (const auto& range : allowed_ranges) {
            if (range.matches(addr)) {
                return true;
            }
        }
        return false;
    }

    // Returns true if the address is a loopback address (127.0.0.0/8 or ::1)
    static bool isLoopback(const struct sockaddr* addr) {
        if (addr->sa_family == AF_INET) {
            return (ntohl(reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr.s_addr) >> 24) == 127;
        }
        if (addr->sa_family == AF_INET6) {
            return IN6_IS_ADDR_LOOPBACK(&reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr);
        }
        return false;
    }

    //! Returns true if the denied ranges or the rules of blockPrivateNetworks() deny the address
    /** @param orig the address as given
        @param addr the address that the rules apply to (see normalizeAddr()); a denied range that contains either
        denies it, so a range that the host denies on an IPv6 translation prefix still applies (issue #6858)
    */
    bool isDeniedAny(const struct sockaddr* orig, const struct sockaddr* addr) const {
        if (isDenied(addr) || (orig != addr && isDenied(orig))) {
            return true;
        }
        // an IPv6 address that is not a global unicast address (outside 2000::/3), other than the unspecified address
        // (a bind to it binds every interface; a connection to it is judged as one to the loopback address)
        if (block_non_global_ipv6 && addr->sa_family == AF_INET6) {
            const struct in6_addr& a = reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr;
            if ((a.s6_addr[0] & 0xe0) != 0x20 && !IN6_IS_ADDR_UNSPECIFIED(&a)) {
                return true;
            }
        }
        return false;
    }

    //! Returns true if an allowed range contains the address as given or the address that the rules apply to
    bool inAllowedRangeAny(const struct sockaddr* orig, const struct sockaddr* addr) const {
        return inAllowedRange(addr) || (orig != addr && inAllowedRange(orig));
    }

    //! Returns the address for a message: the address as given, and the address that the rules apply to if it differs
    std::string describeAddr(const struct sockaddr* orig, const struct sockaddr* addr) const {
        std::string rv = getAddrString(orig);
        if (orig != addr) {
            std::string applied = getAddrString(addr);
            if (applied != rv) {
                rv += " (" + applied + ")";
            }
        }
        return rv;
    }

    // Check if address is in denied ranges
    bool isDenied(const struct sockaddr* addr) const {
        for (const auto& range : denied_ranges) {
            if (range.matches(addr)) {
                return true;
            }
        }
        return false;
    }

    // Check if port is allowed
    bool isPortAllowed(int port, int proto) const {
        if (allowed_ports.empty()) return true;  // No port restrictions

        for (const auto& range : allowed_ports) {
            if (range.matches(port, proto)) {
                return true;
            }
        }
        return false;
    }

    // Get port from sockaddr
    int getPort(const struct sockaddr* addr) const {
        if (addr->sa_family == AF_INET) {
            return ntohs(reinterpret_cast<const struct sockaddr_in*>(addr)->sin_port);
        } else if (addr->sa_family == AF_INET6) {
            return ntohs(reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_port);
        }
        return 0;
    }

    // Get IP address string from sockaddr
    std::string getAddrString(const struct sockaddr* addr) const {
        char buf[INET6_ADDRSTRLEN];
        if (addr->sa_family == AF_INET) {
            inet_ntop(AF_INET, &reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr,
                      buf, sizeof(buf));
        } else if (addr->sa_family == AF_INET6) {
            inet_ntop(AF_INET6, &reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr,
                      buf, sizeof(buf));
#ifndef _Q_WINDOWS
        } else if (addr->sa_family == AF_UNIX) {
            const struct sockaddr_un* sun = reinterpret_cast<const struct sockaddr_un*>(addr);
            return std::string("UNIX socket ") + std::string(sun->sun_path,
                strnlen(sun->sun_path, sizeof(sun->sun_path)));
#endif
        } else {
            return "<unknown>";
        }
        return buf;
    }
};

//------------------------------------------------------------------------------
// Network Security Manager - Public Implementation
//------------------------------------------------------------------------------

QoreNetworkSecurityManager::QoreNetworkSecurityManager() {
    priv = new qore_net_security_private;
}

QoreNetworkSecurityManager::~QoreNetworkSecurityManager() {
    delete priv;
}

int QoreNetworkSecurityManager::addAllowedHost(const char* pattern, ExceptionSink* xsink) {
    if (!pattern || !*pattern) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "Empty hostname pattern");
        return -1;
    }
    priv->allowed_hosts.push_back(pattern);
    return 0;
}

int QoreNetworkSecurityManager::addAllowedIPRange(const char* cidr, ExceptionSink* xsink) {
    CIDRRange range;
    if (!priv->parseCIDR(cidr, range, xsink)) {
        return -1;
    }
    priv->allowed_ranges.push_back(range);
    return 0;
}

int QoreNetworkSecurityManager::addDeniedIPRange(const char* cidr, ExceptionSink* xsink) {
    CIDRRange range;
    if (!priv->parseCIDR(cidr, range, xsink)) {
        return -1;
    }
    priv->denied_ranges.push_back(range);
    return 0;
}

void QoreNetworkSecurityManager::addAllowedPort(int port, int proto) {
    priv->allowed_ports.push_back({port, port, proto});
}

void QoreNetworkSecurityManager::addAllowedPortRange(int low, int high, int proto) {
    priv->allowed_ports.push_back({low, high, proto});
}

void QoreNetworkSecurityManager::blockPrivateNetworks() {
    ExceptionSink xsink;

    // every IPv4 range that is not a public unicast destination (IANA IPv4 special-purpose registry, issue #6858)
    // "this network" (0.0.0.0/8), which reaches the local host on common platforms, but the unspecified address
    // 0.0.0.0 itself: a connection to it is judged as one to the loopback address (see normalizeAddr()), and a bind to
    // it binds every interface, which a host denies explicitly if it must
    static const char* this_network[] = {
        "0.0.0.1/32",
        "0.0.0.2/31",
        "0.0.0.4/30",
        "0.0.0.8/29",
        "0.0.0.16/28",
        "0.0.0.32/27",
        "0.0.0.64/26",
        "0.0.0.128/25",
        "0.0.1.0/24",
        "0.0.2.0/23",
        "0.0.4.0/22",
        "0.0.8.0/21",
        "0.0.16.0/20",
        "0.0.32.0/19",
        "0.0.64.0/18",
        "0.0.128.0/17",
        "0.1.0.0/16",
        "0.2.0.0/15",
        "0.4.0.0/14",
        "0.8.0.0/13",
        "0.16.0.0/12",
        "0.32.0.0/11",
        "0.64.0.0/10",
        "0.128.0.0/9",
    };
    for (const char* range : this_network) {
        addDeniedIPRange(range, &xsink);
    }
    addDeniedIPRange("10.0.0.0/8", &xsink);       // RFC 1918
    addDeniedIPRange("100.64.0.0/10", &xsink);    // shared address space (carrier-grade NAT)
    addDeniedIPRange("127.0.0.0/8", &xsink);      // loopback
    addDeniedIPRange("169.254.0.0/16", &xsink);   // link-local (includes cloud metadata)
    addDeniedIPRange("172.16.0.0/12", &xsink);    // RFC 1918
    addDeniedIPRange("192.0.0.0/24", &xsink);     // IETF protocol assignments
    addDeniedIPRange("192.0.2.0/24", &xsink);     // documentation
    addDeniedIPRange("192.88.99.0/24", &xsink);   // 6to4 relay anycast (deprecated)
    addDeniedIPRange("192.168.0.0/16", &xsink);   // RFC 1918
    addDeniedIPRange("198.18.0.0/15", &xsink);    // benchmarking
    addDeniedIPRange("198.51.100.0/24", &xsink);  // documentation
    addDeniedIPRange("203.0.113.0/24", &xsink);   // documentation
    addDeniedIPRange("224.0.0.0/4", &xsink);      // multicast
    addDeniedIPRange("240.0.0.0/4", &xsink);      // reserved, including the limited broadcast address

    // every IPv6 range that is not a public unicast destination; the addresses that embed an IPv4 address are judged
    // by it (see normalizeAddr())
    // the unspecified address :: is judged as the loopback address for a connection, as 0.0.0.0 is
    addDeniedIPRange("::1/128", &xsink);          // loopback
    addDeniedIPRange("64:ff9b:1::/48", &xsink);   // local-use IPv4/IPv6 translation
    addDeniedIPRange("100::/64", &xsink);         // discard-only
    // IETF protocol assignments (2001::/23) but Teredo (2001::/32), which is judged by the IPv4 address it embeds
    addDeniedIPRange("2001:1::/32", &xsink);
    addDeniedIPRange("2001:2::/31", &xsink);
    addDeniedIPRange("2001:4::/30", &xsink);
    addDeniedIPRange("2001:8::/29", &xsink);
    addDeniedIPRange("2001:10::/28", &xsink);
    addDeniedIPRange("2001:20::/27", &xsink);
    addDeniedIPRange("2001:40::/26", &xsink);
    addDeniedIPRange("2001:80::/25", &xsink);
    addDeniedIPRange("2001:100::/24", &xsink);
    addDeniedIPRange("2001:db8::/32", &xsink);    // documentation
    addDeniedIPRange("3fff::/20", &xsink);        // documentation
    addDeniedIPRange("fc00::/7", &xsink);         // unique local
    addDeniedIPRange("fe80::/10", &xsink);        // link-local
    addDeniedIPRange("fec0::/10", &xsink);        // site-local (deprecated)
    addDeniedIPRange("ff00::/8", &xsink);         // multicast
    // and every other address outside the global unicast range 2000::/3 that embeds no IPv4 address (see
    // isDeniedAny())
    priv->block_non_global_ipv6 = true;

    assert(!xsink);  // These should never fail
}

void QoreNetworkSecurityManager::blockLocalhost() {
    ExceptionSink xsink;
    addDeniedIPRange("127.0.0.0/8", &xsink);
    addDeniedIPRange("::1/128", &xsink);
    assert(!xsink);
}

void QoreNetworkSecurityManager::allowHTTPSOnly() {
    addAllowedPort(443, QSEC_NET_TCP);
}

bool qore_network_security_manager_ops::allowsPortImpl(QoreNetworkSecurityManager* b, int port, int proto) {
    return b->priv->isPortAllowed(port, proto);
}

void QoreNetworkSecurityManager::setDefaultPolicy(bool allow) {
    priv->default_allow = allow;
}

bool QoreNetworkSecurityManager::getDefaultPolicy() const {
    return priv->default_allow;
}

bool QoreNetworkSecurityManager::isRestricting() const {
    // a composition holds no state of its own: it restricts if any member does
    if (priv->composition) {
        for (const auto* manager : priv->composition->managers) {
            if (manager->network().isRestricting()) {
                return true;
            }
        }
        return false;
    }
    // allowed host patterns alone are not a restriction: with the default policy "allow" they restrict nothing, and
    // with "deny" the default policy counts
    return !priv->default_allow || !priv->allowed_ranges.empty() || !priv->denied_ranges.empty()
        || !priv->allowed_ports.empty();
}

bool QoreNetworkSecurityManager::checkConnect(const struct sockaddr* addr, socklen_t len,
                                               int proto, ExceptionSink* xsink) {
    return checkConnect(nullptr, addr, len, proto, xsink);
}

bool QoreNetworkSecurityManager::checkConnect(const char* hostname, const struct sockaddr* addr, socklen_t len,
                                               int proto, ExceptionSink* xsink) {
    if (priv->composition) {
        unsigned checked = 0;
        for (auto* manager : priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            if (!manager->checkNetworkAccess(hostname, addr, len, proto, xsink)) {
                return false;
            }
        }
        return true;
    }
    struct sockaddr_storage storage;
    const struct sockaddr* orig = addr;
    addr = qore_net_security_private::normalizeAddr(addr, storage, true);

    // Check denied ranges first (always take precedence, also over an allowed host name)
    if (priv->isDeniedAny(orig, addr)) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Connection to %s denied by security policy (private/blocked network)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    // Check port restrictions
    int port = priv->getPort(addr);
    if (port > 0 && !priv->isPortAllowed(port, proto)) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Connection to port %d denied by security policy", port);
        return false;
    }

    // An allowed host name allows the connection
    if (priv->isHostAllowed(hostname)) {
        return true;
    }

    // Check allowed ranges
    if (!priv->allowed_ranges.empty()) {
        if (priv->inAllowedRangeAny(orig, addr)) {
            return true;
        }
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Connection to %s denied by security policy (not in allowed list)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    // Fall back to default policy
    if (!priv->default_allow) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Connection to %s denied by security policy (default deny)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    return true;
}

bool QoreNetworkSecurityManager::checkBind(const struct sockaddr* addr, socklen_t len,
                                            int proto, ExceptionSink* xsink) {
    if (priv->composition) {
        unsigned checked = 0;
        for (auto* manager : priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            if (!manager->checkNetworkBind(addr, len, proto, xsink)) {
                return false;
            }
        }
        return true;
    }
    struct sockaddr_storage storage;
    const struct sockaddr* orig = addr;
    addr = qore_net_security_private::normalizeAddr(addr, storage, false);

    // denied ranges keep code from reaching networks; a socket bound to a loopback address can only be reached from
    // the local host, which is less than a bind on all interfaces exposes, so denied ranges do not apply to it: only a
    // loopback address itself, or an IPv4-mapped one, not another IPv6 form that embeds a loopback address, which would
    // be an address of a real interface
    bool loopback = qore_net_security_private::isLoopback(orig)
        || (orig->sa_family == AF_INET6
            && IN6_IS_ADDR_V4MAPPED(&reinterpret_cast<const struct sockaddr_in6*>(orig)->sin6_addr)
            && qore_net_security_private::isLoopback(addr));
    if (!loopback && priv->isDeniedAny(orig, addr)) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Binding to %s denied by security policy (private/blocked network)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    // a system-assigned port (port 0) is not restricted
    int port = priv->getPort(addr);
    if (port > 0 && !priv->isPortAllowed(port, proto)) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Binding to port %d denied by security policy", port);
        return false;
    }

    if (!priv->allowed_ranges.empty()) {
        if (priv->inAllowedRangeAny(orig, addr)) {
            return true;
        }
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Binding to %s denied by security policy (not in allowed list)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    if (!priv->default_allow) {
        xsink->raiseException("NETWORK-ACCESS-DENIED",
            "Binding to %s denied by security policy (default deny)",
            priv->describeAddr(orig, addr).c_str());
        return false;
    }

    return true;
}

bool QoreNetworkSecurityManager::checkHostname(const char* hostname, int port, int proto) const {
    if (port > 0 && !priv->isPortAllowed(port, proto)) {
        return false;
    }
    // a matching host name is allowed unless it resolves to a denied range; any other name can only be allowed
    // by the address it resolves to
    return priv->isHostAllowed(hostname) || !priv->allowed_ranges.empty() || priv->default_allow;
}

bool QoreNetworkSecurityManager::isHostAllowed(const char* hostname) const {
    return priv->isHostAllowed(hostname);
}

QoreHashNode* QoreNetworkSecurityManager::getConfiguration(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> config(new QoreHashNode(hashdeclNetworkSecurityConfigInfo, xsink), xsink);

    // Default policy
    config->setKeyValue("default_policy",
        new QoreStringNode(priv->default_allow ? "allow" : "deny"), xsink);

    // Allowed hosts
    ReferenceHolder<QoreListNode> hosts(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& host : priv->allowed_hosts) {
        hosts->push(new QoreStringNode(host.c_str()), xsink);
    }
    config->setKeyValue("allowed_hosts", hosts.release(), xsink);

    // Note: For security, we don't expose the full CIDR range details
    config->setKeyValue("allowed_ranges_count", (int64)priv->allowed_ranges.size(), xsink);
    config->setKeyValue("denied_ranges_count", (int64)priv->denied_ranges.size(), xsink);

    // Allowed ports
    ReferenceHolder<QoreListNode> ports(new QoreListNode(hashdeclPortRangeInfo->getTypeInfo()), xsink);
    for (const auto& pr : priv->allowed_ports) {
        ReferenceHolder<QoreHashNode> entry(new QoreHashNode(hashdeclPortRangeInfo, xsink), xsink);
        entry->setKeyValue("low", pr.low, xsink);
        entry->setKeyValue("high", pr.high, xsink);
        entry->setKeyValue("proto", pr.proto, xsink);
        ports->push(entry.release(), xsink);
    }
    config->setKeyValue("allowed_ports", ports.release(), xsink);

    return config.release();
}

QoreNetworkSecurityManager* QoreNetworkSecurityManager::copy() const {
    QoreNetworkSecurityManager* result = new QoreNetworkSecurityManager();
    result->priv->composition = priv->composition;
    result->priv->allowed_hosts = priv->allowed_hosts;
    result->priv->allowed_ranges = priv->allowed_ranges;
    result->priv->denied_ranges = priv->denied_ranges;
    result->priv->allowed_ports = priv->allowed_ports;
    result->priv->default_allow = priv->default_allow;
    result->priv->block_non_global_ipv6 = priv->block_non_global_ipv6;
    return result;
}

void QoreNetworkSecurityManager::reset() {
    priv->allowed_hosts.clear();
    priv->allowed_ranges.clear();
    priv->denied_ranges.clear();
    priv->allowed_ports.clear();
    priv->default_allow = false;
    priv->block_non_global_ipv6 = false;
}

void QoreNetworkSecurityManager::copyFrom(const QoreNetworkSecurityManager& other) {
    priv->composition = other.priv->composition;
    priv->allowed_hosts = other.priv->allowed_hosts;
    priv->allowed_ranges = other.priv->allowed_ranges;
    priv->denied_ranges = other.priv->denied_ranges;
    priv->allowed_ports = other.priv->allowed_ports;
    priv->default_allow = other.priv->default_allow;
    priv->block_non_global_ipv6 = other.priv->block_non_global_ipv6;
}

//------------------------------------------------------------------------------
// Sandbox Manager - Public Implementation
//------------------------------------------------------------------------------

#ifdef DEBUG
//! true once a sandbox manager has been constructed in the process; never cleared (qore#8286)
/** Read by qore_sandbox_prepare_deny_all() to check that the deny-all manager is created only after a manager of the
    application has marked the process
*/
static std::atomic<bool> qore_dbg_sandbox_manager_constructed{false};
#endif

namespace {
//! the serial number of each manager, which identifies the tenant of a sandbox without an isolation domain
//! (qore#6750); kept apart from QoreSandboxManager, so that its layout, which is part of the C++ API, does not change
struct QoreSandboxSerials {
    std::mutex lck;
    std::unordered_map<const QoreSandboxManager*, uint64_t> map;
    uint64_t next = 0;
};

QoreSandboxSerials& qore_sandbox_serials() {
    // never destroyed: managers can be destroyed after static destruction has begun
    static QoreSandboxSerials* serials = new QoreSandboxSerials;
    return *serials;
}
}

//! the manager that denies every policy access, for code whose policy cannot be resolved; see
//! qore_sandbox_prepare_deny_all(); it is no tenant's: code that it governs alone gets a tenant that no other code has
//! (qore#6750)
/** Kept for the life of the process once it is created: a manager with no rules and the default policy "deny"
*/
static std::atomic<QoreSandboxManager*> qore_deny_all_sandbox_manager{nullptr};

//! Returns a tenant that no other code has: code whose tenant cannot be identified sees nothing that is kept for a
//! tenant (fails closed; qore#6750)
static std::string qore_unique_tenant_id() {
    static std::atomic<uint64_t> unique_serial{0};
    return "x:" + std::to_string(++unique_serial);
}

QoreSandboxManager::QoreSandboxManager()
    : max_threads(0), interrupt_flags(0), wall_time_limit(0), cpu_time_limit(0), max_stack_size(0),
    mem_account(new QoreSandboxMemoryAccount), active_threads(0) {
    try {
        QoreSandboxSerials& serials = qore_sandbox_serials();
        std::lock_guard<std::mutex> lck(serials.lck);
        serials.map[this] = ++serials.next;
    } catch (...) {
        // the destructor does not run for an object whose constructor throws
        mem_account->deref();
        throw;
    }
    // a sandbox can govern code from now on: the checks of the calling code no longer answer at once for trusted code
    // (qore#7374); set before the constructor returns, so before the manager can be published anywhere
    qore_note_sandbox_seen();
    QORE_ASSERT_SANDBOX_SEEN("manager created");
#ifdef DEBUG
    qore_dbg_sandbox_manager_counted();
#endif
#ifdef DEBUG
    qore_dbg_sandbox_manager_constructed.store(true, std::memory_order_release);
#endif
}

static uint64_t qore_sandbox_manager_serial(const QoreSandboxManager* sm) {
    QoreSandboxSerials& serials = qore_sandbox_serials();
    std::lock_guard<std::mutex> lck(serials.lck);
    auto i = serials.map.find(sm);
    return i == serials.map.end() ? 0 : i->second;
}

std::string qore_sandbox_tenant_id(const QoreSandboxManager* sm, const std::string* build_domain) {
    std::string domain = sm ? sm->getIsolationDomain() : std::string();
    // code in a trusted build that a tenant entered works for that tenant (qore#6536)
    if (domain.empty() && build_domain) {
        domain = *build_domain;
    }
    // code that the sandboxes of more than one tenant govern belongs to no tenant: it is given a tenant of its own that
    // nothing else has, so that it sees nothing that is kept for a tenant (fails closed; qore#6750)
    if (qore_isolation_domain_is_mixed(domain)) {
        return qore_unique_tenant_id();
    }
    if (!domain.empty()) {
        return "d:" + domain;
    }
    if (!sm) {
        return std::string();
    }
    // a sandbox without a domain is a tenant of its own (fails closed); a combination of sandboxes is the tenant of
    // all of its members, identified by their serial numbers, as a combination is made anew on each lookup
    // the shared manager that denies everything, and a manager without a serial, identify no tenant: such code gets a
    // tenant of its own, so that unrelated code never shares one (fails closed)
    const QoreSandboxManager* deny_all = qore_deny_all_sandbox_manager.load(std::memory_order_acquire);
    std::vector<uint64_t> ids;
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            uint64_t serial = member == deny_all ? 0 : qore_sandbox_manager_serial(member);
            if (!serial) {
                return qore_unique_tenant_id();
            }
            ids.push_back(serial);
        }
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    } else {
        uint64_t serial = sm == deny_all ? 0 : qore_sandbox_manager_serial(sm);
        if (!serial) {
            return qore_unique_tenant_id();
        }
        ids.push_back(serial);
    }
    std::string rv = "s:";
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) {
            rv += ',';
        }
        rv += std::to_string(ids[i]);
    }
    return rv;
}

std::string qore_caller_tenant_id() {
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::All);
    // the domain as qore_caller_isolation_domain() resolves it: the governing sandbox's, else that of the tenant
    // that entered the trusted build that the code runs in
    return qore_sandbox_tenant_id(governing ? governing.get() : nullptr, qore_sandbox_build_caller_domain());
}

// the only constructor: every manager, also a composition, a copy, and one that a binary module or the embedding
// application creates, runs it, so none exists while qore_sandbox_seen_flag is not set (qore#7374)
static_assert(!std::is_copy_constructible<QoreSandboxManager>::value
    && !std::is_move_constructible<QoreSandboxManager>::value,
    "QoreSandboxManager must have only the constructor that sets qore_sandbox_seen_flag");

namespace {
//! the managers that code that is not trusted created, with the ID of the Program it ran in (issue #5659)
/** Kept apart from QoreSandboxManager, so that its layout, which is part of the C++ API, does not change
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> untrusted_creators_lock_storage;
std::mutex& untrusted_creators_lock = untrusted_creators_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const QoreSandboxManager*, qore_program_id_t>> untrusted_creators_storage;
std::unordered_map<const QoreSandboxManager*, qore_program_id_t>& untrusted_creators = untrusted_creators_storage.value;

//! returns the ID of the Program of the calling code, or QORE_NO_PROGRAM_ID
/** The current Program, or the Program that compiled the code when it runs in another Program (qore#7202)
*/
qore_program_id_t qore_sandbox_caller_pgm_id() {
    if (const QoreProgram* code_pgm = qore_foreign_calling_code_program()) {
        return code_pgm->getProgramId();
    }
    QoreProgram* pgm = getProgram();
    return pgm ? pgm->getProgramId() : QORE_NO_PROGRAM_ID;
}
}

void qore_sandbox_manager_record_creator(const QoreSandboxManager* sm) {
    if (!sm || !qore_calling_code_is_untrusted()) {
        return;
    }
    qore_program_id_t id = qore_sandbox_caller_pgm_id();
    std::lock_guard<std::mutex> lck(untrusted_creators_lock);
    untrusted_creators[sm] = id;
}

int qore_sandbox_set_tz_path_limits(QoreSandboxManager* sm, int64 max_zones, int64 max_bytes,
        ExceptionSink* xsink) {
    assert(sm);
    if (max_zones < 0 || max_bytes < 0) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "the time zone path limits cannot be negative; got: zones "
            QLLD ", bytes " QLLD, max_zones, max_bytes);
        return -1;
    }
    if (QoreSandboxComposition::members(sm)) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "a composite sandbox has no time zone path limits of its own; "
            "the limits of each of its sandboxes apply");
        return -1;
    }
    QoreSandboxMemoryAccount* account = sm->getMemoryAccount();
    // restricted code (also through the code of a module that acts for it) can only lower a limit: a budget that it
    // could raise, also of a manager that it created, would let it pin memory that the host did not grant (qore#7566)
    if ((max_zones > account->tz_max_zones.load() || max_bytes > account->tz_max_bytes.load())
            && qore_caller_is_untrusted()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setTimeZonePathLimits(): restricted code can "
            "only lower the time zone path limits of a sandbox");
        return -1;
    }
    account->tz_max_zones.store(max_zones);
    account->tz_max_bytes.store(max_bytes);
    return 0;
}

int qore_sandbox_manager_check_change(const QoreSandboxManager* sm, const char* what, ExceptionSink* xsink) {
    if (!qore_calling_code_is_untrusted()) {
        return 0;
    }
    qore_program_id_t id = qore_sandbox_caller_pgm_id();
    {
        std::lock_guard<std::mutex> lck(untrusted_creators_lock);
        auto i = untrusted_creators.find(sm);
        if (i != untrusted_creators.end() && i->second == id) {
            return 0;
        }
    }
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code, or code whose functional domains are "
        "restricted, can lift a restriction only of a SandboxManager that its own Program created; not of one that "
        "governs it or another Program", what);
    return -1;
}

QoreSandboxManager::~QoreSandboxManager() {
    {
        QoreSandboxSerials& serials = qore_sandbox_serials();
        std::lock_guard<std::mutex> lck(serials.lck);
        serials.map.erase(this);
    }
    // an interrupt requested of a manager that is destroyed is no longer pending anywhere
    if (interrupt_flags.load(std::memory_order_seq_cst) & QSB_INTR_REQUESTED) {
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }
    {
        std::lock_guard<std::mutex> lck(untrusted_creators_lock);
        untrusted_creators.erase(this);
    }
    // the account lives on while data charged to it is alive
    mem_account->deref();
}

QoreFilesystemSecurityManager& QoreSandboxManager::filesystem() {
    return fs_mgr;
}

const QoreFilesystemSecurityManager& QoreSandboxManager::filesystem() const {
    return fs_mgr;
}

QoreNetworkSecurityManager& QoreSandboxManager::network() {
    return net_mgr;
}

const QoreNetworkSecurityManager& QoreSandboxManager::network() const {
    return net_mgr;
}

// Enforcement views report the tightest positive constituent limit; zero means unlimited.
// The manager is the one whose own limit is given (never null): its members are read with the overload for a manager,
// as the null check of the one for a pointer, made after its own limit was read, gave GCC a path on which that limit
// was read through a null pointer once the getters are inlined (qore#7936)
template <typename T>
static T sandbox_intersection_limit(const QoreSandboxManager& manager, T own,
        T (QoreSandboxManager::*get)() const) {
    if (const auto* members = QoreSandboxComposition::members(manager)) {
        for (const auto* member : *members) {
            T limit = (member->*get)();
            if (limit > 0 && (own <= 0 || limit < own)) {
                own = limit;
            }
        }
    }
    return own;
}

void QoreSandboxManager::setUncontrolledApiPolicy(bool allow) {
    // a manager that refuses uncontrolled APIs makes the code that it governs restricted (qore#7303)
    QoreRestrictionChangeHelper rch;
    fs_mgr.priv->uncontrolled_api_allowed.store(allow, std::memory_order_release);
}

bool QoreSandboxManager::getUncontrolledApiPolicy() const {
    // a composition allows them only if every member does
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (!member->getUncontrolledApiPolicy()) {
                return false;
            }
        }
        return !members->empty();
    }
    return fs_mgr.priv->uncontrolled_api_allowed.load(std::memory_order_acquire);
}

bool QoreSandboxManager::trustsUncontrolledApis() const {
    // there is no unreadable state; a composition is true only if every member is (getUncontrolledApiPolicy())
    return getUncontrolledApiPolicy();
}

void QoreSandboxManager::setRawDatasourcePolicy(bool allow) {
    // a raw datasource denial changes no restriction of the code: whether the code is restricted
    // (trustsUncontrolledApis(), restricts()) never reads this setting, and a manager that denies raw datasources
    // effectively (getRawDatasourcePolicy()) either denies uncontrolled APIs or restricts files or the network, so it
    // is restricted already
    fs_mgr.priv->raw_datasource_allowed.store(allow, std::memory_order_release);
}

bool QoreSandboxManager::getRawDatasourcePolicySetting() const {
    // a composition's setting allows them only if every member's does
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (!member->getRawDatasourcePolicySetting()) {
                return false;
            }
        }
        return !members->empty();
    }
    return fs_mgr.priv->raw_datasource_allowed.load(std::memory_order_acquire);
}

bool QoreSandboxManager::getRawDatasourcePolicy() const {
    // the effective policy: the stored setting (of every member of a composition; an empty one denies), or the use of
    // uncontrolled APIs, which reach any database (JDBC, Python), by the sandbox as a whole: it allows them only if it
    // restricts no restriction class, as it refuses the uncontrolled APIs that do not enforce a class that it
    // restricts (qore#7832); so an explicit denial holds wherever the governed code cannot use those APIs.  Both
    // getters below judge a composition as a whole (every member allows uncontrolled APIs, no member restricts)
    return getRawDatasourcePolicySetting()
        || (getUncontrolledApiPolicy() && !filesystemRestricts() && !networkRestricts());
}

namespace {
//! serializes the changes of the enforcement level of the managers, which are rare, so that a lowering that found the
//! level not fixed cannot be stored after a concurrent raise fixed it
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> enforcement_level_lock_storage;
std::mutex& enforcement_level_lock = enforcement_level_lock_storage.value;
}

int QoreSandboxManager::setEnforcementLevel(QoreSandboxEnforcementLevel level, ExceptionSink* xsink) {
    assert(xsink);
    if (level != QSEL_CODE_SAFETY && level != QSEL_TENANT_ISOLATION) {
        xsink->raiseException("SANDBOX-ENFORCEMENT-LEVEL-ERROR", "invalid sandbox enforcement level %d; expecting "
            "QSEL_CODE_SAFETY (%d) or QSEL_TENANT_ISOLATION (%d)", static_cast<int>(level), QSEL_CODE_SAFETY,
            QSEL_TENANT_ISOLATION);
        return -1;
    }
    if (QoreSandboxComposition::members(this)) {
        xsink->raiseException("SANDBOX-ENFORCEMENT-LEVEL-ERROR", "the enforcement level of a composition of "
            "sandboxes cannot be set: it is the strictest level of its members");
        return -1;
    }
    qore_fs_security_private* p = fs_mgr.priv;
    if (level == QSEL_TENANT_ISOLATION) {
        // raising the level only adds restrictions, and fixes it
        std::lock_guard<std::mutex> lck(enforcement_level_lock);
        p->enforcement_level.store(QSEL_TENANT_ISOLATION, std::memory_order_release);
        p->enforcement_level_fixed.store(true, std::memory_order_release);
        return 0;
    }
    // lowering the level lifts the owner rules: never by the code that the manager governs, which is decided from the
    // thread's sandboxes (without the lock: the walk can take the locks of Programs)
    if (qore_thread_sandbox_governed_by(this)) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setEnforcementLevel(): code that a sandbox "
            "governs cannot lower its enforcement level");
        return -1;
    }
    // only by the creator of the manager: trusted code, or the code of the Program that created it
    if (qore_sandbox_manager_check_change(this, "SandboxManager::setEnforcementLevel()", xsink)) {
        return -1;
    }
    std::lock_guard<std::mutex> lck(enforcement_level_lock);
    if (p->enforcement_level_fixed.load(std::memory_order_acquire)) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setEnforcementLevel(): the enforcement level "
            "of the sandbox was raised to tenant isolation and can no longer be lowered");
        return -1;
    }
    p->enforcement_level.store(QSEL_CODE_SAFETY, std::memory_order_release);
    return 0;
}

QoreSandboxEnforcementLevel QoreSandboxManager::getEnforcementLevel() const {
    // a composition: the strictest level of its members
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (member->getEnforcementLevel() == QSEL_TENANT_ISOLATION) {
                return QSEL_TENANT_ISOLATION;
            }
        }
        return members->empty() ? QSEL_TENANT_ISOLATION : QSEL_CODE_SAFETY;
    }
    return static_cast<QoreSandboxEnforcementLevel>(fs_mgr.priv->enforcement_level.load(std::memory_order_acquire));
}

bool QoreSandboxManager::isEnforcementLevelFixed() const {
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (member->isEnforcementLevelFixed()) {
                return true;
            }
        }
        return false;
    }
    return fs_mgr.priv->enforcement_level_fixed.load(std::memory_order_acquire);
}

void QoreSandboxManager::setMaxThreads(int count) {
    max_threads = count;
    // a raised limit frees slots for the thread pools waiting for one
    qore_sandbox_manager_ops(this).notifyThreadSlotReleased();
}

int QoreSandboxManager::getMaxThreads() const {
    return sandbox_intersection_limit<int>(*this, max_threads.load(), &QoreSandboxManager::getMaxThreads);
}

//! true once a sandbox has an isolation domain: until then no sandbox can be mixed (see
//! QoreSandboxComposition::callerIsMixed())
static std::atomic<bool> qore_isolation_domains_used{false};

int QoreSandboxManager::setIsolationDomain(const char* domain, ExceptionSink* xsink) {
    // the domain decides which code may run for which tenant: only the host sets it
    if (qore_calling_code_is_untrusted()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setIsolationDomain(): sandboxed code, or code "
            "whose functional domains are restricted, cannot set the isolation domain of a sandbox");
        return -1;
    }
    if (!domain || !*domain) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): the isolation domain "
            "must not be empty");
        return -1;
    }
    if (QoreSandboxComposition::members(this)) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): a composite sandbox has "
            "the isolation domains of its members");
        return -1;
    }
    // the error is raised after the lock is released: raising an exception resolves the sandbox of the code that
    // raises it (qore#7139), which can take the domain lock of this manager as a member of a composition
    std::string current;
    bool governs = false;
    {
        std::lock_guard<std::mutex> lck(fs_mgr.priv->domain_lock);
        if (fs_mgr.priv->isolation_domain == domain) {
            return 0;
        }
        if (fs_mgr.priv->isolation_domain.empty()) {
            governs = fs_mgr.priv->governs.load(std::memory_order_acquire);
            if (!governs) {
                fs_mgr.priv->isolation_domain = domain;
                qore_isolation_domains_used.store(true, std::memory_order_release);
                return 0;
            }
        } else {
            current = fs_mgr.priv->isolation_domain;
        }
    }
    if (!current.empty()) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): the isolation domain of "
            "the sandbox is already set to '%s'; it cannot be changed", current.c_str());
        return -1;
    }
    assert(governs);
    xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): the sandbox already "
        "governs code; its isolation domain must be set before it is given to a Program");
    return -1;
}

std::string qore_caller_isolation_domain() {
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::All);
    if (governing) {
        std::string domain;
        // code that the sandboxes of different tenants govern together belongs to no tenant: the mixed value is
        // returned, never one of their domains nor that of the caller of a trusted build (fails closed)
        if (QoreSandboxComposition::foldIsolationDomain(governing.get(), domain)) {
            return domain;
        }
    }
    // code in a trusted build that a tenant entered works for that tenant, whose sandbox the build's barrier hides
    // (qore#6536)
    if (const std::string* domain = qore_sandbox_build_caller_domain()) {
        return *domain;
    }
    return std::string();
}

const std::string* QoreSandboxComposition::governingIsolationDomain(const QoreSandboxManager* sm) {
    // the domain of a manager cannot change once it governs code, so it is read without a lock
    const std::string& domain = sm->fs_mgr.priv->isolation_domain;
    return domain.empty() ? nullptr : &domain;
}

void QoreSandboxComposition::setGoverns(QoreSandboxManager* sm) {
    // after a concurrent setIsolationDomain() has written the domain
    std::lock_guard<std::mutex> lck(sm->fs_mgr.priv->domain_lock);
    sm->fs_mgr.priv->governs.store(true, std::memory_order_release);
}

std::string QoreSandboxManager::getIsolationDomain() const {
    std::string domain;
    QoreSandboxComposition::foldIsolationDomain(this, domain);
    return domain;
}

// starts with a NUL character, so that QoreSandboxManager::setIsolationDomain() can never set it
// never destroyed: code run at exit can use it (qore#8518)
static QoreNeverDestroyed<std::string> QoreSandboxComposition_MixedIsolationDomain_storage("\0mixed", 6);
const std::string& QoreSandboxComposition::MixedIsolationDomain =
    QoreSandboxComposition_MixedIsolationDomain_storage.value;

int QoreSandboxComposition::foldIsolationDomain(const QoreSandboxManager* sm, std::string& domain) {
    domain.clear();
    const auto* managers = members(sm);
    if (!managers) {
        std::lock_guard<std::mutex> lck(sm->fs_mgr.priv->domain_lock);
        domain = sm->fs_mgr.priv->isolation_domain;
        if (domain.empty()) {
            return 0;
        }
        return qore_isolation_domain_is_mixed(domain) ? -1 : 1;
    }
    // the sandboxes of different tenants govern code together when one tenant calls code or an object of another
    // tenant's (whose provenance applies that tenant's sandbox), and such code belongs to neither: the composite is
    // mixed, which every caller treats as refused (fails closed); a member without a domain belongs to no tenant and
    // adds nothing, as for the isolation of trusted builds
    for (const QoreSandboxManager* member : *managers) {
        std::string d;
        {
            std::lock_guard<std::mutex> lck(member->fs_mgr.priv->domain_lock);
            d = member->fs_mgr.priv->isolation_domain;
        }
        if (d.empty()) {
            continue;
        }
        if (qore_isolation_domain_is_mixed(d) || (!domain.empty() && d != domain)) {
            domain = MixedIsolationDomain;
            return -1;
        }
        if (domain.empty()) {
            domain = std::move(d);
        }
    }
    return domain.empty() ? 0 : 1;
}

bool QoreSandboxComposition::callerIsMixed() {
    // no sandbox has a domain: nothing can be mixed, at no cost
    if (!qore_isolation_domains_used.load(std::memory_order_acquire)) {
        return false;
    }
    try {
        ReferenceHolder<QoreSandboxManager> sm(qore_find_thread_sandbox_manager_ref(), nullptr);
        std::string domain;
        return sm && foldIsolationDomain(*sm, domain) < 0;
    } catch (std::bad_alloc&) {
        return true;
    }
}

int QoreSandboxComposition::inheritIsolationDomain(QoreSandboxManager* sm, ExceptionSink* xsink) {
    if (!qore_calling_code_is_untrusted()) {
        return 0;
    }
    // a sandbox that sandboxed code creates belongs to the tenant of that code
    ReferenceHolder<QoreSandboxManager> creator(qore_find_thread_sandbox_manager_ref(), nullptr);
    if (!creator) {
        return 0;
    }
    std::string domain;
    // code that the sandboxes of different tenants govern together belongs to no tenant, so it cannot create a
    // sandbox of one of them, nor one without a domain that would escape theirs (fails closed)
    if (foldIsolationDomain(*creator, domain) < 0) {
        xsink->raiseException("SANDBOX-ISOLATION-ERROR", "SandboxManager: code that the sandboxes of more than one "
            "isolation domain govern together cannot create a sandbox");
        return -1;
    }
    std::lock_guard<std::mutex> lck(sm->fs_mgr.priv->domain_lock);
    assert(!sm->fs_mgr.priv->governs.load(std::memory_order_relaxed));
    sm->fs_mgr.priv->isolation_domain = std::move(domain);
    return 0;
}

void QoreSandboxManager::setWallTimeLimit(int64 ms) {
    wall_time_limit = ms > 0 ? ms : 0;
}

int64 QoreSandboxManager::getWallTimeLimit() const {
    return sandbox_intersection_limit<int64>(*this, wall_time_limit.load(), &QoreSandboxManager::getWallTimeLimit);
}

void QoreSandboxManager::setCPUTimeLimit(int64 ms) {
    cpu_time_limit = ms > 0 ? ms : 0;
}

int64 QoreSandboxManager::getCPUTimeLimit() const {
    return sandbox_intersection_limit<int64>(*this, cpu_time_limit.load(), &QoreSandboxManager::getCPUTimeLimit);
}

void QoreSandboxManager::setMemoryLimit(int64 bytes) {
    mem_account->limit.store(bytes > 0 ? bytes : 0, std::memory_order_relaxed);
}

int64 QoreSandboxManager::getMemoryLimit() const {
    return sandbox_intersection_limit<int64>(*this, mem_account->limit.load(std::memory_order_relaxed),
        &QoreSandboxManager::getMemoryLimit);
}

int64 QoreSandboxManager::getMemoryUsage() const {
    return mem_account->used.load(std::memory_order_relaxed);
}

void QoreSandboxManager::setMaxStackSize(int64 bytes) {
    max_stack_size = bytes > 0 ? bytes : 0;
}

int64 QoreSandboxManager::getMaxStackSize() const {
    return sandbox_intersection_limit<int64>(*this, max_stack_size.load(), &QoreSandboxManager::getMaxStackSize);
}

bool QoreSandboxManager::networkRestricts() const {
    return net_mgr.isRestricting();
}

bool QoreSandboxManager::filesystemRestricts() const {
    return fs_mgr.isRestricting();
}

bool QoreSandboxManager::limitsRestrict() const {
    // the getters report the tightest positive limit of the members of a composition
    return getMaxThreads() > 0 || getWallTimeLimit() > 0 || getCPUTimeLimit() > 0 || getMaxStackSize() > 0
        || getMemoryLimit() > 0;
}

bool QoreSandboxManager::restricts() const {
    return networkRestricts() || filesystemRestricts() || limitsRestrict();
}

int qore_sandbox_manager_ops::acquireThreadSlotImpl(QoreSandboxManager* b, ExceptionSink* xsink) {
    bool released = false;
    int rc = qore_sandbox_manager_ops(b).acquireThreadSlotQuiet(xsink, released);
    if (released) {
        // the slots of a composition taken before a member refused one were released again
        qore_sandbox_manager_ops(b).notifyThreadSlotReleased();
    }
    return rc;
}

int qore_sandbox_manager_ops::acquireThreadSlotQuietImpl(QoreSandboxManager* b, ExceptionSink* xsink, bool& released) {
    if (const auto* managers = QoreSandboxComposition::members(b)) {
        size_t acquired = 0;
        for (auto* manager : *managers) {
            if ((!(acquired % 100) && qore_check_cancel(xsink, "sandbox thread reservation"))
                    || qore_sandbox_manager_ops(manager).acquireThreadSlotQuiet(xsink, released)) {
                while (acquired) {
                    qore_sandbox_manager_ops((*managers)[--acquired]).releaseThreadSlotQuiet();
                    released = true;
                }
                return -1;
            }
            ++acquired;
        }
        return 0;
    }
    int count = b->active_threads.load();
    while (true) {
        int max = b->max_threads.load();
        if (max > 0 && count >= max) {
            xsink->raiseException("THREAD-CREATION-FAILURE", "cannot start a thread: sandbox thread limit of %d "
                "reached", max);
            return -1;
        }
        if (b->active_threads.compare_exchange_weak(count, count + 1)) {
            return 0;
        }
    }
}

//------------------------------------------------------------------------------
// Thread pools waiting for a thread slot
//------------------------------------------------------------------------------


//! The thread pools waiting for a thread slot of a sandbox manager
/** Pools register with their own lock held and are notified without it: a notifier takes this lock, references the
    waiting pools, releases this lock and then takes the lock of each pool to wake it, so a pool lock and this lock are
    never taken in the opposite order.
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> slot_waiters_lock_storage;
static std::mutex& slot_waiters_lock = slot_waiters_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::multimap<QoreSandboxManager*, ThreadPool*>> slot_waiters_storage;
static std::multimap<QoreSandboxManager*, ThreadPool*>& slot_waiters = slot_waiters_storage.value;
//! The number of registered pools, so that a release can skip the registry when no pool waits
/** Sequentially consistent with the slot counts: a pool registers before it tries to take a slot, and a release
    reads this count after releasing the slot, so either the pool takes the slot or the release sees the pool.
*/
static std::atomic<int> slot_waiter_count{0};

void ThreadPool::registerSlotWaiter(ThreadPool* tp) {
    assert(tp->sbx);
    std::lock_guard<std::mutex> lck(slot_waiters_lock);
    slot_waiters.emplace(tp->sbx, tp);
    slot_waiter_count.fetch_add(1, std::memory_order_seq_cst);
}

void ThreadPool::unregisterSlotWaiter(ThreadPool* tp) {
    std::lock_guard<std::mutex> lck(slot_waiters_lock);
    auto range = slot_waiters.equal_range(tp->sbx);
    for (auto i = range.first; i != range.second; ++i) {
        if (i->second == tp) {
            slot_waiters.erase(i);
            slot_waiter_count.fetch_sub(1, std::memory_order_seq_cst);
            return;
        }
    }
    assert(false);
}

void ThreadPool::notifySlotReleased(QoreSandboxManager* sm, const AbstractPrivateData* except) {
    if (!slot_waiter_count.load(std::memory_order_seq_cst)) {
        return;
    }
    // the waiting pools, referenced so that they stay valid after the registry lock is released
    std::vector<ThreadPool*> pools;
    {
        std::lock_guard<std::mutex> lck(slot_waiters_lock);
        auto range = slot_waiters.equal_range(sm);
        for (auto i = range.first; i != range.second; ++i) {
            // a pool being destroyed (no references left) cannot use a slot; never revive it
            if (static_cast<const AbstractPrivateData*>(i->second) != except && i->second->optRef()) {
                pools.push_back(i->second);
            }
        }
    }
    ExceptionSink xsink;
    for (ThreadPool* tp : pools) {
        {
            AutoLocker al(tp->m);
            tp->slot_notified = true;
            tp->cond.signal();
        }
        tp->deref(&xsink);
    }
}

void qore_sandbox_manager_ops::releaseThreadSlotImpl(QoreSandboxManager* b) {
    qore_sandbox_manager_ops(b).releaseThreadSlotQuiet();
    qore_sandbox_manager_ops(b).notifyThreadSlotReleased();
}

void qore_sandbox_manager_ops::notifyThreadSlotReleasedImpl(QoreSandboxManager* b, const AbstractPrivateData* except) {
    // a thread pool waiting for a slot of this manager, or of a member of this composition, can start a worker now
    ThreadPool::notifySlotReleased(b, except);
    if (const auto* managers = QoreSandboxComposition::members(b)) {
        for (auto* manager : *managers) {
            ThreadPool::notifySlotReleased(manager, except);
        }
    }
}

void qore_sandbox_manager_ops::releaseThreadSlotQuietImpl(QoreSandboxManager* b) {
    // the caller counted a thread of the manager, so it exists: the null test of members(const QoreSandboxManager*)
    // would give the compiler a path releasing the count of a null manager after inlining (#7757)
    assert(b);
    if (const auto* managers = QoreSandboxComposition::members(*b)) {
        for (auto* manager : *managers) {
            qore_sandbox_manager_ops(manager).releaseThreadSlotQuiet();
        }
        return;
    }
    int prev = b->active_threads.fetch_sub(1);
    assert(prev > 0);
    (void)prev;
}

std::atomic<int> qore_sandbox_interrupt_count{0};

// see QoreClassIntern.h (qore#6842)
std::atomic<bool> qore_sandboxed_code_present{false};
// see QoreClassIntern.h (qore#8007)
std::atomic<bool> qore_owner_rules_present{false};

// see QoreClassIntern.h (qore#7374)
std::atomic<bool> qore_sandbox_seen_flag{false};

void qore_note_sandbox_seen() {
    // release: the store comes before the publication of the manager or of the Program's mark in the setting thread,
    // so every thread that finds either finds the flag set; checked first, so that the flag's cache line is written
    // only once in the life of the process
    if (!qore_sandbox_seen_flag.load(std::memory_order_acquire)) {
        qore_sandbox_seen_flag.store(true, std::memory_order_release);
    }
}

#ifdef DEBUG
namespace {
// the trusted-only fast path of the caller classification (qore#7374), tests only
// true: every check runs in full, as if a sandbox had been seen
std::atomic<bool> dbg_sandbox_force_full{false};
// the number of classifications answered by the fast path, and of those that ran in full
std::atomic<int64> dbg_sandbox_fast_count{0};
std::atomic<int64> dbg_sandbox_full_count{0};
// the pause of the next fast-path answer of a Qore thread after it found the flag not set:
// 0: no pause, 1: the next answer of the thread pauses, 2: an answer is paused
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_sandbox_fast_lock_storage;
std::mutex& dbg_sandbox_fast_lock = dbg_sandbox_fast_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::condition_variable> dbg_sandbox_fast_cond_storage;
std::condition_variable& dbg_sandbox_fast_cond = dbg_sandbox_fast_cond_storage.value;
int dbg_sandbox_fast_state = 0;
int dbg_sandbox_fast_tid = 0;
// a cheap test of dbg_sandbox_fast_state != 0 without the lock
std::atomic<bool> dbg_sandbox_fast_armed{false};
// the longest hold of an answer: a test that fails before it resumes the answer does not leave the thread blocked
constexpr std::chrono::seconds dbg_sandbox_fast_max_hold{60};
// the managers created and the calls of qore_program_private::setSandboxedFlag()
std::atomic<int64> dbg_sandbox_managers{0};
std::atomic<int64> dbg_sandbox_marks{0};
// true once qore_dbg_sandbox_seen_clear() cleared qore_sandbox_seen_flag; never cleared
std::atomic<bool> dbg_sandbox_seen_cleared{false};
}

bool qore_dbg_sandbox_seen_was_cleared() {
    return dbg_sandbox_seen_cleared.load(std::memory_order_acquire);
}

void qore_dbg_sandbox_manager_counted() {
    dbg_sandbox_managers.fetch_add(1, std::memory_order_relaxed);
}

void qore_dbg_sandbox_mark_counted() {
    dbg_sandbox_marks.fetch_add(1, std::memory_order_relaxed);
}

void qore_dbg_sandbox_setter_counts(int64& managers, int64& marks) {
    managers = dbg_sandbox_managers.load(std::memory_order_relaxed);
    marks = dbg_sandbox_marks.load(std::memory_order_relaxed);
}

bool qore_dbg_sandbox_fast_path_allowed() {
    return !dbg_sandbox_force_full.load(std::memory_order_relaxed);
}

void qore_dbg_sandbox_fast_path_taken() {
    dbg_sandbox_fast_count.fetch_add(1, std::memory_order_relaxed);
    if (!dbg_sandbox_fast_armed.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock<std::mutex> lck(dbg_sandbox_fast_lock);
    if (dbg_sandbox_fast_state != 1 || dbg_sandbox_fast_tid != q_gettid()) {
        return;
    }
    dbg_sandbox_fast_state = 2;
    dbg_sandbox_fast_cond.notify_all();
    // bounded: the answer goes on if no resume comes in time (a test that failed before it resumed)
    if (!dbg_sandbox_fast_cond.wait_for(lck, dbg_sandbox_fast_max_hold,
            [] () { return dbg_sandbox_fast_state != 2; })) {
        dbg_sandbox_fast_state = 0;
        dbg_sandbox_fast_armed.store(false, std::memory_order_release);
        dbg_sandbox_fast_cond.notify_all();
    }
}

void qore_dbg_sandbox_full_check_taken() {
    dbg_sandbox_full_count.fetch_add(1, std::memory_order_relaxed);
}

bool qore_dbg_sandbox_force_full_checks(bool force) {
    return dbg_sandbox_force_full.exchange(force, std::memory_order_relaxed);
}

void qore_dbg_sandbox_check_counts(int64& fast, int64& full) {
    fast = dbg_sandbox_fast_count.load(std::memory_order_relaxed);
    full = dbg_sandbox_full_count.load(std::memory_order_relaxed);
}

void qore_dbg_sandbox_fast_path_arm(int tid) {
    std::lock_guard<std::mutex> lck(dbg_sandbox_fast_lock);
    dbg_sandbox_fast_state = 1;
    dbg_sandbox_fast_tid = tid;
    dbg_sandbox_fast_armed.store(true, std::memory_order_release);
}

bool qore_dbg_sandbox_fast_path_wait_paused(int64 timeout_ms) {
    std::unique_lock<std::mutex> lck(dbg_sandbox_fast_lock);
    return dbg_sandbox_fast_cond.wait_for(lck, std::chrono::milliseconds(timeout_ms),
        [] () { return dbg_sandbox_fast_state == 2; });
}

void qore_dbg_sandbox_fast_path_resume() {
    std::lock_guard<std::mutex> lck(dbg_sandbox_fast_lock);
    dbg_sandbox_fast_state = 0;
    dbg_sandbox_fast_armed.store(false, std::memory_order_release);
    dbg_sandbox_fast_cond.notify_all();
}

void qore_dbg_sandbox_seen_clear(bool exempt) {
    // fails closed: the checks run in full from now on, so that the sandboxes that exist still govern their code
    // while the flag is clear; only dbg_sandbox_force_full_checks(False) lets the fast path answer again
    dbg_sandbox_force_full.store(true, std::memory_order_relaxed);
    // before the flag is cleared (release), so that a thread that finds the flag cleared finds this set; without the
    // exemption, QORE_ASSERT_SANDBOX_SEEN() fails where the broken invariant is relied on
    if (exempt) {
        dbg_sandbox_seen_cleared.store(true, std::memory_order_release);
    }
    qore_sandbox_seen_flag.store(false, std::memory_order_release);
}
#endif

#ifdef DEBUG
thread_local constinit void (*qore_sandbox_interrupt_request_hook)(QoreSandboxManager* sm) = nullptr;
#endif

void QoreSandboxManager::requestInterrupt() {
    // seq_cst pairs with seq_cst on the waiter side (register waiting_on, then check interrupt) to
    // defeat the lost-wakeup race in QoreCondition::waitWithInterrupt; the count of requested interrupts, which
    // cancellation points read first, is incremented before the waiters are woken as well.  It is incremented before
    // the bit is set, so that it is never less than the number of set bits: a concurrent clearInterrupt() decrements
    // it only after clearing a set bit (see qore_sandbox_interrupt_count)
    qore_sandbox_interrupt_count.fetch_add(1, std::memory_order_seq_cst);
#ifdef DEBUG
    if (qore_sandbox_interrupt_request_hook) {
        qore_sandbox_interrupt_request_hook(this);
    }
#endif
    if (interrupt_flags.fetch_or(QSB_INTR_REQUESTED, std::memory_order_seq_cst) & QSB_INTR_REQUESTED) {
        // the bit was already set and counted
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }

    // Wake any threads currently blocked in QoreCondition::waitWithInterrupt — they re-check their
    // cancel/interrupt state on wakeup.  We don't filter by program (no back-ref from manager to
    // program); spurious wakeups for threads in other programs are harmless — those threads recheck
    // their own program's interrupt state, find it not set, and resume waiting.
    thread_list.wakeAllWaiters();

    // Copy callbacks under lock, then invoke outside lock to avoid deadlock
    // (callbacks may call unregisterCancelCallback() which needs the lock)
    std::vector<cancel_callback_t> callbacks_copy;
    {
        std::lock_guard<std::mutex> lock(cancel_mutex);
        callbacks_copy.reserve(cancel_callbacks.size());
        for (const auto& cb : cancel_callbacks) {
            callbacks_copy.push_back(cb.second);
        }
    }

    // Call all registered cancel callbacks without holding the lock
    for (auto& cb : callbacks_copy) {
        try {
            cb();
        } catch (...) {
            // Ignore exceptions from callbacks
        }
    }
}

void QoreSandboxManager::clearInterrupt() {
    if (interrupt_flags.fetch_and(~QSB_INTR_REQUESTED, std::memory_order_seq_cst) & QSB_INTR_REQUESTED) {
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }
}

bool QoreSandboxManager::isInterruptRequested() const {
    if (const auto* managers = QoreSandboxComposition::members(this)) {
        for (auto* manager : *managers) {
            if (manager->isInterruptRequested()) {
                return true;
            }
        }
    }
    return interrupt_flags.load(std::memory_order_seq_cst) & QSB_INTR_REQUESTED;
}

void QoreSandboxManager::registerCancelCallback(void* context, cancel_callback_t callback) {
    if (const auto* managers = QoreSandboxComposition::members(this)) {
        auto invoked = std::make_shared<std::atomic<bool>>(false);
        cancel_callback_t once = [invoked, callback = std::move(callback)]() {
            return !invoked->exchange(true) && callback();
        };
        size_t registered = 0;
        try {
            for (auto* manager : *managers) {
                manager->registerCancelCallback(context, once);
                ++registered;
            }
        } catch (...) {
            while (registered) {
                (*managers)[--registered]->unregisterCancelCallback(context);
            }
            throw;
        }
        return;
    }
    std::lock_guard<std::mutex> lock(cancel_mutex);
    cancel_callbacks.emplace_back(context, std::move(callback));
}

void QoreSandboxManager::unregisterCancelCallback(void* context) {
    if (const auto* managers = QoreSandboxComposition::members(this)) {
        for (auto* manager : *managers) {
            manager->unregisterCancelCallback(context);
        }
        return;
    }
    std::lock_guard<std::mutex> lock(cancel_mutex);
    cancel_callbacks.erase(
        std::remove_if(cancel_callbacks.begin(), cancel_callbacks.end(),
            [context](const auto& pair) { return pair.first == context; }),
        cancel_callbacks.end());
}

bool QoreSandboxManager::checkIOInterrupt(ExceptionSink* xsink, const char* operation) const {
    if (isInterruptRequested()) {
        xsink->raiseException("PROGRAM-INTERRUPTED",
            "program execution was interrupted during %s", operation);
        return true;
    }
    return false;
}

QoreHashNode* QoreSandboxManager::getConfiguration(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> config(new QoreHashNode(hashdeclSandboxConfigInfo, xsink), xsink);

    config->setKeyValue("filesystem", fs_mgr.getConfiguration(xsink), xsink);
    config->setKeyValue("network", net_mgr.getConfiguration(xsink), xsink);

    config->setKeyValue("max_threads", max_threads.load(), xsink);
    config->setKeyValue("wall_time_limit", wall_time_limit.load(), xsink);
    config->setKeyValue("cpu_time_limit", cpu_time_limit.load(), xsink);
    config->setKeyValue("max_stack_size", max_stack_size.load(), xsink);
    config->setKeyValue("memory_limit", static_cast<int64>(mem_account->limit.load()), xsink);
    config->setKeyValue("interrupt_requested", static_cast<bool>(interrupt_flags.load() & QSB_INTR_REQUESTED),
        xsink);
    config->setKeyValue("uncontrolled_api_policy", getUncontrolledApiPolicy(), xsink);
    // the stored setting, not the effective policy (qore#8320)
    config->setKeyValue("raw_datasource_policy", getRawDatasourcePolicySetting(), xsink);
    config->setKeyValue("enforcement_level", static_cast<int64>(getEnforcementLevel()), xsink);

    return config.release();
}

//! Returns true for a read of a resource beneath the module's own directory while the module is being loaded
/** Module initialization commonly materializes immutable resources such as application logos into constants.
    The module loader sets a private thread-local module context only for the load/initialization phase.  Allowing
    read-only access beneath that module's directory preserves this supported packaging pattern without granting
    module methods any filesystem access when they are later called by sandboxed user code.

    Both paths are canonicalized before the containment check, so `..` traversal and symlinks escaping the module
    directory remain denied.  Directory-backed source modules use the module path itself; file-backed modules use
    its lexical parent.  The parent is canonicalized rather than the module file because in-tree `.qmod` files can
    be symlinks while their resources intentionally remain beside the symlink.
*/
static bool is_module_initialization_resource_read(const char* path, int mode) {
    if (mode != QSEC_READ) {
        return false;
    }
    // only library code reads its resources this way: a module that code which is not trusted chose outside of the
    // module path is read, with its resources, with the file-system policy of that code (qore#7518)
    // a library module loaded into a container of such code reads its resources beneath its canonical directory of
    // library code, and not beneath the path that that code gave
    const char* library_root = nullptr;
    if (qore_module_load_is_untrusted()) {
        library_root = qore_module_load_library_root();
        if (!library_root) {
            return false;
        }
    }

    std::string module_root;
    if (library_root) {
        module_root = library_root;
    } else {
        const char* module_path = get_module_context_path();
        if (!module_path || !*module_path) {
            return false;
        }

        module_root = module_path;
        struct stat sb;
        if (stat(module_path, &sb) || !S_ISDIR(sb.st_mode)) {
            size_t sep = module_root.find_last_of("/\\");
            if (sep == std::string::npos) {
                // A module name alone does not establish a safe resource directory.
                return false;
            }
            module_root.resize(sep ? sep : 1);
        }
    }

    std::unique_ptr<char, decltype(&free)> canonical_root(realpath(module_root.c_str(), nullptr), &free);
    std::unique_ptr<char, decltype(&free)> canonical_path(realpath(path, nullptr), &free);
    if (!canonical_root || !canonical_path) {
        return false;
    }

    std::string root(canonical_root.get());
    std::string target(canonical_path.get());
    if (target.compare(0, root.size(), root)) {
        return false;
    }
    return target.size() == root.size() || root.back() == '/' || target[root.size()] == '/';
}

bool QoreSandboxComposition::checkCanonicalFilesystemAccess(QoreSandboxManager& sm, const char* canon,
        const char* path, int mode, ExceptionSink* xsink) {
    if (is_module_initialization_resource_read(canon, mode)) {
        return true;
    }
    return checkCanonicalAccess(sm.fs_mgr, canon, path, mode, xsink);
}

bool QoreSandboxManager::checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink) {
    if (is_module_initialization_resource_read(path, mode)) {
        return true;
    }
    return fs_mgr.checkAccess(path, mode, xsink);
}

bool QoreSandboxManager::checkNetworkAccess(const struct sockaddr* addr, socklen_t len,
                                             int proto, ExceptionSink* xsink) {
    return net_mgr.checkConnect(addr, len, proto, xsink);
}

bool QoreSandboxManager::checkNetworkAccess(const char* hostname, const struct sockaddr* addr, socklen_t len,
                                             int proto, ExceptionSink* xsink) {
    return net_mgr.checkConnect(hostname, addr, len, proto, xsink);
}

bool QoreSandboxManager::checkNetworkBind(const struct sockaddr* addr, socklen_t len,
                                           int proto, ExceptionSink* xsink) {
    return net_mgr.checkBind(addr, len, proto, xsink);
}

QoreSandboxManager* QoreSandboxManager::copy() const {
    QoreSandboxManager* result = new QoreSandboxManager();

    // Copy filesystem and network managers
    result->fs_mgr.copyFrom(fs_mgr);
    result->net_mgr.copyFrom(net_mgr);

    // Copy the thread limit; the copy governs no threads yet
    result->max_threads = max_threads.load();
    result->wall_time_limit = wall_time_limit.load();
    result->cpu_time_limit = cpu_time_limit.load();
    result->max_stack_size = max_stack_size.load();
    result->mem_account->limit.store(mem_account->limit.load());
    // the effective policy: a copy of a composition allows them only if every member does
    result->setUncontrolledApiPolicy(getUncontrolledApiPolicy());
    // the stored setting, never the effective policy: a manager that allows uncontrolled APIs and denies raw
    // datasources copies as denying them (qore#8320)
    result->setRawDatasourcePolicy(getRawDatasourcePolicySetting());
    // the effective enforcement level, fixed if this manager's is: a copy is never looser
    result->fs_mgr.priv->enforcement_level.store(getEnforcementLevel(), std::memory_order_release);
    result->fs_mgr.priv->enforcement_level_fixed.store(isEnforcementLevelFixed(), std::memory_order_release);
    // the copy belongs to the same tenant
    result->fs_mgr.priv->isolation_domain = getIsolationDomain();
    // Don't copy interrupt state

    return result;
}

QoreSandboxManager* QoreSandboxManager::createLockdown() {
    QoreSandboxManager* sm = new QoreSandboxManager();

    // No filesystem access - leave empty allow list
    sm->fs_mgr.setDefaultPolicy(false);

    // No network access - leave empty allow list
    sm->net_mgr.setDefaultPolicy(false);

    // one thread started by the sandboxed code at a time
    sm->setMaxThreads(1);

    // 5 seconds per call, of which 1 second of CPU time
    sm->setWallTimeLimit(5000);
    sm->setCPUTimeLimit(1000);

    // 1MB of stack per call
    sm->setMaxStackSize(1024 * 1024);

    // 10MB of data
    sm->setMemoryLimit(10 * 1024 * 1024);

    return sm;
}

QoreSandboxManager* QoreSandboxManager::createWebSafe() {
    QoreSandboxManager* sm = new QoreSandboxManager();

    // No filesystem access
    sm->fs_mgr.setDefaultPolicy(false);

    // Network allowed but private networks blocked
    sm->net_mgr.setDefaultPolicy(true);
    sm->net_mgr.blockPrivateNetworks();

    // up to 4 threads
    sm->setMaxThreads(4);

    // 30 seconds per call, of which 10 seconds of CPU time
    sm->setWallTimeLimit(30000);
    sm->setCPUTimeLimit(10000);

    // 2MB of stack per call
    sm->setMaxStackSize(2 * 1024 * 1024);

    // 100MB of data
    sm->setMemoryLimit(100 * 1024 * 1024);

    return sm;
}

//------------------------------------------------------------------------------
// qore_program_private::getSandboxManagerRef() - defined here to avoid
// incomplete type issues (QoreSandboxManager is forward-declared in the header)
//------------------------------------------------------------------------------

static QoreSandboxManager* qore_ref_deny_all_sandbox_manager();

#ifdef DEBUG
//! set by dbg_sandbox_unresolve_program(): the policy managers of this Program cannot be referenced on the thread
static thread_local const QoreProgram* qore_sandbox_dbg_unresolved_pgm = nullptr;

const QoreProgram* qore_sandbox_dbg_set_unresolved_program(const QoreProgram* pgm) {
    const QoreProgram* old = qore_sandbox_dbg_unresolved_pgm;
    qore_sandbox_dbg_unresolved_pgm = pgm;
    return old;
}
#endif

//! Returns a reference to \a sm for a lookup of a Program's sandbox, or nullptr if it is not set
/** A manager set on a Program is always referenced by the Program (the slots are written under sm_lock, and a manager
    is released only after it is taken out of its slot), so it can always be referenced here.  As a defense in depth
    against a broken invariant, a manager that cannot be referenced fails closed for a policy lookup (issue #8133):
    the deny-all manager stands for it, so every position of the policy walk where such a Program is visited (the
    current Program, its callers up to a policy barrier, the Programs of a continued context) denies instead of
    allowing; a policy barrier or a system-policy capability is honoured, as the Programs that it hides are not visited
*/
static QoreSandboxManager* qore_program_ref_sandbox_manager(const QoreProgram* pgm, QoreSandboxManager* sm,
        bool policy) {
    if (!sm) {
        return nullptr;
    }
#ifdef DEBUG
    if (policy && pgm == qore_sandbox_dbg_unresolved_pgm) {
        return qore_ref_deny_all_sandbox_manager();
    }
#endif
    if (sm->optRef()) {
        return sm;
    }
    assert(!"a sandbox manager set on a Program cannot be referenced");
    return policy ? qore_ref_deny_all_sandbox_manager() : nullptr;
}

void qore_program_private::getSandboxManagerRefs(QoreSandboxManager*& own, QoreSandboxManager*& creator,
        bool policy, bool* own_additive, QoreSandboxManager** pending) {
    own = nullptr;
    creator = nullptr;
    if (own_additive) {
        *own_additive = false;
    }
    if (pending) {
        *pending = nullptr;
        // the sandbox of the code that added the pending code governs the code that the thread that holds the parse
        // lock parses and commits, before it is attached to the Program when the code is committed: module code that
        // the parse or the commit runs (a class handler) is governed by it, also when other code commits the code
        // (qore#8243).  The pending managers are only changed with the parse lock held, by the thread that holds it
        if (pending_creator_set.load(std::memory_order_acquire) && parsingLocked()) {
            QoreSandboxManager* sm = policy ? pending_creator_policy : pending_creator_sandbox;
            if (sm) {
                sm->ref();
                *pending = sm;
            }
        }
    }
    // Almost every program has no manager, and this runs at every cancellation point of every thread running in
    // the program, so that is decided without sm_lock.  A manager set concurrently is found by the next lookup,
    // exactly as if this one had taken the lock just before it was set.
    if (!hasSandboxManager()) {
        return;
    }
    // a manager has to be referenced under the lock, which keeps it from being released in between
    AutoLocker al(sm_lock);
    own = qore_program_ref_sandbox_manager(pgm, sandbox_manager.load(std::memory_order_relaxed), policy);
    if (own && own_additive) {
        *own_additive = own_manager_additive.load(std::memory_order_relaxed);
    }
    creator = qore_program_ref_sandbox_manager(pgm,
        (policy ? creator_policy_manager : creator_sandbox_manager).load(std::memory_order_relaxed), policy);
}

void qore_program_private::getCreatorSandboxRefs(QoreSandboxManager*& creator, QoreSandboxManager*& policy) {
    creator = nullptr;
    policy = nullptr;
    if (!hasSandboxManager()) {
        return;
    }
    AutoLocker al(sm_lock);
    QoreSandboxManager* sm = creator_sandbox_manager.load(std::memory_order_relaxed);
    if (sm && sm->optRef()) {
        creator = sm;
    }
    sm = creator_policy_manager.load(std::memory_order_relaxed);
    if (sm && sm->optRef()) {
        policy = sm;
    }
}

int qore_program_private::setOwnSandboxManager(QoreSandboxManager* sm, bool additive, bool no_replace,
        ExceptionSink* refill_xsink) {
    // the manager that denies every policy access exists before the Program can be governed by a policy, so that the
    // policy lookup never allocates it (qore#8286); created before anything is changed, so that a failure leaves the
    // Program as it was, and the gate of sandboxed code closed if no code was sandboxed before
    if (sm) {
        qore_sandbox_prepare_deny_all();
    }
    QoreSandboxManager* old;
    // a manager set or removed can make the Program's code restricted (qore#7303)
    QoreRestrictionChangeHelper rch;
    {
        AutoLocker al(sm_lock);
        QoreSandboxManager* cur = sandbox_manager.load(std::memory_order_relaxed);
        if (no_replace && cur && cur != sm) {
            return -1;
        }
        // the closed standard descriptors are reopened only once the call is allowed, and before anything is
        // changed (qore#8347)
        if (sm && refill_xsink && qore_refill_standard_descriptors(refill_xsink)) {
            return -2;
        }
        if (sm) {
            // its isolation domain is fixed from now on
            QoreSandboxComposition::setGoverns(sm);
            // referenced before it is published: a lookup that finds it without the lock must find it alive
            sm->ref();
            // the Program's code is sandboxed from now on, also once the manager is removed or the Program deleted
            // the manager flag first: a reader that sees the Program sandboxed also sees that it has a manager
            any_sandbox_manager.store(true, std::memory_order_release);
            // does not throw: the manager that denies every policy access was created above
            setSandboxedFlag();
        }
        own_manager_additive.store(sm && additive, std::memory_order_release);
        old = sandbox_manager.exchange(sm, std::memory_order_acq_rel);
        // after the manager is published: a thread that finds the new generation finds the manager (see
        // ProgramThreadCountContextHelper::sandboxChainClear())
        if (sm) {
            qore_sandbox_manager_generation.fetch_add(1, std::memory_order_seq_cst);
        }
    }
    if (old) {
        old->deref(nullptr);
    }
    return 0;
}

QoreSandboxManager* qore_program_private::getOwnSandboxManagerRef() {
    if (!sandbox_manager.load(std::memory_order_acquire)) {
        return nullptr;
    }
    AutoLocker al(sm_lock);
    QoreSandboxManager* sm = sandbox_manager.load(std::memory_order_relaxed);
    if (sm && sm->optRef()) {
        return sm;
    }
    return nullptr;
}

namespace {
//! Returns true if the code that declares the class is sandboxed (see qore_class_declared_by_sandboxed_code())
bool qore_class_own_code_sandboxed(const qore_class_private& qc, qore_program_id_t* id) {
    // spgm is cleared under the lock before the Program can be freed (see getReferencedSourceProgram()); a builtin
    // class without a source Program and without a released state gives false
    std::lock_guard<std::mutex> al(qc.dataLock());
    QoreProgram* p = qc.spgm.load();
    if (p) {
        if (!qore_program_is_sandboxed(p)) {
            return false;
        }
        if (id) {
            *id = qore_program_private::get(*p)->getProgramId();
        }
        return true;
    }
    if (!qc.released_sandboxed.load()) {
        return false;
    }
    if (id) {
        *id = qc.released_spgm_id.load();
    }
    return true;
}

//! Returns true if \a check is true for the class or one of its base classes (qore#7576)
/** The hierarchy is walked depth first, the class before its base classes, in the order of their declaration, each
    class once: a class reached through more than one path is not looked at again, so that the walk is linear in the
    number of classes of the hierarchy
*/
template <typename F>
bool qore_class_hierarchy_any(const qore_class_private& qc, F check) {
    std::vector<const qore_class_private*> stack{&qc};
    std::vector<const qore_class_private*> visited;
    while (!stack.empty()) {
        const qore_class_private* c = stack.back();
        stack.pop_back();
        if (std::find(visited.begin(), visited.end(), c) != visited.end()) {
            continue;
        }
        visited.push_back(c);
        if (check(*c)) {
            return true;
        }
        if (c->scl) {
            // pushed in reverse, so that the first base class is looked at first
            for (auto i = c->scl->rbegin(), e = c->scl->rend(); i != e; ++i) {
                if ((*i)->sclass) {
                    stack.push_back(qore_class_private::get(*(*i)->sclass));
                }
            }
        }
    }
    return false;
}

//! Returns true if the code that declares the class, or one of its base classes, is sandboxed (qore#7576)
/** The Program whose code declares a class is its source Program (qore_class_private::spgm), also for a class that
    was imported into another Program, whose namespace then holds it; once that Program has released the class, the
    state that it had then is used (see qore_class_private::isSandboxedCode()).

    @param qc the class
    @param id if not null, set to the ID of the Program that declares the first sandboxed class found
*/
bool qore_class_declared_by_sandboxed_code(const qore_class_private& qc, qore_program_id_t* id) {
    return qore_class_hierarchy_any(qc, [id] (const qore_class_private& c) {
        return qore_class_own_code_sandboxed(c, id);
    });
}

//! Returns true if the code that declares the class, or one of its base classes, is restricted (qore#7576)
bool qore_class_declared_by_restricted_code(const qore_class_private& qc) {
    return qore_class_hierarchy_any(qc, [] (const qore_class_private& c) {
        return c.isRestrictedCode();
    });
}
}

bool qore_object_program_is_sandboxed(const QoreObject* obj) {
    if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*obj->getClass()), nullptr)) {
        return true;
    }
    QoreProgram* pgm = obj->getProgram();
    return pgm && qore_program_is_sandboxed(pgm);
}

bool qore_object_program_is_restricted(const QoreObject* obj) {
    try {
        // the code that declares the class or a base class (qore#7576), and the Program the class is used in
        if (qore_class_declared_by_restricted_code(*qore_class_private::get(*obj->getClass()))) {
            return true;
        }
    } catch (std::bad_alloc&) {
        // fails closed
        return true;
    }
    return qore_program_is_restricted(obj->getProgram());
}

bool qore_calling_class_is_restricted() {
    const qore_class_private* cls = qore_innermost_frame_is_builtin() ? runtime_get_caller_class()
        : runtime_get_class();
    // a builtin class is trusted; sandbox_ctx is the permanent mark of a class that restricted code committed
    // (qore#7635)
    return cls && !cls->sys && (cls->sandbox_ctx || cls->isRestrictedCode());
}

namespace {
//! the restriction epoch of the process (qore#7303): starts at 1, so that 0 is never a valid epoch
std::atomic<int64> qore_restriction_epoch_value{1};
}

int64 qore_restriction_epoch() {
    return qore_restriction_epoch_value.load(std::memory_order_acquire);
}

#ifdef DEBUG
namespace {
// the pause of a change of state that can make code restricted after its first change of the epoch (tests only):
// 0: no pause, 1: the next change pauses, 2: a change is paused
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_restriction_change_lock_storage;
std::mutex& dbg_restriction_change_lock = dbg_restriction_change_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::condition_variable> dbg_restriction_change_cond_storage;
std::condition_variable& dbg_restriction_change_cond = dbg_restriction_change_cond_storage.value;
int dbg_restriction_change_state = 0;
// the Qore thread whose next change pauses
int dbg_restriction_change_tid = 0;
// the number of checks made by the checks that give an epoch (tests only)
std::atomic<int64> dbg_restriction_checks{0};
}

void qore_dbg_restriction_change_pause() {
    std::unique_lock<std::mutex> lck(dbg_restriction_change_lock);
    if (dbg_restriction_change_state != 1 || dbg_restriction_change_tid != q_gettid()) {
        return;
    }
    dbg_restriction_change_state = 2;
    dbg_restriction_change_cond.notify_all();
    dbg_restriction_change_cond.wait(lck, [] () { return dbg_restriction_change_state != 2; });
}

void qore_dbg_restriction_change_arm(int tid) {
    std::lock_guard<std::mutex> lck(dbg_restriction_change_lock);
    dbg_restriction_change_state = 1;
    dbg_restriction_change_tid = tid;
}

bool qore_dbg_restriction_change_wait_paused(int64 timeout_ms) {
    std::unique_lock<std::mutex> lck(dbg_restriction_change_lock);
    return dbg_restriction_change_cond.wait_for(lck, std::chrono::milliseconds(timeout_ms),
        [] () { return dbg_restriction_change_state == 2; });
}

void qore_dbg_restriction_change_resume() {
    std::lock_guard<std::mutex> lck(dbg_restriction_change_lock);
    dbg_restriction_change_state = 0;
    dbg_restriction_change_cond.notify_all();
}

void qore_dbg_restriction_check_inc() {
    dbg_restriction_checks.fetch_add(1, std::memory_order_relaxed);
}

int64 qore_dbg_restriction_check_count() {
    return dbg_restriction_checks.load(std::memory_order_relaxed);
}
#endif

void qore_restriction_epoch_bump() {
    // release: the state changes before the bump can be seen by a reader that sees the new epoch; acquire: the bump
    // is ordered after the state changes that come before it in the writer (QoreRestrictionChangeHelper)
    qore_restriction_epoch_value.fetch_add(1, std::memory_order_acq_rel);
}

bool qore_program_is_restricted(const QoreProgram* pgm) {
    // fails closed: true if the sandboxes cannot be resolved
    return qore_program_restricted_state(pgm) != 0;
}

int qore_program_restricted_state(const QoreProgram* pgm) {
    // every restricted Program is sandboxed (a Program with a manager is); checked first, as it is cheap
    if (!pgm || !qore_program_is_sandboxed(pgm)) {
        return 0;
    }
    // restricted code created the Program or committed code in it with no restricting sandbox that the Program could
    // keep (qore#7737): restricted for good
    if (qore_program_private::get(*const_cast<QoreProgram*>(pgm))->restricted_marked.load(
            std::memory_order_acquire)) {
        return 1;
    }
    try {
        // evaluated now: the policy of a sandbox can be tightened after the Program started; a composition trusts
        // its code only if every member does
        ReferenceHolder<QoreSandboxManager> sm(qore_program_private::get(*const_cast<QoreProgram*>(pgm))
            ->getSandboxManagerRef(), nullptr);
        if (!sm) {
            // a Program marked sandboxed whose sandboxes are gone (it was deleted) or that has none (it was marked
            // sandboxed without a manager) cannot be told trusted: fails closed
            return 1;
        }
        return sm->trustsUncontrolledApis() ? 0 : 1;
    } catch (std::bad_alloc&) {
        // the composition of the Program's sandboxes could not be made: not known (each caller fails closed in its
        // own direction)
        return -1;
    }
}

int qore_program_tenant_isolated_state(const QoreProgram* pgm) {
    if (!pgm || !qore_program_is_sandboxed(pgm)) {
        return 0;
    }
    try {
        // a composition has the strictest level of its members
        ReferenceHolder<QoreSandboxManager> sm(qore_program_private::get(*const_cast<QoreProgram*>(pgm))
            ->getSandboxManagerRef(), nullptr);
        if (!sm) {
            // no sandbox that could be asked: fails closed
            return 1;
        }
        return sm->getEnforcementLevel() == QSEL_CODE_SAFETY ? 0 : 1;
    } catch (std::bad_alloc&) {
        return -1;
    }
}

bool qore_object_sandboxed_program_id(const QoreObject* obj, qore_program_id_t& id) {
    if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*obj->getClass()), &id)) {
        return true;
    }
    QoreProgram* pgm = obj->getProgram();
    if (!pgm || !qore_program_is_sandboxed(pgm)) {
        return false;
    }
    id = qore_program_private::get(*pgm)->getProgramId();
    return true;
}

QoreSandboxManager* qore_program_private::getSandboxManagerRef() {
    QoreSandboxManager* own_ptr;
    QoreSandboxManager* creator_ptr;
    getSandboxManagerRefs(own_ptr, creator_ptr);
    ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
    ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
    if (!creator) {
        return own.release();
    }
    if (!own) {
        return creator.release();
    }
    // both govern the Program's code: the stricter wins (a composition is the same manager if one contains the other)
    return QoreSandboxComposition::combine({own.operator->(), creator.operator->()});
}

namespace {
//! Combines \a sm with the manager in \a slot, which is written only under \a lock; may throw std::bad_alloc
/** The composition is made outside the lock, which only publishes it; a concurrent change is retried with the
    manager that it published, so that no addition is lost

    @return true if the manager in the slot changed
*/
bool qore_add_sandbox_to_slot(QoreThreadLock& lock, std::atomic<QoreSandboxManager*>& slot, QoreSandboxManager* sm,
        std::atomic<bool>& any) {
    while (true) {
        ReferenceHolder<QoreSandboxManager> current(nullptr, nullptr);
        {
            AutoLocker al(lock);
            QoreSandboxManager* cur = slot.load(std::memory_order_relaxed);
            if (!cur) {
                // referenced before it is published: a lookup that finds it without the lock must find it alive
                sm->ref();
                // before the manager is published (see qore_program_private::any_sandbox_manager)
                any.store(true, std::memory_order_release);
                slot.store(sm, std::memory_order_release);
                return true;
            }
            if (QoreSandboxComposition::same(cur, sm)) {
                return false;
            }
            cur->ref();
            current = cur;
        }
        ReferenceHolder<QoreSandboxManager> combined(QoreSandboxComposition::combine({*current, sm}), nullptr);
        QoreSandboxManager* old;
        {
            AutoLocker al(lock);
            if (slot.load(std::memory_order_relaxed) != *current) {
                continue;
            }
            old = slot.exchange(combined.release(), std::memory_order_acq_rel);
        }
        // the reference that the Program held
        old->deref(nullptr);
        return true;
    }
}
}

void qore_program_private::addCreatorSandbox(QoreSandboxManager* sm, QoreSandboxManager* policy_sm) {
    assert(sm || policy_sm);
    // the sandbox of the code that created the Program or added code to it can make its code restricted (qore#7303)
    QoreRestrictionChangeHelper rch;
    // after a manager is published, also when the other one cannot be combined: a thread that finds the new
    // generation finds it (see ProgramThreadCountContextHelper::sandboxChainClear())
    bool changed = false;
    auto bump = [&changed]() {
        if (changed) {
            qore_sandbox_manager_generation.fetch_add(1, std::memory_order_seq_cst);
        }
    };
    try {
        if (policy_sm && qore_add_sandbox_to_slot(sm_lock, creator_policy_manager, policy_sm, any_sandbox_manager)) {
            changed = true;
        }
        if (sm && qore_add_sandbox_to_slot(sm_lock, creator_sandbox_manager, sm, any_sandbox_manager)) {
            changed = true;
        }
    } catch (...) {
        bump();
        throw;
    }
    bump();
}

void qore_program_private::addDenyAllSandbox() {
    QoreSandboxManager* deny_all = qore_deny_all_sandbox_manager.load(std::memory_order_acquire);
    assert(deny_all);
    addCreatorSandbox(deny_all, deny_all);
}

QoreParseCreatorSandbox::~QoreParseCreatorSandbox() {
    if (sm) {
        sm->deref(nullptr);
    }
    if (policy) {
        policy->deref(nullptr);
    }
}

int qore_program_private::getParseCreatorSandbox(QoreParseCreatorSandbox& pcs, ExceptionSink* xsink) {
    assert(!pcs.sm && !pcs.policy);
    if (!qore_caller_is_sandboxed()) {
        return 0;
    }
    pcs.sandboxed = true;
    pcs.restricted = qore_caller_has_restricted_code();
    try {
        {
            // the Program is sandboxed from now on (qore#7303)
            QoreRestrictionChangeHelper rch;
            setSandboxedFlag();
        }
        qore_caller_sandbox_refs(pcs.sm, pcs.policy);
    } catch (std::bad_alloc&) {
        // the code would not be governed: the parse does not go ahead
        xsink->outOfMemory();
        return -1;
    }
    // restricted code with no restricting sandbox that the Program could keep (a Program restricted by its flag
    // alone): the Program is marked restricted for good when the code is committed, as the sandbox that it keeps would
    // not tell (qore#7737; see pendCreatorSandbox() and commitPendingCreatorSandbox())
    pcs.mark_restricted = pcs.restricted && !(pcs.sm && !pcs.sm->trustsUncontrolledApis());
    return 0;
}

int qore_program_private::pendCreatorSandbox(QoreParseCreatorSandbox& pcs, ExceptionSink* xsink) {
    // the combination of a manager with a pending one (referenced), or nullptr if the pending one does not change;
    // the pending managers are only accessed with the parse lock held
    auto combine = [](QoreSandboxManager* pending, QoreSandboxManager* add) -> QoreSandboxManager* {
        if (!add || (pending && QoreSandboxComposition::same(pending, add))) {
            return nullptr;
        }
        if (!pending) {
            add->ref();
            return add;
        }
        return QoreSandboxComposition::combine({pending, add});
    };
    // the sandbox of the code that created the Program or added code to it as it will be once the pending code is
    // committed (see addCreatorSandbox()), referenced, or nullptr
    auto view = [](QoreSandboxManager* kept, QoreSandboxManager* pending) -> QoreSandboxManager* {
        if (!pending || (kept && QoreSandboxComposition::same(kept, pending))) {
            if (kept) {
                kept->ref();
            }
            return kept;
        }
        if (!kept) {
            pending->ref();
            return pending;
        }
        return QoreSandboxComposition::combine({kept, pending});
    };
    // all are made before any is changed, so that a failure changes nothing
    ReferenceHolder<QoreSandboxManager> sm(nullptr, nullptr);
    ReferenceHolder<QoreSandboxManager> policy(nullptr, nullptr);
    ReferenceHolder<QoreSandboxManager> sm_view(nullptr, nullptr);
    ReferenceHolder<QoreSandboxManager> policy_view(nullptr, nullptr);
    try {
        sm = combine(pending_creator_sandbox, pcs.sm);
        policy = combine(pending_creator_policy, pcs.policy);
        if (sm || policy) {
            QoreSandboxManager* kept_ptr;
            QoreSandboxManager* kept_policy_ptr;
            getCreatorSandboxRefs(kept_ptr, kept_policy_ptr);
            ReferenceHolder<QoreSandboxManager> kept(kept_ptr, nullptr);
            ReferenceHolder<QoreSandboxManager> kept_policy(kept_policy_ptr, nullptr);
            sm_view = view(*kept, sm ? *sm : pending_creator_sandbox);
            policy_view = view(*kept_policy, policy ? *policy : pending_creator_policy);
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    if (sm || policy) {
        if (sm) {
            if (pending_creator_sandbox) {
                pending_creator_sandbox->deref(nullptr);
            }
            pending_creator_sandbox = sm.release();
        }
        if (policy) {
            if (pending_creator_policy) {
                pending_creator_policy->deref(nullptr);
            }
            pending_creator_policy = policy.release();
        }
        for (QoreSandboxManager* m : {pending_creator_view, pending_policy_view}) {
            if (m) {
                m->deref(nullptr);
            }
        }
        pending_creator_view = sm_view.release();
        pending_policy_view = policy_view.release();
        pending_creator_set.store(true, std::memory_order_release);
        // a thread whose sandbox lookups found no manager in its contexts looks again (see
        // ProgramThreadCountContextHelper::sandboxChainClear())
        qore_sandbox_manager_generation.fetch_add(1, std::memory_order_seq_cst);
    }
    // code that restricted code calls is restricted for the classes that it declares, also when a manager of a Program
    // that trusts its code governs it: such code acts for the restricted code (qore#7635)
    if (pcs.sandboxed && pcs.restricted) {
        pending_restricted_caller = true;
    }
    // the mark of a Program restricted by its flag alone, set if the code is committed (qore#7737)
    if (pcs.mark_restricted) {
        pending_restricted_mark = true;
    }
    return 0;
}

void qore_program_private::releaseSandboxManagers(ExceptionSink* xsink, bool keep_creator) {
    QoreSandboxManager* sm;
    QoreSandboxManager* creator_sm;
    QoreSandboxManager* creator_policy;
    QoreSandboxManager* old_retired_sm = nullptr;
    QoreSandboxManager* old_retired_policy = nullptr;
    // a sandboxed Program whose managers are gone is restricted (qore#7303)
    QoreRestrictionChangeHelper rch;
    {
        AutoLocker al(sm_lock);
        sm = sandbox_manager.exchange(nullptr, std::memory_order_acq_rel);
        creator_sm = creator_sandbox_manager.exchange(nullptr, std::memory_order_acq_rel);
        creator_policy = creator_policy_manager.exchange(nullptr, std::memory_order_acq_rel);
        any_sandbox_manager.store(false, std::memory_order_release);
        // the managers that an earlier teardown kept are released in any case; they are replaced if this one keeps
        // the creator's (qore#7028)
        old_retired_sm = retired_creator_sandbox;
        old_retired_policy = retired_creator_policy;
        if (keep_creator) {
            retired_creator_sandbox = creator_sm;
            retired_creator_policy = creator_policy;
            creator_sm = nullptr;
            creator_policy = nullptr;
        } else {
            retired_creator_sandbox = nullptr;
            retired_creator_policy = nullptr;
        }
    }
    // outside the lock: a release can destroy a manager
    for (QoreSandboxManager* m : {sm, creator_sm, creator_policy, old_retired_sm, old_retired_policy}) {
        if (m) {
            m->deref(xsink);
        }
    }
    dropPendingCreatorSandbox();
}

void qore_program_private::releaseRetiredCreatorSandbox(ExceptionSink* xsink) {
    QoreSandboxManager* sm;
    QoreSandboxManager* policy;
    {
        AutoLocker al(sm_lock);
        sm = retired_creator_sandbox;
        policy = retired_creator_policy;
        retired_creator_sandbox = nullptr;
        retired_creator_policy = nullptr;
    }
    // outside the lock: a release can destroy a manager
    for (QoreSandboxManager* m : {sm, policy}) {
        if (m) {
            m->deref(xsink);
        }
    }
}

void qore_program_private::getKeptCreatorSandboxRefs(QoreSandboxManager*& creator, QoreSandboxManager*& policy) {
    // in the thread that parses or commits pending code, the sandbox as it will be once the code is committed: module
    // code that the parse or the commit runs sees the sandbox of the code that added the pending code (qore#8243)
    if (pending_creator_set.load(std::memory_order_acquire) && parsingLocked()) {
        creator = pending_creator_view;
        policy = pending_policy_view;
        if (creator) {
            creator->ref();
        }
        if (policy) {
            policy->ref();
        }
        return;
    }
    getCreatorSandboxRefs(creator, policy);
    if (creator || policy) {
        return;
    }
    // in the teardown, the managers that it kept: the live ones are released then (qore#7028)
    AutoLocker al(sm_lock);
    if (retired_creator_sandbox && retired_creator_sandbox->optRef()) {
        creator = retired_creator_sandbox;
    }
    if (retired_creator_policy && retired_creator_policy->optRef()) {
        policy = retired_creator_policy;
    }
}

bool qore_program_private::pendingCreatorSandboxIsRestricted() const {
    assert(parsingLocked());
    return pending_restricted_caller || commit_restricted_caller
        || (pending_creator_sandbox && !pending_creator_sandbox->trustsUncontrolledApis());
}

void qore_program_private::dropPendingCreatorSandbox() {
    pending_restricted_caller = false;
    pending_restricted_mark = false;
    pending_creator_set.store(false, std::memory_order_release);
    for (QoreSandboxManager** m : {&pending_creator_view, &pending_policy_view}) {
        if (*m) {
            (*m)->deref(nullptr);
            *m = nullptr;
        }
    }
    if (pending_creator_sandbox) {
        pending_creator_sandbox->deref(nullptr);
        pending_creator_sandbox = nullptr;
    }
    if (pending_creator_policy) {
        pending_creator_policy->deref(nullptr);
        pending_creator_policy = nullptr;
    }
}

int qore_program_private::commitPendingCreatorSandbox(ExceptionSink* xsink) {
    // the classes that the commit commits are decided with it (see initSandboxAccess()); set only when the commit
    // goes ahead, cleared when it ends
    const bool restricted = pending_restricted_caller;
    const bool mark = pending_restricted_mark;
    if (pending_creator_sandbox || pending_creator_policy) {
        try {
            addCreatorSandbox(pending_creator_sandbox, pending_creator_policy);
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return -1;
        }
    }
    dropPendingCreatorSandbox();
    commit_restricted_caller = restricted;
    // restricted code commits code with no restricting sandbox that the Program keeps: restricted for good
    // (qore#7737); set only when the code is committed, so a parse that fails or is rolled back does not mark it.  The
    // mark makes the Program and its classes restricted (qore#7303); the sandbox attached for the code changed the
    // epoch in addCreatorSandbox(), and the classes that the commit commits are new
    if (mark) {
        QoreRestrictionChangeHelper rch;
        restricted_marked.store(true, std::memory_order_release);
    }
    return 0;
}

bool qore_program_is_sandboxed(const QoreProgram* pgm) {
    if (!pgm) {
        return false;
    }
    const qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    // the flag is set whenever a manager is set; the manager is read as well, so that the answer never depends on
    // the order of the two stores
    return pp->sandboxed.load(std::memory_order_acquire) || pp->hasSandboxManager();
}

void qore_program_mark_sandboxed(QoreProgram& pgm) {
    QoreRestrictionChangeHelper rch;
    qore_program_private::get(pgm)->setSandboxedFlag();
}

namespace {
//! the Programs with module lifetime, each with a dependency reference; see qore_program_set_module_lifetime()
struct ModuleProgramPins {
    std::mutex m;
    //! leaf lock: only the reference count is changed while it is held
    QoreForkStdMutex fork_handler{m, QFLR_LEAF, "module_program_pins"};
    std::vector<QoreProgram*> pgms;
};

ModuleProgramPins& module_program_pins() {
    // never destroyed: the pins are released by qore_cleanup(), which can run after static destructors started
    static ModuleProgramPins* p = new ModuleProgramPins;
    return *p;
}
}

// written under ModuleProgramPins::m; constant-initialized, so it is valid before and after static initialization
std::atomic<bool> qore_module_lifetime_flag{true};

void qore_program_set_module_lifetime(QoreProgram& pgm) {
    qore_program_private* pp = qore_program_private::get(pgm);
    if (pp->module_lifetime.load(std::memory_order_acquire)) {
        return;
    }
    ModuleProgramPins& pins = module_program_pins();
    std::lock_guard<std::mutex> l(pins.m);
    if (!qore_module_lifetime_flag.load(std::memory_order_relaxed)
            || pp->module_lifetime.load(std::memory_order_relaxed)) {
        return;
    }
    pins.pgms.push_back(&pgm);
    pgm.depRef();
    // published after the reference has been taken
    pp->module_lifetime.store(true, std::memory_order_release);
}

bool qore_program_has_module_lifetime(const QoreProgram* pgm) {
    return pgm && qore_module_lifetime_flag.load(std::memory_order_acquire)
        && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->module_lifetime.load(
            std::memory_order_acquire);
}

void qore_get_module_lifetime_programs(std::vector<QoreProgram*>& pgms) {
    ModuleProgramPins& pins = module_program_pins();
    std::lock_guard<std::mutex> l(pins.m);
    pgms = pins.pgms;
}

void qore_release_module_program_pins() {
    ModuleProgramPins& pins = module_program_pins();
    std::vector<QoreProgram*> pgms;
    {
        std::lock_guard<std::mutex> l(pins.m);
        qore_module_lifetime_flag.store(false, std::memory_order_release);
        pgms.swap(pins.pgms);
    }
    // the method lookups cached for classes of Programs with module lifetime are no longer known to be stable
    // (QoreCallTargetCheckCache, issue #5824)
    qore_bump_method_dispatch_epoch();
    for (QoreProgram* pgm : pgms) {
        pgm->depDeref();
    }
}

//------------------------------------------------------------------------------
// QoreSandboxManagerHelper implementation
//------------------------------------------------------------------------------

const std::vector<QoreSandboxManager*>* QoreSandboxComposition::members(const QoreSandboxManager* manager) {
    return manager ? members(*manager) : nullptr;
}

const std::vector<QoreSandboxManager*>* QoreSandboxComposition::members(const QoreSandboxManager& manager) {
    return manager.fs_mgr.priv->composition ? &manager.fs_mgr.priv->composition->managers : nullptr;
}

bool QoreSandboxComposition::same(const QoreSandboxManager* a, const QoreSandboxManager* b) {
    if (a == b) {
        return true;
    }
    const auto* am = members(a);
    const auto* bm = members(b);
    return am && bm && *am == *bm;
}

QoreSandboxManager* QoreSandboxComposition::combine(const std::vector<QoreSandboxManager*>& managers) {
    QoreSandboxManager* first = nullptr;
    bool identical = true;
    for (auto* manager : managers) {
        if (!manager) {
            continue;
        }
        if (!first) {
            first = manager;
        } else if (first != manager) {
            identical = false;
        }
    }
    if (identical) {
        if (first) {
            first->ref();
        }
        return first;
    }
    std::vector<QoreSandboxManager*> flat;
    for (auto* manager : managers) {
        if (const auto* entries = members(manager)) {
            flat.insert(flat.end(), entries->begin(), entries->end());
        } else if (manager) {
            flat.push_back(manager);
        }
    }
    std::sort(flat.begin(), flat.end(), std::less<QoreSandboxManager*>());
    flat.erase(std::unique(flat.begin(), flat.end()), flat.end());
    for (auto* manager : managers) {
        const auto* entries = members(manager);
        if ((entries && *entries == flat) || (flat.size() == 1 && manager == flat.front())) {
            manager->ref();
            return manager;
        }
    }
    // the isolation domains of the members are fixed from now on
    for (QoreSandboxManager* member : flat) {
        QoreSandboxComposition::setGoverns(member);
    }
    auto composition = std::make_shared<const QoreSandboxMembers>(std::move(flat));
    ReferenceHolder<QoreSandboxManager> result(new QoreSandboxManager, nullptr);
    result->fs_mgr.priv->composition = composition;
    result->net_mgr.priv->composition = std::move(composition);
    return result.release();
}

QoreSandboxManagerHelper::QoreSandboxManagerHelper() {
    // Resolve the active manager across the thread's program-context (call) stack so that
    // module/library code invoked from a sandboxed program inherits the caller's sandbox.
    // A Qore-language module executes in the module's own QoreProgram (which has no manager
    // of its own), so resolving from getProgram() alone would silently bypass the sandbox.
    // See design/module-sandboxing-audit-guide.md.
    ptr = qore_find_thread_sandbox_manager_ref();
}

#ifdef DEBUG
//! set by the debug hooks that drop the policy: the policy lookups of the thread find no policy (issues #6913, #6942)
static thread_local bool qore_sandbox_dbg_drop_policy = false;

bool qore_sandbox_dbg_set_drop_policy(bool drop) {
    bool old = qore_sandbox_dbg_drop_policy;
    qore_sandbox_dbg_drop_policy = drop;
    return old;
}
#endif

#ifdef DEBUG
//! set by a debug hook: the creation of the deny-all manager fails with std::bad_alloc in this thread (qore#8286)
static thread_local bool qore_sandbox_dbg_deny_all_fail = false;

bool qore_sandbox_dbg_set_deny_all_fails(bool fail) {
    bool old = qore_sandbox_dbg_deny_all_fail;
    qore_sandbox_dbg_deny_all_fail = fail;
    return old;
}
#endif

void qore_sandbox_prepare_deny_all() {
    if (qore_deny_all_sandbox_manager.load(std::memory_order_acquire)) {
        return;
    }
    // only for code that a policy can govern: a manager of the application exists already and has marked the process
    // as one with sandboxed code (the constructor of a manager does that too, so creating this one in a process with
    // no sandbox would take the trusted fast paths from it; qore#7374)
#ifdef DEBUG
    assert(qore_dbg_sandbox_manager_constructed.load(std::memory_order_acquire));
    if (qore_sandbox_dbg_deny_all_fail) {
        throw std::bad_alloc();
    }
#endif
    ReferenceHolder<QoreSandboxManager> sm(new QoreSandboxManager, nullptr);
    QoreSandboxManager* expected = nullptr;
    // several threads can sandbox their first Program at the same time: one manager is kept, and the others are
    // released
    if (qore_deny_all_sandbox_manager.compare_exchange_strong(expected, *sm, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        sm.release();
    }
}

bool qore_sandbox_deny_all_exists() {
    return qore_deny_all_sandbox_manager.load(std::memory_order_acquire);
}

//! Returns a reference to a manager that denies every policy access, for code whose policy cannot be resolved
/** Never allocates: the manager was created before any Program could be governed by a policy (see
    qore_sandbox_prepare_deny_all())
*/
static QoreSandboxManager* qore_ref_deny_all_sandbox_manager() {
    QoreSandboxManager* deny_all = qore_deny_all_sandbox_manager.load(std::memory_order_acquire);
    // the code is governed by a policy, so the gate of sandboxed code is open, which it is only with this manager
    assert(deny_all);
    assert(qore_sandbox_owner_rules_active());
    deny_all->ref();
    return deny_all;
}

#ifdef DEBUG
QoreSandboxManager* qore_sandbox_dbg_filter_policy(QoreSandboxManager* sm) {
    if (sm && qore_sandbox_dbg_drop_policy) {
        sm->deref(nullptr);
        return nullptr;
    }
    return sm;
}
#endif

//! Returns the current Program if a policy governs its code, so that a policy lookup that resolves none must fail closed
/** A sandbox manager of its own or the policy manager of the code that created it; not while library code is
    initialized: the policy walk does not look at the Program that loads it, whose sandbox does not govern the
    initialization (see QoreModuleInitSandboxBarrierHelper); nullptr on a native thread, which has no Program
*/
static QoreProgram* qore_policy_governed_program() {
    QoreProgram* pgm = qore_thread_current_program_if_any();
    if (!pgm || !qore_program_has_policy_sandbox(pgm) || qore_module_init_library()) {
        return nullptr;
    }
    // the Program has a manager: the trusted-only fast paths, which answer while the flag is not set, never answer for
    // the code that the caller refuses (qore#7374)
    QORE_ASSERT_SANDBOX_SEEN("governed Program");
    return pgm;
}

//! Returns the policy manager of code whose first policy lookup found none while sandboxed code exists in the process
/** Fails closed in every build (issues #6913, #6942): the code of a Program governed by a policy (a sandbox manager
    of its own, or the policy manager of the code that created it) is always governed by one; a policy barrier or an
    applied sandbox context never lowers the sandbox of the Program that is running (see
    find_thread_sandbox_stack_ref_intern()), so a lookup that resolves no policy for such code gives a manager that
    denies every access instead of no manager, which would allow it; returns nullptr for code that no policy governs

    Out of line and cold, so that the lookup of unrestricted code (QoreSandboxManagerHelper(Policy)) adds only the
    test of the process-wide flag
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreSandboxManager* qore_find_thread_unresolved_policy_manager_ref() {
    QoreProgram* pgm = qore_policy_governed_program();
    if (!pgm) {
        return nullptr;
    }
    // a manager set by another thread since the walk: the walk finds it now; the policy of the code only, without the
    // confinements of the thread, which allow everything but the file system, and which the caller combines with the
    // result (see qore_find_thread_sandbox_policy_manager_ref())
    QoreSandboxManager* sm = qore_find_thread_sandbox_base_policy_manager_ref();
    if (sm) {
        return sm;
    }
    // a governed Program whose policy cannot be resolved: every check is denied
    printd(1, "qore_find_thread_unresolved_policy_manager_ref() pgm: %p policy unresolved; denying all\n", pgm);
    return qore_ref_deny_all_sandbox_manager();
}

QoreSandboxManagerHelper::QoreSandboxManagerHelper(Purpose purpose) {
    if (purpose != Policy) {
        // every other purpose (notably interrupt/force-terminate) resolves the governing sandbox
        ptr = qore_find_thread_sandbox_manager_ref();
        return;
    }
    // a POLICY check honors an active policy barrier, so trusted infrastructure does not inherit a sandboxed caller's
    // filesystem/network policy
    ptr = qore_find_thread_sandbox_policy_manager_ref();
    // and fails closed for the code of a Program that a policy governs (issue #6942); the common case of unrestricted
    // code with no sandboxed code in the process costs one relaxed load.  The gate is the sandbox's
    // (qore_sandbox_owner_rules_active()): a Program that a policy governs is sandboxed, which sets it before the
    // Program's flag; not the owner-rule gate (qore_sandboxed_code_active()), which also opens for the code of a class
    // restricted from a lent domain where no code is sandboxed (qore#8007), whose lookup would find no governed
    // Program
    if (!ptr && qore_sandbox_owner_rules_active()) {
        ptr = qore_find_thread_unresolved_policy_manager_ref();
    }
}

QoreSandboxManager* qore_sandbox_policy_fail_closed(QoreSandboxManager* sm) {
    if (sm || !qore_sandbox_owner_rules_active()) {
        return sm;
    }
    return qore_find_thread_unresolved_policy_manager_ref();
}

bool qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Purpose purpose) {
    // the governing managers are resolved as QoreSandboxManagerHelper(purpose) resolves them, without combining them
    // (which would allocate a composition on every call of an uncontrolled API): the composition allows them only if
    // every member does
    assert(purpose == QoreSandboxManagerHelper::Policy || purpose == QoreSandboxManagerHelper::All);
    if (purpose != QoreSandboxManagerHelper::Policy) {
        return qore_thread_sandbox_allows_uncontrolled_apis(false);
    }
    bool found = false;
    bool allows = qore_thread_sandbox_allows_uncontrolled_apis(true, &found);
#ifdef DEBUG
    if (qore_sandbox_dbg_drop_policy) {
        allows = true;
        found = false;
    }
#endif
    // fails closed as the policy lookup does (issue #6942): the code of a Program that a policy governs whose policy
    // cannot be resolved is refused uncontrolled APIs
    if (allows && !found && qore_sandbox_owner_rules_active() && qore_policy_governed_program()) {
        printd(1, "qore_sandbox_allows_uncontrolled_apis() policy unresolved; refused\n");
        return false;
    }
    return allows;
}

int64 qore_sandbox_uncontrolled_api_state(QoreSandboxManagerHelper::Purpose purpose) {
    // resolved as qore_sandbox_allows_uncontrolled_apis() resolves the managers, in one walk that also collects the
    // restriction classes that they restrict (qore#7832)
    assert(purpose == QoreSandboxManagerHelper::Policy || purpose == QoreSandboxManagerHelper::All);
    if (purpose != QoreSandboxManagerHelper::Policy) {
        return qore_thread_sandbox_uncontrolled_api_state(false);
    }
    bool found = false;
    int64 state = qore_thread_sandbox_uncontrolled_api_state(true, &found);
#ifdef DEBUG
    if (qore_sandbox_dbg_drop_policy) {
        state = 0;
        found = false;
    }
#endif
    // fails closed as qore_sandbox_allows_uncontrolled_apis() does (issue #6942)
    if (state >= 0 && !found && qore_sandbox_owner_rules_active() && qore_policy_governed_program()) {
        printd(1, "qore_sandbox_uncontrolled_api_state() policy unresolved; refused\n");
        return -1;
    }
    return state;
}

bool qore_sandbox_allows_raw_datasources(QoreSandboxManagerHelper::Purpose purpose) {
    // resolved as qore_sandbox_allows_uncontrolled_apis() resolves the governing managers (qore#8320)
    assert(purpose == QoreSandboxManagerHelper::Policy || purpose == QoreSandboxManagerHelper::All);
    if (purpose != QoreSandboxManagerHelper::Policy) {
        return qore_thread_sandbox_allows_raw_datasources(false);
    }
    bool found = false;
    bool allows = qore_thread_sandbox_allows_raw_datasources(true, &found);
    // fails closed as the policy lookup does (issue #6942)
    if (allows && !found && qore_sandbox_owner_rules_active() && qore_policy_governed_program()) {
        return false;
    }
    return allows;
}

bool qore_caller_owns_object(const QoreObject& obj) {
    return qore_owner_check_caller_created_object(obj);
}

int qore_check_caller_owns_object(const QoreObject& obj, const char* what, ExceptionSink* xsink) {
    assert(what);
    assert(xsink);
    if (qore_owner_check_caller_created_object(obj)) {
        return 0;
    }
    xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "code that is sandboxed or acts for sandboxed code cannot "
        "%s an object of class '%s' that its sandbox did not create", what, obj.getClassName());
    return -1;
}

int qore_check_caller_deletes_object(const QoreObject& obj, ExceptionSink* xsink) {
    assert(xsink);
    // the order of the delete operator: system object, shared object (qore#6843), owner (qore#6842)
    if (obj.isSystemObject()) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot delete a system constant object (class '%s')",
            obj.getClassName());
        return -1;
    }
    if (qore_object_private::get(obj)->checkSharedChange(nullptr, xsink, true)) {
        return -1;
    }
    return qore_check_caller_owns_object(obj, "delete", xsink);
}

int qore_transfer_object_to_caller(QoreObject& obj, ExceptionSink* xsink) {
    assert(xsink);
    // the code that transfers: never sandboxed code itself
    const QoreProgram* pgm = getProgram();
    const qore_class_private* class_ctx = runtime_get_class();
    if ((pgm && qore_program_is_sandboxed(pgm)) || (class_ctx && class_ctx->isSandboxedCode())) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "sandboxed code cannot transfer an object to its caller");
        return -1;
    }
    qore_object_private* priv = qore_object_private::get(obj);
    if (priv->getSandboxOwner()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' that a sandbox owns already cannot be "
            "transferred", obj.getClassName());
        return -1;
    }
    if (!qore_caller_is_sandboxed()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' can only be transferred to the "
            "sandboxed code that the calling code serves", obj.getClassName());
        return -1;
    }
    // the caller must be governed by a sandbox at the enforcement level of tenant isolation, and the object must have
    // been created for it: its provenance names the caller's sandbox; the caller's context then owns the object
    QoreSandboxContext* owner = qore_sandbox_transfer_owner_context(priv->sandbox_provenance);
    if (!owner) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' can only be transferred to sandboxed "
            "code at the enforcement level of tenant isolation, and only while the code that it was created for is "
            "served", obj.getClassName());
        return -1;
    }
    QoreSandboxContext* expected = nullptr;
    if (!priv->sandbox_owner.compare_exchange_strong(expected, owner, std::memory_order_acq_rel)) {
        owner->deref();
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' that a sandbox owns already cannot be "
            "transferred", obj.getClassName());
        return -1;
    }
    return 0;
}

int qore_check_caller_terminal_io(const char* what, ExceptionSink* xsink) {
    assert(what);
    assert(xsink);
    // a module is a capability, but the terminal is not lent to code that is restricted from it: library code that
    // serves such code writes nothing to the process's terminal for it (qore#7140)
    if (!qore_caller_restricts_terminal_io()) {
        return 0;
    }
    xsink->raiseException("ILLEGAL-EXPRESSION", "%s cannot be called for code that is restricted from terminal I/O "
        "(functional domain TERMINAL_IO, PO_NO_TERMINAL_IO)", what);
    return -1;
}

namespace {
int qore_process_wide_registration_decision(const QoreValue* values, size_t count, std::string* desc);
}

int qore_check_system_object_change(const char* what, ExceptionSink* xsink, bool shared_descriptor) {
    assert(what);
    assert(xsink);
    // the rule of the process-wide settings (qore#7745): a change of a standard I/O object changes process state and
    // records no code of the caller, so code that a trusted (governed) sandbox governs makes it as trusted code does,
    // unless a sandbox with an isolation domain governs it; fails closed; not restricted under a module
    // initialization barrier for the code that loads library code
    if (!qore_process_wide_registration_decision(nullptr, 0, nullptr)) {
        return 0;
    }
    if (shared_descriptor) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "code that is restricted or acts for restricted code, or that a "
            "sandbox with an isolation domain governs, cannot call %s() with a file whose descriptor is, or shares the "
            "open file description of, a process-wide standard stream (descriptor 0, 1 or 2, or see File::redirect()): "
            "the standard streams are shared by every Program of the process", what);
        return -1;
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "code that is restricted or acts for restricted code, or that a "
        "sandbox with an isolation domain governs, cannot call %s() with a system constant object: the process-wide "
        "standard I/O objects are shared by every Program of the process", what);
    return -1;
}

namespace {
//! the class whose objects describe classes, and the function that returns the class (qore#7745); the function is
//! stored last and read first, so that a function that is read comes with its class
std::atomic<qore_classid_t> sandbox_class_descriptor_cid{0};
std::atomic<q_sandbox_described_class_t> sandbox_class_descriptor_fn{nullptr};
}

namespace {
//! how the value-aware registration checks judge the private data of a builtin class (qore#7745): value-free
//! (nullptr visitor) or visited; a class that has no entry is refused
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::shared_mutex> private_data_rule_lock_storage;
std::shared_mutex& private_data_rule_lock = private_data_rule_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<qore_classid_t, q_private_data_values_t>> private_data_rules_storage;
std::unordered_map<qore_classid_t, q_private_data_values_t>& private_data_rules = private_data_rules_storage.value;

//! returns 1 if the private data of the class is value-free, 2 if it has a visitor (set in \a visitor), 0 if it has
//! no rule (it is refused)
int private_data_rule(qore_classid_t cid, q_private_data_values_t& visitor) {
    std::shared_lock<std::shared_mutex> l(private_data_rule_lock);
    auto i = private_data_rules.find(cid);
    if (i == private_data_rules.end()) {
        return 0;
    }
    visitor = i->second;
    return visitor ? 2 : 1;
}
}

void qore_class_set_private_data_value_free(const QoreClass* cls) {
    assert(cls);
    std::unique_lock<std::shared_mutex> l(private_data_rule_lock);
    private_data_rules[cls->getID()] = nullptr;
}

void qore_class_set_private_data_visitor(const QoreClass* cls, q_private_data_values_t visitor) {
    assert(cls && visitor);
    std::unique_lock<std::shared_mutex> l(private_data_rule_lock);
    private_data_rules[cls->getID()] = visitor;
}

void qore_register_sandbox_class_descriptor(qore_classid_t cid, q_sandbox_described_class_t fn) {
    sandbox_class_descriptor_cid.store(cid, std::memory_order_relaxed);
    sandbox_class_descriptor_fn.store(fn, std::memory_order_release);
}

namespace {
//! The check of the values of a process-wide registration (qore_sandbox_value_is_detached(); qore#7745)
/** Walks the value and everything that it holds: the elements of lists and hashes, the members of objects at every
    access level (from their internal storage), and the objects of method references; each object and call reference
    is tested for sandbox provenance, restrictions of its creator and code of a sandboxed Program.  Each container,
    object and call reference is visited once, so cycles end; fails closed when the value is nested too deeply or
    holds too many values, when the members of an object cannot be read now, and for a value whose target it cannot
    judge (a reference, a weak reference to a hash or list)
*/
class QoreDetachedValueCheck {
public:
    //! the deepest nesting that is checked
    static constexpr size_t MaxDepth = 256;
    //! the most values that are checked
    static constexpr size_t MaxValues = 1000000;

    //! \a deep: also what objects, closures and the private data of builtin classes hold
    QoreDetachedValueCheck(std::string* desc, bool deep = true) : desc(desc), deep(deep) {
    }

    //! returns true if the value passes; may throw std::bad_alloc
    bool check(const QoreValue v, size_t depth) {
        if (depth > MaxDepth || ++count > MaxValues) {
            return fail("a value that is nested too deeply or holds too many values to be checked");
        }
        switch (v.getType()) {
            case NT_LIST: {
                const QoreListNode* l = v.get<const QoreListNode>();
                if (seen(l)) {
                    return true;
                }
                ConstListIterator i(l);
                while (i.next()) {
                    if (!check(i.getValue(), depth + 1)) {
                        return false;
                    }
                }
                return true;
            }
            case NT_HASH: {
                const QoreHashNode* h = v.get<const QoreHashNode>();
                if (seen(h)) {
                    return true;
                }
                ConstHashIterator i(h);
                while (i.next()) {
                    if (!check(i.get(), depth + 1)) {
                        return false;
                    }
                }
                return true;
            }
            case NT_OBJECT:
                return checkObject(v.get<const QoreObject>(), depth);
            case NT_WEAKREF: {
                const QoreObject* obj = v.get<const WeakReferenceNode>()->get();
                return !obj || checkObject(obj, depth);
            }
            case NT_REFERENCE:
            case NT_WEAKREF_HASH:
            case NT_WEAKREF_LIST:
                return fail("a reference");
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                return checkCallReference(v, depth);
            default:
                return true;
        }
    }

private:
    //! referenced values that are released when it is destroyed
    struct ValueList {
        std::vector<QoreValue> values;
        ~ValueList() {
            ExceptionSink xsink;
            for (QoreValue& v : values) {
                v.discard(&xsink);
            }
            // an exception of a destructor that a released value runs is not the check's
            xsink.clear();
        }
    };

    //! referenced private data of the builtin classes of an object, released when it is destroyed
    struct PrivateDataList {
        std::vector<std::pair<qore_classid_t, AbstractPrivateData*>> data;
        ~PrivateDataList() {
            ExceptionSink xsink;
            for (auto& i : data) {
                i.second->deref(&xsink);
            }
            xsink.clear();
        }
    };

    std::string* desc;
    //! true to check what objects, closures and the private data of builtin classes hold (the registration checks and
    //! the detached build of a lazy value); false for the publication of a lazy value that no trusted (governed)
    //! sandbox built, which checks the value, its lists and hashes and their objects and call references only
    bool deep;
    //! the containers, objects and call references visited
    std::unordered_set<const void*> visited;
    size_t count = 0;

    bool seen(const void* p) {
        return !visited.insert(p).second;
    }

    bool fail(const char* what) {
        if (desc) {
            *desc = what;
        }
        return false;
    }

    bool failObject(const QoreObject* obj, const char* suffix = nullptr) {
        if (desc) {
            *desc = "an object of class '";
            *desc += obj->getClassName();
            *desc += "'";
            if (suffix) {
                *desc += suffix;
            }
        }
        return false;
    }

    bool checkObject(const QoreObject* obj, size_t depth) {
        if (seen(obj)) {
            return true;
        }
        // the provenance of a sandbox (or the restrictions of the code that created it), or the code of a class of a
        // sandboxed Program, which that Program's sandbox governs whoever calls it
        if (qore_object_private::get(*obj)->sandbox_provenance || qore_object_program_is_sandboxed(obj)
                || !qore_callable_origin_restrictions_po(QoreValue(const_cast<QoreObject*>(obj))).empty()) {
            return failObject(obj);
        }
        // an object that describes a class (a reflection object of a class): the class's code, which a registry that
        // creates objects of it runs for every later user; fails closed for one whose class is not known
        if (q_sandbox_described_class_t fn = sandbox_class_descriptor_fn.load(std::memory_order_acquire)) {
            qore_classid_t cid = sandbox_class_descriptor_cid.load(std::memory_order_relaxed);
            if (obj->getClass()->getClass(cid)) {
                const QoreClass* described = fn(obj);
                if (!described || qore_class_declared_by_sandboxed_code(*qore_class_private::get(*described),
                        nullptr)) {
                    return failObject(obj);
                }
            }
        }
        if (!deep) {
            return true;
        }
        // the members at every access level, which the object's methods use for every later caller, and the private
        // data of its builtin classes
        ValueList members;
        PrivateDataList pdl;
        if (qore_object_private::get(*obj)->getMemberValuesForCheck(members.values, &pdl.data)) {
            return failObject(obj, " whose members cannot be read now");
        }
        for (const QoreValue& m : members.values) {
            if (!check(m, depth + 1)) {
                return false;
            }
        }
        // the private data of a builtin class is checked only through its rule: value-free, or the values that its
        // visitor gives; the private data of a class without a rule can hold anything and is refused (fails closed)
        std::vector<const AbstractPrivateData*> visited_pd;
        for (const auto& i : pdl.data) {
            q_private_data_values_t visitor = nullptr;
            int rule = private_data_rule(i.first, visitor);
            if (!rule) {
                return failPrivateData(obj, i.first);
            }
            if (rule == 1) {
                continue;
            }
            // virtual private data of a base class is the same as that of the class that it was created for
            if (std::find(visited_pd.begin(), visited_pd.end(), i.second) != visited_pd.end()) {
                continue;
            }
            visited_pd.push_back(i.second);
            // an exception of a destructor that a released value runs is not the check's
            ExceptionSink xs;
            ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
            ReferenceHolder<QoreListNode> values(visitor(i.second), &xs);
            if (!values) {
                return failPrivateData(obj, i.first);
            }
            ConstListIterator li(*values);
            while (li.next()) {
                if (!check(li.getValue(), depth + 1)) {
                    return false;
                }
            }
        }
        return true;
    }

    bool failPrivateData(const QoreObject* obj, qore_classid_t cid) {
        if (desc) {
            const QoreClass* pc = obj->getClass()->getClass(cid);
            *desc = "an object of class '";
            *desc += obj->getClassName();
            *desc += "' with data of builtin class '";
            *desc += pc ? pc->getName() : "<unknown>";
            *desc += "' that cannot be checked";
        }
        return false;
    }

    bool checkCallReference(const QoreValue v, size_t depth) {
        const ResolvedCallReferenceNode* ref = v.get<const ResolvedCallReferenceNode>();
        if (seen(ref)) {
            return true;
        }
        QoreSandboxContext* creation = qore_get_call_reference_provenance(ref);
        if (creation) {
            creation->deref();
        }
        // the code that the reference runs: a closure's, function's or method's Program
        const QoreProgram* code_pgm = qore_call_reference_code_program(ref);
        if (creation || !qore_callable_origin_restrictions_po(v).empty()
                || (code_pgm && qore_program_is_sandboxed(code_pgm))) {
            return fail(v.getType() == NT_RUNTIME_CLOSURE ? "a closure" : "a call reference");
        }
        if (!deep) {
            return true;
        }
        // the values that a closure captured (and the object that it is bound to), which it runs with for every
        // later caller
        if (const QoreClosureBase* closure = dynamic_cast<const QoreClosureBase*>(ref)) {
            ValueList captured;
            if (closure->getCapturedValuesForCheck(captured.values)) {
                return fail("a closure whose captured values cannot be read now");
            }
            for (const QoreValue& c : captured.values) {
                if (!check(c, depth + 1)) {
                    return false;
                }
            }
        }
        // the callback that a capability or bound callback calls
        if (const ResolvedCallReferenceNode* bound = qore_get_sandbox_bound_callback(ref)) {
            if (!check(QoreValue(const_cast<ResolvedCallReferenceNode*>(bound)), depth + 1)) {
                return false;
            }
        }
        // and the object whose method a method reference calls, in each kind of method reference, or the value whose
        // pseudo-method a reference calls (qore#7838)
        const QoreObject* obj = nullptr;
        if (const RunTimeObjectMethodReferenceNode* mr = dynamic_cast<const RunTimeObjectMethodReferenceNode*>(ref)) {
            obj = mr->getObject();
        } else if (const RunTimeResolvedMethodReferenceNode* rmr
                = dynamic_cast<const RunTimeResolvedMethodReferenceNode*>(ref)) {
            obj = rmr->getObject();
        } else if (const MethodCallReferenceNode* mcr = dynamic_cast<const MethodCallReferenceNode*>(ref)) {
            obj = mcr->getObject();
        } else if (const RunTimePseudoMethodReferenceNode* pmr
                = dynamic_cast<const RunTimePseudoMethodReferenceNode*>(ref)) {
            return check(pmr->getValue(), depth + 1);
        }
        return !obj || checkObject(obj, depth + 1);
    }
};

//! Returns true if the caller may make process-wide registrations as code that a sandbox governs: no isolation
//! domain (also no mixed one), no restricting sandbox; the admission of SandboxManager::callDetached() (qore#7745)
/** Fails closed: false if the sandboxes cannot be resolved; may throw std::bad_alloc
*/
bool qore_caller_detach_admitted() {
    // the managers that govern the caller now
    struct ContextHolder {
        QoreSandboxContext* ctx;
        ~ContextHolder() {
            ctx->deref();
        }
    } holder{new QoreSandboxContext(false)};
    const QoreSandboxContext* ctx = holder.ctx;
    // a sandbox with an isolation domain (or a mixed one): what such code creates or registers could reach the code of
    // another domain as if trusted code had created it; a manager that does not trust its code makes the code
    // restricted
    std::string domain = qore_caller_isolation_domain();
    if (!domain.empty() || ctx->restricted) {
        return false;
    }
    for (const QoreSandboxManager* sm : {ctx->manager, ctx->policy_manager, ctx->provenance_manager,
            ctx->provenance_policy_manager}) {
        if (sm && (QoreSandboxComposition::foldIsolationDomain(sm, domain) || !sm->trustsUncontrolledApis())) {
            return false;
        }
    }
    return true;
}

//! The decision of the process-wide registration checks (qore#7745): 0 allowed, 1 refused to restricted code, 2
//! refused under an isolation domain, 3 a value refused (\a desc set), 4 the sandboxes cannot be resolved
int qore_process_wide_registration_decision(const QoreValue* values, size_t count, std::string* desc) {
    assert(values || !count);
    // restricted code, or code that acts for it, is refused whatever it registers; fails closed
    if (qore_caller_is_restricted()) {
        return 1;
    }
    // code that no sandbox governs registers what it likes, as before; fails closed: governed if the governing
    // sandbox cannot be resolved
    if (!qore_caller_is_sandboxed()) {
        return 0;
    }
    try {
        // code that a sandbox with an isolation domain governs registers nothing that every Program shares, also no
        // setting that stores no value
        if (!qore_caller_detach_admitted()) {
            return 2;
        }
        // code that a trusted (governed) sandbox governs: only values that carry no sandbox provenance and no code of
        // a sandboxed Program, which would bring the interrupts and limits of the sandbox to every later user
        QoreDetachedValueCheck check(desc);
        for (size_t i = 0; i < count; ++i) {
            if (!check.check(values[i], 0)) {
                return 3;
            }
        }
    } catch (std::bad_alloc&) {
        // fails closed
        return 4;
    }
    return 0;
}
}

bool qore_sandbox_value_is_detached(const QoreValue v, std::string* desc, bool deep) {
    QoreDetachedValueCheck check(desc, deep);
    return check.check(v, 0);
}

int qore_check_process_wide_registration_of(const char* what, const QoreValue* values, size_t count,
        ExceptionSink* xsink) {
    assert(what);
    assert(xsink);
    std::string desc;
    switch (qore_process_wide_registration_decision(values, count, &desc)) {
        case 0:
            return 0;
        case 1:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that is restricted or acts for restricted code "
                "cannot %s: a process-wide registry or setting is shared by the code of every Program in the process",
                what);
            return -1;
        case 2:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox with an isolation domain governs "
                "cannot %s: a process-wide registry or setting is shared by the code of every Program in the process",
                what);
            return -1;
        case 3:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s with %s that "
                "records the provenance of a sandbox or runs the code of a sandboxed Program, or that cannot be "
                "checked: a process-wide registry is shared by the code of every Program in the process; create the "
                "value in SandboxManager::callDetached()", what, desc.c_str());
            return -1;
        default:
            xsink->outOfMemory();
            return -1;
    }
}

bool qore_process_wide_registration_of_allowed(const QoreValue* values, size_t count) {
    return !qore_process_wide_registration_decision(values, count, nullptr);
}

QoreValue qore_sandbox_call_detached(const ResolvedCallReferenceNode* code, const QoreListNode* args,
        ExceptionSink* xsink) {
    assert(code);
    assert(xsink);
    // never for restricted code, or code that acts for it, whose provenance is never left out; fails closed: the
    // sandboxes that cannot be resolved make the code restricted
    if (qore_caller_is_restricted()) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "SandboxManager::callDetached() cannot be called by code "
            "that is restricted or acts for restricted code");
        return QoreValue();
    }
    std::unique_ptr<QoreSandboxDetachHelper> detach;
    try {
        // a sandbox with an isolation domain (or a mixed one) would lose its domain with its provenance (fails closed)
        if (!qore_caller_detach_admitted()) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "SandboxManager::callDetached() cannot be called by "
                "code that a sandbox with an isolation domain governs");
            return QoreValue();
        }
        // the managers that govern the caller now, which the creations of the call leave out (referenced by the
        // helper)
        struct ContextHolder {
            QoreSandboxContext* ctx;
            ~ContextHolder() {
                ctx->deref();
            }
        } holder{new QoreSandboxContext(false)};
        detach.reset(new QoreSandboxDetachHelper(holder.ctx));
    } catch (std::bad_alloc&) {
        // the call cannot be detached: nothing runs
        xsink->outOfMemory();
        return QoreValue();
    }
    return code->execValue(args, xsink);
}

int qore_check_process_wide_registration(const char* what, ExceptionSink* xsink) {
    assert(what);
    assert(xsink);
    // fails closed: true if the governing sandbox cannot be resolved; false under a module initialization barrier
    // for the code that loads library code
    if (!qore_caller_is_sandboxed()) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that is sandboxed or acts for sandboxed code cannot "
        "%s: a process-wide registry or setting is shared by the code of every Program in the process", what);
    return -1;
}

QoreSandboxManagerHelper::QoreSandboxManagerHelper(QoreProgram* pgm) {
    // the Program's own manager: a binary module that installs it as the manager of another Program (which then
    // governs that Program's code alone) must not install the sandbox that the Program keeps of the code that created
    // it, which only adds to the sandbox of its callers (see qore_program_private::creator_sandbox_manager)
    if (pgm) {
        ptr = qore_program_private::get(*pgm)->getOwnSandboxManagerRef();
    } else {
        ptr = nullptr;
    }
}

QoreSandboxManager* qore_program_get_creator_sandbox(const QoreProgram* pgm, QoreSandboxManager** policy) {
    QoreSandboxManager* creator = nullptr;
    QoreSandboxManager* creator_policy = nullptr;
    if (pgm) {
        // both managers, read together under the Program's lock (qore#7028)
        qore_program_private::get(*const_cast<QoreProgram*>(pgm))->getKeptCreatorSandboxRefs(creator, creator_policy);
    }
    if (policy) {
        *policy = creator_policy;
    } else if (creator_policy) {
        creator_policy->deref();
    }
    return creator;
}

QoreSandboxManagerHelper::~QoreSandboxManagerHelper() {
    if (ptr) {
        ptr->deref(nullptr);
    }
}

QoreSandboxPolicyBarrierHelper::QoreSandboxPolicyBarrierHelper() {
    active = !qore_push_sandbox_policy_barrier();
}

QoreSandboxPolicyBarrierHelper::~QoreSandboxPolicyBarrierHelper() {
    if (active) {
        qore_pop_sandbox_policy_barrier();
    }
}

//------------------------------------------------------------------------------
// Pinned paths for name-based operations (qore#7518)
//------------------------------------------------------------------------------

#ifndef _Q_WINDOWS
//! opens a directory by an absolute path without following any link in it
/** Each component is opened relative to the one before it with O_NOFOLLOW, so that a component that is or has become
    a link is refused (ELOOP), as is one that is no longer a directory (ENOTDIR)

    @return the descriptor, or -1 with errno set
*/
static int open_dir_nofollow(const std::string& dir) {
#if defined(O_PATH)
    const int dflags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#elif defined(O_SEARCH)
    const int dflags = O_SEARCH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
    const int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif
    assert(!dir.empty() && dir[0] == '/');
    int fd;
    do {
        fd = open("/", dflags & ~O_NOFOLLOW);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return -1;
    }
    size_t pos = 1;
    while (pos < dir.size()) {
        size_t end = dir.find('/', pos);
        if (end == std::string::npos) {
            end = dir.size();
        }
        if (end > pos) {
            std::string comp = dir.substr(pos, end - pos);
            int nfd;
            do {
                nfd = openat(fd, comp.c_str(), dflags);
            } while (nfd < 0 && errno == EINTR);
            int err = errno;
            // a link is refused as ENOTDIR by some systems with O_DIRECTORY (ex: Linux with O_PATH): it is reported as
            // a link
            if (nfd < 0 && err == ENOTDIR) {
                struct stat lbuf;
                if (!fstatat(fd, comp.c_str(), &lbuf, AT_SYMLINK_NOFOLLOW) && S_ISLNK(lbuf.st_mode)) {
                    err = ELOOP;
                }
            }
            close(fd);
            if (nfd < 0) {
                errno = err;
                return -1;
            }
            fd = nfd;
        }
        pos = end + 1;
    }
    return fd;
}
#endif

QoreSandboxPinnedPath::~QoreSandboxPinnedPath() {
#ifndef _Q_WINDOWS
    if (dirfd >= 0) {
        // the error of the operation is kept for the caller
        int err = errno;
        close(dirfd);
        errno = err;
    }
#endif
}

#ifndef _Q_WINDOWS
// true if the name ends with '/' or names a directory by its last component ('.' or '..'); the name reaches a
// directory if it reaches anything
static bool q_name_requires_dir(const char* name) {
    size_t len = strlen(name);
    if (len > 1 && name[len - 1] == '/') {
        return true;
    }
    const char* leaf = strrchr(name, '/');
    leaf = leaf ? leaf + 1 : name;
    return !strcmp(leaf, ".") || !strcmp(leaf, "..");
}
#endif

#ifndef _Q_WINDOWS
// true if the name is a descriptor alias as such: /dev/fd/<digits>, with any number of '/' between its components
static bool q_is_literal_descriptor_alias(const char* name) {
    const char* p = name;
    for (const char* comp : {"dev", "fd"}) {
        if (*p != '/') {
            return false;
        }
        while (*p == '/') {
            ++p;
        }
        size_t len = strlen(comp);
        if (strncmp(p, comp, len)) {
            return false;
        }
        p += len;
    }
    if (*p != '/') {
        return false;
    }
    while (*p == '/') {
        ++p;
    }
    if (!isdigit((unsigned char)*p)) {
        return false;
    }
    while (isdigit((unsigned char)*p)) {
        ++p;
    }
    return !*p;
}

// pins a descriptor alias for reading its status: the descriptor is duplicated, and the policy is checked for the
// file of the duplicate, which the operation then uses (pin.dirfd, with an empty leaf)
static int pin_descriptor_alias(QoreSandboxManager& sm, const char* name, int mode, bool query,
        QoreSandboxPinnedPath& pin, ExceptionSink* xsink) {
    if ((!query && (mode & (QSEC_WRITE | QSEC_CREATE | QSEC_DELETE))) || !q_is_literal_descriptor_alias(name)) {
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: a descriptor alias cannot be "
            "changed under a security policy", qore_msg_path(name).c_str());
        return -1;
    }
    int fd;
    for (int flags : {O_RDONLY, O_WRONLY}) {
        do {
            fd = open(name, flags | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd >= 0 || errno != EACCES) {
            break;
        }
    }
    if (fd < 0) {
        return -2;
    }
    pin.dirfd = fd;
    pin.leaf.clear();
    pin.alias = true;
    struct stat sbuf;
    std::string target;
    if (fstat(fd, &sbuf) || q_get_open_file_path(fd, sbuf, nullptr, target)) {
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: it refers to a descriptor whose "
            "file cannot be identified by a path, so the security policy cannot be applied to it",
            qore_msg_path(name).c_str());
        return -1;
    }
    ExceptionSink xsink2;
    std::string canon;
    {
        qore_fs_security_private resolver;
        canon = resolver.canonicalize(target.c_str(), &xsink2);
    }
    if (xsink2 || is_descriptor_alias(canon)) {
        xsink2.clear();
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the file it refers to cannot be "
            "resolved", qore_msg_path(name).c_str());
        return -1;
    }
    pin.canon = canon;
    if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(sm, pin.canon.c_str(), name, mode, xsink)) {
        return -1;
    }
    q_dbg_fs_swap_point(name);
    return 0;
}
#endif

int q_sandbox_pin_path(QoreSandboxManager& sm, const char* name, int mode, bool entry, QoreSandboxPinnedPath& pin,
        ExceptionSink* xsink, bool lookup) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -2;
#else
    assert(pin.dirfd < 0);
    // an operation that only queries the object (QSEC_PIN_QUERY) can query a descriptor alias
    bool query = mode & QSEC_PIN_QUERY;
    mode &= ~QSEC_PIN_QUERY;
    // a lookup of an entry (lstat()) reaches the object when the name ends with '/' or with '.' or '..', or is '/'
    if (entry && lookup && (q_name_requires_dir(name) || !strcmp(name, "/"))) {
        entry = false;
    }
    std::string canon_parent;
    {
        qore_fs_security_private resolver;
        if (entry) {
            // the entry itself: the directory holding it is resolved, its last component is not
            std::string n(name);
            while (n.size() > 1 && n.back() == '/') {
                n.pop_back();
                pin.dir_required = true;
            }
            size_t sep = n.rfind('/');
            std::string dir = sep == std::string::npos ? std::string(".") : (sep ? n.substr(0, sep) : std::string("/"));
            pin.leaf = sep == std::string::npos ? n : n.substr(sep + 1);
            if (pin.leaf.empty() || pin.leaf == "." || pin.leaf == "..") {
                errno = EINVAL;
                return -2;
            }
            canon_parent = resolver.canonicalize(dir.c_str(), xsink);
        } else {
            // the object that the name reaches: every component is resolved; a name that requires a directory is
            // checked to reach one, and its trailing '/' is not given to the operation, as it would make the operation
            // follow a link that replaced the directory afterwards
            pin.dir_required = q_name_requires_dir(name);
            std::string canon = resolver.canonicalize(name, xsink);
            if (!*xsink) {
                if (canon == "/") {
                    canon_parent = "/";
                    pin.leaf = ".";
                } else {
                    size_t sep = canon.rfind('/');
                    canon_parent = sep ? canon.substr(0, sep) : std::string("/");
                    pin.leaf = canon.substr(sep + 1);
                }
            }
        }
        if (*xsink) {
            return -1;
        }
    }
    if (pin.leaf == ".") {
        pin.canon = canon_parent;
    } else {
        pin.canon = canon_parent == "/" ? "/" + pin.leaf : canon_parent + "/" + pin.leaf;
    }

    // a descriptor alias (/dev/fd/N where /dev/fd is not a link: macOS, the BSDs) reaches the file of the descriptor,
    // whatever its path, so it cannot be pinned by its path; only the status of a descriptor named as such is given,
    // through a duplicate of the descriptor whose file the policy is checked for; any other operation in /dev/fd is
    // denied
    if (is_descriptor_alias(pin.canon) || is_descriptor_alias(canon_parent + "/")) {
        return pin_descriptor_alias(sm, name, mode, query, pin, xsink);
    }

    // the directory is pinned: the operation acts in it, whatever its path reaches afterwards
    pin.dirfd = open_dir_nofollow(canon_parent);
    if (pin.dirfd < 0) {
        // a component that is a link (it became one after the path was resolved) denies the operation; one that is
        // not a directory (ENOTDIR) is the error of the operation, as without a policy
        if (errno == ELOOP) {
            xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the path changed while it was "
                "checked", qore_msg_path(name).c_str());
            return -1;
        }
        return -2;
    }

    // the policy is checked for the canonical path pinned, without resolving it again: the directory was opened along
    // it without following a link, so the decision applies to the directory pinned; the error names the path as given
    if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(sm, pin.canon.c_str(), name, mode, xsink)) {
        return -1;
    }
    if (pin.dir_required) {
        if (entry) {
            // a name ending with '/' keeps it for an operation on an entry (that does not follow a link with it), to
            // which the operating system applies its rules
            pin.leaf += '/';
        } else if (pin.leaf != ".") {
            struct stat sbuf;
            if (fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW)) {
                return -2;
            }
            if (!S_ISDIR(sbuf.st_mode)) {
                errno = ENOTDIR;
                return -2;
            }
        }
    }

    // test hook: a concurrent change of the file system after the path was pinned
    q_dbg_fs_swap_point(name);
    return 0;
#endif
}

int q_fchmodat_nofollow(int dirfd, const char* leaf, int mode) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#else
    // a change of mode that does not follow a link: supported on macOS and by Linux with fchmodat2()
    if (!fchmodat(dirfd, leaf, mode, AT_SYMLINK_NOFOLLOW)) {
        return 0;
    }
    if (errno != ENOTSUP && errno != EOPNOTSUPP && errno != ENOSYS && errno != EINVAL) {
        return -1;
    }
#if defined(O_PATH) && defined(__linux__)
    // the object is opened without following a link, and its mode is changed through the descriptor's procfs link,
    // which reaches the object itself
    int fd;
    do {
        fd = openat(dirfd, leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return -1;
    }
    ON_BLOCK_EXIT(close, fd);
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        return -1;
    }
    // the mode of a link is not changed (as with AT_SYMLINK_NOFOLLOW, which Linux does not support for links)
    if (S_ISLNK(sbuf.st_mode)) {
        errno = ELOOP;
        return -1;
    }
    char proc_path[64];
    snprintf(proc_path, sizeof proc_path, "/proc/self/fd/%d", fd);
    return chmod(proc_path, mode);
#else
    // without a change of mode that does not follow a link, the operation is refused rather than raced
    errno = ENOTSUP;
    return -1;
#endif
#endif
}

int q_sandbox_pinned_stat(QoreSandboxManager& sm, const char* name, bool follow, struct stat& sbuf,
        ExceptionSink* xsink) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#else
    QoreSandboxPinnedPath pin;
    if (q_sandbox_pin_path(sm, name, QSEC_READ, !follow, pin, xsink, true)) {
        return -1;
    }
    if (pin.alias) {
        return fstat(pin.dirfd, &sbuf) ? -1 : 0;
    }
    return fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW) ? -1 : 0;
#endif
}

#ifdef Q_HAVE_STATVFS
int q_sandbox_pinned_statvfs(QoreSandboxManager& sm, const char* name, struct statvfs& vfs, ExceptionSink* xsink) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#else
    QoreSandboxPinnedPath pin;
    if (q_sandbox_pin_path(sm, name, QSEC_READ, false, pin, xsink)) {
        return -1;
    }
    if (pin.alias) {
        return fstatvfs(pin.dirfd, &vfs) ? -1 : 0;
    }
#ifdef O_PATH
    // the object is reached without following a link and without opening it
    int fd = openat(pin.dirfd, pin.leaf.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    int rc = fstatvfs(fd, &vfs);
    int err = errno;
    close(fd);
    errno = err;
    return rc ? -1 : 0;
#else
    // an object on the file system of the directory pinned has that file system; another one is a directory on which
    // a file system is mounted, which is opened as a directory without following a link
    struct stat lsb, dsb;
    if (fstatat(pin.dirfd, pin.leaf.c_str(), &lsb, AT_SYMLINK_NOFOLLOW) || fstat(pin.dirfd, &dsb)) {
        return -1;
    }
    if (S_ISLNK(lsb.st_mode)) {
        // the object was replaced by a link after it was checked
        errno = ELOOP;
        return -1;
    }
    if (lsb.st_dev == dsb.st_dev) {
        return fstatvfs(pin.dirfd, &vfs) ? -1 : 0;
    }
    int fd = openat(pin.dirfd, pin.leaf.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY
        | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    int rc = fstatvfs(fd, &vfs);
    int err = errno;
    close(fd);
    errno = err;
    return rc ? -1 : 0;
#endif
#endif
}
#endif

int q_sandbox_pinned_access(QoreSandboxManager& sm, const char* name, int mode, int amode, ExceptionSink* xsink) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#else
    QoreSandboxPinnedPath pin;
    if (q_sandbox_pin_path(sm, name, mode | QSEC_PIN_QUERY, false, pin, xsink)) {
        return -1;
    }
    if (pin.alias) {
        // a descriptor alias can be opened for the access of the descriptor
        int acc = fcntl(pin.dirfd, F_GETFL);
        if (acc < 0) {
            return -1;
        }
        acc &= O_ACCMODE;
        if (((amode & R_OK) && acc == O_WRONLY) || ((amode & W_OK) && acc == O_RDONLY)) {
            errno = EACCES;
            return -1;
        }
        return 0;
    }
    // the access of the object is checked without opening it (which has side effects on devices and FIFOs)
    if (!faccessat(pin.dirfd, pin.leaf.c_str(), amode, AT_EACCESS | AT_SYMLINK_NOFOLLOW)) {
        return 0;
    }
    if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP && errno != EOPNOTSUPP) {
        return -1;
    }
    // without a check of access that does not follow a link, the object is opened for the access without following a
    // link, blocking or making a terminal the controlling terminal
    int fd = openat(pin.dirfd, pin.leaf.c_str(), ((amode & W_OK) ? ((amode & R_OK) ? O_RDWR : O_WRONLY) : O_RDONLY)
        | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    return 0;
#endif
}

// ---- restriction classes of uncontrolled APIs (qore#7832) ----
bool qore_program_trusts_uncontrolled_apis(const QoreProgram* pgm) {
    return pgm && (qore_program_private::getModuleTrustedDomains(*pgm) & QDOM_UNCONTROLLED_API);
}

std::string qore_uncontrolled_api_class_desc(int64 classes) {
    std::string rv;
    struct QoreUncontrolledApiClassDesc {
        int64 dom;
        const char* desc;
    };
    static_assert(std::is_trivially_destructible_v<QoreUncontrolledApiClassDesc>,
        "the table of the restriction classes is constant data without a destructor (qore#8450)");
    static const QoreUncontrolledApiClassDesc class_list[] = {
        {QDOM_FILESYSTEM, "FILESYSTEM (PO_NO_FILESYSTEM)"},
        {QDOM_NETWORK, "NETWORK (PO_NO_NETWORK)"},
        {QDOM_EXTERNAL_PROCESS, "EXTERNAL_PROCESS (PO_NO_EXTERNAL_PROCESS)"},
    };
    for (const auto& i : class_list) {
        if (classes & i.dom) {
            if (!rv.empty()) {
                rv += ", ";
            }
            rv += i.desc;
        }
    }
    return rv;
}

std::string qore_uncontrolled_api_denial_note(int64 implied_denied) {
    implied_denied &= QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
    if (!implied_denied) {
        return std::string();
    }
    return std::string("; it is an uncontrolled API whose module does not enforce the restriction of the calling "
        "code: ") + qore_uncontrolled_api_class_desc(implied_denied) + " (qore#7832)";
}

bool qore_sandbox_refuses_uncontrolled_api_classes(int64 enforced, QoreSandboxManagerHelper::Purpose purpose) {
    // a thread that Qore does not know: no sandbox can be resolved (fail closed)
    if (!qore_get_thread_data()) {
        return true;
    }
    const int64 state = qore_sandbox_uncontrolled_api_state(purpose);
    return state < 0 || (state & ~enforced) != 0;
}

int64 qore_class_uncontrolled_api_refused_classes(const QoreClass& cls) {
    return qore_class_private::get(cls)->getUncontrolledApiImpliedDomain();
}

int64 qore_variant_uncontrolled_api_refused_classes(const QoreExternalVariant& variant) {
    return qore_variant_uncontrolled_api_implied_domain(reinterpret_cast<const AbstractQoreFunctionVariant*>(
        &variant));
}

int64 qore_uncontrolled_api_refused_options(int64 restrictions, int64 enforced) {
    return (restrictions & PO_NO_UNCONTROLLED_APIS)
        | (restrictions & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced);
}

bool qore_program_refuses_uncontrolled_apis(const QoreProgram* pgm, int64 enforced) {
    if (!pgm) {
        return true;
    }
    int64 po = pgm->getParseOptions64();
    if (po & PO_NO_UNCONTROLLED_APIS) {
        return true;
    }
    // a library module trusted with uncontrolled APIs is trusted with what they reach, as in the checks of the builtins
    if (qore_program_trusts_uncontrolled_apis(pgm)) {
        return false;
    }
    return (po & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced) != 0;
}

//! returns the restriction classes that qore_caller_restricts_domain() (or, with \a lent_to,
//! qore_caller_lent_to_restricts_domain()) answers for
static int64 qore_caller_restricted_classes(bool lent_to) {
    int64 rv = 0;
    for (int64 dom : {static_cast<int64>(QDOM_FILESYSTEM), static_cast<int64>(QDOM_NETWORK),
            static_cast<int64>(QDOM_EXTERNAL_PROCESS)}) {
        if ((QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & dom)
                && (lent_to ? qore_caller_lent_to_restricts_domain(dom) : qore_caller_restricts_domain(dom))) {
            rv |= dom;
        }
    }
    return rv;
}

int64 qore_caller_uncontrolled_api_restricted_classes() {
    // a thread that Qore does not know has no calling code that could be judged: every class (fail closed)
    if (!qore_get_thread_data()) {
        return QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
    }
    return (runtime_get_parse_options().getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)
        | qore_caller_restricted_classes(false);
}

class qore_caller_restriction_snapshot_private : public QoreReferenceCounter {
public:
    //! the sandbox of the code that took the snapshot
    QoreSandboxCapture capture;
    //! the restriction classes of the code's own options, of the calling code, and of the code it was lent to
    int64 code = 0;
    int64 caller = 0;
    int64 lent_to = 0;
    //! true if the snapshot is sandboxed in addition to the capture (the issuer of a module command)
    bool sandboxed = false;

    //! takes the restriction classes of the code running on the thread if \a of_thread, else none (the restrictions of
    //! a command issuer are set by the caller)
    DLLLOCAL qore_caller_restriction_snapshot_private(bool of_thread = true) {
        if (!of_thread) {
            return;
        }
        if (qore_get_thread_data()) {
            code = runtime_get_parse_options().getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
            // the code of a library module trusted with uncontrolled APIs is trusted with the classes that it takes
            // from its own Program, as for the checks of the builtins (see qore_uncontrolled_api_implied_denied())
            if (code) {
                code &= ~qore_uncontrolled_api_library_relief(getProgram());
            }
            caller = qore_caller_restricted_classes(false);
            lent_to = qore_caller_restricted_classes(true);
        } else {
            // a thread that Qore does not know has no calling code that could be judged (fail closed)
            code = caller = lent_to = QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
            sandboxed = true;
        }
    }

    DLLLOCAL void ref() const {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    DLLLOCAL int64 getRestrictedClasses() const {
        return code | caller | lent_to;
    }

private:
    DLLLOCAL ~qore_caller_restriction_snapshot_private() = default;
};

QoreCallerRestrictionSnapshot::QoreCallerRestrictionSnapshot() : priv(nullptr) {
    try {
        priv = new qore_caller_restriction_snapshot_private;
    } catch (std::bad_alloc&) {
        // fail closed: every class is restricted
        priv = nullptr;
    }
}

QoreCallerRestrictionSnapshot::QoreCallerRestrictionSnapshot(const QoreModuleCommandContext& ctx) : priv(nullptr) {
    try {
        // the handler runs with the target Program current: the issuer's restrictions are those of the command, not
        // those of the code running on the thread (which are the target's)
        priv = new qore_caller_restriction_snapshot_private(false);
        // a thread that Qore does not know: every class (fail closed), as for the snapshot of the calling code
        const bool known = qore_get_thread_data() != nullptr;
        int64 issuer = known ? (ctx.getParseOptions().getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)
            : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
        priv->code = issuer;
        priv->caller = issuer;
        priv->lent_to = issuer;
        priv->sandboxed = !known || ctx.isSandboxed();
    } catch (std::bad_alloc&) {
        if (priv) {
            priv->deref();
        }
        priv = nullptr;
    }
}

QoreCallerRestrictionSnapshot::QoreCallerRestrictionSnapshot(const QoreCallerRestrictionSnapshot& old)
        : priv(old.priv) {
    if (priv) {
        priv->ref();
    }
}

QoreCallerRestrictionSnapshot::~QoreCallerRestrictionSnapshot() {
    if (priv) {
        priv->deref();
    }
}

int64 QoreCallerRestrictionSnapshot::getCodeRestrictedDomains() const {
    return priv ? priv->code : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
}

int64 QoreCallerRestrictionSnapshot::getCallerRestrictedDomains() const {
    return priv ? priv->caller : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
}

int64 QoreCallerRestrictionSnapshot::getLentToRestrictedDomains() const {
    return priv ? priv->lent_to : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
}

int64 QoreCallerRestrictionSnapshot::getRestrictedClasses() const {
    return priv ? priv->getRestrictedClasses() : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
}

bool QoreCallerRestrictionSnapshot::restricts(int64 domains) const {
    return (getRestrictedClasses() & domains) != 0;
}

bool QoreCallerRestrictionSnapshot::isSandboxed() const {
    return !priv || priv->sandboxed || priv->capture.isSandboxed();
}

QoreSandboxManager* QoreCallerRestrictionSnapshot::getPolicyManagerRef() const {
    if (!priv) {
        return nullptr;
    }
    try {
        return priv->capture.getPolicyManagerRef();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

const QoreSandboxCapture* QoreCallerRestrictionSnapshot::getSandboxCapture() const {
    return priv ? &priv->capture : nullptr;
}

//! raises the exception of a check of a snapshot that could not be taken; returns false
static bool qore_snapshot_failed(const char* err, ExceptionSink* xsink) {
    xsink->raiseException(err, "the restrictions of the code that created the object could not be recorded (out of "
        "memory): access denied");
    return false;
}

//! returns the policy manager that a check of the snapshot applies (referenced, or nullptr), or raises \a err and
//! returns false if the check must be refused
/** A snapshot of a sandboxed command issuer whose capture has no sandbox (the handler ran in the context of a target
    Program that no sandbox governs) cannot apply the issuer's policy: refused (fail closed); so is a check for which
    the policy manager cannot be resolved for lack of memory
*/
static bool qore_snapshot_policy(const qore_caller_restriction_snapshot_private& priv, const char* err,
        QoreSandboxManager*& pm, ExceptionSink* xsink) {
    pm = nullptr;
    if (priv.sandboxed && !priv.capture.isSandboxed()) {
        xsink->raiseException(err, "the code that created the object is sandboxed, and its sandbox was not "
            "captured: access denied");
        return false;
    }
    try {
        pm = priv.capture.getPolicyManagerRef();
    } catch (std::bad_alloc&) {
        xsink->raiseException(err, "the policy of the code that created the object could not be resolved (out of "
            "memory): access denied");
        return false;
    }
    return true;
}

bool QoreCallerRestrictionSnapshot::checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink) const {
    assert(xsink);
    if (!priv) {
        return qore_snapshot_failed("FILESYSTEM-ACCESS-DENIED", xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_FILESYSTEM) {
        xsink->raiseException("FILESYSTEM-ACCESS-DENIED", "Access to '%s' denied: the code that created the object is "
            "restricted from file-system access (PO_NO_FILESYSTEM)", path ? path : "<unknown>");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, "FILESYSTEM-ACCESS-DENIED", policy, xsink)) {
        return false;
    }
    ReferenceHolder<QoreSandboxManager> pm(policy, xsink);
    return !pm || pm->checkFilesystemAccess(path, mode, xsink);
}

bool QoreCallerRestrictionSnapshot::checkNetworkAccess(const char* hostname, const struct sockaddr* addr,
        socklen_t len, int proto, ExceptionSink* xsink) const {
    assert(xsink);
    if (!priv) {
        return qore_snapshot_failed("NETWORK-ACCESS-DENIED", xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_NETWORK) {
        xsink->raiseException("NETWORK-ACCESS-DENIED", "network access%s%s denied: the code that created the object "
            "is restricted from network access (PO_NO_NETWORK)", hostname ? " to " : "", hostname ? hostname : "");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, "NETWORK-ACCESS-DENIED", policy, xsink)) {
        return false;
    }
    ReferenceHolder<QoreSandboxManager> pm(policy, xsink);
    if (!pm) {
        return true;
    }
    return hostname ? pm->checkNetworkAccess(hostname, addr, len, proto, xsink)
        : pm->checkNetworkAccess(addr, len, proto, xsink);
}

bool QoreCallerRestrictionSnapshot::checkNetworkBind(const struct sockaddr* addr, socklen_t len, int proto,
        ExceptionSink* xsink) const {
    assert(xsink);
    if (!priv) {
        return qore_snapshot_failed("NETWORK-ACCESS-DENIED", xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_NETWORK) {
        xsink->raiseException("NETWORK-ACCESS-DENIED", "network bind denied: the code that created the object is "
            "restricted from network access (PO_NO_NETWORK)");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, "NETWORK-ACCESS-DENIED", policy, xsink)) {
        return false;
    }
    ReferenceHolder<QoreSandboxManager> pm(policy, xsink);
    return !pm || pm->checkNetworkBind(addr, len, proto, xsink);
}

//! returns the reason that the snapshot refuses a process operation of \a domain, or nullptr if it allows it
static const char* qore_snapshot_process_refusal(const qore_caller_restriction_snapshot_private* priv, int64 domain) {
    if (!priv) {
        return "the restrictions of the code that created the object could not be recorded (out of memory)";
    }
    // only the external-process class is a class; anything else is refused (fail closed)
    if (domain != QDOM_EXTERNAL_PROCESS) {
        return "the operation is not of a process restriction class that the snapshot can check";
    }
    if (priv->getRestrictedClasses() & domain) {
        return "the code that created the object is restricted from starting external processes "
            "(PO_NO_EXTERNAL_PROCESS)";
    }
    return nullptr;
}

int QoreCallerRestrictionSnapshot::checkProcess(int64 domain, const char* what, ExceptionSink* xsink) const {
    assert(xsink);
    if (const char* reason = qore_snapshot_process_refusal(priv, domain)) {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "cannot %s: %s", what ? what : "start a process", reason);
        return -1;
    }
    return 0;
}

bool QoreCallerRestrictionSnapshot::allowsProcess(int64 domain, std::string* reason) const {
    if (const char* r = qore_snapshot_process_refusal(priv, domain)) {
        if (reason) {
            try {
                *reason = r;
            } catch (std::bad_alloc&) {
                // the refusal stands without the reason
            }
        }
        return false;
    }
    return true;
}
// ---- end of restriction classes of uncontrolled APIs ----
