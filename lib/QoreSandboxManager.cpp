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
#include "qore/intern/QoreRetryableOnce.h"
#include "qore/intern/QoreOpenFlags.h"
#include <qore/QoreSandboxManager.h>
#include <qore/TypedHashDecl.h>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_dbi_private.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
// the classes whose private data holds no values, for the check of a restricted origin (qore#8245)
#include "qore/intern/QC_AbstractThreadResource.h"
#include "qore/intern/QC_CancellationScope.h"
#include "qore/intern/QC_HostAttestation.h"
#include "qore/intern/QC_ProgramControl.h"
#include "qore/intern/QC_RegexMatchIterator.h"
#include "qore/intern/QC_Scanner.h"
#include "qore/intern/QC_StringCharIterator.h"
#include "qore/intern/QC_StringRegexSplitIterator.h"
#include "qore/intern/QC_StringSplitIterator.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreTypeAccount.h"
#include "qore/intern/ThreadPool.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreSandboxLimits.h"
#include "qore/intern/QoreWatchdog.h"
#include "qore/intern/QoreSandboxPollOps.h"
#include "qore/intern/QoreSandboxNetworkLease.h"
#include "qore/intern/SingleValueIterator.h"
#include "qore/intern/QoreListIterator.h"
#include "qore/intern/QoreHashIterator.h"
#include "qore/intern/QoreHashListIterator.h"
#include "qore/intern/QC_TreeMap.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/QoreEpochReclaimer.h"
#include "qore/intern/QoreAOTMethodDispatchReclaim.h"
#include "qore/intern/typed_hash_decl_private.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif

#ifdef __APPLE__
#include <cstddef>
#include <sys/attr.h>
#include <unistd.h>
#endif
#include <cassert>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#ifdef __linux__
#include <sys/vfs.h>
#ifndef PROC_SUPER_MAGIC
#define PROC_SUPER_MAGIC 0x9fa0
#endif
#endif
#ifdef __APPLE__
// for getattrlistat(), attrreference_t, ATTR_CMN_EXTENDED_SECURITY and fsobj_type_t / VLNK
#include <sys/attr.h>
#include <sys/vnode.h>
#endif
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <condition_variable>
#include <chrono>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <iterator>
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
    //! true if the path is on a procfs file system: only such a rule allows files of procfs
    bool procfs;

    PathRule(const std::string& p, int m, bool procfs) : path(p), mode(m), procfs(procfs) {}
};

#ifdef __linux__
//! the f_type of a procfs file system (PROC_SUPER_MAGIC of <linux/magic.h>)
static constexpr unsigned long QORE_PROC_SUPER_MAGIC = 0x9fa0;

//! returns the answer of q_procfs_fd() for the result of fstatfs() or statfs()
static int procfs_answer(int rc, const struct statfs& sfs) {
    if (rc) {
        return -errno;
    }
    return static_cast<unsigned long>(sfs.f_type) == QORE_PROC_SUPER_MAGIC ? 1 : 0;
}
#endif

int q_procfs_fd(int fd) {
#ifdef __linux__
    struct statfs sfs;
    int rc;
    do {
        rc = fstatfs(fd, &sfs);
    } while (rc && errno == EINTR);
#ifdef DEBUG
    return qore_dbg_procfs_answer(procfs_answer(rc, sfs), false);
#else
    return procfs_answer(rc, sfs);
#endif
#else
    return 0;
#endif
}

#ifdef __APPLE__
bool q_get_stored_entry_name(int dirfd, const char* leaf, std::string& name) {
    struct attrlist al;
    memset(&al, 0, sizeof al);
    al.bitmapcount = ATTR_BIT_MAP_COUNT;
    al.commonattr = ATTR_CMN_NAME;
    // the length of the returned attributes, the reference to the name, and the name (at most NAME_MAX bytes and a
    // NUL character in UTF-8 on the file systems of macOS)
    struct NameBuf {
        uint32_t len;
        attrreference_t ref;
        char buf[NAME_MAX * 3 + 1];
    } __attribute__((aligned(4), packed));
    NameBuf nb;
    if (!getattrlistat(dirfd, leaf, &al, &nb, sizeof nb, FSOPT_NOFOLLOW)) {
        // the name must be within the returned data and end with a NUL character; the offset is relative to the
        // reference
        size_t avail = std::min(static_cast<size_t>(nb.len), sizeof nb);
        size_t ref_pos = offsetof(NameBuf, ref);
        int32_t off = nb.ref.attr_dataoffset;
        size_t len = nb.ref.attr_length;
        if (off >= static_cast<int32_t>(sizeof nb.ref) && len && ref_pos + static_cast<size_t>(off) + len <= avail) {
            const char* start = reinterpret_cast<const char*>(&nb) + ref_pos + off;
            if (!start[len - 1]) {
                name.assign(start, len - 1);
                return true;
            }
        }
    }
    return false;
}

//! sets the name that the policy is asked for, for an entry of a pinned directory (macOS)
/** The file systems of macOS do not distinguish the case of names by default, and the rules of a policy are compared
    with names as they are stored.  The name is read through the descriptor of the pinned directory, so it is the name
    of the entry that the operation reaches.  For a file with more than one name, the system can give the name of
    another one of its links, so its name is looked up in the directory, as is a name that the system does not give.
    Without an entry, it is the name given

    @return false if there is an entry, but its stored name cannot be found out: the policy cannot judge it then, and
    the access must be refused
*/
static bool q_policy_entry_name(int dirfd, const std::string& leaf, std::string& name) {
    struct stat sbuf;
    if (leaf == ".") {
        name = leaf;
        return true;
    }
    if (fstatat(dirfd, leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW)) {
        // the assignment can change errno
        int err = errno;
        name = leaf;
        // with these errors, the operation does not reach an entry either, and reports the error
        return err == ENOENT || err == ENOTDIR || err == ENAMETOOLONG || err == EACCES || err == ELOOP;
    }
    if ((S_ISDIR(sbuf.st_mode) || sbuf.st_nlink == 1) && q_get_stored_entry_name(dirfd, leaf.c_str(), name)
            && !name.empty() && name.find('/') == std::string::npos) {
        return true;
    }
    if (q_find_stored_entry_name(dirfd, leaf, name, true)) {
        return true;
    }
    // the entry can have been removed in the meantime
    name = leaf;
    return fstatat(dirfd, leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
}
#endif

int q_procfs_at(int dirfd, const char* leaf) {
    int rv = q_procfs_fd(dirfd);
#ifdef __linux__
    if (rv || !leaf || !*leaf || !strcmp(leaf, ".")) {
        return rv;
    }
    // the object can be on another file system than the directory: a mount point, or a single file that is mounted
    int fd;
    do {
        fd = qore_move_internal_descriptor(openat(dirfd, leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        // an object that does not exist can only be made in the directory
        return errno == ENOENT || errno == ENOTDIR || errno == ENAMETOOLONG ? rv : -errno;
    }
    ON_BLOCK_EXIT(close, fd);
    rv = q_procfs_fd(fd);
#endif
    return rv;
}

int q_procfs_path(std::string canon) {
#ifdef __linux__
    while (true) {
        struct statfs sfs;
        int rc;
        do {
            rc = statfs(canon.c_str(), &sfs);
        } while (rc && errno == EINTR);
        if (!rc || (errno != ENOENT && errno != ENOTDIR && errno != ENAMETOOLONG) || canon.size() <= 1) {
            return procfs_answer(rc, sfs);
        }
        // the parent directory; that of a path directly below the root is the root itself
        size_t pos = canon.rfind('/');
        assert(pos != std::string::npos);
        canon.resize(pos ? pos : 1);
    }
#else
    return 0;
#endif
}

//! the maximum number of symbolic links resolved when canonicalizing a path that does not exist
/** matches the traditional kernel limit (SYMLOOP_MAX / MAXSYMLINKS)
*/
static constexpr unsigned qore_sandbox_max_symlinks = 40;

#ifndef _Q_WINDOWS
// opens a directory only to look names up in it, and never through a link
#if defined(O_PATH)
static constexpr int qore_dir_lookup_flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#elif defined(O_SEARCH)
static constexpr int qore_dir_lookup_flags = O_SEARCH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
static constexpr int qore_dir_lookup_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif
#endif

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

// the sandbox root is a directory of the host that the host configured: it is named neither to code restricted from
// external information (qore#7507) nor to sandboxed code, the code whose access the policy decides, also where the
// library checks for it on the async I/O thread (qore_code_origin_sandboxed(), which fails closed as
// qore_caller_is_sandboxed()); the unrestricted host, which configured it, gets it for its diagnostics
bool qore_fs_policy_msg_restricted() {
    return qore_msg_restricted() || qore_caller_no_external_info() || qore_code_origin_sandboxed(nullptr);
}

//! the reclamation domain of the rule sets of the file-system and network policies that a change replaced (qore#8727)
/** A check reads a rule set in a read section without a lock; a change copies the set, changes the copy, publishes it
    and retires the replaced set, which is freed once no check can still read it.  Checks are frequent and changes
    rare, so with a process-wide barrier available, a check's read section has only a compiler barrier and a change
    issues the process-wide barrier, as the replacements of the AOT method dispatch cache do
*/
struct DLLLOCAL QoreSandboxRulesReclaimTag {
    static bool lightReaders() noexcept {
        return stack_walk_heavy_barrier;
    }
    static void heavyBarrier() noexcept {
        qore_process_heavy_barrier();
    }
};
typedef QoreEpochReclaimer<QoreSandboxRulesReclaimTag> QoreSandboxRulesReclaimer;

namespace {
//! holds the lock of the rule sets' reclamation domain across fork()
class QoreSandboxRulesReclaimForkHandler : public QoreForkHandler {
public:
    QoreSandboxRulesReclaimForkHandler() : QoreForkHandler(QFLR_LEAF, "sandbox_rules_reclaim") {
    }

    void prepare() noexcept override {
        QoreSandboxRulesReclaimer::forkPrepare();
    }

    void parent() noexcept override {
        QoreSandboxRulesReclaimer::forkParent();
    }

    void child() noexcept override {
        QoreSandboxRulesReclaimer::forkChild();
    }
};

QoreNeverDestroyed<QoreSandboxRulesReclaimForkHandler> sandbox_rules_reclaim_fork_handler;
}

#ifdef DEBUG
//! the number of read sections of rule sets that the current thread holds (debug builds; qore#8727)
static thread_local unsigned qore_sandbox_rules_read_depth = 0;
//! the accesses of published rule sets by the checks (debug builds; see QoreSandboxRulesBase::readCheck())
static std::atomic<int64> qore_sandbox_rules_checked_reads{0};
//! the accesses of published rule sets by the checks that were made outside a read section (debug builds)
static std::atomic<int64> qore_sandbox_rules_unprotected_reads{0};
#endif

//! the base of the rule sets of the policies (qore#8727)
/** Every method of a rule set that a check uses to read it calls readCheck().  In debug builds, a set knows if it was
    published (a copy is not: a change changes its copy before publishing it), and readCheck() counts each access of a
    published set and each one made outside a read section (QoreSandboxRulesRead); dbg_sandbox_rule_read_stats() gives
    the counts, so a test that drives a check proves that the check reads the rules in a read section.  The current set
    of a policy can only be reached through a read (QoreSandboxRulesSlot), so a check cannot load it without one
*/
struct QoreSandboxRulesBase {
#ifdef DEBUG
    //! true for a published set; a copy is not published
    struct Published {
        bool value = false;

        Published() = default;

        Published(const Published&) noexcept {
        }

        Published& operator=(const Published&) noexcept {
            return *this;
        }
    };
    Published published;
#endif

    //! records an access of the set by a check (debug builds)
    void readCheck() const {
#ifdef DEBUG
        if (published.value) {
            qore_sandbox_rules_checked_reads.fetch_add(1, std::memory_order_relaxed);
            if (!qore_sandbox_rules_read_depth) {
                qore_sandbox_rules_unprotected_reads.fetch_add(1, std::memory_order_relaxed);
            }
        }
#endif
    }
};

template <typename Rules>
class QoreSandboxRulesSlot;

//! the rule set of a policy as a check reads it: the set that was current when the read began (qore#8727)
/** The set stays valid while this object lives, also when a change replaces it: a check applies one consistent set,
    and a check that began before a change completes with the rules from before it.  The read takes no lock; only if
    the calling thread's record of the reclamation domain cannot be allocated does it read under the lock of the
    policy's changes, which keeps the set from being replaced (and so retired) while it is read.  No check reads a
    policy within a read of the same policy or changes it within one, so that lock is never taken twice by a thread;
    the only nested reads (QoreSandboxComposition::dbgHeldRuleRead()) refuse the fallback.  As the fallback holds that
    lock, a check builds no message and calls no other code in a read: it decides in the read and raises its exception
    after it, and reports are built from a copy (copy())
*/
template <typename Rules>
class DLLLOCAL QoreSandboxRulesRead {
public:
    explicit QoreSandboxRulesRead(QoreSandboxRulesSlot<Rules>& slot) : lck(slot.lock, std::defer_lock) {
        if (!guard) {
            lck.lock();
        }
        rules = slot.current.load(std::memory_order_acquire);
        assert(rules);
#ifdef DEBUG
        ++qore_sandbox_rules_read_depth;
#endif
    }

    ~QoreSandboxRulesRead() {
#ifdef DEBUG
        assert(qore_sandbox_rules_read_depth);
        --qore_sandbox_rules_read_depth;
#endif
    }

    const Rules* operator->() const {
        return rules;
    }

    //! returns a copy of the set, which is not published: for a report built after the read, or for a change
    Rules copy() const {
        rules->readCheck();
        return *rules;
    }

    //! returns true if the read holds the lock of the policy's changes (the thread's record could not be allocated)
    bool locked() const {
        return lck.owns_lock();
    }

    QoreSandboxRulesRead(const QoreSandboxRulesRead&) = delete;
    QoreSandboxRulesRead& operator=(const QoreSandboxRulesRead&) = delete;

private:
    QoreSandboxRulesReclaimer::ReadGuard guard;
    std::unique_lock<QoreForkSafeMutex> lck;
    const Rules* rules;
};

//! the current rule set of a policy (qore#8727)
/** The set can only be read with read() and replaced with change(): no code can load it without a read section
*/
template <typename Rules>
class QoreSandboxRulesSlot {
public:
    QoreSandboxRulesSlot() : current(publish(new Rules)) {
    }

    ~QoreSandboxRulesSlot() {
        // no check can read the rules any more: the policy is being destroyed
        delete current.load(std::memory_order_relaxed);
    }

    //! returns the current rules for a read
    QoreSandboxRulesRead<Rules> read() {
        return QoreSandboxRulesRead<Rules>(*this);
    }

    //! changes the rule set: copies the current set, applies @p change to the copy and publishes it
    /** @p change returns 0 to publish the copy, or nonzero to keep the current set; an exception thrown by it
        (std::bad_alloc) also keeps the current set.  Changes are serialized by the lock of the slot; the replaced set
        is retired after the lock is released, and freed once no check can read it

        @return the value of @p change
    */
    template <typename F>
    int change(F&& change) {
        // allocated first, so that retiring the replaced set cannot fail once the new set has been published
        QoreSandboxRulesReclaimer::Retirement retirement;
        const Rules* old;
        {
            std::lock_guard<QoreForkSafeMutex> lock_guard(lock);
            old = current.load(std::memory_order_relaxed);
            std::unique_ptr<Rules> rules(new Rules(*old));
            if (change(*rules)) {
                return -1;
            }
            current.store(publish(rules.release()), std::memory_order_release);
        }
        retirement.retire(old);
        return 0;
    }

    QoreSandboxRulesSlot(const QoreSandboxRulesSlot&) = delete;
    QoreSandboxRulesSlot& operator=(const QoreSandboxRulesSlot&) = delete;

private:
    friend class QoreSandboxRulesRead<Rules>;

    //! the current set, which checks read without a lock
    std::atomic<const Rules*> current;
    //! serializes the changes of the set; a change makes a new set and stores it last, so that a child process created
    //! with fork() during one finds a complete set
    QoreForkSafeMutex lock;

    static Rules* publish(Rules* rules) noexcept {
#ifdef DEBUG
        rules->published.value = true;
#endif
        return rules;
    }
};

//! the rules of a file-system policy (see qore_fs_security_private); never changed once published (qore#8727)
struct QoreFilesystemRules : public QoreSandboxRulesBase {
    std::vector<PathRule> allowed_paths;
    std::vector<std::string> denied_paths;
    std::string sandbox_root;
    bool default_allow = false;

    // Check if path starts with prefix (for directory containment)
    static bool pathStartsWith(const std::string& path, const std::string& prefix) {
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
        readCheck();
        for (const auto& denied : denied_paths) {
            if (pathStartsWith(canon_path, denied)) {
                return true;
            }
        }
        return false;
    }

    //! true if a path in the denied list is below the given path
    bool isAboveDenied(const std::string& canon_path) const {
        readCheck();
        for (const auto& denied : denied_paths) {
            if (denied.size() > canon_path.size() && pathStartsWith(denied, canon_path)) {
                return true;
            }
        }
        return false;
    }

    // Check if path is in allowed list with required mode; a path on procfs is allowed only by a rule for procfs
    bool isAllowed(const std::string& canon_path, int mode, bool procfs) const {
        readCheck();
        for (const auto& rule : allowed_paths) {
            if (procfs && !rule.procfs) {
                continue;
            }
            if (pathStartsWith(canon_path, rule.path)) {
                // Check if all required modes are allowed
                if ((rule.mode & mode) == mode) {
                    return true;
                }
            }
        }
        return false;
    }

    //! true if the path is equal to or below an allowed path, with any mode (qore#9181)
    bool isListedAllowed(const std::string& canon_path) const {
        readCheck();
        for (const auto& rule : allowed_paths) {
            if (pathStartsWith(canon_path, rule.path)) {
                return true;
            }
        }
        return false;
    }

    // Check sandbox root containment
    bool isInSandboxRoot(const std::string& canon_path) const {
        readCheck();
        if (sandbox_root.empty()) return true;
        return pathStartsWith(canon_path, sandbox_root);
    }

    //! true if the policy restricts any access
    bool isRestricting() const {
        readCheck();
        // the sandbox root confines every access to a subtree, so it restricts like a path rule
        return !default_allow || !allowed_paths.empty() || !denied_paths.empty() || !sandbox_root.empty();
    }

    //! the default policy
    bool defaultAllow() const {
        readCheck();
        return default_allow;
    }

    //! true if the policy has a sandbox root
    bool hasSandboxRoot() const {
        readCheck();
        return !sandbox_root.empty();
    }

    //! the decisions of checkRules()
    enum Decision {
        ALLOWED,
        //! the path is in the denied list
        DENIED_PATH,
        //! the path is outside the sandbox root
        OUTSIDE_ROOT,
        //! the access is not allowed
        NOT_PERMITTED,
        //! the path is on procfs, and only the default policy or a rule for a directory above procfs covers it
        PROCFS_NOT_ALLOWED,
    };

    //! applies the rules of the policy to a canonical path
    /** @param procfs true if the canonical path is on a procfs file system (see
        q_procfs_path()), or if that is not known; it is found before the read
        @param mode the access; with QSEC_PIN_TREE, it is made to everything below the path as well, so that a path
        above a denied one is not permitted
        @param root set to the sandbox root for @ref OUTSIDE_ROOT

        The exception is raised by applyDecision() after the read (see QoreSandboxRulesRead)
    */
    Decision checkRules(const std::string& canon, int mode, bool procfs, std::string& root) const {
        readCheck();
        // denied paths always take precedence
        if (isDenied(canon)) {
            return DENIED_PATH;
        }
        if (!isInSandboxRoot(canon)) {
            root = sandbox_root;
            return OUTSIDE_ROOT;
        }
        if (mode & QSEC_PIN_TREE) {
            // an allowed path allows the same access to all that is below it, except for the denied paths; the rules
            // are compared with paths, and what is below a directory has another path after a rename of the directory
            if (isAboveDenied(canon)) {
                return NOT_PERMITTED;
            }
            mode &= ~QSEC_PIN_TREE;
        }
        if (isAllowed(canon, mode, procfs)) {
            return ALLOWED;
        }
        if (procfs) {
            return default_allow || isAllowed(canon, mode, false) ? PROCFS_NOT_ALLOWED : NOT_PERMITTED;
        }
        return default_allow ? ALLOWED : NOT_PERMITTED;
    }

    //! raises the exception of a decision of checkRules() other than @ref ALLOWED; errors name the path as given
    //! (\a path), in the form for the code that the messages are built for (qore_msg_path(), see
    //! qore_fs_security_private::canonicalize())
    /** @param procfs the answer that checkRules() had, or a negative error number (see q_procfs_path())

        @return true if the access is allowed
    */
    static bool applyDecision(Decision decision, int procfs, const std::string& root, const char* path, int mode,
            ExceptionSink* xsink) {
        switch (decision) {
            case ALLOWED:
                return true;

            case DENIED_PATH:
                qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                    "Access to '%s' denied by security policy (path is in denied list)", qore_msg_path(path).c_str());
                return false;

            case OUTSIDE_ROOT:
                if (qore_fs_policy_msg_restricted()) {
                    qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                        "Access to '%s' denied: path is outside the sandbox root", qore_msg_path(path).c_str());
                } else {
                    qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                        "Access to '%s' denied: path is outside sandbox root '%s'",
                        qore_msg_path(path).c_str(), qore_msg_path(root.c_str()).c_str());
                }
                return false;

            case PROCFS_NOT_ALLOWED:
                if (procfs < 0) {
                    qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                        "Access to '%s' denied: it is not known if it is a file of the proc file system: %s",
                        qore_msg_path(path).c_str(), strerror(-procfs));
                    return false;
                }
                qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                    "Access to '%s' denied: files of the proc file system must be allowed with a path in it",
                    qore_msg_path(path).c_str());
                return false;

            case NOT_PERMITTED:
                break;
        }

        // Build mode string for error message
        std::string mode_str;
        if (mode & QSEC_READ) {
            mode_str += "read,";
        }
        if (mode & QSEC_WRITE) {
            mode_str += "write,";
        }
        if (mode & QSEC_EXECUTE) {
            mode_str += "execute,";
        }
        if (mode & QSEC_DELETE) {
            mode_str += "delete,";
        }
        if (mode & QSEC_CREATE) {
            mode_str += "create,";
        }
        if (!mode_str.empty()) {
            // Remove trailing comma
            mode_str.pop_back();
        }

        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: %s access not permitted by security policy",
            qore_msg_path(path).c_str(), mode_str.c_str());
        return false;
    }
};

//! what made a canonicalization fail, for a caller that handles the cause itself (qore#8548)
/** Returned through the call, not kept in the policy object, which threads checking with the same policy share
*/
struct DLLLOCAL QoreCanonFailure {
    //! the error of the operating system, else 0
    int os_err = 0;
    //! true if the path reaches a descriptor whose file has no path (a procfs descriptor link of a pipe or socket)
    bool descriptor = false;
    //! with an error of the operating system, the canonical path of the place where it was met, with the names after it
    //! (unless there is a ".." among them, which has no meaning there); a policy can be asked for it before the error,
    //! which tells what is there, is given; empty if the error was not met in a place
    std::string place;
    //! if the directory of the place that was resolved is on a procfs file system (see q_procfs_path()); the place
    //! itself cannot be looked at
    int procfs = 0;
    //! true if the place where the path fails is not known: the resolution ended for a reason that is not one of the
    //! path (ex: no descriptor was left), or it met no error, while the system gave one (the path was changed)
    bool unknown = false;
};

//! Returns true for the errors that tell something of a path, and not of the process or the system
static bool q_is_path_error(int err) {
    return err == ENOENT || err == ENOTDIR || err == ENAMETOOLONG || err == ELOOP || err == EACCES;
}

static std::atomic<uint64_t> next_sandbox_manager_id{1};

struct DLLLOCAL qore_fs_security_private {
    //! Unique monotonic ID for the owning QoreSandboxManager (never reused; qore#8988)
    const uint64_t sandbox_id = next_sandbox_manager_id.fetch_add(1, std::memory_order_relaxed);
    //! the members of a composition, or none: set only before the manager is shared (QoreSandboxComposition::combine(),
    //! QoreSandboxManager::copy()), and never changed afterwards
    std::shared_ptr<const QoreSandboxMembers> composition;
    //! the members of the governing sandbox in a composition that counts threads, or none; set and kept as the
    //! composition is, whose members keep them alive (QoreSandboxComposition::combineAccount())
    std::shared_ptr<const std::vector<QoreSandboxManager*>> account_own;
    //! the uncontrolled-API policy of the QoreSandboxManager (see QoreSandboxManager::setUncontrolledApiPolicy());
    //! state of the whole manager, kept here as the composition is, so that the layout of QoreSandboxManager, which is
    //! part of the C++ API, does not change
    std::atomic<bool> uncontrolled_api_allowed{false};
    //! the raw datasource policy of the QoreSandboxManager (see QoreSandboxManager::setRawDatasourcePolicy()); kept
    //! here for the same reason (qore#8320)
    std::atomic<bool> raw_datasource_allowed{false};
    //! the raw SQL policy of the QoreSandboxManager (see QoreSandboxManager::setRawSqlPolicy()); kept here for the
    //! same reason (qore#9135)
    std::atomic<bool> raw_sql_allowed{true};
    //! the enforcement level of the QoreSandboxManager (see QoreSandboxManager::setEnforcementLevel()); kept here for
    //! the same reason
    std::atomic<int> enforcement_level{QSEL_TENANT_ISOLATION};
    //! true once the enforcement level was raised explicitly: it can no longer be lowered
    std::atomic<bool> enforcement_level_fixed{false};
    //! the isolation domain (tenant) of the QoreSandboxManager, or nullptr; written only before the manager governs
    //! code (see QoreSandboxManager::setIsolationDomain(); manager state, kept here for the same reason; qore#6536)
    /** A finished string that is never changed, published in one step: a reader needs no lock, and a child process
        created with fork() finds the whole domain or none, never a part of one
    */
    std::atomic<const std::string*> isolation_domain{nullptr};
    //! the account of what the governed code makes that stays in the process (see QoreTypeAccount), or nullptr until it
    //! is needed; read and replaced with \c domain_lock held
    /** Published in one step like the domain: a child process created with fork() finds a whole reference or none
    */
    std::atomic<const std::shared_ptr<QoreTypeAccount>*> type_account{nullptr};
    //! true once the manager governs code (see QoreSandboxManager::setGoverns()): the domain cannot be set any more
    std::atomic<bool> governs{false};
    //! serializes QoreSandboxManager::setIsolationDomain(), setGoverns() and the uses of \c type_account; no read of
    //! the domain takes it
    QoreForkSafeMutex domain_lock;
    //! the current rules of the policy, which checks read without a lock; a change replaces them (qore#8727)
    QoreSandboxRulesSlot<QoreFilesystemRules> rules;

    qore_fs_security_private() = default;

    ~qore_fs_security_private() {
        delete type_account.load(std::memory_order_relaxed);
        delete isolation_domain.load(std::memory_order_relaxed);
    }

    //! Sets the domain of a manager that no other thread has yet; it replaces that of the source of a copy
    void setNewIsolationDomain(std::string&& domain) {
        assert(!governs.load(std::memory_order_relaxed));
        std::unique_ptr<const std::string> d(domain.empty() ? nullptr : new std::string(std::move(domain)));
        // the account of the domain is used from now on
        delete type_account.exchange(nullptr, std::memory_order_acq_rel);
        std::unique_ptr<const std::string> old(isolation_domain.exchange(d.release(), std::memory_order_acq_rel));
    }

    //! returns the current rules for a read
    QoreSandboxRulesRead<QoreFilesystemRules> read() {
        return rules.read();
    }

    //! changes the rules (see QoreSandboxRulesSlot::change())
    template <typename F>
    int change(F&& f) {
        return rules.change(std::forward<F>(f));
    }

    //! Returns the path of components below a canonical directory
    static std::string joinPath(const std::string& base, const std::vector<std::string>& comps) {
        std::string result = base == "/" ? std::string() : base;
        for (const std::string& c : comps) {
            result += '/';
            result += c;
        }
        return result.empty() ? "/" : result;
    }

#ifndef _Q_WINDOWS
    //! The directory in which a name is looked up while a path is resolved; none after a file
    class WalkDir {
    public:
        WalkDir() = default;
        WalkDir(const WalkDir&) = delete;
        WalkDir& operator=(const WalkDir&) = delete;

        ~WalkDir() {
            set(-1);
        }

        int get() const {
            return fd;
        }

        void set(int nfd) {
            if (fd >= 0) {
                close(fd);
            }
            fd = nfd;
        }

        //! Goes to a directory by its name in this one, which is no link, or by its path, if there is none yet
        /** @return 0 for OK, or the error number; the directory is not changed then
        */
        int enter(const char* name, bool follow = false) {
            int nfd;
            do {
                nfd = qore_move_internal_descriptor(openat(fd < 0 ? AT_FDCWD : fd, name,
                    follow ? (qore_dir_lookup_flags & ~O_NOFOLLOW) : qore_dir_lookup_flags));
            } while (nfd < 0 && errno == EINTR);
            if (nfd < 0) {
                return errno;
            }
            set(nfd);
            return 0;
        }

    private:
        int fd = -1;
    };
#endif

    //! Adds the components of a path to those that are still to be resolved, which are kept in reverse order
    /** Empty components (from "//" or a trailing separator) and "." are dropped
    */
    static void pushComponents(std::vector<std::string>& rest, const std::string& path) {
        size_t end = path.size();
        while (true) {
            size_t sep = end ? path.rfind('/', end - 1) : std::string::npos;
            size_t begin = sep == std::string::npos ? 0 : sep + 1;
            if (end > begin && path.compare(begin, end - begin, ".")) {
                rest.push_back(path.substr(begin, end - begin));
            }
            if (sep == std::string::npos) {
                break;
            }
            end = sep;
        }
    }

    //! Raises the exception for a path that cannot be resolved because of an error of the operating system
    static std::string canonError(const char* path, int err, ExceptionSink* xsink, QoreCanonFailure* failure) {
        if (failure) {
            failure->os_err = err;
        }
        // the message names the path as given only, never a link target or a directory reached while resolving it
        // (qore#7498)
        xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize path '%s': %s", qore_msg_path(path).c_str(),
            strerror(err));
        return "";
    }

    //! Resolves a path to an absolute, symlink-free canonical path for security checks
    /** q_canonical_path() requires every component of the path to exist, but a path naming a file that
        has not been created yet is a legitimate target for stat(), open(O_CREAT), mkdir(), etc.
        Such a path is resolved one component after the other from the root, as the OS does it:
        each name is looked up in the open directory before it, so that a further level costs
        the same at any depth.

        A component that is missing cannot be a symbolic link, and neither can those after it: they
        are appended, and ".." removes the one before it.  What follows a ".." that removed the last
        missing component is looked up again, as it can exist, and be a link: the OS follows it as
        soon as the missing component is made ("missing/../link/../name").

        The target of a symbolic link takes the place of the link, also if it does not exist;
        otherwise the link path rather than the link target would be subjected to the containment
        checks, and a link inside the sandbox root pointing outside it could be used to create
        files outside the root.

        Only ENOENT and ENOTDIR mean that a component is missing; any other error means that the
        path cannot be resolved safely, and guessing at a canonical form that the containment
        checks would then trust could place a path outside the sandbox inside it.  A name can be
        too long only as a whole: the components are looked up below their resolved directory.

        Errors name the path as given, in the form for the code that the messages are built for: without its
        directories in a scope of messages for code restricted from external information (qore_msg_path(), a module
        load or the parse of a source for such code, qore#7507)
    */
    std::string canonicalize(const char* path, ExceptionSink* xsink, QoreCanonFailure* failure = nullptr) {
        if (!path || !*path) {
            xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize an empty path");
            return "";
        }

        // make the path absolute the same way q_canonical_path() would
        std::string probe;
        if (*path == '/') {
            probe = path;
        } else {
            if (q_canonical_path(".", probe)) {
                int err = errno;
                if (failure) {
                    failure->os_err = err;
                }
                xsink->raiseException("SANDBOX-PATH-ERROR", "cannot canonicalize relative path "
                    "'%s': the current directory cannot be resolved: %s", qore_msg_path(path).c_str(), strerror(err));
                return "";
            }
            if (probe != "/") {
                probe += '/';
            }
            probe += path;
        }

        std::string real;
        if (!q_canonical_path(probe.c_str(), real)) {
            return real;
        }
        int err = errno;
        // another error is the answer, but the place where it is met is found below, if it is asked for
        const int os_err = err != ENOENT && err != ENOTDIR && err != ENAMETOOLONG ? err : 0;
        if (os_err && !failure) {
            return canonError(path, os_err, xsink, failure);
        }

        // the canonical path of what exists of the path
        std::string base = "/";
        // the components after it that do not exist, in path order; ".." is not one of them
        std::vector<std::string> missing;
        // the components that are still to be resolved, in reverse order
        std::vector<std::string> rest;
        pushComponents(rest, probe);

#ifndef _Q_WINDOWS
        // the directory "base"
        WalkDir dir;
#endif

        // gives an error that is met at a name in "base", or at "base" itself: for a caller that asks for the place, it
        // is the error met here, as the one of the system can be of another place, if the path was changed
        auto fail = [&](int error, const std::string* name = nullptr, bool met = true) -> std::string {
            if (failure) {
                std::vector<std::string> names = missing;
                if (name) {
                    names.push_back(*name);
#ifdef __APPLE__
                    std::string entry_name;
                    if (dir.get() >= 0 && q_policy_entry_name(dir.get(), *name, entry_name)) {
                        names.back() = entry_name;
                    }
#endif
                }
                if (std::find(rest.begin(), rest.end(), "..") == rest.end()) {
                    names.insert(names.end(), rest.rbegin(), rest.rend());
                }
                // the rules have the names that the OS gives
                std::string dir_name;
                if (q_canonical_path(base.c_str(), dir_name)) {
                    dir_name = base;
                }
                failure->procfs = q_procfs_path(dir_name);
                failure->place = joinPath(dir_name, names);
                failure->unknown = !met || (!q_is_path_error(error) && error != os_err);
            }
            return canonError(path, error, xsink, failure);
        };

        // each round takes one component, and only the target of a link, which is counted, adds any
        size_t rounds = 0;
#ifndef _Q_WINDOWS
        // the number of symbolic links followed, to break symbolic link loops; the OS has such a limit as well
        unsigned links = 0;
        if ((err = dir.enter("/", true))) {
            return fail(err);
        }
#endif
        while (!rest.empty()) {
            if (!(++rounds % 1000) && qore_check_cancel(xsink, "path resolution")) {
                return "";
            }
            std::string comp = std::move(rest.back());
            rest.pop_back();

            if (!missing.empty()) {
                if (comp == "..") {
                    missing.pop_back();
                } else {
                    missing.push_back(std::move(comp));
                }
                continue;
            }
            // ".." at the root is the root
            if (comp == ".." && base == "/") {
                continue;
            }

#ifndef _Q_WINDOWS
            if (comp == "..") {
                // a file has no parent directory for the OS
                if ((err = dir.get() < 0 ? ENOTDIR : dir.enter(".."))) {
                    return fail(err);
                }
#ifdef F_GETPATH
                // macOS: the parent of a firmlink's directory is another one than its path says, ex: that of
                // /System/Volumes/Data/Users is /
                char parent[PATH_MAX];
                if (fcntl(dir.get(), F_GETPATH, parent)) {
                    return fail(errno);
                }
                base = parent;
#else
                size_t sep = base.rfind('/');
                base.resize(sep ? sep : 1);
#endif
                continue;
            }

            struct stat sb;
            err = dir.get() < 0 ? ENOTDIR : (fstatat(dir.get(), comp.c_str(), &sb, AT_SYMLINK_NOFOLLOW) ? errno : 0);
            if (!err && S_ISLNK(sb.st_mode)) {
                if (++links > qore_sandbox_max_symlinks) {
                    return fail(ELOOP, &comp);
                }
                // the whole target: the checks must judge the path that the operating system follows
                std::string target;
                if (q_readlink(dir.get(), comp.c_str(), target)) {
                    return fail(errno, &comp);
                }
                // no system call takes such a target as it is (only an unusual file system can have one)
                if (target.empty() || target.find('\0') != std::string::npos) {
                    return fail(EINVAL, &comp);
                }
                int in_proc = q_procfs_fd(dir.get());
                if (in_proc < 0) {
                    return fail(-in_proc, &comp);
                }
                if (in_proc) {
                    // a link in procfs that does not resolve is a link to an object without a path (ex:
                    // /proc/self/fd/N, also reached as /dev/fd/N, to "pipe:[1234]" or "anon_inode:..."), to a removed
                    // file ("/path (deleted)") or to a memfd ("/memfd:name (deleted)"): its target names no file, and
                    // it is not resolved as a link, which would name another file (qore#7498)
                    if (q_canonical_path((base == "/" ? base + comp : base + "/" + comp).c_str(), real)) {
                        err = errno;
                        if (err != ENOENT && err != ENOTDIR) {
                            return fail(err, &comp);
                        }
                        if (os_err) {
                            return fail(os_err, &comp, false);
                        }
                        if (failure) {
                            failure->descriptor = true;
                        }
                        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                            "Access to '%s' denied: it refers to a "
                            "descriptor whose file cannot be identified by a path, so the security policy cannot be "
                            "applied to it", qore_msg_path(path).c_str());
                        return "";
                    }
                    target = real;
                }
                // a relative link target is resolved against the directory holding the link
                if (target[0] == '/') {
                    base = "/";
                    if ((err = dir.enter("/", true))) {
                        return fail(err);
                    }
                }
                pushComponents(rest, target);
                continue;
            }
            if (!err) {
                if (!S_ISDIR(sb.st_mode)) {
                    dir.set(-1);
                } else {
                    // it is missing if it was removed meanwhile; what is a link now is refused
                    err = dir.enter(comp.c_str());
                    if (err && err != ENOENT) {
                        return fail(err, &comp);
                    }
                }
            }
            if (!err) {
                if (base != "/") {
                    base += '/';
                }
                base += comp;
                continue;
            }
            if (err != ENOENT && err != ENOTDIR) {
                return fail(err, &comp);
            }
#else
            std::string next = base == "/" ? base + comp : base + "/" + comp;
            if (!q_canonical_path(next.c_str(), base)) {
                continue;
            }
            err = errno;
            // the parent of what exists is never missing
            if (comp == ".." || (err != ENOENT && err != ENOTDIR)) {
                return fail(err, &comp);
            }
#endif
            missing.push_back(std::move(comp));
        }

#if !defined(__linux__) && !defined(_Q_WINDOWS)
        // a file system can ignore the case of names (ex: macOS): what exists gets the names that the OS gives it, as
        // the rules have them
        unsigned retries = 0;
        while (q_canonical_path(base.c_str(), real)) {
            err = errno;
            if (err != ENOENT || base == "/") {
                return fail(err);
            }
            struct stat sb;
            if (!lstat(base.c_str(), &sb)) {
                // it is there again; what is a link now is refused
                if (S_ISLNK(sb.st_mode) || ++retries > qore_sandbox_max_symlinks) {
                    return fail(err);
                }
                continue;
            }
            if (errno != ENOENT) {
                return fail(errno);
            }
            // the directory was removed after it was entered: it is missing
            size_t sep = base.rfind('/');
            missing.insert(missing.begin(), base.substr(sep + 1));
            base.resize(sep ? sep : 1);
        }
        base = real;
#endif

        if (os_err) {
            return fail(os_err, nullptr, false);
        }
        return joinPath(base, missing);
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

    // only a rule that is known to be for procfs allows files of procfs
    bool procfs = q_procfs_path(canon) == 1;
    // the root that the path is outside of, if it is; the error is raised after the change, outside its lock
    std::string outside_root;
    int rc = priv->change([&](QoreFilesystemRules& rules) -> int {
        // If sandbox root is set, verify path is within it
        if (!rules.sandbox_root.empty() && !rules.isInSandboxRoot(canon)) {
            outside_root = rules.sandbox_root;
            return -1;
        }
        rules.allowed_paths.emplace_back(canon, mode, procfs);
        return 0;
    });
    if (rc) {
        assert(!outside_root.empty());
        // the canonical form of the path can name directories of the host (the current directory of a relative
        // path, the targets of links), so restricted code gets the path as it gave it
        if (qore_fs_policy_msg_restricted()) {
            xsink->raiseException("SANDBOX-CONFIG-ERROR", "Allowed path '%s' is outside the sandbox root",
                qore_msg_path(path).c_str());
        } else {
            xsink->raiseException("SANDBOX-CONFIG-ERROR", "Allowed path '%s' is outside sandbox root '%s'",
                qore_msg_path(canon.c_str()).c_str(), qore_msg_path(outside_root.c_str()).c_str());
        }
    }
    return rc;
}

int QoreFilesystemSecurityManager::addDeniedPath(const char* path, ExceptionSink* xsink) {
    std::string canon = priv->canonicalize(path, xsink);
    if (*xsink) return -1;

    return priv->change([&](QoreFilesystemRules& rules) -> int {
        rules.denied_paths.push_back(canon);
        return 0;
    });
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

    bool procfs = q_procfs_path(canon) == 1;
    // the root and its rule are replaced in one change, so a check sees both or neither (qore#8727); a failure (an
    // exception while the rules are copied) leaves the old root and the old rules
    return priv->change([&](QoreFilesystemRules& rules) -> int {
        // replacing a root removes the rule of the previous one; the rule implicitly allows the root with all access
        remove_sandbox_root_rule(rules.allowed_paths, rules.sandbox_root);
        rules.allowed_paths.emplace_back(canon, QSEC_ALL, procfs);
        rules.sandbox_root = canon;
        return 0;
    });
}

void QoreFilesystemSecurityManager::clearSandboxRoot() {
    // setSandboxRoot() adds exactly one allowed path rule for the root (and changes nothing else, in particular not
    // the default policy); remove that rule, so that the configuration is the one from before the root was set.  A
    // rule equal to it that was added separately is indistinguishable from it, and one of the two remains; rules
    // added after the root remain.  Without a root there is nothing to change, and no new rule set is made
    if (!priv->read()->hasSandboxRoot()) {
        return;
    }
    priv->change([](QoreFilesystemRules& rules) -> int {
        if (rules.sandbox_root.empty()) {
            // cleared by another thread meanwhile
            return 1;
        }
        remove_sandbox_root_rule(rules.allowed_paths, rules.sandbox_root);
        rules.sandbox_root.clear();
        return 0;
    });
}

void QoreFilesystemSecurityManager::setDefaultPolicy(bool allow) {
    priv->change([allow](QoreFilesystemRules& rules) -> int {
        rules.default_allow = allow;
        return 0;
    });
}

bool QoreFilesystemSecurityManager::getDefaultPolicy() const {
    return priv->read()->defaultAllow();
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
    return priv->read()->isRestricting();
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
            fd = qore_move_internal_descriptor(open(path, flags | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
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

//! Raises the denial for a path whose place is not known
/** @return false, as the checks of a path by its name
*/
static bool q_deny_unresolved(const char* path, ExceptionSink* xsink) {
    qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
        "Access to '%s' denied: the policy cannot be applied, as the path cannot be resolved",
        qore_msg_path(path).c_str());
    return false;
}

static bool is_module_initialization_resource_read(const char* path, int mode);

//! Gives the error of a path that cannot be resolved if all policies allow the place where it is met
/** @param allowed false if the access was denied, with the exception in \a xsink
    @param path_xsink the error of the path, if there is one; it is dropped with a denial
    @param xsink for the error

    @return true if the access is allowed
*/
static bool q_finish_path_check(bool allowed, std::unique_ptr<ExceptionSink>& path_xsink, ExceptionSink* xsink) {
    if (!path_xsink) {
        return allowed;
    }
    if (allowed) {
        xsink->assimilate(*path_xsink);
    } else {
        path_xsink->clear();
    }
    return false;
}

bool QoreFilesystemSecurityManager::checkAccess(const char* path, int mode, ExceptionSink* xsink) {
    std::unique_ptr<ExceptionSink> path_xsink;
    bool allowed = QoreSandboxComposition::checkAccess(*this, path, mode, xsink, path_xsink);
    return q_finish_path_check(allowed, path_xsink, xsink);
}

bool QoreSandboxComposition::checkFilesystemAccess(const std::vector<QoreSandboxManager*>& managers, const char* path,
        int mode, ExceptionSink* xsink, QoreSandboxManager** denied_by) {
    if (is_module_initialization_resource_read(path, mode)) {
        return true;
    }
    std::unique_ptr<ExceptionSink> path_xsink;
    bool allowed = true;
    unsigned checked = 0;
    for (auto* manager : managers) {
        if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy check")) {
            allowed = false;
            break;
        }
        // a refusal counts for the sandbox that decides, also if it does not govern the calling code
        QoreAccessDeciderHelper decider(*manager);
        if (!checkAccess(manager->filesystem(), path, mode, xsink, path_xsink)) {
            if (denied_by) {
                *denied_by = manager;
            }
            allowed = false;
            break;
        }
    }
    return q_finish_path_check(allowed, path_xsink, xsink);
}

bool QoreSandboxComposition::checkAccess(QoreFilesystemSecurityManager& fs, const char* path, int mode,
        ExceptionSink* xsink, std::unique_ptr<ExceptionSink>& path_xsink) {
    qore_fs_security_private* priv = fs.priv;
    if (priv->composition) {
        unsigned checked = 0;
        for (auto* manager : priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            // a denial of any member is given, also if the path cannot be resolved for a member before it
            if (!checkAccess(manager->filesystem(), path, mode, xsink, path_xsink)) {
                return false;
            }
        }
        return true;
    }
    // an error of the path tells what is there: it is only given if the policy allows the place where it is met
    auto path_error = [&](const std::string& place, int place_procfs, int err, ExceptionSink& sink) -> bool {
        std::string root;
        QoreFilesystemRules::Decision decision = priv->read()->checkRules(place, mode, place_procfs, root);
        if (decision != QoreFilesystemRules::ALLOWED) {
            // an error that is not one of the path (ex: no descriptor is left) gets the same text as if the place were
            // not known, as it can depend on what is there which of the two it is
            return q_is_path_error(err)
                ? QoreFilesystemRules::applyDecision(decision, place_procfs, root, path, mode, xsink)
                : q_deny_unresolved(path, xsink);
        }
        if (!path_xsink) {
            path_xsink.reset(new ExceptionSink);
            path_xsink->assimilate(sink);
        } else {
            sink.clear();
        }
        return true;
    };
    // canonicalized into a sink of its own: the caller's sink can hold an exception already, which is no failure of
    // this check (qore#8669)
    ExceptionSink canon_xsink;
    QoreCanonFailure failure;
    std::string canon = priv->canonicalize(path, &canon_xsink, &failure);
    if (canon_xsink) {
        // an error without a place (an empty path, no current directory) tells nothing of the path
        if (!failure.os_err || failure.place.empty()) {
            xsink->assimilate(canon_xsink);
            return false;
        }
        if (failure.unknown) {
            canon_xsink.clear();
            return q_deny_unresolved(path, xsink);
        }
        bool rv = path_error(failure.place, failure.procfs, failure.os_err, canon_xsink);
        canon_xsink.clear();
        return rv;
    }

    // a descriptor alias is checked as the file that it reaches
    if (is_descriptor_alias(canon)) {
        std::string target;
        // the name as given is opened: realpath() of a descriptor alias on macOS does not keep the descriptor number
        // (it gives "/dev/fd/<name of the file>"), and the file is identified by the descriptor that the open gives
        if (resolve_descriptor_alias(path, target)) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                "Access to '%s' denied: it refers to a descriptor "
                "whose file cannot be identified by a path, so the security policy cannot be applied to it",
                qore_msg_path(path).c_str());
            return false;
        }
        // errors name the path as given, not the file reached
        ExceptionSink xsink2;
        canon = priv->canonicalize(target.c_str(), &xsink2);
        if (xsink2 || is_descriptor_alias(canon)) {
            xsink2.clear();
            qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, "Access to '%s' denied: the file it refers to "
                "cannot be resolved", qore_msg_path(path).c_str());
            return false;
        }
    }

    // whether the file is on procfs: the object that the name reaches answers, or for a name that reaches nothing, the
    // file system that the path would be in
    int procfs = -1;
    bool procfs_known = false;
#ifdef O_PATH
    // the object that the name reaches must be the one at its canonical path: a name through a procfs link (ex:
    // /proc/self/fd/N) reaches the object of the link, whatever a file at the path that the link shows is (ex: a file
    // named "/x (deleted)" made for the link of a removed file "/x"); O_PATH opens the object without opening the file
    // (no side effect), and a name that reaches nothing is not checked here (qore#7498); with any other error, it is
    // not known what the name reaches
    {
        int pfd;
        do {
            pfd = qore_move_internal_descriptor(open(path, O_PATH | O_CLOEXEC));
        } while (pfd < 0 && errno == EINTR);
        if (pfd < 0 && errno != ENOENT && errno != ENOTDIR) {
            int err = errno;
            ExceptionSink sink;
            sink.raiseException("SANDBOX-PATH-ERROR", "cannot check path '%s': %s", qore_msg_path(path).c_str(),
                strerror(err));
            bool rv = path_error(canon, q_procfs_path(canon), err, sink);
            sink.clear();
            return rv;
        }
        if (pfd >= 0) {
            ON_BLOCK_EXIT(close, pfd);
            struct stat obuf, cbuf;
            if (fstat(pfd, &obuf) || stat(canon.c_str(), &cbuf) || obuf.st_dev != cbuf.st_dev
                    || obuf.st_ino != cbuf.st_ino) {
                qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                    "Access to '%s' denied: the file it refers to "
                    "cannot be identified by a path, so the security policy cannot be applied to it",
                    qore_msg_path(path).c_str());
                return false;
            }
            procfs = q_procfs_fd(pfd);
            procfs_known = true;
        }
    }
#elif !defined(_Q_WINDOWS)
    // a name that the system does not take (ex: too long as a whole) is refused with the system's error; a name that
    // reaches nothing is not checked here
    {
        struct stat sbuf;
        if (stat(path, &sbuf) && errno != ENOENT && errno != ENOTDIR) {
            int err = errno;
            ExceptionSink sink;
            sink.raiseException("SANDBOX-PATH-ERROR", "cannot check path '%s': %s", qore_msg_path(path).c_str(),
                strerror(err));
            bool rv = path_error(canon, q_procfs_path(canon), err, sink);
            sink.clear();
            return rv;
        }
    }
#endif

    // decided in the read, raised after it (see QoreSandboxRulesRead)
    if (!procfs_known) {
        procfs = q_procfs_path(canon);
    }
#ifdef DEBUG
    procfs = qore_dbg_procfs_answer(procfs, true);
#endif
    std::string root;
    QoreFilesystemRules::Decision decision = priv->read()->checkRules(canon, mode, procfs, root);
    return QoreFilesystemRules::applyDecision(decision, procfs, root, path, mode, xsink);
}

bool QoreSandboxComposition::checkCanonicalAccess(QoreFilesystemSecurityManager& fs, const char* canon,
        const char* path, int mode, int procfs, ExceptionSink* xsink) {
    if (fs.priv->composition) {
        unsigned checked = 0;
        for (auto* manager : fs.priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            if (!checkCanonicalAccess(manager->filesystem(), canon, path, mode, procfs, xsink)) {
                return false;
            }
        }
        return true;
    }
    std::string root;
    QoreFilesystemRules::Decision decision = fs.priv->read()->checkRules(canon, mode, procfs, root);
    return QoreFilesystemRules::applyDecision(decision, procfs, root, path, mode, xsink);
}

QoreHashNode* QoreFilesystemSecurityManager::getConfiguration(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> config(new QoreHashNode(hashdeclFilesystemSecurityConfigInfo, xsink), xsink);

    // one set of rules: a change made meanwhile is reported entirely or not at all (qore#8727); the report is built
    // from a copy, after the read (see QoreSandboxRulesRead)
    const QoreFilesystemRules rules = priv->read().copy();

    // Sandbox root
    if (!rules.sandbox_root.empty()) {
        config->setKeyValue("sandbox_root", new QoreStringNode(rules.sandbox_root.c_str()), xsink);
    }

    // Default policy
    config->setKeyValue("default_policy",
        new QoreStringNode(rules.default_allow ? "allow" : "deny"), xsink);

    // Allowed paths
    ReferenceHolder<QoreListNode> allowed(new QoreListNode(hashdeclFilesystemPathInfo->getTypeInfo()), xsink);
    for (const auto& rule : rules.allowed_paths) {
        ReferenceHolder<QoreHashNode> entry(new QoreHashNode(hashdeclFilesystemPathInfo, xsink), xsink);
        entry->setKeyValue("path", new QoreStringNode(rule.path.c_str()), xsink);
        entry->setKeyValue("mode", rule.mode, xsink);
        allowed->push(entry.release(), xsink);
    }
    config->setKeyValue("allowed_paths", allowed.release(), xsink);

    // Denied paths
    ReferenceHolder<QoreListNode> denied(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& path : rules.denied_paths) {
        denied->push(new QoreStringNode(path.c_str()), xsink);
    }
    config->setKeyValue("denied_paths", denied.release(), xsink);

    return config.release();
}

QoreFilesystemSecurityManager* QoreFilesystemSecurityManager::copy() const {
    std::unique_ptr<QoreFilesystemSecurityManager> result(new QoreFilesystemSecurityManager);
    result->copyFrom(*this);
    return result.release();
}

void QoreFilesystemSecurityManager::reset() {
    priv->change([](QoreFilesystemRules& rules) -> int {
        rules = QoreFilesystemRules();
        return 0;
    });
}

void QoreFilesystemSecurityManager::copyFrom(const QoreFilesystemSecurityManager& other) {
    // the composition of a manager is only set before it is shared (see qore_fs_security_private::composition)
    priv->composition = other.priv->composition;
    // copied before the change: the copy of the rules of this manager in the change must not read those of the other
    // under the lock of this one
    QoreFilesystemRules copy = other.priv->read().copy();
    priv->change([&copy](QoreFilesystemRules& rules) -> int {
        rules = std::move(copy);
        return 0;
    });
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

//! the rules of a network policy (see qore_net_security_private); never changed once published (qore#8727)
struct QoreNetworkRules : public QoreSandboxRulesBase {
    std::vector<std::string> allowed_hosts;
    std::vector<CIDRRange> allowed_ranges;
    std::vector<CIDRRange> denied_ranges;
    std::vector<PortRange> allowed_ports;
    bool default_allow = false;
    //! the default policy for binds (qore#9158): 0 = not set, 1 = allow, 2 = deny
    uint8_t bind_policy = 0;
    //! set by blockPrivateNetworks(): an IPv6 address outside the global unicast range 2000::/3 that embeds no IPv4
    //! address is denied (issue #6858)
    bool block_non_global_ipv6 = false;
    //! the grants of the network fixture leases of the policy (qore#8854): each allows connections to one address,
    //! port and protocol while its lease is active (QoreNetworkLeaseState::isActive()), whatever the other rules say;
    //! the state is shared with the copies of the manager and with the lease object, so a revocation applies to all
    std::vector<std::shared_ptr<const QoreNetworkLeaseState>> leases;

    //! Returns true if the policy holds a lease grant, active or not, so that a check without one can skip the lease
    //! path (qore#8854)
    bool hasLeases() const {
        readCheck();
        return !leases.empty();
    }

    //! Returns true if an active lease allows a connection to the (normalized) address and port with the protocol
    bool leaseAllows(const struct sockaddr* addr, int port, int proto) const {
        readCheck();
        for (const auto& lease : leases) {
            if (lease->allows(addr, port, proto)) {
                return true;
            }
        }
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
            c = static_cast<char>(qore_ascii_tolower(c));
        }
        return host;
    }

    // Check if host pattern matches hostname
    static bool hostMatches(const std::string& pattern, const char* hostname) {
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
        readCheck();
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

    // Returns true if the address is in an allowed range
    bool inAllowedRange(const struct sockaddr* addr) const {
        readCheck();
        for (const auto& range : allowed_ranges) {
            if (range.matches(addr)) {
                return true;
            }
        }
        return false;
    }

    //! Returns true if the denied ranges or the rules of blockPrivateNetworks() deny the address
    /** @param orig the address as given
        @param addr the address that the rules apply to (see normalizeAddr()); a denied range that contains either
        denies it, so a range that the host denies on an IPv6 translation prefix still applies (issue #6858)
    */
    bool isDeniedAny(const struct sockaddr* orig, const struct sockaddr* addr) const {
        readCheck();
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
        readCheck();
        return inAllowedRange(addr) || (orig != addr && inAllowedRange(orig));
    }

    // Check if address is in denied ranges
    bool isDenied(const struct sockaddr* addr) const {
        readCheck();
        for (const auto& range : denied_ranges) {
            if (range.matches(addr)) {
                return true;
            }
        }
        return false;
    }

    // Check if port is allowed
    bool isPortAllowed(int port, int proto) const {
        readCheck();
        if (allowed_ports.empty()) return true;  // No port restrictions

        for (const auto& range : allowed_ports) {
            if (range.matches(port, proto)) {
                return true;
            }
        }
        return false;
    }

    //! the default policy
    bool defaultAllow() const {
        readCheck();
        return default_allow;
    }

    //! true if the policy has allowed address ranges
    bool hasAllowedRanges() const {
        readCheck();
        return !allowed_ranges.empty();
    }

    //! true if the policy has a denied range or denies the non-global IPv6 addresses
    bool hasDeniedRanges() const {
        readCheck();
        return !denied_ranges.empty() || block_non_global_ipv6;
    }

    //! the default policy for binds: 0 = not set, 1 = allow, 2 = deny
    uint8_t bindPolicy() const {
        readCheck();
        return bind_policy;
    }

    //! true if the policy restricts any access
    bool isRestricting() const {
        readCheck();
        // allowed host patterns alone are not a restriction: with the default policy "allow" they restrict nothing,
        // and with "deny" the default policy counts; the bind policy is not part of it, as it says nothing about
        // outgoing connections (QoreSandboxManager::networkRestricts() counts it; qore#9158)
        return !default_allow || !allowed_ranges.empty() || !denied_ranges.empty() || !allowed_ports.empty();
    }
};

struct qore_net_security_private {
    //! the members of a composition, or none: set only before the manager is shared (QoreSandboxComposition::combine(),
    //! QoreSandboxManager::copy()), and never changed afterwards
    std::shared_ptr<const QoreSandboxMembers> composition;
    //! the current rules of the policy, which checks read without a lock; a change replaces them (qore#8727)
    QoreSandboxRulesSlot<QoreNetworkRules> rules;
    //! the enforcement level of the sandbox manager that owns the rules, or null for rules of their own: the level
    //! decides what a bind policy that was not set means, so a bind check that does not name the kind of bind asks it
    //! (qore#9158); a member of the owner, so it lives as long as the rules do
    const std::atomic<int>* owner_level = nullptr;

    //! returns the current rules for a read
    QoreSandboxRulesRead<QoreNetworkRules> read() {
        return rules.read();
    }

    //! changes the rules (see QoreSandboxRulesSlot::change())
    template <typename F>
    int change(F&& f) {
        return rules.change(std::forward<F>(f));
    }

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

    // Returns the address that network fixture leases are compared with (qore#8854): an IPv4-mapped IPv6 address
    // (::ffff:a.b.c.d) is the IPv4 address, which a socket of either family reaches; every other address is compared as
    // it is given: the other forms that embed an IPv4 address (see embeddedIPv4Offset()) are routed to other hosts
    // than the one that they carry, so a lease of an address never allows them
    static const struct sockaddr* leaseAddr(const struct sockaddr* addr, struct sockaddr_storage& storage) {
        if (addr->sa_family == AF_INET6) {
            const struct sockaddr_in6* sin6 = reinterpret_cast<const struct sockaddr_in6*>(addr);
            if (IN6_IS_ADDR_V4MAPPED(&sin6->sin6_addr)) {
                in_port_t port = sin6->sin6_port;
                struct in_addr v4;
                memcpy(&v4, &sin6->sin6_addr.s6_addr[12], sizeof(v4));
                storage = {};
                struct sockaddr_in* sin = reinterpret_cast<struct sockaddr_in*>(&storage);
                sin->sin_family = AF_INET;
                sin->sin_port = port;
                sin->sin_addr = v4;
                return reinterpret_cast<const struct sockaddr*>(&storage);
            }
        }
        return addr;
    }

    // Parses a numeric IPv4 or IPv6 address (the forms of inet_pton(): no IPv6 zone, no brackets, no shortened IPv4
    // form) into \a out, with port 0; returns false, leaving \a out cleared, if the string is not one (qore#8854)
    static bool parseNumericAddr(const char* str, struct sockaddr_storage& out) {
        out = {};
        if (inet_pton(AF_INET, str, &reinterpret_cast<struct sockaddr_in*>(&out)->sin_addr) == 1) {
            out.ss_family = AF_INET;
            return true;
        }
        if (inet_pton(AF_INET6, str, &reinterpret_cast<struct sockaddr_in6*>(&out)->sin6_addr) == 1) {
            out.ss_family = AF_INET6;
            return true;
        }
        out = {};
        return false;
    }

    // Returns true if an IPv6 address cannot be the address of a network fixture lease (qore#8854): it carries an IPv4
    // address that it is routed to, other than an IPv4-mapped address (see embeddedIPv4Offset()), or it is a
    // link-local or site-local unicast address, whose zone a lease cannot name
    static bool leaseRefusesAddr(const struct in6_addr& a) {
        if (IN6_IS_ADDR_V4MAPPED(&a)) {
            return false;
        }
        bool xor_bits;
        return embeddedIPv4Offset(a, xor_bits) >= 0 || IN6_IS_ADDR_LINKLOCAL(&a) || IN6_IS_ADDR_SITELOCAL(&a);
    }

    // Returns true if the address of a network fixture lease (as leaseAddr() gives it) names no single host: a
    // multicast or the IPv4 broadcast address (qore#8854)
    static bool leaseAddrIsGroup(const struct sockaddr* addr) {
        if (addr->sa_family == AF_INET) {
            uint32_t a = ntohl(reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr.s_addr);
            return IN_MULTICAST(a) || a == INADDR_BROADCAST;
        }
        return IN6_IS_ADDR_MULTICAST(&reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr);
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

    //! Returns true if the address is a wildcard address (0.0.0.0 or ::): a bind to it binds every interface
    /** The address is the one that normalizeAddr() returned, which turns an IPv4-mapped address into an IPv4 one, so
        ::ffff:0.0.0.0 arrives as 0.0.0.0
    */
    static bool isWildcard(const struct sockaddr* addr) {
        if (addr->sa_family == AF_INET) {
            return !reinterpret_cast<const struct sockaddr_in*>(addr)->sin_addr.s_addr;
        }
        if (addr->sa_family == AF_INET6) {
            return IN6_IS_ADDR_UNSPECIFIED(&reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_addr);
        }
        return false;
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

    //! Returns the destination of a connection for the message of a denial: as the caller named it
    /** A host name, or a form of an address that only the resolver reads, is given as it was written: the address that
        it stands for is not known to the caller.  An address given as such is described with describeAddr()
    */
    std::string describeDestination(const char* hostname, const struct sockaddr* orig, const struct sockaddr* addr)
            const {
        struct sockaddr_storage numeric;
        if (!hostname || orig->sa_family == AF_UNIX || parseNumericAddr(hostname, numeric)) {
            return describeAddr(orig, addr);
        }
        return "'" + qore_msg_text(hostname) + "'";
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
            // the path is shown valid in the default encoding (qore#9064)
            return std::string("UNIX socket ") + qore_msg_path(std::string(sun->sun_path,
                strnlen(sun->sun_path, sizeof(sun->sun_path))).c_str());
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
    return priv->change([pattern](QoreNetworkRules& rules) -> int {
        rules.allowed_hosts.push_back(pattern);
        return 0;
    });
}

int QoreNetworkSecurityManager::addAllowedIPRange(const char* cidr, ExceptionSink* xsink) {
    CIDRRange range;
    if (!priv->parseCIDR(cidr, range, xsink)) {
        return -1;
    }
    return priv->change([&range](QoreNetworkRules& rules) -> int {
        rules.allowed_ranges.push_back(range);
        return 0;
    });
}

int QoreNetworkSecurityManager::addDeniedIPRange(const char* cidr, ExceptionSink* xsink) {
    CIDRRange range;
    if (!priv->parseCIDR(cidr, range, xsink)) {
        return -1;
    }
    return priv->change([&range](QoreNetworkRules& rules) -> int {
        rules.denied_ranges.push_back(range);
        return 0;
    });
}

void QoreNetworkSecurityManager::addAllowedPort(int port, int proto) {
    priv->change([port, proto](QoreNetworkRules& rules) -> int {
        rules.allowed_ports.push_back({port, port, proto});
        return 0;
    });
}

void QoreNetworkSecurityManager::addAllowedPortRange(int low, int high, int proto) {
    priv->change([low, high, proto](QoreNetworkRules& rules) -> int {
        rules.allowed_ports.push_back({low, high, proto});
        return 0;
    });
}

void QoreNetworkSecurityManager::blockPrivateNetworks() {
    ExceptionSink xsink;
    // the ranges are added in one change, so that a check sees all of them or none (qore#8727)
    std::vector<CIDRRange> ranges;
    auto deny = [&](const char* cidr, ExceptionSink* xs) {
        CIDRRange range;
        if (priv->parseCIDR(cidr, range, xs)) {
            ranges.push_back(range);
        }
    };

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
        deny(range, &xsink);
    }
    deny("10.0.0.0/8", &xsink);       // RFC 1918
    deny("100.64.0.0/10", &xsink);    // shared address space (carrier-grade NAT)
    deny("127.0.0.0/8", &xsink);      // loopback
    deny("169.254.0.0/16", &xsink);   // link-local (includes cloud metadata)
    deny("172.16.0.0/12", &xsink);    // RFC 1918
    deny("192.0.0.0/24", &xsink);     // IETF protocol assignments
    deny("192.0.2.0/24", &xsink);     // documentation
    deny("192.88.99.0/24", &xsink);   // 6to4 relay anycast (deprecated)
    deny("192.168.0.0/16", &xsink);   // RFC 1918
    deny("198.18.0.0/15", &xsink);    // benchmarking
    deny("198.51.100.0/24", &xsink);  // documentation
    deny("203.0.113.0/24", &xsink);   // documentation
    deny("224.0.0.0/4", &xsink);      // multicast
    deny("240.0.0.0/4", &xsink);      // reserved, including the limited broadcast address

    // every IPv6 range that is not a public unicast destination; the addresses that embed an IPv4 address are judged
    // by it (see normalizeAddr())
    // the unspecified address :: is judged as the loopback address for a connection, as 0.0.0.0 is
    deny("::1/128", &xsink);          // loopback
    deny("64:ff9b:1::/48", &xsink);   // local-use IPv4/IPv6 translation
    deny("100::/64", &xsink);         // discard-only
    // IETF protocol assignments (2001::/23) but Teredo (2001::/32), which is judged by the IPv4 address it embeds
    deny("2001:1::/32", &xsink);
    deny("2001:2::/31", &xsink);
    deny("2001:4::/30", &xsink);
    deny("2001:8::/29", &xsink);
    deny("2001:10::/28", &xsink);
    deny("2001:20::/27", &xsink);
    deny("2001:40::/26", &xsink);
    deny("2001:80::/25", &xsink);
    deny("2001:100::/24", &xsink);
    deny("2001:db8::/32", &xsink);    // documentation
    deny("3fff::/20", &xsink);        // documentation
    deny("fc00::/7", &xsink);         // unique local
    deny("fe80::/10", &xsink);        // link-local
    deny("fec0::/10", &xsink);        // site-local (deprecated)
    deny("ff00::/8", &xsink);         // multicast
    // and every other address outside the global unicast range 2000::/3 that embeds no IPv4 address (see
    // isDeniedAny())
    assert(!xsink);  // These should never fail
    priv->change([&ranges](QoreNetworkRules& rules) -> int {
        rules.denied_ranges.insert(rules.denied_ranges.end(), ranges.begin(), ranges.end());
        rules.block_non_global_ipv6 = true;
        return 0;
    });
}

void QoreNetworkSecurityManager::blockLocalhost() {
    ExceptionSink xsink;
    // both ranges in one change (qore#8727)
    std::vector<CIDRRange> ranges;
    auto deny = [&](const char* cidr, ExceptionSink* xs) {
        CIDRRange range;
        if (priv->parseCIDR(cidr, range, xs)) {
            ranges.push_back(range);
        }
    };
    deny("127.0.0.0/8", &xsink);
    deny("::1/128", &xsink);
    assert(!xsink);
    priv->change([&ranges](QoreNetworkRules& rules) -> int {
        rules.denied_ranges.insert(rules.denied_ranges.end(), ranges.begin(), ranges.end());
        return 0;
    });
}

void QoreNetworkSecurityManager::allowHTTPSOnly() {
    addAllowedPort(443, QSEC_NET_TCP);
}

bool qore_network_security_manager_ops::allowsPortImpl(QoreNetworkSecurityManager* b, int port, int proto) {
    return b->priv->read()->isPortAllowed(port, proto);
}

// ---- network fixture leases (qore#8854) ----
#ifdef DEBUG
//! the offset of the lease clock (debug builds: dbg_sandbox_network_lease_clock_advance())
static std::atomic<int64_t> qore_sandbox_network_lease_clock_offset{0};

int64_t qore_dbg_sandbox_network_lease_clock_advance(int64_t us) {
    return qore_sandbox_network_lease_clock_offset.fetch_add(us, std::memory_order_relaxed) + us;
}
#endif

int64_t qore_sandbox_network_lease_now_us() {
    int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
#ifdef DEBUG
    now += qore_sandbox_network_lease_clock_offset.load(std::memory_order_relaxed);
#endif
    return now;
}

bool QoreNetworkLeaseState::allows(const struct sockaddr* a, int p, int pr) const {
    // the one protocol of the lease: a check for several protocols at once is not for this lease
    if (p != port || pr != proto || a->sa_family != addr.ss_family) {
        return false;
    }
    if (a->sa_family == AF_INET) {
        if (memcmp(&reinterpret_cast<const struct sockaddr_in*>(a)->sin_addr,
                &reinterpret_cast<const struct sockaddr_in*>(&addr)->sin_addr, sizeof(struct in_addr))) {
            return false;
        }
    } else if (a->sa_family == AF_INET6) {
        if (memcmp(&reinterpret_cast<const struct sockaddr_in6*>(a)->sin6_addr,
                &reinterpret_cast<const struct sockaddr_in6*>(&addr)->sin6_addr, sizeof(struct in6_addr))) {
            return false;
        }
    } else {
        return false;
    }
    // checked last: it reads the clock
    return isActive();
}

int qore_network_security_manager_ops::addLeaseImpl(QoreNetworkSecurityManager* b,
        std::shared_ptr<const QoreNetworkLeaseState> state, ExceptionSink* xsink) {
    // Qore code never holds a composition (Program::getSandboxManager() returns a Program's own manager); refused
    // for the C++ callers all the same, as a composition has no rules of its own to hold the grant
    if (b->priv->composition) {
        xsink->raiseException("SANDBOX-ERROR", "SandboxManager::leaseNetworkFixture(): a composition of sandbox "
            "managers holds no network rules of its own; grant the lease on the member manager that governs the code");
        return -1;
    }
    return b->priv->change([&state](QoreNetworkRules& rules) -> int {
        // the grants of ended leases are dropped: those that a copy of the manager was made with, and those whose
        // removal could not be allocated
        rules.leases.erase(std::remove_if(rules.leases.begin(), rules.leases.end(),
            [](const std::shared_ptr<const QoreNetworkLeaseState>& l) { return !l->isActive(); }),
            rules.leases.end());
        rules.leases.push_back(state);
        return 0;
    });
}

void qore_network_security_manager_ops::removeLeaseImpl(QoreNetworkSecurityManager* b,
        const QoreNetworkLeaseState* state) {
    b->priv->change([state](QoreNetworkRules& rules) -> int {
        auto i = std::find_if(rules.leases.begin(), rules.leases.end(),
            [state](const std::shared_ptr<const QoreNetworkLeaseState>& l) { return l.get() == state; });
        if (i == rules.leases.end()) {
            // not held: nothing to publish
            return -1;
        }
        rules.leases.erase(i);
        return 0;
    });
}

//! Revokes the leases among \a leases that \a b granted; returns the number of them that were active
/** The grants of the leases of another manager, which a copy of it shares, are left to that manager
*/
static int64 qore_revoke_own_leases(const QoreNetworkSecurityManager* b,
        const std::vector<std::shared_ptr<const QoreNetworkLeaseState>>& leases) {
    int64 count = 0;
    for (const auto& lease : leases) {
        if (lease->owner != b) {
            continue;
        }
        // only an active lease is counted: an expired one ends nothing
        bool active = lease->isActive();
        if (lease->revoke() && active) {
            ++count;
        }
    }
    return count;
}

int64 qore_network_security_manager_ops::revokeLeasesImpl(QoreNetworkSecurityManager* b) {
    int64 count = 0;
    // revoked first, in a read, so that they end even if the change below cannot be made
    {
        auto rules = b->priv->read();
        rules->readCheck();
        if (rules->leases.empty()) {
            // nothing to revoke or drop: a lease granted after the read is granted after this call
            return 0;
        }
        count += qore_revoke_own_leases(b, rules->leases);
    }
    try {
        b->priv->change([b, &count](QoreNetworkRules& rules) -> int {
            if (rules.leases.empty()) {
                return -1;
            }
            // also the leases granted since the read; the grants of the leases of another manager are dropped: this
            // manager no longer honors them
            count += qore_revoke_own_leases(b, rules.leases);
            rules.leases.clear();
            return 0;
        });
    } catch (std::bad_alloc&) {
        // the grants stay in the rules, so they are all revoked here, with a read, which allocates nothing: also a
        // lease granted after the read above, and the leases of the manager that this one was copied from, which
        // this manager would otherwise go on honoring; only its own are counted
        auto rules = b->priv->read();
        rules->readCheck();
        count += qore_revoke_own_leases(b, rules->leases);
        for (const auto& lease : rules->leases) {
            lease->revoke();
        }
    }
    return count;
}

int qore_sandbox_network_lease_check_caller(const char* what, ExceptionSink* xsink) {
    if (!qore_calling_code_is_untrusted()) {
        return 0;
    }
    xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code, or code whose functional domains are "
        "restricted, cannot create, inspect or use a network fixture lease", what);
    return -1;
}

bool QoreSandboxNetworkLease::revoke() {
    if (!state->revoke()) {
        // revoked before, by this object or by its manager, which removed the grant then
        return false;
    }
    try {
        qore_network_security_manager_ops(sm->network()).removeLease(state.get());
    } catch (std::bad_alloc&) {
        // the grant stays in the rules, revoked: inert, and dropped when the next lease is granted
    }
    return true;
}

QoreSandboxNetworkLease::~QoreSandboxNetworkLease() {
    // revoked by deref() before; this only makes sure, without the manager, which may be gone
    state->revoke();
}

void QoreSandboxNetworkLease::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        revoke();
        sm->deref(xsink);
        delete this;
    }
}

void QoreSandboxNetworkLease::deref() {
    if (ROdereference()) {
        revoke();
        sm->deref();
        delete this;
    }
}

QoreObject* qore_sandbox_grant_network_lease(const QoreObject* receiver, QoreSandboxManager* sm,
        const QoreHashNode* fixture, int64 timeout_ms, ExceptionSink* xsink) {
    static const char* what = "SandboxManager::leaseNetworkFixture()";
    if (qore_sandbox_network_lease_check_caller(what, xsink)) {
        return nullptr;
    }
    // every member of the fixture must be given (qorus#1741)
    QoreValue address = fixture->getKeyValue("address");
    QoreValue port = fixture->getKeyValue("port");
    QoreValue proto = fixture->getKeyValue("proto");
    if (address.getType() != NT_STRING || port.getType() != NT_INT || proto.getType() != NT_INT) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the fixture must give its address, port and proto", what);
        return nullptr;
    }
    int64 port_value = port.getAsBigInt();
    if (port_value < 1 || port_value > 65535) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the port of the fixture (" QLLD ") is not in the range 1 - 65535",
            what, port_value);
        return nullptr;
    }
    int64 proto_value = proto.getAsBigInt();
    if (proto_value != QSEC_NET_TCP && proto_value != QSEC_NET_UDP) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the proto of the fixture (" QLLD ") must be QSEC_NET_TCP or "
            "QSEC_NET_UDP: a lease allows one protocol", what, proto_value);
        return nullptr;
    }
    if (timeout_ms <= 0) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the timeout of a lease must be positive (got " QLLD " ms): a "
            "lease always expires", what, timeout_ms);
        return nullptr;
    }
    // a numeric IPv4 or IPv6 address, normalized as the addresses of connections are
    QoreStringValueHelper str(address);
    if (strlen(str->c_str()) != str->strlen()) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the address of the fixture contains a NUL character", what);
        return nullptr;
    }
    struct sockaddr_storage parsed;
    if (!qore_net_security_private::parseNumericAddr(str->c_str(), parsed)) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the address of the fixture ('%s') is not a numeric IPv4 or IPv6 "
            "address", what, str->c_str());
        return nullptr;
    }
    std::shared_ptr<QoreNetworkLeaseState> state;
    try {
        state = std::make_shared<QoreNetworkLeaseState>();
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return nullptr;
    }
    const struct sockaddr* norm = qore_net_security_private::leaseAddr(
        reinterpret_cast<const struct sockaddr*>(&parsed), state->addr);
    if (norm != reinterpret_cast<const struct sockaddr*>(&state->addr)) {
        memcpy(&state->addr, &parsed, sizeof(parsed));
    }
    if (state->addr.ss_family == AF_INET6 && qore_net_security_private::leaseRefusesAddr(
            reinterpret_cast<const struct sockaddr_in6*>(&state->addr)->sin6_addr)) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the address of the fixture ('%s') is an IPv6 address whose "
            "zone a lease cannot name (link-local or site-local), or an IPv6 address that carries an IPv4 address "
            "that it is routed to (IPv4-compatible, NAT64, 6to4 or Teredo): give the global address of the host",
            what, str->c_str());
        return nullptr;
    }
    if (qore_net_security_private::leaseAddrIsGroup(reinterpret_cast<const struct sockaddr*>(&state->addr))) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the address of the fixture ('%s') is a multicast or broadcast "
            "address, which names no single host", what, str->c_str());
        return nullptr;
    }
    if ((state->addr.ss_family == AF_INET
            && reinterpret_cast<const struct sockaddr_in*>(&state->addr)->sin_addr.s_addr == htonl(INADDR_ANY))
        || (state->addr.ss_family == AF_INET6
            && IN6_IS_ADDR_UNSPECIFIED(&reinterpret_cast<const struct sockaddr_in6*>(&state->addr)->sin6_addr))) {
        xsink->raiseException("SANDBOX-ERROR", "%s: the address of the fixture ('%s') is the unspecified address, "
            "which names no host", what, str->c_str());
        return nullptr;
    }
    state->port = (int)port_value;
    state->proto = (int)proto_value;
    state->process = QoreProcessIdentity::current();
    state->owner = &sm->network();
    int64_t now = qore_sandbox_network_lease_now_us();
    state->deadline_us = timeout_ms > (INT64_MAX - now) / 1000 ? INT64_MAX : now + timeout_ms * 1000;

    try {
        if (qore_network_security_manager_ops(sm->network()).addLease(state, xsink)) {
            return nullptr;
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return nullptr;
    }
    // the lease object owns the lease from here; if it cannot be created, the lease is revoked
    QoreSandboxNetworkLease* lease = nullptr;
    try {
        sm->ref();
        lease = new QoreSandboxNetworkLease(sm, state);
    } catch (std::bad_alloc&) {
        sm->deref(xsink);
        state->revoke();
        try {
            qore_network_security_manager_ops(sm->network()).removeLease(state.get());
        } catch (std::bad_alloc&) {
        }
        xsink->outOfMemory();
        return nullptr;
    }
    try {
        return qore_new_caller_object(receiver, QC_SANDBOXNETWORKLEASE, getProgram(), lease);
    } catch (std::bad_alloc&) {
        // revokes the lease and releases the manager
        lease->deref(xsink);
        xsink->outOfMemory();
        return nullptr;
    }
}
// ---- end of network fixture leases ----

void QoreNetworkSecurityManager::setDefaultPolicy(bool allow) {
    priv->change([allow](QoreNetworkRules& rules) -> int {
        rules.default_allow = allow;
        return 0;
    });
}

bool QoreNetworkSecurityManager::getDefaultPolicy() const {
    return priv->read()->defaultAllow();
}

void QoreNetworkSecurityManager::setBindDefaultPolicy(bool allow) {
    priv->change([allow](QoreNetworkRules& rules) -> int {
        rules.bind_policy = allow ? 1 : 2;
        return 0;
    });
}

bool QoreNetworkSecurityManager::getBindDefaultPolicy() const {
    auto rules = priv->read();
    uint8_t policy = rules->bindPolicy();
    return policy ? policy == 1 : rules->defaultAllow();
}

bool QoreNetworkSecurityManager::isBindDefaultPolicySet() const {
    return priv->read()->bindPolicy() != 0;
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
    return priv->read()->isRestricting();
}

//! the decisions of a network check, made in a read of the rules and raised after it (qore#8727)
enum class QoreNetDecision {
    Allowed,
    //! the address is in a denied range
    DeniedRange,
    //! the port is not allowed
    DeniedPort,
    //! the address is not in an allowed range
    NotAllowed,
    //! the default policy denies the access
    DefaultDeny,
};

//! the lease path of QoreNetworkSecurityManager::checkConnect() (qore#8854): returns true if an active network fixture
//! lease of the rules allows a connection to the address as given (compared as leaseAddr() gives it)
/** Called only for rules that hold a lease (QoreNetworkRules::hasLeases()), in the read of the check.  It is kept out of
    line and cold so that a check of rules without a lease, the usual case, keeps the code that it had before leases:
    with this path in its body, the compiler no longer inlined the rest of the check into it
*/
static __attribute__((noinline, cold)) bool qore_net_lease_allows_connect(const QoreNetworkRules* rules,
        const struct sockaddr* orig, int port, int proto) {
    struct sockaddr_storage lease_storage;
    return rules->leaseAllows(qore_net_security_private::leaseAddr(orig, lease_storage), port, proto);
}

//! the lease path of QoreNetworkSecurityManager::checkHostname() (qore#8854): returns true if the host is a numeric
//! address that an active network fixture lease of the rules allows a connection to
/** Called only for rules that hold a lease (QoreNetworkRules::hasLeases()), in the read of the check (inet_pton() does
    not allocate); out of line and cold as qore_net_lease_allows_connect()
*/
static __attribute__((noinline, cold)) bool qore_net_lease_allows_host(const QoreNetworkRules* rules,
        const char* hostname, int port, int proto) {
    struct sockaddr_storage numeric;
    if (!qore_net_security_private::parseNumericAddr(hostname, numeric)) {
        return false;
    }
    struct sockaddr_storage lease_storage;
    return rules->leaseAllows(qore_net_security_private::leaseAddr(reinterpret_cast<const struct sockaddr*>(&numeric),
        lease_storage), port, proto);
}

//! raises the exception of a network decision other than QoreNetDecision::Allowed
/** @param what the start of the message: \c "Connection to" or \c "Binding to"
    @param desc the description of the address (not used for QoreNetDecision::DeniedPort)

    @return true if the access is allowed
*/
static bool qore_net_apply_decision(QoreNetDecision decision, const char* what, const std::string& desc, int port,
        ExceptionSink* xsink) {
    switch (decision) {
        case QoreNetDecision::Allowed:
            return true;

        case QoreNetDecision::DeniedRange:
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "%s %s denied by security policy (private/blocked network)",
                what, desc.c_str());
            break;

        case QoreNetDecision::DeniedPort:
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "%s port %d denied by security policy", what, port);
            break;

        case QoreNetDecision::NotAllowed:
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "%s %s denied by security policy (not in allowed list)",
                what, desc.c_str());
            break;

        case QoreNetDecision::DefaultDeny:
            qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                "%s %s denied by security policy (default deny)", what,
                desc.c_str());
            break;
    }
    return false;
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
    int port = priv->getPort(addr);

    // one set of rules for the whole check: a change made meanwhile applies to the next check (qore#8727); decided
    // in the read, raised after it (see QoreSandboxRulesRead)
    // the leases are compared only when the rules hold one, out of line (see qore_net_lease_allows_connect()), and a
    // lease that allows the connection returns at once (an allowed check raises nothing), so that a check without a
    // lease keeps the code that it had before leases
    QoreNetDecision decision;
    {
        auto rules = priv->read();
        if (rules->hasLeases() && qore_net_lease_allows_connect(rules.operator->(), orig, port, proto)) [[unlikely]] {
            // an active network fixture lease allows its one address, port and protocol, and nothing else (qore#8854)
            return true;
        }
        if (rules->isDeniedAny(orig, addr)) {
            // denied ranges always take precedence, also over an allowed host name
            decision = QoreNetDecision::DeniedRange;
        } else if (port > 0 && !rules->isPortAllowed(port, proto)) {
            decision = QoreNetDecision::DeniedPort;
        } else if (rules->isHostAllowed(hostname)) {
            // an allowed host name allows the connection
            decision = QoreNetDecision::Allowed;
        } else if (rules->hasAllowedRanges()) {
            decision = rules->inAllowedRangeAny(orig, addr) ? QoreNetDecision::Allowed : QoreNetDecision::NotAllowed;
        } else {
            decision = rules->defaultAllow() ? QoreNetDecision::Allowed : QoreNetDecision::DefaultDeny;
        }
    }
    // the destination is described only for a denial whose message names it, as an allowed check is on the path of
    // every connection
    if (decision == QoreNetDecision::Allowed) {
        return true;
    }
    return qore_net_apply_decision(decision, "Connection to", decision == QoreNetDecision::DeniedPort
        ? std::string() : priv->describeDestination(hostname, orig, addr), port, xsink);
}

bool QoreNetworkSecurityManager::checkBind(const struct sockaddr* addr, socklen_t len,
                                            int proto, ExceptionSink* xsink) {
    // the kind of bind is the owner's: a manager of the enforcement level QSEL_TENANT_ISOLATION denies a bind when no
    // bind policy was set, whoever asks (a binary module calls this overload; qore#9158); rules without an owner
    // follow the rules of connections
    // (a composition has no level of its own that decides: each member applies its own level with the kind that is
    // named here)
    const std::atomic<int>* level = priv->composition ? nullptr : priv->owner_level;
    return checkBind(addr, len, proto, level && level->load(std::memory_order_acquire) == QSEL_TENANT_ISOLATION
        ? BK_LISTENER_TENANT : BK_LISTENER, xsink);
}

bool QoreNetworkSecurityManager::checkBind(const struct sockaddr* addr, socklen_t len,
                                            int proto, BindKind kind, ExceptionSink* xsink) {
    if (priv->composition) {
        unsigned checked = 0;
        for (auto* manager : priv->composition->managers) {
            if (!(checked++ % 100) && qore_check_cancel(xsink, "sandbox policy intersection")) {
                return false;
            }
            // each member applies its own enforcement level and the kind that the caller named: the stricter of the
            // two decides, as for a single manager (qore#9158)
            if (!manager->network().checkBind(addr, len, proto, kind, xsink)) {
                return false;
            }
        }
        return true;
    }
    struct sockaddr_storage storage;
    const struct sockaddr* orig = addr;
    addr = qore_net_security_private::normalizeAddr(addr, storage, false);
    // the stricter of the kind that the caller names and the level of the owner of these rules: a caller (a binary
    // module can call this overload) cannot pass BK_LISTENER to skip the default of a tenant manager (qore#9158)
    const std::atomic<int>* owner_level = priv->owner_level;
    bool unset_denies = kind == BK_LISTENER_TENANT
        || (owner_level && owner_level->load(std::memory_order_acquire) == QSEL_TENANT_ISOLATION);

    // denied ranges keep code from reaching networks; a socket bound to a loopback address can only be reached from
    // the local host, which is less than a bind on all interfaces exposes, so denied ranges do not apply to it: only a
    // loopback address itself, or an IPv4-mapped one, not another IPv6 form that embeds a loopback address, which would
    // be an address of a real interface
    bool loopback = qore_net_security_private::isLoopback(orig)
        || (orig->sa_family == AF_INET6
            && IN6_IS_ADDR_V4MAPPED(&reinterpret_cast<const struct sockaddr_in6*>(orig)->sin6_addr)
            && qore_net_security_private::isLoopback(addr));
    // a system-assigned port (port 0) is not restricted
    int port = priv->getPort(addr);
    // a wildcard address binds every interface (qore#9158)
    bool wildcard = qore_net_security_private::isWildcard(addr);

    // one set of rules for the whole check (qore#8727); decided in the read, raised after it
    QoreNetDecision decision;
    {
        auto rules = priv->read();
        uint8_t bind_policy = rules->bindPolicy();
        if (bind_policy == 2 || (!bind_policy && unset_denies)) {
            // a bind policy of deny, or none at the enforcement level that denies binds by default
            decision = QoreNetDecision::DefaultDeny;
        } else if (!loopback && rules->isDeniedAny(orig, addr)) {
            decision = QoreNetDecision::DeniedRange;
        } else if (wildcard && bind_policy != 1 && rules->hasDeniedRanges()) {
            // the interfaces that a wildcard bind exposes are unknown: unless binds are allowed explicitly, a denied
            // range could cover one of them
            decision = QoreNetDecision::DeniedRange;
        } else if (port > 0 && !rules->isPortAllowed(port, proto)) {
            decision = QoreNetDecision::DeniedPort;
        } else if (bind_policy == 1) {
            decision = QoreNetDecision::Allowed;
        } else if (rules->hasAllowedRanges()) {
            decision = rules->inAllowedRangeAny(orig, addr) ? QoreNetDecision::Allowed : QoreNetDecision::NotAllowed;
        } else {
            decision = rules->defaultAllow() ? QoreNetDecision::Allowed : QoreNetDecision::DefaultDeny;
        }
    }
    if (decision == QoreNetDecision::Allowed) {
        return true;
    }
    return qore_net_apply_decision(decision, "Binding to", decision == QoreNetDecision::DeniedPort
        ? std::string() : priv->describeAddr(orig, addr), port, xsink);
}

bool QoreNetworkSecurityManager::checkHostname(const char* hostname, int port, int proto) const {
    // a numeric host is compared with the network fixture leases as checkConnect() compares the address (qore#8854);
    // a host name is not: a lease names an address, and a name is allowed or denied by the addresses it resolves to,
    // which checkConnect() then compares with the leases.  The host is parsed only when the rules hold a lease, in
    // the read and out of line (see qore_net_lease_allows_host()), so that a check without one costs what it did
    // before leases
    auto rules = priv->read();
    if (rules->hasLeases() && hostname && port > 0
        && qore_net_lease_allows_host(rules.operator->(), hostname, port, proto)) [[unlikely]] {
        return true;
    }
    if (port > 0 && !rules->isPortAllowed(port, proto)) {
        return false;
    }
    // a matching host name is allowed unless it resolves to a denied range; any other name can only be allowed
    // by the address it resolves to
    return rules->isHostAllowed(hostname) || rules->hasAllowedRanges() || rules->defaultAllow();
}

bool QoreNetworkSecurityManager::isHostAllowed(const char* hostname) const {
    return priv->read()->isHostAllowed(hostname);
}

QoreHashNode* QoreNetworkSecurityManager::getConfiguration(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> config(new QoreHashNode(hashdeclNetworkSecurityConfigInfo, xsink), xsink);

    // one set of rules: a change made meanwhile is reported entirely or not at all (qore#8727); the report is built
    // from a copy, after the read (see QoreSandboxRulesRead)
    const QoreNetworkRules rules = priv->read().copy();

    // Default policy
    config->setKeyValue("default_policy",
        new QoreStringNode(rules.default_allow ? "allow" : "deny"), xsink);

    // the default policy for binds: 0 = not set, 1 = allow, 2 = deny
    config->setKeyValue("bind_policy", new QoreStringNode(rules.bindPolicy() == 1 ? "allow"
        : (rules.bindPolicy() == 2 ? "deny" : "unset")), xsink);

    // Allowed hosts
    ReferenceHolder<QoreListNode> hosts(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& host : rules.allowed_hosts) {
        hosts->push(new QoreStringNode(host.c_str()), xsink);
    }
    config->setKeyValue("allowed_hosts", hosts.release(), xsink);

    // Note: For security, we don't expose the full CIDR range details
    config->setKeyValue("allowed_ranges_count", (int64)rules.allowed_ranges.size(), xsink);
    config->setKeyValue("denied_ranges_count", (int64)rules.denied_ranges.size(), xsink);

    // Allowed ports
    ReferenceHolder<QoreListNode> ports(new QoreListNode(hashdeclPortRangeInfo->getTypeInfo()), xsink);
    for (const auto& pr : rules.allowed_ports) {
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
    std::unique_ptr<QoreNetworkSecurityManager> result(new QoreNetworkSecurityManager);
    result->copyFrom(*this);
    return result.release();
}

void QoreNetworkSecurityManager::reset() {
    // the network fixture leases granted on the manager are revoked, which also ends them in its copies; those of
    // another manager that a copy shares are only dropped: revoked first, so that they end even if the change cannot
    // be made (qore#8854)
    qore_network_security_manager_ops::revokeLeasesImpl(this);
    priv->change([this](QoreNetworkRules& rules) -> int {
        // also the leases granted since the revocation above, which would otherwise be dropped while active
        qore_revoke_own_leases(this, rules.leases);
        rules = QoreNetworkRules();
        return 0;
    });
}

void QoreNetworkSecurityManager::copyFrom(const QoreNetworkSecurityManager& other) {
    // the composition of a manager is only set before it is shared (see qore_net_security_private::composition)
    priv->composition = other.priv->composition;
    // copied before the change: the copy of the rules of this manager in the change must not read those of the other
    // under the lock of this one
    QoreNetworkRules copy = other.priv->read().copy();
    // the network fixture leases granted on this manager end with its rules, as with reset() (qore#8854)
    qore_network_security_manager_ops::revokeLeasesImpl(this);
    priv->change([this, &copy](QoreNetworkRules& rules) -> int {
        qore_revoke_own_leases(this, rules.leases);
        rules = std::move(copy);
        return 0;
    });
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
    //! a child process created with fork() can take the lock (see QoreForkHandlers.h)
    QoreForkStdMutex fork_handler{lck, QFLR_SIDE_TABLES, "sandbox_serials"};
    std::unordered_map<const QoreSandboxManager*, uint64_t> map;
    uint64_t next = 0;
};

// never destroyed: managers can be destroyed after static destruction has begun
QoreNeverDestroyed<QoreSandboxSerials> sandbox_serials_storage;

QoreSandboxSerials& qore_sandbox_serials() {
    return sandbox_serials_storage.value;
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
    // the network rules ask the enforcement level of this manager (qore#9158)
    net_mgr.priv->owner_level = &fs_mgr.priv->enforcement_level;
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
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkStdMutex> untrusted_creators_fork_handler(untrusted_creators_lock, QFLR_SANDBOX_CREATORS,
    "sandbox_untrusted_creators");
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

void qore_sandbox_manager_cap_limits(QoreSandboxManager* sm, QoreSandboxLimitCaps& caps) {
    assert(sm);
    // returns true if the limit (0 or less = none) is looser than the cap (0 = none)
    auto looser = [](int64 limit, int64 cap) -> bool {
        return cap > 0 && (limit <= 0 || limit > cap);
    };
    if (looser(sm->getMaxThreads(), caps.max_threads)) {
        sm->setMaxThreads((int)caps.max_threads);
    }
    if (looser(sm->getWallTimeLimit(), caps.wall_time_ms)) {
        sm->setWallTimeLimit(caps.wall_time_ms);
    }
    if (looser(sm->getCPUTimeLimit(), caps.cpu_time_ms)) {
        sm->setCPUTimeLimit(caps.cpu_time_ms);
    }
    if (caps.cpu_period_limit_ms > 0) {
        QoreSandboxCallLimits limits;
        sm->getCPUPeriodLimit(limits.cpu_period_limit_ms, limits.cpu_period_ms);
        limits.tightenCpuPeriod(caps.cpu_period_limit_ms, caps.cpu_period_ms);
        sm->setCPUPeriodLimit(limits.cpu_period_limit_ms, limits.cpu_period_ms);
    }
    if (looser(sm->getMaxStackSize(), caps.stack_bytes)) {
        sm->setMaxStackSize(caps.stack_bytes);
    }
    if (looser(sm->getMemoryLimit(), caps.memory_bytes)) {
        sm->setMemoryLimit(caps.memory_bytes);
    }
    // no other thread uses the manager yet
    QoreSandboxMemoryAccount* account = sm->getMemoryAccount();
    uint64_t limits = account->async_limits.load(std::memory_order_relaxed);
    uint32_t max_tasks = QoreSandboxMemoryAccount::asyncQueueLimit(limits, QAQK_TASK);
    uint32_t max_timers = QoreSandboxMemoryAccount::asyncQueueLimit(limits, QAQK_TIMER);
    if (looser(max_tasks, caps.async_tasks)) {
        max_tasks = static_cast<uint32_t>(caps.async_tasks);
    }
    if (looser(max_timers, caps.async_timers)) {
        max_timers = static_cast<uint32_t>(caps.async_timers);
    }
    account->async_limits.store(QoreSandboxMemoryAccount::asyncQueueLimits(max_tasks, max_timers),
        std::memory_order_relaxed);
    assert(account->creators.empty());
    account->creators.swap(caps.creators.accounts);
}

QoreSandboxMemoryAccount::~QoreSandboxMemoryAccount() {
    for (QoreSandboxMemoryAccount* account : creators) {
        account->deref();
    }
}

namespace {
//! the count of async_counts, which is 0 if another fork generation counted
uint32_t async_queue_count(uint64_t value, unsigned generation) {
    return static_cast<uint32_t>(value >> 32) == generation ? static_cast<uint32_t>(value) : 0;
}

uint64_t async_queue_value(uint32_t count, unsigned generation) {
    return (static_cast<uint64_t>(generation) << 32) | count;
}
}

bool QoreSandboxMemoryAccount::takeAsyncQueueSlot(QoreAsyncQueueKind kind, unsigned generation) {
    uint64_t value = async_counts[kind].load(std::memory_order_relaxed);
    while (true) {
        const uint32_t count = async_queue_count(value, generation);
        const uint32_t max = asyncQueueLimit(async_limits.load(std::memory_order_relaxed), kind);
        if ((max && count >= max) || count == UINT32_MAX) {
            return false;
        }
        if (async_counts[kind].compare_exchange_weak(value, async_queue_value(count + 1, generation),
                std::memory_order_relaxed)) {
            return true;
        }
    }
}

void QoreSandboxMemoryAccount::giveAsyncQueueSlot(QoreAsyncQueueKind kind, unsigned generation) {
    if (generation != qore_fork_get_generation()) {
        return;
    }
    // the count is of this generation, as it includes the slot
    [[maybe_unused]] uint64_t old = async_counts[kind].fetch_sub(1, std::memory_order_relaxed);
    assert(async_queue_count(old, generation) > 0);
}

uint32_t QoreSandboxMemoryAccount::getAsyncQueueCount(QoreAsyncQueueKind kind) const {
    return async_queue_count(async_counts[kind].load(std::memory_order_relaxed), qore_fork_get_generation());
}

void QoreSandboxAccountList::add(QoreSandboxMemoryAccount* account) {
    if (std::find(accounts.begin(), accounts.end(), account) == accounts.end()) {
        accounts.push_back(account);
        account->ref();
    }
}

void QoreSandboxAccountList::add(const QoreSandboxManager* sm) {
    auto add_manager = [this](const QoreSandboxManager* m) {
        QoreSandboxMemoryAccount* account = m->getMemoryAccount();
        add(account);
        for (QoreSandboxMemoryAccount* creator : account->creators) {
            add(creator);
        }
    };
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            add_manager(member);
        }
    } else if (sm) {
        add_manager(sm);
    }
}

bool QoreSandboxAccountList::operator==(const QoreSandboxAccountList& other) const {
    return accounts.size() == other.accounts.size()
        && std::is_permutation(accounts.begin(), accounts.end(), other.accounts.begin());
}

QoreAsyncQueueSlot::QoreAsyncQueueSlot(QoreSandboxAccountList&& accounts, QoreAsyncQueueKind kind)
        : list(std::move(accounts)), kind(kind), generation(qore_fork_get_generation()) {
}

QoreAsyncQueueSlot::~QoreAsyncQueueSlot() {
    for (size_t i = 0; i < counted; ++i) {
        list.accounts[i]->giveAsyncQueueSlot(kind, generation);
    }
}

//! Returns true if the account is the one of the sandbox, or of a member of it if it is a composition
static bool is_own_account(const QoreSandboxManager* sm, const QoreSandboxMemoryAccount* account) {
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        return std::any_of(members->begin(), members->end(), [account](const QoreSandboxManager* member) {
            return member->getMemoryAccount() == account;
        });
    }
    return sm->getMemoryAccount() == account;
}

QoreAsyncQueueSlotPtr QoreAsyncQueueSlot::take(const QoreSandboxContext& ctx, QoreAsyncQueueKind kind,
        const char* method, QoreAsyncQueueSlotPtr* reuse, ExceptionSink* xsink) {
    if (!ctx.manager) {
        return nullptr;
    }
    QoreSandboxAccountList accounts;
    accounts.add(ctx.manager);
    // also those of the calls that the code is in, each once: an inner sandbox does not go round their limits
    for (const QoreSandboxManager* sm : ctx.enclosing.get()) {
        accounts.add(sm);
    }
    // a slot of the parent process counts nothing in a child
    if (reuse && *reuse && (*reuse)->kind == kind && (*reuse)->generation == qore_fork_get_generation()
            && (*reuse)->list == accounts) {
        return std::move(*reuse);
    }
    // gives back what it has counted if an account refuses it
    QoreAsyncQueueSlotPtr rv(new QoreAsyncQueueSlot(std::move(accounts), kind));
    for (QoreSandboxMemoryAccount* account : rv->list.accounts) {
        if (!account->takeAsyncQueueSlot(kind, rv->generation)) {
            const char* what = kind == QAQK_TASK ? "tasks" : "timers";
            if (is_own_account(ctx.manager, account)) {
                const uint32_t max = QoreSandboxMemoryAccount::asyncQueueLimit(
                    account->async_limits.load(std::memory_order_relaxed), kind);
                xsink->raiseException("SANDBOX-QUEUE-LIMIT", "AsyncIoController::%s(): the sandbox has reached its "
                    "limit of %u waiting %s; see SandboxManager::setAsyncQueueLimits()", method, max, what);
            } else {
                // the code is not told the limit of a sandbox that does not govern it
                xsink->raiseException("SANDBOX-QUEUE-LIMIT", "AsyncIoController::%s(): a sandbox of the calls that "
                    "the code is in, or one whose code created its sandbox, has reached its limit of waiting %s; see "
                    "SandboxManager::setAsyncQueueLimits()", method, what);
            }
            return nullptr;
        }
        ++rv->counted;
    }
    return rv;
}

QoreAsyncQueueInfo qore_sandbox_get_async_queue_info(const QoreSandboxManager* sm) {
    QoreAsyncQueueInfo rv;
    auto add = [&rv](const QoreSandboxManager* m) {
        const QoreSandboxMemoryAccount* account = m->getMemoryAccount();
        const uint64_t limits = account->async_limits.load(std::memory_order_relaxed);
        // 0 = none
        auto strictest = [](int64_t& value, uint32_t limit) {
            if (limit && (!value || limit < value)) {
                value = limit;
            }
        };
        strictest(rv.max_tasks, QoreSandboxMemoryAccount::asyncQueueLimit(limits, QAQK_TASK));
        strictest(rv.max_timers, QoreSandboxMemoryAccount::asyncQueueLimit(limits, QAQK_TIMER));
        rv.tasks = std::max<int64_t>(rv.tasks, account->getAsyncQueueCount(QAQK_TASK));
        rv.timers = std::max<int64_t>(rv.timers, account->getAsyncQueueCount(QAQK_TIMER));
    };
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            add(member);
        }
    } else {
        add(sm);
    }
    return rv;
}

int qore_sandbox_set_async_queue_limits(QoreSandboxManager* sm, int64_t max_tasks, int64_t max_timers,
        ExceptionSink* xsink) {
    assert(sm);
    if (max_tasks < 0 || max_timers < 0 || max_tasks > INT32_MAX || max_timers > INT32_MAX) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "the async queue limits must be between 0 (no limit) and %d; "
            "got: tasks " QLLD ", timers " QLLD, INT32_MAX, static_cast<long long>(max_tasks),
            static_cast<long long>(max_timers));
        return -1;
    }
    if (QoreSandboxComposition::members(sm)) {
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "a composite sandbox has no async queue limits of its own; the "
            "limits of each of its sandboxes apply");
        return -1;
    }
    // restricted code (also through the code of a module that acts for it) can only make a limit stricter
    const bool untrusted = qore_caller_is_untrusted();
    auto looser = [](int64_t value, uint32_t current) {
        return current && (!value || value > current);
    };
    std::atomic<uint64_t>& limits = sm->getMemoryAccount()->async_limits;
    const uint64_t value = QoreSandboxMemoryAccount::asyncQueueLimits(static_cast<uint32_t>(max_tasks),
        static_cast<uint32_t>(max_timers));
    // both are compared and set as one value: another thread that sets them does not come between
    uint64_t current = limits.load(std::memory_order_relaxed);
    do {
        if (untrusted && (looser(max_tasks, QoreSandboxMemoryAccount::asyncQueueLimit(current, QAQK_TASK))
                || looser(max_timers, QoreSandboxMemoryAccount::asyncQueueLimit(current, QAQK_TIMER)))) {
            xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setAsyncQueueLimits(): restricted code can "
                "only lower the async queue limits of a sandbox, and not remove them");
            return -1;
        }
    } while (!limits.compare_exchange_weak(current, value, std::memory_order_relaxed));
    return 0;
}

int qore_sandbox_check_limit_cap(int64 value, int64 cap, const char* unit, const char* what, ExceptionSink* xsink) {
    if (cap <= 0 || (value > 0 && value <= cap)) {
        return 0;
    }
    if (value <= 0) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code cannot remove a limit that the sandboxes "
            "that govern it have: their limit is " QLLD " %s", what, cap, unit);
    } else {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code cannot set a limit of " QLLD " %s, which "
            "is looser than the limit of " QLLD " %s of the sandboxes that govern it", what, value, unit, cap, unit);
    }
    return -1;
}

int qore_sandbox_check_cpu_period_cap(int64 limit_ms, int64 period_ms, const QoreSandboxLimitCaps& caps,
        const char* what, ExceptionSink* xsink) {
    if (caps.cpu_period_limit_ms <= 0 || (limit_ms > 0 && limit_ms <= caps.cpu_period_limit_ms
            && period_ms >= caps.cpu_period_ms)) {
        return 0;
    }
    if (limit_ms <= 0) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code cannot remove a limit that the sandboxes "
            "that govern it have: their limit is " QLLD " ms in " QLLD " ms", what, caps.cpu_period_limit_ms,
            caps.cpu_period_ms);
    } else {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "%s: sandboxed code cannot set a limit of " QLLD " ms in " QLLD
            " ms, which is looser than the limit of " QLLD " ms in " QLLD " ms of the sandboxes that govern it", what,
            limit_ms, period_ms, caps.cpu_period_limit_ms, caps.cpu_period_ms);
    }
    return -1;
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

//! guards the rests of every manager; a leaf lock that is taken when an interrupt is requested or cleared, and by each
//! call of the code of a sandbox that is interrupted
static QoreNeverDestroyed<std::mutex> qore_interrupt_rest_lock_storage;
static std::mutex& qore_interrupt_rest_lock = qore_interrupt_rest_lock_storage.value;

//! holds the lock of the rests across fork()
static QoreNeverDestroyed<QoreForkStdMutex> interrupt_rest_fork_handler(qore_interrupt_rest_lock, QFLR_LEAF,
    "sandbox_interrupt_rests");

//! What a thread that has found the requested interrupt has left
struct QoreSandboxInterruptRest {
    //! of the sandboxed code
    QoreSandboxRest rest;
    //! true once the interrupt was reported to code that was started after it, which has no rest
    bool late_reported = false;
    //! the monotonic time at which the time of the code of the host ends, or 0 before the thread found the interrupt
    int64 host_deadline_us = 0;
};

//! Returns true if the code that the thread runs was started after the interrupt with the given serial
/** Such code has nothing to clean up and gets no calls after the interrupt.  A thread of a pool runs code of both kinds
    one after the other
*/
static bool qore_started_after_interrupt(uint64_t serial) {
    return qore_get_thread_interrupt_serial() >= serial;
}

//! The rests of the threads that have found the requested interrupt
struct QoreSandboxInterruptRests {
    //! by TID: a thread that reuses the TID of an ended one continues its rest
    std::map<int, QoreSandboxInterruptRest> threads;
};

QoreSandboxManager::~QoreSandboxManager() {
    {
        QoreSandboxSerials& serials = qore_sandbox_serials();
        std::lock_guard<std::mutex> lck(serials.lck);
        serials.map.erase(this);
    }
    QoreSandboxInterruptCleanup::reset(*this);
    // an interrupt requested of a manager that is destroyed is no longer pending anywhere
    if (interrupt_flags.load(std::memory_order_seq_cst) & QSB_INTR_REQUESTED) {
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }
    delete mem_account->interrupt_rests;
    mem_account->interrupt_rests = nullptr;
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

//! true once any manager denied raw SQL: until then every caller may give it, and the check costs nothing (qore#9135)
std::atomic<bool> qore_raw_sql_denied{false};

void QoreSandboxManager::setRawSqlPolicy(bool allow) {
    if (!allow) {
        qore_raw_sql_denied.store(true, std::memory_order_release);
    }
    fs_mgr.priv->raw_sql_allowed.store(allow, std::memory_order_release);
}

bool QoreSandboxManager::getRawSqlPolicy() const {
    // the manager's own setting (also a composition's: trusted code can refuse it for a composition)
    if (!fs_mgr.priv->raw_sql_allowed.load(std::memory_order_acquire)) {
        return false;
    }
    // a composition allows it only if every member does, and an empty one denies
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (!member->getRawSqlPolicy()) {
                return false;
            }
        }
        return !members->empty();
    }
    return true;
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
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkStdMutex> enforcement_level_fork_handler(enforcement_level_lock, QFLR_LEAF,
    "sandbox_enforcement_level");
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
    bool fixed;
    {
        std::lock_guard<std::mutex> lck(enforcement_level_lock);
        fixed = p->enforcement_level_fixed.load(std::memory_order_acquire);
        if (!fixed) {
            p->enforcement_level.store(QSEL_CODE_SAFETY, std::memory_order_release);
        }
    }
    // raised without the lock: making an exception takes other locks
    if (fixed) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "SandboxManager::setEnforcementLevel(): the enforcement level "
            "of the sandbox was raised to tenant isolation and can no longer be lowered");
        return -1;
    }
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
    // a raised limit lets the starts of threads that wait for the OS threads of the sandbox to be joined go on
    qore_sandbox_manager_ops::wakeOsThreadWaitersImpl();
    // and frees slots for the thread pools waiting for one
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
    std::unique_ptr<const std::string> new_domain(new std::string(domain));
    const std::string* current;
    std::unique_ptr<const std::shared_ptr<QoreTypeAccount>> old_account;
    {
        std::lock_guard<QoreForkSafeMutex> lck(fs_mgr.priv->domain_lock);
        current = fs_mgr.priv->isolation_domain.load(std::memory_order_acquire);
        if (!current && !fs_mgr.priv->governs.load(std::memory_order_acquire)) {
            // the account of the domain is used from now on; the other one is taken away before the domain is set, so
            // that a child process created with fork() never finds the domain with it
            old_account.reset(fs_mgr.priv->type_account.exchange(nullptr, std::memory_order_acq_rel));
            // before the domain can be seen: a reader that finds the domain finds that domains are used
            qore_isolation_domains_used.store(true, std::memory_order_release);
            fs_mgr.priv->isolation_domain.store(new_domain.release(), std::memory_order_release);
            return 0;
        }
    }
    if (current) {
        // a domain that is set stays until the manager is deleted
        if (*current == domain) {
            return 0;
        }
        xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): the isolation domain of "
            "the sandbox is already set to '%s'; it cannot be changed", current->c_str());
        return -1;
    }
    xsink->raiseException("SANDBOX-CONFIG-ERROR", "SandboxManager::setIsolationDomain(): the sandbox already "
        "governs code; its isolation domain must be set before it is given to a Program");
    return -1;
}

namespace {
//! the accounts of the isolation domains; the table does not keep them (see QoreTypeAccount::keep())
struct QoreTypeAccountTable {
    std::mutex lck;
    std::map<std::string, std::weak_ptr<QoreTypeAccount>> accounts;
    //! the number of entries at which those of accounts that are gone are removed
    size_t sweep_at = 64;
    //! true once the library cleanup has released the accounts
    std::atomic<bool> closed{false};
    //! the holders of the lock take no other lock; a child of fork() gets it free
    QoreForkStdMutex fork_handler{lck, QFLR_TYPE_ACCOUNTS, "type_accounts"};
};
}

//! never destroyed: a declaration or Program that is destroyed at exit can still hold an account
static QoreTypeAccountTable& qore_type_account_table() {
    static QoreNeverDestroyedLocal<QoreTypeAccountTable> table;
    return table.get();
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] static QoreTypeAccountTable& qore_type_account_table_init = qore_type_account_table();

std::shared_ptr<QoreTypeAccount> QoreTypeAccount::getForDomain(const std::string& domain) {
    assert(!domain.empty());
    QoreTypeAccountTable& table = qore_type_account_table();
    std::lock_guard<std::mutex> lck(table.lck);
    auto i = table.accounts.find(domain);
    if (i != table.accounts.end()) {
        if (std::shared_ptr<QoreTypeAccount> rv = i->second.lock()) {
            return rv;
        }
    } else if (table.accounts.size() >= table.sweep_at) {
        // the last release of an account takes no lock, so its entry is removed here; the cost for each new domain is
        // constant on average
        for (auto j = table.accounts.begin(); j != table.accounts.end();) {
            j = j->second.expired() ? table.accounts.erase(j) : std::next(j);
        }
        table.sweep_at = std::max<size_t>(64, table.accounts.size() * 2);
    }
    std::shared_ptr<QoreTypeAccount> rv = std::make_shared<QoreTypeAccount>(domain);
    table.accounts[domain] = rv;
    return rv;
}

void QoreTypeAccount::keep() {
    if (domain.empty() || kept.load(std::memory_order_relaxed)
            || qore_type_account_table().closed.load(std::memory_order_acquire)) {
        return;
    }
    if (!kept.exchange(true, std::memory_order_acq_rel)) {
        self = shared_from_this();
    }
}

void QoreTypeAccount::releaseKept() {
    QoreTypeAccountTable& table = qore_type_account_table();
    table.closed.store(true, std::memory_order_release);
    qore_type_accounts_t release;
    {
        std::lock_guard<std::mutex> lck(table.lck);
        for (auto& i : table.accounts) {
            if (std::shared_ptr<QoreTypeAccount> account = i.second.lock()) {
                account->self.reset();
                release.push_back(std::move(account));
            }
        }
        table.accounts.clear();
    }
    // the accounts are released here, without the lock
}

//! adds the account if it is not among them
static void qore_add_type_account(std::shared_ptr<QoreTypeAccount> account, qore_type_accounts_t& accounts) {
    if (std::find(accounts.begin(), accounts.end(), account) == accounts.end()) {
        accounts.push_back(std::move(account));
    }
}

std::shared_ptr<QoreTypeAccount> QoreSandboxComposition::getTypeAccount(const QoreSandboxManager* sm) {
    assert(!members(sm));
    auto* priv = sm->fs_mgr.priv;
    std::unique_ptr<const std::shared_ptr<QoreTypeAccount>> account;
    // valid until the manager is deleted: a domain that is set is never changed
    const std::string* domain = nullptr;
    while (true) {
        {
            std::lock_guard<QoreForkSafeMutex> lck(priv->domain_lock);
            const std::string* current = priv->isolation_domain.load(std::memory_order_acquire);
            if (account && domain == current && !priv->type_account.load(std::memory_order_acquire)) {
                priv->type_account.store(account.release(), std::memory_order_release);
            }
            if (const std::shared_ptr<QoreTypeAccount>* rv = priv->type_account.load(std::memory_order_acquire)) {
                return *rv;
            }
            domain = current;
        }
        // made without the lock of the manager, which is held only for short reads and writes; it is used only if the
        // manager still has the domain that it was made for, and no other thread has set one
        account = std::make_unique<const std::shared_ptr<QoreTypeAccount>>(
            domain ? QoreTypeAccount::getForDomain(*domain) : std::make_shared<QoreTypeAccount>());
    }
}

void qore_add_sandbox_type_accounts(const QoreSandboxManager* sm, qore_type_accounts_t& accounts) {
    if (!sm) {
        return;
    }
    if (const auto* managers = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *managers) {
            qore_add_type_account(QoreSandboxComposition::getTypeAccount(member), accounts);
        }
        return;
    }
    qore_add_type_account(QoreSandboxComposition::getTypeAccount(sm), accounts);
}

void qore_add_program_type_accounts(const QoreProgram* pgm, qore_type_accounts_t& accounts) {
    qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    for (const std::shared_ptr<QoreTypeAccount>& account : pp->creator_type_accounts) {
        qore_add_type_account(account, accounts);
    }
    bool found = !pp->creator_type_accounts.empty();
    if (pp->hasSandboxManager()) {
        QoreSandboxManager* own_ptr;
        QoreSandboxManager* creator_ptr;
        pp->getSandboxManagerRefs(own_ptr, creator_ptr, false);
        ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
        ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
        qore_add_sandbox_type_accounts(*own, accounts);
        qore_add_sandbox_type_accounts(*creator, accounts);
        found = found || own || creator;
    }
    if (!found && pp->own_type_account) {
        qore_add_type_account(pp->own_type_account, accounts);
    }
}

qore_type_accounts_t qore_get_current_type_accounts() {
    qore_type_accounts_t rv;
    // getProgram() needs the data of the thread, which the background compile thread does not have
    if (!is_valid_qore_thread()) {
        return rv;
    }
    // a module that the host chose is loaded once for the whole process: what its initialization makes is not charged to
    // the code that happens to load it first; a module that untrusted code chose itself has no barrier in the call
    // stack, and is that code's
    {
        ReferenceHolder<QoreSandboxManager> sm(qore_caller_in_untrusted_module_init()
            ? qore_find_thread_sandbox_manager_ref() : qore_caller_sandbox_ref(), nullptr);
        qore_add_sandbox_type_accounts(*sm, rv);
    }
    if (const QoreProgram* pgm = qore_innermost_untrusted_program(false)) {
        qore_add_program_type_accounts(pgm, rv);
    }
    if (rv.empty()) {
        if (const QoreProgram* pgm = getProgram()) {
            qore_add_program_type_accounts(pgm, rv);
        }
    }
    return rv;
}

bool qore_charge_type_accounts(const qore_type_accounts_t& accounts,
        QoreTypeAccount::Counter QoreTypeAccount::* counter, int64_t n) {
    assert(n > 0);
    for (size_t i = 0; i < accounts.size(); ++i) {
        if (!(accounts[i].get()->*counter).add(n)) {
            while (i) {
                (accounts[--i].get()->*counter).remove(n);
            }
            return false;
        }
    }
    return true;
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
    // the domain of a manager cannot change once it governs code
    return sm->fs_mgr.priv->isolation_domain.load(std::memory_order_acquire);
}

bool QoreSandboxComposition::hasIsolationDomain(const QoreSandboxManager* sm) {
    auto has_domain = [] (const QoreSandboxManager* m) -> bool {
        return m->fs_mgr.priv->isolation_domain.load(std::memory_order_acquire);
    };
    if (const auto* managers = members(sm)) {
        for (const QoreSandboxManager* member : *managers) {
            if (has_domain(member)) {
                return true;
            }
        }
        return false;
    }
    return has_domain(sm);
}

void QoreSandboxComposition::setGoverns(QoreSandboxManager* sm) {
    // after a concurrent setIsolationDomain() has stored the domain
    std::lock_guard<QoreForkSafeMutex> lck(sm->fs_mgr.priv->domain_lock);
    sm->fs_mgr.priv->governs.store(true, std::memory_order_release);
}

#ifdef DEBUG
void QoreSandboxComposition::dbgCallWithDomainLock(QoreSandboxManager& sm, const std::function<void()>& call) {
    std::lock_guard<QoreForkSafeMutex> lck(sm.fs_mgr.priv->domain_lock);
    call();
}
#endif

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
        const std::string* d = sm->fs_mgr.priv->isolation_domain.load(std::memory_order_acquire);
        if (!d) {
            return 0;
        }
        domain = *d;
        return qore_isolation_domain_is_mixed(domain) ? -1 : 1;
    }
    // the sandboxes of different tenants govern code together when one tenant calls code or an object of another
    // tenant's (whose provenance applies that tenant's sandbox), and such code belongs to neither: the composite is
    // mixed, which every caller treats as refused (fails closed); a member without a domain belongs to no tenant and
    // adds nothing, as for the isolation of trusted builds
    for (const QoreSandboxManager* member : *managers) {
        const std::string* d = member->fs_mgr.priv->isolation_domain.load(std::memory_order_acquire);
        if (!d) {
            continue;
        }
        if (qore_isolation_domain_is_mixed(*d) || (!domain.empty() && *d != domain)) {
            domain = MixedIsolationDomain;
            return -1;
        }
        if (domain.empty()) {
            domain = *d;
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
    // the manager is new, or a new copy: no other thread has it yet
    sm->fs_mgr.priv->setNewIsolationDomain(std::move(domain));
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

// the limit and the length of the periods are kept in one value, so that a call never starts with the limit of one
// setting and the periods of another
void QoreSandboxManager::setCPUPeriodLimit(int64 limit_ms, int64 period_ms) {
    if (limit_ms <= 0 || period_ms <= 0) {
        mem_account->cpu_period.store(0, std::memory_order_relaxed);
        return;
    }
    constexpr int64 max = UINT32_MAX;
    mem_account->cpu_period.store((static_cast<uint64_t>(std::min(limit_ms, max)) << 32)
        | static_cast<uint64_t>(std::min(period_ms, max)), std::memory_order_relaxed);
}

bool QoreSandboxManager::getCPUPeriodLimit(int64& limit_ms, int64& period_ms) const {
    uint64_t own = mem_account->cpu_period.load(std::memory_order_relaxed);
    limit_ms = static_cast<int64>(own >> 32);
    period_ms = static_cast<int64>(own & UINT32_MAX);
    if (const auto* members = QoreSandboxComposition::members(*this)) {
        for (const auto* member : *members) {
            int64 limit, period;
            // the smaller share: limit / period < limit_ms / period_ms; the products of 32-bit values fit
            if (member->getCPUPeriodLimit(limit, period) && (!limit_ms
                    || static_cast<uint64_t>(limit) * static_cast<uint64_t>(period_ms)
                        < static_cast<uint64_t>(limit_ms) * static_cast<uint64_t>(period))) {
                limit_ms = limit;
                period_ms = period;
            }
        }
    }
    return limit_ms > 0;
}

void QoreSandboxManager::setMemoryLimit(int64 bytes) {
    // in one order with the use that other threads add (QoreSandboxCharge::add()): they see the new limit, or their use
    // is seen here
    mem_account->limit.store(bytes > 0 ? bytes : 0, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    // no allocation finds a limit that is set below the memory in use
    if (mem_account->isOverLimit()) {
        thread_list.requestSandboxMemoryLimit(mem_account->getMask());
    }
}

int64 QoreSandboxManager::getMemoryLimit() const {
    return sandbox_intersection_limit<int64>(*this, mem_account->limit.load(std::memory_order_relaxed),
        &QoreSandboxManager::getMemoryLimit);
}

int64 QoreSandboxManager::getMemoryUsage() const {
    return mem_account->used.load(std::memory_order_relaxed);
}

int64 QoreSandboxManager::getMemoryRefusals() const {
    return mem_account->refusals.load(std::memory_order_relaxed);
}

int64 QoreSandboxManager::getAccessRefusals(QoreAccessKind kind) const {
    int64 rv = mem_account->access_refusals.get(kind);
    // a composition has no numbers of its own
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(this)) {
        for (const QoreSandboxManager* member : *members) {
            rv = std::max(rv, static_cast<int64>(member->mem_account->access_refusals.get(kind)));
        }
    }
    return rv;
}

void QoreSandboxComposition::countAccessRefusal(QoreSandboxManager& sm, QoreAccessKind kind) {
    assert(!members(sm));
    sm.mem_account->access_refusals.add(kind);
}

void QoreSandboxManager::setMaxStackSize(int64 bytes) {
    max_stack_size = bytes > 0 ? bytes : 0;
}

int64 QoreSandboxManager::getMaxStackSize() const {
    return sandbox_intersection_limit<int64>(*this, max_stack_size.load(), &QoreSandboxManager::getMaxStackSize);
}

bool QoreSandboxManager::networkRestricts() const {
    return net_mgr.isRestricting() || !getNetworkBindDefaultPolicy();
}

bool QoreSandboxManager::filesystemRestricts() const {
    return fs_mgr.isRestricting();
}

bool QoreSandboxManager::limitsRestrict() const {
    // the getters report the tightest positive limit of the members of a composition
    int64 cpu_period_limit, cpu_period;
    return getMaxThreads() > 0 || getWallTimeLimit() > 0 || getCPUTimeLimit() > 0 || getMaxStackSize() > 0
        || getMemoryLimit() > 0 || getCPUPeriodLimit(cpu_period_limit, cpu_period);
}

bool QoreSandboxManager::restricts() const {
    return networkRestricts() || filesystemRestricts() || limitsRestrict();
}

uint64_t QoreSandboxComposition::getManagerId(const QoreSandboxManager* b) {
    return (b && b->fs_mgr.priv) ? b->fs_mgr.priv->sandbox_id : 0;
}

uint64_t qore_sandbox_manager_ops::getIdImpl(const QoreSandboxManager* b) {
    return QoreSandboxComposition::getManagerId(b);
}

int qore_sandbox_manager_ops::acquireThreadSlotImpl(QoreSandboxManager* b, ExceptionSink* xsink,
        bool* limit_reached) {
    bool released = false;
    int rc = qore_sandbox_manager_ops(b).acquireThreadSlotQuiet(xsink, released, limit_reached);
    if (released) {
        // the slots of a composition taken before a member refused one were released again
        qore_sandbox_manager_ops(b).notifyThreadSlotReleased();
    }
    return rc;
}

//! Raises the exception for a thread that a sandbox at its thread limit cannot start, or marks \a limit_reached;
//! returns -1
/** @param own false if the sandbox does not govern the code: the code is not told its limit then
*/
static int raise_thread_limit(int max, ExceptionSink* xsink, bool* limit_reached, bool own = true) {
    if (limit_reached) {
        *limit_reached = true;
        return -1;
    }
    if (!own) {
        xsink->raiseException("THREAD-CREATION-FAILURE", "cannot start a thread: a sandbox of the calls that the code "
            "is in has reached its thread limit");
        return -1;
    }
    xsink->raiseException("THREAD-CREATION-FAILURE", "cannot start a thread: sandbox thread limit of %d reached", max);
    return -1;
}

int qore_sandbox_manager_ops::acquireThreadSlotQuietImpl(QoreSandboxManager* b, ExceptionSink* xsink, bool& released,
        bool* limit_reached) {
    if (const auto* managers = QoreSandboxComposition::members(b)) {
        // no slot is taken while a member has none free: slots that are taken and released again wake the pools that
        // wait for them, and two pools that wait for the same members would wake each other without end (qore#9437)
        for (auto* manager : *managers) {
            int max = manager->max_threads.load();
            if (max > 0 && manager->active_threads.load() >= max) {
                return raise_thread_limit(max, xsink, limit_reached, QoreSandboxComposition::ownsAccount(b, manager));
            }
        }
        size_t acquired = 0;
        for (auto* manager : *managers) {
            // set if another thread took the last slot since the test above
            bool full = false;
            if ((!(acquired % 100) && qore_check_cancel(xsink, "sandbox thread reservation"))
                    || qore_sandbox_manager_ops(manager).acquireThreadSlotQuiet(xsink, released, &full)) {
                if (full) {
                    raise_thread_limit(manager->max_threads.load(), xsink, limit_reached,
                        QoreSandboxComposition::ownsAccount(b, manager));
                }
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
            return raise_thread_limit(max, xsink, limit_reached);
        }
        if (b->active_threads.compare_exchange_weak(count, count + 1)) {
            return 0;
        }
    }
}

//------------------------------------------------------------------------------
// OS threads of a sandbox (qore#9437)
//------------------------------------------------------------------------------

//! The counts of the OS threads that sandboxes started and that have not been joined yet
/** The counts are in this table and not in QoreSandboxManager, whose layout is part of the public headers.  One lock
    covers the counts of every sandbox, so that the limits of all the members of a composition are checked and charged
    as one step (a charge that does not fit changes nothing, and nothing has to be rolled back), and a release and
    the threads waiting for it cannot miss each other.  A manager has an entry only while it has threads counted.
    Never destroyed: code run at exit can use it (qore#8458).
*/
struct QoreOsThreadTable {
    std::mutex lck;
    std::condition_variable cond;
    std::unordered_map<const QoreSandboxManager*, int> counts;
    //! the number of starts waiting in chargeOsThreadImpl(), so that a test can tell that a start is waiting
    int waiters = 0;
#ifdef DEBUG
    //! the entry that the charges get next (one per member) whose allocation fails, counted from 1; 0 for none (see
    //! dbgFailOsThreadEntryImpl())
    int dbg_entry_failure = 0;
#endif
};
static QoreNeverDestroyed<QoreOsThreadTable> os_thread_table_storage;
static QoreOsThreadTable& os_thread_table = os_thread_table_storage.value;

//! The fork handler of the counts of the OS threads
/** The threads counted do not exist in the child: no reaper joins them there, so a start would wait for ever for one
    that had ended and was not joined yet.  The child counts from zero, and a charge that was made in another process
    is not given back (QoreOsThreadCharge::reset()).
*/
class QoreOsThreadTableForkHandler : public QoreForkStdMutex {
public:
    QoreOsThreadTableForkHandler() : QoreForkStdMutex(os_thread_table_storage.value.lck, QFLR_THREAD_COUNTERS,
        "sandbox_os_threads", QFLM_ACQUIRE, {&os_thread_table_storage.value.cond}) {
    }

    void child() noexcept override {
        QoreForkStdMutex::child();
        os_thread_table_storage.value.counts.clear();
        os_thread_table_storage.value.waiters = 0;
    }
};

static QoreNeverDestroyed<QoreOsThreadTableForkHandler> os_thread_table_fork_handler;

//! Calls \a f for each manager that a charge of \a b counts against: the members of a composition, else \a b
/** \a b is never null (the OS threads are counted only for a manager that governs the thread): the null test of
    members(const QoreSandboxManager*) would give the compiler a path calling \a f with a null manager after inlining
    (-Wstringop-overflow in a gcc release build, as in releaseThreadSlotQuietImpl(), #7757)
*/
template <typename F>
static void os_thread_for_each(QoreSandboxManager* b, F f) {
    assert(b);
    if (const auto* managers = QoreSandboxComposition::members(*b)) {
        for (auto* manager : *managers) {
            f(manager);
        }
    } else {
        f(b);
    }
}

bool qore_sandbox_manager_ops::canChargeOsThreadLocked(QoreSandboxManager* b) {
    const QoreOsThreadTable& t = os_thread_table;
    bool fits = true;
    os_thread_for_each(b, [&](QoreSandboxManager* m) {
        int max = m->max_threads.load();
        if (max > 0) {
            auto i = t.counts.find(m);
            if (i != t.counts.end() && i->second >= max) {
                fits = false;
            }
        }
    });
    return fits;
}

bool qore_sandbox_manager_ops::canChargeOsThreadImpl(QoreSandboxManager* b) {
    std::lock_guard<std::mutex> lck(os_thread_table.lck);
    return canChargeOsThreadLocked(b);
}

bool qore_sandbox_manager_ops::tryChargeOsThreadLocked(QoreSandboxManager* b) {
    if (!canChargeOsThreadLocked(b)) {
        return false;
    }
    QoreOsThreadTable& t = os_thread_table;
    try {
        // create the entries first: the counts change only when every member has its entry
        os_thread_for_each(b, [&](QoreSandboxManager* m) {
#ifdef DEBUG
            if (t.dbg_entry_failure && !--t.dbg_entry_failure) {
                throw std::bad_alloc();
            }
#endif
            t.counts.try_emplace(m, 0);
        });
    } catch (...) {
        os_thread_for_each(b, [&](QoreSandboxManager* m) {
            auto i = t.counts.find(m);
            if (i != t.counts.end() && !i->second) {
                t.counts.erase(i);
            }
        });
        throw;
    }
    os_thread_for_each(b, [&](QoreSandboxManager* m) {
        ++t.counts.find(m)->second;
    });
    return true;
}

bool qore_sandbox_manager_ops::tryChargeOsThreadImpl(QoreSandboxManager* b) {
    std::lock_guard<std::mutex> lck(os_thread_table.lck);
    return tryChargeOsThreadLocked(b);
}

int qore_sandbox_manager_ops::chargeOsThreadImpl(QoreSandboxManager* b, ExceptionSink* xsink) {
    QoreOsThreadTable& t = os_thread_table;
    std::unique_lock<std::mutex> l(t.lck);
    // the threads that fill the limit and are not running (acquireThreadSlot() has counted the new thread, so fewer
    // than the limit are) have ended and are joined by a reaper, which wakes this wait; the wait does not poll
    while (!tryChargeOsThreadLocked(b)) {
        // registered under the lock: waitOsThreadWaitersImpl() sees this wait before it can end
        ++t.waiters;
        t.cond.notify_all();
        int rc = qore_cond_wait_cancellable(t.cond, l, nullptr, xsink, "sandbox thread start");
        --t.waiters;
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            return -1;
        }
    }
    return 0;
}

void qore_sandbox_manager_ops::wakeOsThreadWaitersImpl() {
    QoreOsThreadTable& t = os_thread_table;
    // the waiting threads check the limit under the lock: one that saw the old limit is waiting when this wakes it
    std::lock_guard<std::mutex> lck(t.lck);
    t.cond.notify_all();
}

void qore_sandbox_manager_ops::releaseOsThreadImpl(QoreSandboxManager* b) {
    assert(b);
    QoreOsThreadTable& t = os_thread_table;
    {
        std::lock_guard<std::mutex> lck(t.lck);
        os_thread_for_each(b, [&](QoreSandboxManager* m) {
            auto i = t.counts.find(m);
            assert(i != t.counts.end() && i->second > 0);
            if (i != t.counts.end() && !--i->second) {
                t.counts.erase(i);
            }
        });
        // waiting threads check the counts under the lock, so one that saw the count before the release is waiting
        // when this wakes it
        t.cond.notify_all();
    }
    qore_sandbox_manager_ops(b).notifyThreadSlotReleased();
}

#ifdef DEBUG
void qore_sandbox_manager_ops::dbgFailOsThreadEntryImpl(int n) {
    std::lock_guard<std::mutex> lck(os_thread_table.lck);
    os_thread_table.dbg_entry_failure = n;
}
#endif

int qore_sandbox_manager_ops::getOsThreadCountImpl(QoreSandboxManager* b) {
    std::lock_guard<std::mutex> lck(os_thread_table.lck);
    auto i = os_thread_table.counts.find(b);
    return i == os_thread_table.counts.end() ? 0 : i->second;
}

bool qore_sandbox_manager_ops::waitOsThreadWaitersImpl(int count, int64_t timeout_ms) {
    QoreOsThreadTable& t = os_thread_table;
    std::unique_lock<std::mutex> l(t.lck);
    // a start that begins to wait notifies under the lock, so the wait sees every start that waits
    return t.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [&]() { return t.waiters >= count; });
}

int qore_sandbox_manager_ops::waitOsThreadCountImpl(QoreSandboxManager* b, int max_count, int64_t timeout_ms) {
    QoreOsThreadTable& t = os_thread_table;
    std::unique_lock<std::mutex> l(t.lck);
    auto count = [&]() {
        auto i = t.counts.find(b);
        return i == t.counts.end() ? 0 : i->second;
    };
    // a release notifies under the lock, so the wait sees every release
    t.cond.wait_for(l, std::chrono::milliseconds(timeout_ms), [&]() { return count() <= max_count; });
    return count();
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
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkStdMutex> slot_waiters_fork_handler(slot_waiters_lock, QFLR_LEAF,
    "sandbox_slot_waiters");
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::multimap<QoreSandboxManager*, ThreadPool*>> slot_waiters_storage;
static std::multimap<QoreSandboxManager*, ThreadPool*>& slot_waiters = slot_waiters_storage.value;
//! The number of registered pools, so that a release can skip the registry when no pool waits
/** Sequentially consistent with the slot counts: a pool registers before it tries to take a slot, and a release
    reads this count after releasing the slot, so either the pool takes the slot or the release sees the pool.
*/
static std::atomic<int> slot_waiter_count{0};

//! Returns the number of managers that a slot of \a sm is taken of: the members of a composition, or \a sm itself
static size_t slot_manager_count(const QoreSandboxManager& sm) {
    const auto* managers = QoreSandboxComposition::members(sm);
    return managers ? managers->size() : 1;
}

//! Returns one of the managers that a slot of \a sm is taken of
static QoreSandboxManager* slot_manager(QoreSandboxManager& sm, size_t i) {
    const auto* managers = QoreSandboxComposition::members(sm);
    return managers ? (*managers)[i] : &sm;
}

void ThreadPool::registerSlotWaiter(ThreadPool* tp, QoreSandboxManager* sm) {
    assert(sm);
    // the entries, allocated before any is added, so that a failed allocation registers nothing
    std::multimap<QoreSandboxManager*, ThreadPool*> entries;
    const size_t count = slot_manager_count(*sm);
    for (size_t i = 0; i < count; ++i) {
        entries.emplace(slot_manager(*sm, i), tp);
    }
    std::lock_guard<std::mutex> lck(slot_waiters_lock);
    slot_waiters.merge(entries);
    slot_waiter_count.fetch_add((int)count, std::memory_order_seq_cst);
}

void ThreadPool::unregisterSlotWaiter(ThreadPool* tp, QoreSandboxManager* sm) {
    assert(sm);
    const size_t count = slot_manager_count(*sm);
    std::lock_guard<std::mutex> lck(slot_waiters_lock);
    for (size_t n = 0; n < count; ++n) {
        auto range = slot_waiters.equal_range(slot_manager(*sm, n));
        auto i = std::find_if(range.first, range.second, [tp](const auto& entry) { return entry.second == tp; });
        assert(i != range.second);
        slot_waiters.erase(i);
    }
    slot_waiter_count.fetch_sub((int)count, std::memory_order_seq_cst);
}

//! Wakes the pools registered for \a sm, or for any manager if it is nullptr, apart from \a except, each one once
/** The pools are taken one at a time, in the order of their addresses, so that no memory is allocated: a release
    notifies also from a worker thread that ends and from the pool's thread, where an allocation failure could not be
    handled (qore#9437).  A pool that registers or unregisters meanwhile does not make another one be passed over.
*/
void ThreadPool::notifyWaiters(QoreSandboxManager* sm, const AbstractPrivateData* except) {
    if (!slot_waiter_count.load(std::memory_order_seq_cst)) {
        return;
    }
    const std::less<ThreadPool*> before;
    ThreadPool* last = nullptr;
    while (true) {
        ThreadPool* next = nullptr;
        {
            std::lock_guard<std::mutex> lck(slot_waiters_lock);
            auto i = sm ? slot_waiters.lower_bound(sm) : slot_waiters.begin();
            const auto e = sm ? slot_waiters.upper_bound(sm) : slot_waiters.end();
            for (; i != e; ++i) {
                // a pool of the parent process has no threads in a child created with fork(), and its lock can be held
                if (static_cast<const AbstractPrivateData*>(i->second) != except && !i->second->inForkedChild()
                    && (!last || before(last, i->second)) && (!next || before(i->second, next))) {
                    next = i->second;
                }
            }
            if (!next) {
                return;
            }
            last = next;
            // referenced so that it stays valid after the registry lock is released; a pool being destroyed (no
            // references left) cannot use a slot and is never revived
            if (!next->optRef()) {
                continue;
            }
        }
        {
            AutoLocker al(next->m);
            next->slot_notified = true;
            next->cond.signal();
        }
        // without an exception sink, which would allocate memory: the destructor of a pool raises no exception
        next->deref(nullptr);
    }
}

void ThreadPool::notifySlotReleased(QoreSandboxManager* sm, const AbstractPrivateData* except) {
    assert(sm);
    notifyWaiters(sm, except);
}

void ThreadPool::notifyAllSlotWaiters(const AbstractPrivateData* except) {
    notifyWaiters(nullptr, except);
}

void qore_sandbox_manager_ops::releaseThreadSlotImpl(QoreSandboxManager* b) {
    qore_sandbox_manager_ops(b).releaseThreadSlotQuiet();
    qore_sandbox_manager_ops(b).notifyThreadSlotReleased();
}

void qore_sandbox_manager_ops::notifyThreadSlotReleasedImpl(QoreSandboxManager* b, const AbstractPrivateData* except) {
    // a thread pool waiting for a slot of this manager, or of a member of this composition, can start a worker now; the
    // pools are registered for the members of a composition (ThreadPool::registerSlotWaiter())
    const size_t count = slot_manager_count(*b);
    for (size_t i = 0; i < count; ++i) {
        ThreadPool::notifySlotReleased(slot_manager(*b, i), except);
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
std::atomic<uint64_t> qore_sandbox_interrupt_serial{0};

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

//! Wakes the waits of all threads at the end of the time of a sandbox's exit blocks after an interrupt
/** Static, for all sandboxes: their times and the held callbacks are guarded by the watchdog's lock, a leaf that a
    child process created with fork() can take
*/
class QoreInterruptCleanupTimer : public QoreTimedEvent {
public:
    //! the time of a sandbox whose exit blocks go on after an interrupt
    struct Time {
        //! the end (monotonic)
        int64 end;
        //! true until the end: the sandbox is referenced
        bool referenced;
    };
    std::map<QoreSandboxManager*, Time> times;
    //! the operations that exit blocks of trusted code began, by the context of their cancel callback
    std::map<void*, size_t> held;
    //! the number of entries in both, so that no lock is needed while there are none
    std::atomic<size_t> count{0};

    // static: never freed
    DLLLOCAL bool tryRefEvent() override {
        return true;
    }

    DLLLOCAL void derefEvent() override {
    }

    DLLLOCAL bool derefEventNotLast() override {
        return true;
    }

    DLLLOCAL int64 onEvent(int64 now) override {
        assert(due.empty());
        due.reserve(times.size());
        for (auto& i : times) {
            if (i.second.referenced && i.second.end <= now) {
                i.second.referenced = false;
                due.push_back(i.first);
            }
        }
        return next(now);
    }

    DLLLOCAL void fireEvent() override {
        thread_list.wakeAllWaiters();
        for (QoreSandboxManager* sm : due) {
            // clearInterrupt() can have ended the request since onEvent(): the operations go on then.  If a new request
            // came as well, they are cancelled although its time has just begun: rare, and only an earlier cancel
            if (sm->isInterruptRequested()) {
                try {
                    runCallbacks(*sm, true);
                } catch (std::bad_alloc&) {
                    // not called: such an operation runs to its own end
                }
            }
            sm->deref(nullptr);
        }
        due.clear();
    }

    //! Calls the cancel callbacks of the operations that run in the sandbox
    /** @param held true for those of the operations that exit blocks of trusted code began, at the end of their time;
        false for all others, and for those whose exit blocks have no time left
    */
    DLLLOCAL static void runCallbacks(QoreSandboxManager& sm, bool held);

    //! Returns true if the callback of the context is held (see QoreSandboxInterruptCleanup::holdCallback())
    DLLLOCAL bool isHeld(void* context) {
        if (!count.load(std::memory_order_acquire)) {
            return false;
        }
        AutoLocker al(qore_watchdog.lck);
        return held.count(context);
    }

    //! Returns the end of the time of the sandbox, which starts now if it has none, or 0 if it cannot be started
    DLLLOCAL int64 start(QoreSandboxManager& sm) {
        AutoLocker al(qore_watchdog.lck);
        auto i = times.find(&sm);
        if (i != times.end()) {
            return i->second.end;
        }
        const int64 now = q_get_monotonic_us();
        const int64 end = now + QORE_SANDBOX_CLEANUP_TIME_US;
        try {
            i = times.emplace(&sm, Time{end, true}).first;
        } catch (std::bad_alloc&) {
            return 0;
        }
        // without the event that ends a wait, an exit block gets no time
        if (qore_watchdog.ensureStartedLocked() || qore_watchdog.scheduleLocked(this, next(now))) {
            times.erase(i);
            return 0;
        }
        // the caller has a reference
        sm.ref();
        update();
        return end;
    }

    //! Counts the entries; the lock must be held
    DLLLOCAL void update() {
        count.store(times.size() + held.size(), std::memory_order_release);
    }

private:
    //! the sandboxes whose time ended in onEvent(), for fireEvent(); only used by the watchdog thread
    std::vector<QoreSandboxManager*> due;

    //! Returns the earliest end after \a now, or 0 if there is none; the lock must be held
    DLLLOCAL int64 next(int64 now) const {
        int64 rv = 0;
        for (const auto& i : times) {
            if (i.second.end > now && (!rv || i.second.end < rv)) {
                rv = i.second.end;
            }
        }
        return rv;
    }
};

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreInterruptCleanupTimer> interrupt_cleanup;

// documented in the header
bool QoreSandboxInterruptCleanup::timeLeft(QoreSandboxManager& sm) {
    if (const auto* managers = QoreSandboxComposition::members(sm)) {
        for (auto* manager : *managers) {
            if (!timeLeft(*manager)) {
                return false;
            }
        }
        return true;
    }
    return !sm.isInterruptRequested() || q_get_monotonic_us() < interrupt_cleanup.value.start(sm);
}

// documented in the header
void QoreSandboxInterruptCleanup::holdCallback(void* context) {
    if (!qore_thread_in_exit_block_cleanup()) {
        return;
    }
    QoreInterruptCleanupTimer& t = interrupt_cleanup.value;
    AutoLocker al(qore_watchdog.lck);
    // the same context can be registered more than once; all are removed together
    ++t.held[context];
    t.update();
}

// documented in the header
void QoreSandboxInterruptCleanup::startHeld(QoreSandboxManager& sm, void* context) {
    QoreInterruptCleanupTimer& t = interrupt_cleanup.value;
    if (t.isHeld(context)) {
        t.start(sm);
    }
}

// documented in the header
void QoreSandboxInterruptCleanup::releaseCallback(void* context) {
    QoreInterruptCleanupTimer& t = interrupt_cleanup.value;
    if (!t.count.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(qore_watchdog.lck);
    t.held.erase(context);
    t.update();
}

// documented in the header
void QoreSandboxInterruptCleanup::reset(QoreSandboxManager& sm) {
    QoreInterruptCleanupTimer& t = interrupt_cleanup.value;
    if (!t.count.load(std::memory_order_acquire)) {
        return;
    }
    bool referenced = false;
    {
        AutoLocker al(qore_watchdog.lck);
        auto i = t.times.find(&sm);
        if (i != t.times.end()) {
            referenced = i->second.referenced;
            t.times.erase(i);
            t.update();
        }
    }
    // the caller has a reference, so this is not the last one
    if (referenced) {
        sm.deref(nullptr);
    }
}

void QoreInterruptCleanupTimer::runCallbacks(QoreSandboxManager& sm, bool held) {
    QoreInterruptCleanupTimer& t = interrupt_cleanup.value;
    // copied under the lock and called without it (a callback may call unregisterCancelCallback(), which needs it)
    std::vector<QoreSandboxManager::cancel_callback_t> callbacks;
    {
        std::lock_guard<std::mutex> lock(sm.cancel_mutex);
        callbacks.reserve(sm.cancel_callbacks.size());
        for (const auto& cb : sm.cancel_callbacks) {
            // start() on purpose, not only a lookup: the time of a held operation starts with the request, as the
            // operation may make no check that would start it; it returns the end of a time that already runs
            const bool cleanup = t.isHeld(cb.first) && (held || q_get_monotonic_us() < t.start(sm));
            if (cleanup == held) {
                callbacks.push_back(cb.second);
            }
        }
    }
    for (auto& cb : callbacks) {
        try {
            cb();
        } catch (...) {
            // ignore exceptions from callbacks
        }
    }
}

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
    // a check that ran beside the last clearInterrupt() can have started a time for the request before this one
    if (!(interrupt_flags.load(std::memory_order_seq_cst) & QSB_INTR_REQUESTED)) {
        QoreSandboxInterruptCleanup::reset(*this);
    }
    bool requested;
    {
        // with the lock that clearInterrupt() holds, so that a new interrupt always has a serial of its own
        std::lock_guard<std::mutex> lock(qore_interrupt_rest_lock);
        requested = interrupt_flags.load(std::memory_order_seq_cst) & QSB_INTR_REQUESTED;
        if (!requested) {
            // a new interrupt: a thread that starts from now on has a serial that is not less (see
            // startInterruptRest())
            mem_account->interrupt_serial.store(
                qore_sandbox_interrupt_serial.fetch_add(1, std::memory_order_seq_cst) + 1, std::memory_order_seq_cst);
            interrupt_flags.fetch_or(QSB_INTR_REQUESTED, std::memory_order_seq_cst);
        }
    }
    if (requested) {
        // the bit was already set and counted
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }

    // Wake any threads currently blocked in QoreCondition::waitWithInterrupt — they re-check their
    // cancel/interrupt state on wakeup.  We don't filter by program (no back-ref from manager to
    // program); spurious wakeups for threads in other programs are harmless — those threads recheck
    // their own program's interrupt state, find it not set, and resume waiting.
    thread_list.wakeAllWaiters();

    // the callbacks of the operations that exit blocks of trusted code began are called at the end of their time
    QoreInterruptCleanupTimer::runCallbacks(*this, false);
}

void QoreSandboxManager::clearInterrupt() {
    bool cleared;
    {
        // the rests of the threads end with the interrupt that they belong to
        std::lock_guard<std::mutex> lock(qore_interrupt_rest_lock);
        cleared = interrupt_flags.fetch_and(~QSB_INTR_REQUESTED, std::memory_order_seq_cst) & QSB_INTR_REQUESTED;
        if (mem_account->interrupt_rests) {
            mem_account->interrupt_rests->threads.clear();
        }
    }
    if (cleared) {
        qore_sandbox_interrupt_count.fetch_sub(1, std::memory_order_seq_cst);
    }
    QoreSandboxInterruptCleanup::reset(*this);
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

template <typename F>
bool qore_sandbox_manager_ops::withInterruptRest(const QoreSandboxManager* b, bool create, F f) {
    // each interrupted member must grant the call: a rest that is new gives none that another one refuses
    if (const auto* managers = QoreSandboxComposition::members(b)) {
        for (auto* manager : *managers) {
            if (manager->isInterruptRequested() && !withInterruptRest(manager, create, f)) {
                return false;
            }
        }
        return true;
    }
    const int tid = q_gettid();
    std::lock_guard<std::mutex> lock(qore_interrupt_rest_lock);
    QoreSandboxInterruptRest* rest = nullptr;
    if (b->interrupt_flags.load(std::memory_order_seq_cst) & QoreSandboxManager::QSB_INTR_REQUESTED) {
        if (b->mem_account->interrupt_rests) {
            auto i = b->mem_account->interrupt_rests->threads.find(tid);
            if (i != b->mem_account->interrupt_rests->threads.end()) {
                rest = &i->second;
            }
        }
        if (!rest && create) {
            if (!b->mem_account->interrupt_rests) {
                b->mem_account->interrupt_rests = new QoreSandboxInterruptRests;
            }
            rest = &b->mem_account->interrupt_rests->threads[tid];
        }
    }
    return f(rest, b->mem_account->interrupt_serial.load(std::memory_order_seq_cst));
}

int64 qore_sandbox_manager_ops::noteInterruptFoundImpl(const QoreSandboxManager* b, bool& known, bool& added) {
    int64 rv = INT64_MAX;
    try {
        withInterruptRest(b, true, [&](QoreSandboxInterruptRest* r, uint64_t serial) {
            if (r) {
                if (qore_started_after_interrupt(serial)) {
                    known = true;
                }
                if (r->host_deadline_us) {
                    known = true;
                } else {
                    r->host_deadline_us = q_get_monotonic_us() + QORE_SANDBOX_REST_US;
                    added = true;
                }
                rv = std::min(rv, r->host_deadline_us);
            }
            return true;
        });
    } catch (const std::bad_alloc&) {
        // no memory for the note: the code of the host has its counted calls only
        known = true;
        rv = 0;
    }
    return rv;
}

bool qore_sandbox_manager_ops::isInterruptFoundImpl(const QoreSandboxManager* b) {
    bool rv = false;
    withInterruptRest(b, false, [&rv](QoreSandboxInterruptRest* r, uint64_t serial) {
        rv = rv || (r && r->host_deadline_us) || qore_started_after_interrupt(serial);
        return true;
    });
    return rv;
}

void qore_sandbox_manager_ops::startInterruptRestImpl(const QoreSandboxManager* b) {
    try {
        withInterruptRest(b, true, [](QoreSandboxInterruptRest* r, uint64_t serial) {
            if (r) {
                if (qore_started_after_interrupt(serial)) {
                    r->late_reported = true;
                } else {
                    r->rest.start();
                }
            }
            return true;
        });
    } catch (const std::bad_alloc&) {
        // no memory for the rest: the next call is refused as well and tries again
    }
}

bool qore_sandbox_manager_ops::isInterruptReportedImpl(const QoreSandboxManager* b) {
    // any of the interrupts: only the first report has a call stack
    bool rv = false;
    withInterruptRest(b, false, [&rv](QoreSandboxInterruptRest* r, uint64_t serial) {
        rv = rv || (r && (qore_started_after_interrupt(serial) ? r->late_reported : r->rest.isReported()));
        return true;
    });
    return rv;
}

int64 qore_sandbox_manager_ops::getInterruptRestDeadlineImpl(const QoreSandboxManager* b) {
    int64 rv = INT64_MAX;
    withInterruptRest(b, false, [&rv](QoreSandboxInterruptRest* r, uint64_t) {
        if (const int64 deadline = r ? r->rest.getDeadline() : 0) {
            rv = std::min(rv, deadline);
        }
        return true;
    });
    return rv;
}

bool qore_sandbox_manager_ops::takeInterruptRestCallImpl(const QoreSandboxManager* b) {
#ifdef DEBUG
    if (qore_sandbox_dbg_ends_rest()) {
        const_cast<QoreSandboxManager*>(b)->clearInterrupt();
    }
#endif
    // creates the rest of a sandbox of a composition whose interrupt was requested since the others were found
    return withInterruptRest(b, true, [](QoreSandboxInterruptRest* r, uint64_t serial) {
        if (!r) {
            // the interrupt has been cleared
            return true;
        }
        if (qore_started_after_interrupt(serial)) {
            return false;
        }
        return r->rest.takeCall();
    });
}

bool qore_sandbox_manager_ops::raiseInterruptImpl(const QoreSandboxManager* b, ExceptionSink* xsink,
        const char* operation) {
    return b->checkIOInterrupt(xsink, operation);
}

//! The registrations of cancel callbacks at the sandboxes that enclose the governing one
/** By the context of the callback, which is unique; the governing sandbox is no part of the key, as a composition of
    several sandboxes can be another object when the callback is removed.  Process-wide, as the sandbox's public class
    has no room for them
*/
struct QoreEnclosingCancelCallbacks {
    std::mutex lck;
    std::map<void*, QoreEnclosingSandboxes> map;
    //! the number of entries, so that no lock is needed while there are none
    std::atomic<size_t> count{0};
};

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreEnclosingCancelCallbacks> enclosing_cancel_callbacks;
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkStdMutex> enclosing_cancel_callbacks_fork_handler(
    enclosing_cancel_callbacks.value.lck, QFLR_SANDBOX_ENCLOSING_CANCEL, "sandbox_enclosing_cancel_callbacks");

void QoreSandboxManager::registerCancelCallback(void* context, cancel_callback_t callback) {
    // a callback of an operation that an exit block begins is held, before it can be called; the hold is released if
    // the registration fails
    struct Hold {
        void* context;
        bool registered = false;

        Hold(void* context) : context(context) {
            QoreSandboxInterruptCleanup::holdCallback(context);
        }
        ~Hold() {
            if (!registered) {
                QoreSandboxInterruptCleanup::releaseCallback(context);
            }
        }
    } hold(context);
    // an interrupt of a sandbox that encloses the governing one ends the operation as well
    QoreEnclosingSandboxes enclosing;
    qore_get_enclosing_sandboxes(enclosing, this, nullptr, false);
    if (enclosing.empty()) {
        QoreSandboxComposition::addCancelCallback(*this, context, std::move(callback));
        hold.registered = true;
        return;
    }
    auto invoked = std::make_shared<std::atomic<bool>>(false);
    cancel_callback_t once = [invoked, callback = std::move(callback)]() {
        return !invoked->exchange(true) && callback();
    };
    QoreEnclosingCancelCallbacks& ecc = enclosing_cancel_callbacks.value;
    try {
        {
            std::lock_guard<std::mutex> lock(ecc.lck);
            // the same context can be registered more than once; all are removed together
            auto i = ecc.map.try_emplace(context).first;
            ecc.count.store(ecc.map.size(), std::memory_order_release);
            for (QoreSandboxManager* sm : enclosing.get()) {
                i->second.add(sm, nullptr, nullptr);
            }
        }
        QoreSandboxComposition::addCancelCallback(*this, context, once);
        for (QoreSandboxManager* sm : enclosing.get()) {
            QoreSandboxComposition::addCancelCallback(*sm, context, once);
        }
    } catch (...) {
        unregisterCancelCallback(context);
        throw;
    }
    hold.registered = true;
}

void QoreSandboxComposition::addCancelCallback(QoreSandboxManager& sm, void* context,
        QoreSandboxManager::cancel_callback_t callback) {
    if (const auto* managers = members(sm)) {
        auto invoked = std::make_shared<std::atomic<bool>>(false);
        QoreSandboxManager::cancel_callback_t once = [invoked, callback = std::move(callback)]() {
            return !invoked->exchange(true) && callback();
        };
        size_t registered = 0;
        try {
            for (auto* manager : *managers) {
                addCancelCallback(*manager, context, once);
                ++registered;
            }
        } catch (...) {
            while (registered) {
                removeCancelCallback(*(*managers)[--registered], context);
            }
            throw;
        }
        return;
    }
    std::lock_guard<std::mutex> lock(sm.cancel_mutex);
    sm.cancel_callbacks.emplace_back(context, std::move(callback));
    // a request that came before has not seen the callback (see requestInterrupt(), which takes the lock after it)
    if (sm.interrupt_flags.load(std::memory_order_seq_cst) & QoreSandboxManager::QSB_INTR_REQUESTED) {
        QoreSandboxInterruptCleanup::startHeld(sm, context);
    }
}

void QoreSandboxComposition::removeCancelCallback(QoreSandboxManager& sm, void* context) {
    if (const auto* managers = members(sm)) {
        for (auto* manager : *managers) {
            removeCancelCallback(*manager, context);
        }
        return;
    }
    std::lock_guard<std::mutex> lock(sm.cancel_mutex);
    sm.cancel_callbacks.erase(
        std::remove_if(sm.cancel_callbacks.begin(), sm.cancel_callbacks.end(),
            [context](const auto& pair) { return pair.first == context; }),
        sm.cancel_callbacks.end());
}

void QoreSandboxManager::unregisterCancelCallback(void* context) {
    QoreSandboxComposition::removeCancelCallback(*this, context);
    QoreSandboxInterruptCleanup::releaseCallback(context);
    QoreEnclosingCancelCallbacks& ecc = enclosing_cancel_callbacks.value;
    // the thread that registered the callback removes it, or one that it handed the operation over to
    if (!ecc.count.load(std::memory_order_acquire)) {
        return;
    }
    QoreEnclosingSandboxes enclosing;
    {
        std::lock_guard<std::mutex> lock(ecc.lck);
        auto i = ecc.map.find(context);
        if (i == ecc.map.end()) {
            return;
        }
        enclosing = std::move(i->second);
        ecc.map.erase(i);
        ecc.count.store(ecc.map.size(), std::memory_order_release);
    }
    // outside of the lock, as the last reference to a sandbox can be released here
    for (QoreSandboxManager* sm : enclosing.get()) {
        QoreSandboxComposition::removeCancelCallback(*sm, context);
    }
}

bool QoreSandboxManager::checkIOInterrupt(ExceptionSink* xsink, const char* operation) const {
    if (isInterruptRequested()) {
        qore_sandbox_manager_ops ops(this);
        // also the interrupt of another sandbox that the code runs in: code can interrupt a sandbox of its own again
        // and again
        const bool reported = ops.isInterruptReported() || qore_thread_interrupt_reported();
        {
            // the first report in the thread has a call stack, those that follow in its cleanup code have none
            QoreLimitReportHelper report(!reported);
            xsink->raiseException("PROGRAM-INTERRUPTED",
                "program execution was interrupted during %s", operation);
        }
        ops.startInterruptRest();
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
    {
        uint64_t cpu_period = mem_account->cpu_period.load(std::memory_order_relaxed);
        config->setKeyValue("cpu_period_limit", static_cast<int64>(cpu_period >> 32), xsink);
        config->setKeyValue("cpu_period", static_cast<int64>(cpu_period & UINT32_MAX), xsink);
    }
    config->setKeyValue("max_stack_size", max_stack_size.load(), xsink);
    config->setKeyValue("memory_limit", static_cast<int64>(mem_account->limit.load()), xsink);
    config->setKeyValue("interrupt_requested", static_cast<bool>(interrupt_flags.load() & QSB_INTR_REQUESTED),
        xsink);
    config->setKeyValue("uncontrolled_api_policy", getUncontrolledApiPolicy(), xsink);
    // the stored setting, not the effective policy (qore#8320)
    config->setKeyValue("raw_datasource_policy", getRawDatasourcePolicySetting(), xsink);
    config->setKeyValue("raw_sql_policy", getRawSqlPolicy(), xsink);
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
        // the module's file or directory must be there: a path that cannot be looked at (a directory that was removed,
        // the source path that a module in a compiled program keeps) does not tell which directory is the module's
        if (stat(module_path, &sb) || (!S_ISDIR(sb.st_mode) && !S_ISREG(sb.st_mode))) {
            return false;
        }
        if (!S_ISDIR(sb.st_mode)) {
            size_t sep = module_root.find_last_of("/\\");
            if (sep == std::string::npos) {
                // A module name alone does not establish a safe resource directory.
                return false;
            }
            module_root.resize(sep ? sep : 1);
        }
    }

    std::string root;
    std::string target;
    if (q_canonical_path(module_root.c_str(), root) || q_canonical_path(path, target)) {
        return false;
    }

    if (target.compare(0, root.size(), root)) {
        return false;
    }
    return target.size() == root.size() || root.back() == '/' || target[root.size()] == '/';
}

bool QoreSandboxComposition::checkCanonicalFilesystemAccess(QoreSandboxManager& sm, const char* canon,
        const char* path, int mode, int procfs, ExceptionSink* xsink) {
    if (is_module_initialization_resource_read(canon, mode)) {
        return true;
    }
    QoreAccessDeciderHelper decider(sm);
    return checkCanonicalAccess(sm.fs_mgr, canon, path, mode, procfs, xsink);
}

bool QoreSandboxManager::checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink) {
    if (is_module_initialization_resource_read(path, mode)) {
        return true;
    }
    QoreAccessDeciderHelper decider(*this);
    return fs_mgr.checkAccess(path, mode, xsink);
}

bool QoreSandboxManager::checkFilesystemTreeAccess(const char* path, int mode, ExceptionSink* xsink) {
    return checkFilesystemAccess(path, mode | QSEC_PIN_TREE, xsink);
}

bool QoreSandboxManager::checkNetworkAccess(const struct sockaddr* addr, socklen_t len,
                                             int proto, ExceptionSink* xsink) {
    QoreAccessDeciderHelper decider(*this);
    return net_mgr.checkConnect(addr, len, proto, xsink);
}

bool QoreSandboxManager::checkNetworkAccess(const char* hostname, const struct sockaddr* addr, socklen_t len,
                                             int proto, ExceptionSink* xsink) {
    QoreAccessDeciderHelper decider(*this);
    return net_mgr.checkConnect(hostname, addr, len, proto, xsink);
}

bool QoreSandboxManager::checkNetworkBind(const struct sockaddr* addr, socklen_t len,
                                           int proto, ExceptionSink* xsink) {
    // a bind policy that was not set denies at the enforcement level QSEL_TENANT_ISOLATION (qore#9158): the rules ask
    // the level of this manager, as for any caller of QoreNetworkSecurityManager::checkBind(); a composition checks
    // each member with its own level
    QoreAccessDeciderHelper decider(*this);
    return net_mgr.checkBind(addr, len, proto, xsink);
}

void QoreSandboxManager::setNetworkBindDefaultPolicy(bool allow) {
    net_mgr.setBindDefaultPolicy(allow);
}

bool QoreSandboxManager::getNetworkBindDefaultPolicy() const {
    if (const auto* members = QoreSandboxComposition::members(this)) {
        for (const auto* member : *members) {
            if (!member->getNetworkBindDefaultPolicy()) {
                return false;
            }
        }
        return true;
    }
    // one read of the rules: a policy that another thread sets between two reads is not mistaken for one that is not
    // set (whether it is set and its value come from the same rules)
    auto rules = net_mgr.priv->read();
    uint8_t policy = rules->bindPolicy();
    if (policy) {
        return policy == 1;
    }
    return getEnforcementLevel() == QSEL_TENANT_ISOLATION ? false : rules->defaultAllow();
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
    result->mem_account->cpu_period.store(mem_account->cpu_period.load());
    {
        // of a composition, the strictest limits of its members
        const QoreAsyncQueueInfo info = qore_sandbox_get_async_queue_info(this);
        result->mem_account->async_limits.store(QoreSandboxMemoryAccount::asyncQueueLimits(
            static_cast<uint32_t>(info.max_tasks), static_cast<uint32_t>(info.max_timers)));
    }
    // the effective policy: a copy of a composition allows them only if every member does
    result->setUncontrolledApiPolicy(getUncontrolledApiPolicy());
    // the stored setting, never the effective policy: a manager that allows uncontrolled APIs and denies raw
    // datasources copies as denying them (qore#8320)
    result->setRawDatasourcePolicy(getRawDatasourcePolicySetting());
    // the raw SQL policy: a copy of a composition allows it only if every member does (qore#9135)
    result->setRawSqlPolicy(getRawSqlPolicy());
    // the effective enforcement level, fixed if this manager's is: a copy is never looser
    result->fs_mgr.priv->enforcement_level.store(getEnforcementLevel(), std::memory_order_release);
    result->fs_mgr.priv->enforcement_level_fixed.store(isEnforcementLevelFixed(), std::memory_order_release);
    // the copy belongs to the same tenant
    result->fs_mgr.priv->setNewIsolationDomain(getIsolationDomain());
    // Don't copy interrupt state

    return result;
}

QoreSandboxManager* QoreSandboxManager::createLockdown() {
    // released if a change below throws (std::bad_alloc)
    SimpleRefHolder<QoreSandboxManager> sm(new QoreSandboxManager());

    // No filesystem access - leave empty allow list
    sm->fs_mgr.setDefaultPolicy(false);

    // No network access - leave empty allow list
    sm->net_mgr.setDefaultPolicy(false);
    sm->net_mgr.setBindDefaultPolicy(false);

    // one thread started by the sandboxed code at a time
    sm->setMaxThreads(1);

    // 5 seconds per call, of which 1 second of CPU time
    sm->setWallTimeLimit(5000);
    sm->setCPUTimeLimit(1000);

    // 1MB of stack per call
    sm->setMaxStackSize(1024 * 1024);

    // 10MB of data
    sm->setMemoryLimit(10 * 1024 * 1024);

    return sm.release();
}

QoreSandboxManager* QoreSandboxManager::createWebSafe() {
    // released if a change below throws (std::bad_alloc)
    SimpleRefHolder<QoreSandboxManager> sm(new QoreSandboxManager());

    // No filesystem access
    sm->fs_mgr.setDefaultPolicy(false);

    // Network allowed but private networks blocked
    sm->net_mgr.setDefaultPolicy(true);
    sm->net_mgr.blockPrivateNetworks();
    // no listeners for the code of the sandbox (qore#9158)
    sm->net_mgr.setBindDefaultPolicy(false);

    // up to 4 threads
    sm->setMaxThreads(4);

    // 30 seconds per call, of which 10 seconds of CPU time
    sm->setWallTimeLimit(30000);
    sm->setCPUTimeLimit(10000);

    // 2MB of stack per call
    sm->setMaxStackSize(2 * 1024 * 1024);

    // 100MB of data
    sm->setMemoryLimit(100 * 1024 * 1024);

    return sm.release();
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
        bool policy, bool* own_additive, QoreSandboxManager** pending, bool context) {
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
    if (!hasSandboxManager() && !(context && hasContextSandboxManager())) {
        return;
    }
    // Read the live slots and their replacements under the same lock as the transfer at clear().
    AutoLocker al(sm_lock);
    bool kept = context && !hasSandboxManager();
    own = qore_program_ref_sandbox_manager(pgm, kept ? context_own : sandbox_manager.load(std::memory_order_relaxed),
        policy);
    if (own && own_additive) {
        *own_additive = own_manager_additive.load(std::memory_order_relaxed);
    }
    creator = qore_program_ref_sandbox_manager(pgm, kept ? (policy ? context_policy : context_creator)
        : (policy ? creator_policy_manager : creator_sandbox_manager).load(std::memory_order_relaxed), policy);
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

bool qore_program_private::lostSandbox() {
    // the marks are written with the slots under this lock: a thread that found a slot empty finds its mark
    AutoLocker al(sm_lock);
    return own_manager_lost || creator_manager_lost;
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
    // the closed standard descriptors are reopened only once the call is allowed, and before anything is changed
    // (qore#8347); without the lock, as the exception that it can raise looks up the thread's sandbox manager
    if (sm && refill_xsink) {
        {
            AutoLocker al(sm_lock);
            QoreSandboxManager* cur = sandbox_manager.load(std::memory_order_relaxed);
            if (no_replace && cur && cur != sm) {
                return -1;
            }
        }
        if (qore_refill_standard_descriptors(refill_xsink)) {
            return -2;
        }
    }
    {
        AutoLocker al(sm_lock);
        QoreSandboxManager* cur = sandbox_manager.load(std::memory_order_relaxed);
        if (no_replace && cur && cur != sm) {
            return -1;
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
        own_manager_lost = !sm && (cur || own_manager_lost);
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

bool qore_weak_reference_by_sandbox_intern() {
    return qore_caller_is_sandboxed() || qore_calling_class_is_restricted();
}

bool qore_weak_reference_is_sandbox_made(const QoreValue v) {
    switch (v.getType()) {
        case NT_WEAKREF_LIST:
            return v.get<const WeakListReferenceNode>()->isSandboxMade();
        case NT_WEAKREF_HASH:
            return v.get<const WeakHashReferenceNode>()->isSandboxMade();
        default:
            return false;
    }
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
            // sandboxed without a manager) cannot be told trusted: fails closed; one whose released sandboxes all
            // trusted its code gives QORE_PROGRAM_RESTRICTED_RELEASED_TRUSTED, which counts as restricted everywhere
            // but in the restricted classification of the code that captures or marks (qore#9373)
            return qore_program_private::get(*const_cast<QoreProgram*>(pgm))->getReleasedSandboxTrust()
                == qore_program_private::QPRT_TRUSTED ? QORE_PROGRAM_RESTRICTED_RELEASED_TRUSTED : 1;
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

void qore_program_private::releaseSandboxManagers(ExceptionSink* xsink, bool keep_context) {
    QoreSandboxManager* sm;
    QoreSandboxManager* creator_sm;
    QoreSandboxManager* creator_policy;
    QoreSandboxManager* old_context[3] = {};
    // a sandboxed Program whose managers are gone is restricted (qore#7303)
    QoreRestrictionChangeHelper rch;
    {
        AutoLocker al(sm_lock);
        // the trust of the managers released, recorded before they leave their slots and before any_sandbox_manager
        // is cleared, so that a lookup that finds them gone finds it (qore#9373): restricted if any of them (own,
        // creator's, creator's policy manager; a composition through its members) does not trust the code, or if the
        // Program is marked restricted (qore#7737, qore#9396); never loosened by a later release
        {
            bool any = false;
            bool trusted = !restricted_marked.load(std::memory_order_acquire);
            for (const std::atomic<QoreSandboxManager*>* slot : {&sandbox_manager, &creator_sandbox_manager,
                    &creator_policy_manager}) {
                if (const QoreSandboxManager* m = slot->load(std::memory_order_relaxed)) {
                    any = true;
                    if (!m->trustsUncontrolledApis()) {
                        trusted = false;
                    }
                }
            }
            if (any) {
                uint8_t trust = released_sandbox_trust.load(std::memory_order_relaxed);
                if (trust != QPRT_RESTRICTED) {
                    released_sandbox_trust.store(trusted ? QPRT_TRUSTED : QPRT_RESTRICTED,
                        std::memory_order_release);
                }
            }
        }
        if (sandbox_manager.load(std::memory_order_relaxed)) {
            own_manager_lost = true;
        }
        if (creator_sandbox_manager.load(std::memory_order_relaxed)
            || creator_policy_manager.load(std::memory_order_relaxed)) {
            creator_manager_lost = true;
        }
        sm = sandbox_manager.exchange(nullptr, std::memory_order_acq_rel);
        creator_sm = creator_sandbox_manager.exchange(nullptr, std::memory_order_acq_rel);
        creator_policy = creator_policy_manager.exchange(nullptr, std::memory_order_acq_rel);
        // A Program object made before its creator's sandboxes were attached relies on its call context alone
        // (qore#9396).  Keep every governing manager (including the distinction between all and policy) for stack
        // walks, so deletion leaves the exact restriction and policy state the Program had while alive, without
        // allocating.
        if (keep_context && (sm || creator_sm || creator_policy)) {
            assert(!context_own && !context_creator && !context_policy);
            context_own = std::exchange(sm, nullptr);
            context_creator = std::exchange(creator_sm, nullptr);
            context_policy = std::exchange(creator_policy, nullptr);
            has_context_sandbox.store(true, std::memory_order_release);
        } else if (!keep_context) {
            has_context_sandbox.store(false, std::memory_order_release);
            old_context[0] = std::exchange(context_own, nullptr);
            old_context[1] = std::exchange(context_creator, nullptr);
            old_context[2] = std::exchange(context_policy, nullptr);
        }
        any_sandbox_manager.store(false, std::memory_order_release);
    }
    // outside the lock: a release can destroy a manager
    for (QoreSandboxManager* m : {sm, creator_sm, creator_policy, old_context[0], old_context[1], old_context[2]}) {
        if (m) {
            m->deref(xsink);
        }
    }
    dropPendingCreatorSandbox();
}

void qore_program_private::getCreatorSandboxRefsOrPending(QoreSandboxManager*& creator, QoreSandboxManager*& policy) {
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

void qore_program_private::keepPendingCreatorSandbox(QoreParseCreatorSandbox& pcs) const {
    assert(!pcs.sm && !pcs.policy);
    if (pending_creator_sandbox) {
        pending_creator_sandbox->ref();
        pcs.sm = pending_creator_sandbox;
    }
    if (pending_creator_policy) {
        pending_creator_policy->ref();
        pcs.policy = pending_creator_policy;
    }
    // restricted code on the call stack is sandboxed (see pendCreatorSandbox())
    pcs.sandboxed = pcs.restricted = pending_restricted_caller;
    pcs.mark_restricted = pending_restricted_mark;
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

QoreSandboxContext* qore_program_sandbox_context(const QoreProgram* pgm) {
    if (!pgm) {
        return nullptr;
    }
    qore_program_private* pp = qore_program_private::get(*const_cast<QoreProgram*>(pgm));
    if (!pp->hasSandboxManager()) {
        return nullptr;
    }
    ReferenceHolder<QoreSandboxManager> manager(pp->getSandboxManagerRef(), nullptr);
    // the policy managers of the Program's sandbox, combined as getSandboxManagerRef() combines the others
    ReferenceHolder<QoreSandboxManager> policy(nullptr, nullptr);
    {
        QoreSandboxManager* own_ptr;
        QoreSandboxManager* creator_ptr;
        pp->getSandboxManagerRefs(own_ptr, creator_ptr, true);
        ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
        ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
        if (own && creator) {
            policy = QoreSandboxComposition::combine({own.operator->(), creator.operator->()});
        } else {
            policy = own ? own.release() : creator.release();
        }
    }
    if (!manager && !policy) {
        return nullptr;
    }
    // a context that governs as no sandbox does, which allocates nothing, given the Program's managers
    QoreSandboxContext* ctx = new QoreSandboxContext(nullptr, QoreSandboxContext::CopyGoverning::Copy);
    ctx->manager = manager.release();
    ctx->policy_manager = policy.release();
    ctx->pgm_id = const_cast<QoreProgram*>(pgm)->getProgramId();
    return ctx;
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

bool qore_program_id_has_module_lifetime(qore_program_id_t id) {
    if (!id) {
        return false;
    }
    ModuleProgramPins& pins = module_program_pins();
    std::lock_guard<std::mutex> l(pins.m);
    // the Programs stay allocated while they are listed, also once they have been deleted
    for (const QoreProgram* pgm : pins.pgms) {
        if (pgm->getProgramId() == id) {
            return true;
        }
    }
    return false;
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

bool QoreSandboxComposition::ownsPathLexically(const QoreSandboxManager& manager, const std::string& path) {
    // an intersection declares a path only if every member does (fails closed)
    if (const std::vector<QoreSandboxManager*>* m = members(manager)) {
        for (const QoreSandboxManager* member : *m) {
            if (!ownsPathLexically(*member, path)) {
                return false;
            }
        }
        return !m->empty();
    }
    auto rules = manager.fs_mgr.priv->read();
    if (rules->isDenied(path) || !rules->isInSandboxRoot(path)) {
        return false;
    }
    // the root itself is allowed with QSEC_ALL (setSandboxRoot() adds the rule), so the allowed paths with any mode
    // decide
    return rules->isListedAllowed(path);
}

int QoreSandboxComposition::dbgHeldRuleRead(QoreSandboxManager& sm, const std::function<void()>& change,
        HeldRuleReadInfo& info) {
    auto fs = sm.fs_mgr.priv->read();
    auto net = sm.net_mgr.priv->read();
    // with the lock of a policy's changes held, a change made by the call would wait for itself
    if (fs.locked() || net.locked()) {
        return -1;
    }
    std::vector<std::string> paths = fs->denied_paths;
    std::vector<CIDRRange> ranges = net->denied_ranges;
    info.held_paths_before = paths.size();
    info.held_ranges_before = ranges.size();
    info.batch = QoreSandboxRulesReclaimer::reclaimBatch();
    QoreSandboxRulesReclaimer::Stats before = QoreSandboxRulesReclaimer::getStats();
    change();
    QoreSandboxRulesReclaimer::Stats after = QoreSandboxRulesReclaimer::getStats();
    info.retired = after.retired - before.retired;
    info.pending = after.pending;
    info.held_paths_after = fs->denied_paths.size();
    info.held_ranges_after = net->denied_ranges.size();
    // the ranges are compared by their members: the bytes of the union that a range does not use are not set
    auto same_range = [](const CIDRRange& a, const CIDRRange& b) -> bool {
        if (a.is_ipv6 != b.is_ipv6) {
            return false;
        }
        if (a.is_ipv6) {
            return !memcmp(a.v6.network, b.v6.network, sizeof a.v6.network)
                && !memcmp(a.v6.mask, b.v6.mask, sizeof a.v6.mask);
        }
        return a.v4.network == b.v4.network && a.v4.mask == b.v4.mask;
    };
    info.held_intact = fs->denied_paths == paths
        && std::equal(net->denied_ranges.begin(), net->denied_ranges.end(), ranges.begin(), ranges.end(), same_range);
    info.new_paths = sm.fs_mgr.priv->read()->denied_paths.size();
    info.new_ranges = sm.net_mgr.priv->read()->denied_ranges.size();
    return 0;
}

QoreSandboxComposition::RuleReadStats QoreSandboxComposition::dbgRuleReadStats() {
    RuleReadStats rv;
#ifdef DEBUG
    rv.checked = qore_sandbox_rules_checked_reads.load(std::memory_order_relaxed);
    rv.unprotected = qore_sandbox_rules_unprotected_reads.load(std::memory_order_relaxed);
#endif
    return rv;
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

QoreSandboxManager* QoreSandboxComposition::combineAccount(QoreSandboxManager* governing,
        const std::vector<QoreSandboxManager*>& enclosing) {
    assert(governing);
    std::vector<QoreSandboxManager*> own;
    if (const auto* entries = members(governing)) {
        own = *entries;
    } else {
        own.push_back(governing);
    }
    std::vector<QoreSandboxManager*> flat = own;
    for (QoreSandboxManager* manager : enclosing) {
        if (const auto* entries = members(manager)) {
            flat.insert(flat.end(), entries->begin(), entries->end());
        } else {
            flat.push_back(manager);
        }
    }
    std::sort(flat.begin(), flat.end(), std::less<QoreSandboxManager*>());
    flat.erase(std::unique(flat.begin(), flat.end()), flat.end());
    if (flat.size() == own.size()) {
        // each enclosing sandbox governs the code as well
        governing->ref();
        return governing;
    }
    // the isolation domains of the members are fixed from now on, as in combine()
    for (QoreSandboxManager* member : flat) {
        setGoverns(member);
    }
    // always a new manager: another one with the same members can be the account of code that others of them govern
    auto composition = std::make_shared<const QoreSandboxMembers>(std::move(flat));
    auto account_own = std::make_shared<const std::vector<QoreSandboxManager*>>(std::move(own));
    ReferenceHolder<QoreSandboxManager> result(new QoreSandboxManager, nullptr);
    result->fs_mgr.priv->composition = composition;
    result->fs_mgr.priv->account_own = std::move(account_own);
    result->net_mgr.priv->composition = std::move(composition);
    return result.release();
}

bool QoreSandboxComposition::ownsAccount(const QoreSandboxManager* account, const QoreSandboxManager* member) {
    const auto* own = (account && account->fs_mgr.priv) ? account->fs_mgr.priv->account_own.get() : nullptr;
    return !own || std::find(own->begin(), own->end(), member) != own->end();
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

//! the policy lookup of qore_sandbox_allows_uncontrolled_apis(), with the walk's \a past_trusting
static bool qore_sandbox_policy_allows_uncontrolled_apis(bool past_trusting) {
    bool found = false;
    bool allows = qore_thread_sandbox_allows_uncontrolled_apis(true, &found, past_trusting);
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

bool qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Purpose purpose) {
    // the governing managers are resolved as QoreSandboxManagerHelper(purpose) resolves them, without combining them
    // (which would allocate a composition on every call of an uncontrolled API): the composition allows them only if
    // every member does
    assert(purpose == QoreSandboxManagerHelper::Policy || purpose == QoreSandboxManagerHelper::All);
    if (purpose != QoreSandboxManagerHelper::Policy) {
        return qore_thread_sandbox_allows_uncontrolled_apis(false);
    }
    return qore_sandbox_policy_allows_uncontrolled_apis(true);
}

bool qore_calling_code_sandbox_allows_uncontrolled_apis() {
    // as qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy), where a Program's own manager that
    // governs alone ends the walk also if it allows uncontrolled APIs: the restricted callers of the code do not count
    return qore_sandbox_policy_allows_uncontrolled_apis(false);
}

int64 qore_sandbox_uncontrolled_api_state(QoreSandboxManagerHelper::Purpose purpose) {
    // resolved as qore_sandbox_allows_uncontrolled_apis() resolves the managers (with the restriction of the code,
    // qore#8947), in one walk that also collects the restriction classes that they restrict (qore#7832)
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

std::vector<uint64_t> qore_sandbox_member_ids() {
    std::vector<uint64_t> rv;
    QoreSandboxManagerHelper sm(QoreSandboxManagerHelper::All);
    if (!sm) {
        return rv;
    }
    // a combination is new for each lookup: its members are the sandboxes (they are never combinations themselves)
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm.get())) {
        rv.reserve(members->size());
        for (const QoreSandboxManager* i : *members) {
            assert(!QoreSandboxComposition::members(i));
            rv.push_back(QoreSandboxComposition::getManagerId(i));
        }
    } else {
        rv.push_back(QoreSandboxComposition::getManagerId(sm.get()));
    }
    // the sandboxes of the calls that the code is in, as for the threads that it starts
    QoreEnclosingSandboxes enclosing;
    qore_get_enclosing_sandboxes(enclosing, sm.get(), nullptr, true);
    for (const QoreSandboxManager* i : enclosing.get()) {
        rv.push_back(QoreSandboxComposition::getManagerId(i));
    }
    std::sort(rv.begin(), rv.end());
    rv.erase(std::unique(rv.begin(), rv.end()), rv.end());
    assert(rv.front());
    return rv;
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

bool qore_provenance_is_sandbox_made(const QoreSandboxContext& ctx) {
    // "restricted" is recorded only where a sandbox or a sandboxed Program is involved, never for the restrictions of
    // parse options alone, which are the origin restrictions: it counts also if no manager is recorded (fails closed)
    return ctx.manager || ctx.policy_manager || ctx.provenance_manager || ctx.provenance_policy_manager
        || ctx.restricted || ctx.isolation || ctx.in_build || ctx.origin_sandboxed || ctx.capturer_sandboxed
        || ctx.pgm_id || ctx.app_id || !ctx.program_ids.empty();
}

bool qore_object_is_sandbox_governed(const QoreObject& obj) {
    // only what the object itself recorded when it was created (or copied): not its members, the objects that it
    // refers to or its class's Program (qore#9328); every record is immutable after the construction except the owner,
    // which is set at most once
    const qore_object_private* priv = qore_object_private::get(obj);
    // created in a detached call, which left out of the provenance the sandboxes that governed its creation, or a copy
    // that code that a sandbox governs made, which has the source's provenance instead of its own; created by the code
    // of a sandboxed Program that no manager governed, which records no provenance, or a copy of such an object; or
    // owned by a sandbox, also one that trusted code transferred to it, which that sandbox's code may change
    if (priv->created_detached || priv->created_unmanaged_sandboxed || priv->getSandboxOwner()) {
        return true;
    }
    // no provenance: no sandbox governed the creating code and it had no restrictions of its own
    const QoreSandboxContext* ctx = priv->sandbox_provenance;
    if (!ctx) {
        return false;
    }
    // a sandbox manager governed the creating code; or the code was restricted or acted for restricted code, which a
    // sandbox decides, or ran in a sandboxed Program, though the context records no manager (fails closed)
    return ctx->manager || ctx->policy_manager || ctx->provenance_manager || ctx->provenance_policy_manager
        || ctx->restricted || ctx->capturer_sandboxed;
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
    // the order of the delete operator: system object, shared object (qore#6843), owner (qore#6842), the functional
    // domains of the class (qore#9125)
    if (obj.isSystemObject()) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot delete a system constant object (class '%s')",
            obj.getClassName());
        return -1;
    }
    if (qore_object_private::get(obj)->checkSharedChange(nullptr, xsink, true)) {
        return -1;
    }
    if (qore_check_caller_owns_object(obj, "delete", xsink)) {
        return -1;
    }
    return qore_check_object_delete_domain(obj, "delete", xsink);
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

std::string qore_caller_program_isolation_domain() {
    std::string domain;
    try {
        // code that restricted code created or declared, which runs in another Program as restricted code does
        // (qore#7202): decided as the code that it acts for
        const bool from_restricted = qore_program_is_restricted(qore_foreign_calling_code_program())
            || qore_calling_class_is_restricted();
        QoreProgram* pgm = from_restricted ? nullptr : qore_get_caller_program();
        if (!pgm) {
            return qore_caller_isolation_domain();
        }
        // the sandbox that governs the Program's code (referenced); its domain, or mixed for a composition of the
        // sandboxes of different domains
        ReferenceHolder<QoreSandboxManager> sm(qore_program_private::get(*pgm)->getSandboxManagerRef(), nullptr);
        if (*sm) {
            QoreSandboxComposition::foldIsolationDomain(*sm, domain);
        }
    } catch (std::bad_alloc&) {
        // the sandboxes cannot be resolved: fails closed
        domain = QoreSandboxComposition::MixedIsolationDomain;
    }
    return domain;
}

bool qore_caller_program_allows_raw_sql() {
    // no manager has denied it: every caller may give it
    if (!qore_raw_sql_denied.load(std::memory_order_acquire)) {
        return true;
    }
    try {
        // the code is decided as for qore_caller_program_isolation_domain(): code that restricted code created or
        // declared, which runs in another Program, as the code that it acts for
        const bool from_restricted = qore_program_is_restricted(qore_foreign_calling_code_program())
            || qore_calling_class_is_restricted();
        QoreProgram* pgm = from_restricted ? nullptr : qore_get_caller_program();
        if (!pgm) {
            // every sandbox that governs the code that runs must allow it
            return qore_thread_sandbox_allows_raw_sql();
        }
        // the sandbox that governs the Program's code (referenced); a composition allows it only if every member does
        ReferenceHolder<QoreSandboxManager> sm(qore_program_private::get(*pgm)->getSandboxManagerRef(), nullptr);
        return !*sm || sm->getRawSqlPolicy();
    } catch (std::bad_alloc&) {
        // the sandboxes cannot be resolved: fails closed
        return false;
    }
}

int qore_check_caller_raw_sql_intern(ExceptionSink* xsink) {
    // the sandboxes of the calling code allow it SQL text
    if (qore_caller_program_allows_raw_sql()) {
        return 0;
    }
    // the code of a library module (of a trusted module path, not a module that a tenant or restricted code chose) runs
    // the SQL that it writes itself or that it decided to take from its caller
    if (qore_builtin_caller_is_library_code()) {
        return 0;
    }
    xsink->raiseException("DB-SANDBOX-ERROR", "code whose sandbox refuses SQL text cannot give SQL text to run on a "
        "connection: it is SQL text, which the database runs as it is (SandboxManager::setRawSqlAllowed())");
    return -1;
}

bool qore_is_plain_sql_name(const char* p, size_t len) {
    if (!p || !len || len > 256) {
        return false;
    }
    // true at the start of the name and of the name after the schema
    bool start = true;
    bool schema = false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c == '.') {
            // one schema, which is not empty
            if (start || schema) {
                return false;
            }
            schema = true;
            start = true;
            continue;
        }
        // the C locale's classes, whatever the locale of the process
        const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        if (start) {
            if (!letter) {
                return false;
            }
            start = false;
            continue;
        }
        if (!letter && !(c >= '0' && c <= '9') && c != '$') {
            return false;
        }
    }
    // a name after the schema
    return !start;
}

int qore_check_caller_sql_names_intern(const QoreString* table, const QoreListNode* columns,
        ExceptionSink* xsink) {
    assert(xsink);
    // the sandboxes of the calling code allow it SQL text, or the code of a library module writes or decides the names
    if (qore_caller_program_allows_raw_sql() || qore_builtin_caller_is_library_code()) {
        return 0;
    }
    // the names are not given in the message: they are not names, and can be in any encoding
    if (!table || !qore_is_plain_sql_name(table->c_str(), table->size())) {
        xsink->raiseException("DB-SANDBOX-ERROR", "code whose sandbox refuses SQL text cannot give a table name of a "
            "native bulk load that is not only a name, with an optional schema: the driver writes it into the SQL as "
            "it is (SandboxManager::setRawSqlAllowed())");
        return -1;
    }
    if (columns) {
        ConstListIterator li(columns);
        while (li.next()) {
            QoreStringDataHelper name(li.getValue());
            if (!name || !qore_is_plain_sql_name(name.c_str(), name.size())) {
                xsink->raiseException("DB-SANDBOX-ERROR", "code whose sandbox refuses SQL text cannot give a column "
                    "name of a native bulk load (column %d) that is not only a name, with an optional schema: the "
                    "driver writes it into the SQL as it is (SandboxManager::setRawSqlAllowed())",
                    static_cast<int>(li.index() + 1));
                return -1;
            }
        }
    }
    return 0;
}

int qore_transfer_object_to_program(QoreObject& obj, QoreProgram& pgm, ExceptionSink* xsink) {
    assert(xsink);
    // the code that transfers: trusted code that serves no sandboxed code (the host provisions the object for the
    // Program, not for a caller; an object for a sandboxed caller that it serves is transferred with
    // qore_transfer_object_to_caller())
    const QoreProgram* cur = getProgram();
    const qore_class_private* class_ctx = runtime_get_class();
    if ((cur && qore_program_is_sandboxed(cur)) || (class_ctx && class_ctx->isSandboxedCode())
            || qore_caller_is_sandboxed()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "code that is sandboxed or acts for sandboxed code cannot "
            "transfer an object to a Program");
        return -1;
    }
    // a process-wide object is never given to one tenant
    if (obj.isSystemObject()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "a system constant object (class '%s') cannot be transferred",
            obj.getClassName());
        return -1;
    }
    qore_object_private* priv = qore_object_private::get(obj);
    if (priv->isShared()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "a shared object (class '%s') cannot be transferred",
            obj.getClassName());
        return -1;
    }
    if (priv->getSandboxOwner()) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' that a sandbox owns already cannot be "
            "transferred", obj.getClassName());
        return -1;
    }
    QoreSandboxProgramOwnerError err;
    QoreSandboxContext* owner = qore_sandbox_program_owner_context(pgm, priv->sandbox_provenance, err);
    if (!owner) {
        switch (err) {
            case QoreSandboxProgramOwnerError::OtherSandbox:
                xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' that was created for the code "
                    "of another sandbox cannot be transferred to the Program", obj.getClassName());
                break;
            case QoreSandboxProgramOwnerError::MixedTenants:
                xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' cannot be transferred to a "
                    "Program that the sandboxes of several tenants govern", obj.getClassName());
                break;
            case QoreSandboxProgramOwnerError::NoMemory:
                xsink->raiseException("SANDBOX-ACCESS-ERROR", "the sandboxes of an object of class '%s' and of the "
                    "Program could not be compared (out of memory); the object is not transferred",
                    obj.getClassName());
                break;
            default:
                xsink->raiseException("SANDBOX-ACCESS-ERROR", "an object of class '%s' can only be transferred to a "
                    "Program whose code a sandbox at the enforcement level of tenant isolation governs",
                    obj.getClassName());
                break;
        }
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

//! Returns true if the process-wide registration checks treat the caller as governed code (qore#6948): a sandbox
//! governs it, or it may not read external information (PO_NO_EXTERNAL_INFO in its effective restrictions, also
//! through a lent object or Program), as for host secrets (qore_caller_may_receive_host_secrets())
/** The other parse-option restrictions do not make code governed: they restrict what the code can reach and claim
    no isolation.  Not under a module initialization barrier for the code that loads library code, as
    qore_caller_is_sandboxed(); fails closed and throws nothing: a sandbox that cannot be resolved (out of memory)
    makes the code governed (qore_caller_is_sandboxed() contains std::bad_alloc), and the checks of the external
    information restriction read only the thread's records
*/
static bool qore_caller_registration_governed() {
    return qore_caller_is_sandboxed() || !qore_caller_may_read_external_info();
}

bool qore_process_wide_registration_allowed() {
    try {
        return !qore_caller_registration_governed();
    } catch (...) {
        // fails closed
        return false;
    }
}

namespace {
int qore_process_wide_registration_decision(const QoreValue* values, size_t count, std::string* desc,
    QoreRegisteredObjectList* collect = nullptr, bool* governed = nullptr, bool publication = false,
    bool refuse_tenant_made = false);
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
//! the class whose objects describe classes, and the function that returns the class (qore#7745): one that holds
//! the Program that declared the class (qore#6948), or one registered with the function of API 2.4 that cannot, whose
//! objects are refused; a function is stored last and read first, so that a function that is read comes with its
//! class, and a registration clears the other function
std::atomic<qore_classid_t> sandbox_class_descriptor_cid{0};
std::atomic<q_sandbox_described_class_t> sandbox_class_descriptor_fn{nullptr};
std::atomic<q_sandbox_held_described_class_t> sandbox_held_class_descriptor_fn{nullptr};
}

namespace {
//! how the value-aware registration checks judge the private data of a builtin class (qore#7745): value-free
//! (nullptr visitor) or visited; a class that has no entry is refused
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::shared_mutex> private_data_rule_lock_storage;
std::shared_mutex& private_data_rule_lock = private_data_rule_lock_storage.value;
// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkSharedMutex> private_data_rule_fork_handler(private_data_rule_lock,
    QFLR_PRIVATE_DATA_RULES, "private_data_rules");
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<qore_classid_t, q_private_data_values_t>> private_data_rules_storage;
std::unordered_map<qore_classid_t, q_private_data_values_t>& private_data_rules = private_data_rules_storage.value;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_set<qore_classid_t>> private_data_registrable_storage;
//! the classes with a visitor that declared that their objects may be held by a registered object (qore#6948)
std::unordered_set<qore_classid_t>& private_data_registrable = private_data_registrable_storage.value;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_set<qore_classid_t>> private_data_immutable_storage;
//! the classes with a visitor whose private data no method changes after the object is created (qore#6948)
std::unordered_set<qore_classid_t>& private_data_immutable = private_data_immutable_storage.value;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const std::type_info*, q_call_reference_values_t>>
    call_reference_visitors_storage;
//! the visitors of the call reference classes of modules, by the address of the type_info object of the exact class,
//! as qore_call_reference_registration_kind() compares them; protected by private_data_rule_lock
std::unordered_map<const std::type_info*, q_call_reference_values_t>& call_reference_visitors
    = call_reference_visitors_storage.value;

//! returns the visitor of the exact class of \a ref, or nullptr if the class registered none
q_call_reference_values_t call_reference_values_visitor(const ResolvedCallReferenceNode* ref) {
    std::shared_lock<std::shared_mutex> l(private_data_rule_lock);
    auto i = call_reference_visitors.find(&typeid(*ref));
    return i == call_reference_visitors.end() ? nullptr : i->second;
}

//! true if the private data of the class is never changed after its object is created (qore#6948)
static bool private_data_is_immutable(qore_classid_t cid) {
    std::shared_lock<std::shared_mutex> l(private_data_rule_lock);
    return private_data_immutable.find(cid) != private_data_immutable.end();
}

//! set while the marking walk of a registration runs a private-data visitor (qore#6948): the values that the
//! declarations that a reflection object designates hold are not marked (QoreDeclarationValuesForCheck)
static constinit thread_local bool qore_private_data_visit_for_mark = false;

//! set while the walk of a store of host code in a registered object runs a private-data visitor (qore#9346), which
//! leaves out the contents of the event queue of a datasource or a pool, as the marking walk of a registration does
//! (qore_private_data_visit_marks())
static constinit thread_local bool qore_private_data_visit_for_store = false;

//! set when a private-data visitor gives the values that declarations hold (QoreDeclarationValuesForCheck): the
//! check of a registration does not collect the objects that it reaches through them for the mark (qore#6948)
static constinit thread_local bool qore_private_data_visit_decl_values = false;

//! set while a check or a marking walk runs that takes no lock that is held (no_wait), as its thread may hold the
//! lock of an object: a private-data visitor that reads a variable then reports a lock held as busy rather than
//! waiting for it (qore#6948)
static constinit thread_local bool qore_private_data_visit_no_wait = false;

//! the object whose private data the check or the marking walk of a registration reads with a private-data visitor
//! now (qore#6948): the visitor of a class whose private data shares state with other objects records it there
//! (SqlMutationContext::appendValuesForCheck())
static constinit thread_local QoreObject* qore_private_data_visit_obj = nullptr;

}

QoreObject* qore_private_data_visit_object() {
    return qore_private_data_visit_obj;
}

bool qore_private_data_visit_marks() {
    return qore_private_data_visit_for_mark || qore_private_data_visit_for_store;
}

bool qore_private_data_visit_waits() {
    return !qore_private_data_visit_no_wait;
}

namespace {

//! sets the object whose private data a walk reads for the call of a visitor, and restores the previous one
class QoreVisitObjectScope {
public:
    //! a visitor takes only a transient reference to the object, which it does not change
    QoreVisitObjectScope(const QoreObject* obj) : saved(qore_private_data_visit_obj) {
        qore_private_data_visit_obj = const_cast<QoreObject*>(obj);
    }
    ~QoreVisitObjectScope() {
        qore_private_data_visit_obj = saved;
    }

private:
    QoreObject* saved;
};

//! sets a thread-local flag for a scope and restores its value at the end, also when an exception ends it
class QoreThreadFlagScope {
public:
    QoreThreadFlagScope(bool& flag, bool value) : flag(flag), saved(flag) {
        flag = value;
    }

    ~QoreThreadFlagScope() {
        flag = saved;
    }

private:
    bool& flag;
    bool saved;
};

//! returns 1 if the private data of the class is value-free, 2 if it has a visitor (set in \a visitor) and is
//! registrable, 3 if it has a visitor (set in \a visitor) and is not registrable, 0 if it has no rule (it is refused)
/** A visitor only makes the values of the private data readable for the checks of code that no sandbox governs; an
    object of a class whose visitor is not registrable (3) is judged as one with no rule by the checks of governed
    code and by the marking walk of a registration (qore#6948, qore#7882)
*/
int private_data_rule(qore_classid_t cid, q_private_data_values_t& visitor) {
    std::shared_lock<std::shared_mutex> l(private_data_rule_lock);
    auto i = private_data_rules.find(cid);
    if (i == private_data_rules.end()) {
        return 0;
    }
    visitor = i->second;
    if (!visitor) {
        return 1;
    }
    return private_data_registrable.find(cid) != private_data_registrable.end() ? 2 : 3;
}

//! returns true if the marking walk of code that no sandbox governs reads the private data of the class with ID
//! \a cid although its visitor is not registrable: a Datasource or a DatasourcePool
/** The check of a registration of such code reads the observers of their mutation contexts, and records the object in
    each context that it reads, so that a change made through another object that shares the context or is the
    original of one is checked against it.  An object that such code registers by storing it in a registered object
    is marked by this walk only, which reads them as that check does: an observer that runs the code of a sandboxed
    Program refuses the store, and the object is recorded in the contexts (qore#6948)
*/
bool private_data_host_mark_reads(qore_classid_t cid) {
    return cid == CID_DATASOURCE || cid == CID_DATASOURCEPOOL;
}

//! returns true if the marking walk of code that no sandbox governs reads the private data of the class with ID
//! \a cid: it has a registrable visitor (or private_data_host_mark_reads()), and is not a queue, whose contents are
//! channel data (qore#7882)
bool private_data_needs_read(qore_classid_t cid) {
    if (cid == CID_QUEUE) {
        return false;
    }
    q_private_data_values_t visitor = nullptr;
    int rule = private_data_rule(cid, visitor);
    return rule == 2 || (rule == 3 && private_data_host_mark_reads(cid));
}

//! returns true if a store of code that no sandbox governs in a registered object reads or judges the private data of
//! the class with ID \a cid (QoreRegisteredGraphMarker::readStoredPrivateData(); qore#9346): it has a visitor, or no
//! rule at all; not a queue, whose contents are channel data (qore#7882)
bool private_data_store_needs_read(qore_classid_t cid) {
    if (cid == CID_QUEUE) {
        return false;
    }
    q_private_data_values_t visitor = nullptr;
    return private_data_rule(cid, visitor) != 1;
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

void qore_class_set_private_data_registrable(const QoreClass* cls) {
    assert(cls);
    std::unique_lock<std::shared_mutex> l(private_data_rule_lock);
    private_data_registrable.insert(cls->getID());
}

void qore_class_set_private_data_immutable(const QoreClass* cls) {
    assert(cls);
    std::unique_lock<std::shared_mutex> l(private_data_rule_lock);
    private_data_immutable.insert(cls->getID());
}

void qore_call_reference_set_values_visitor(const std::type_info& type, q_call_reference_values_t visitor) {
    assert(visitor);
    std::unique_lock<std::shared_mutex> l(private_data_rule_lock);
    call_reference_visitors[&type] = visitor;
}

void qore_register_sandbox_class_descriptor(qore_classid_t cid, q_sandbox_described_class_t fn) {
    sandbox_held_class_descriptor_fn.store(nullptr, std::memory_order_release);
    sandbox_class_descriptor_cid.store(cid, std::memory_order_relaxed);
    sandbox_class_descriptor_fn.store(fn, std::memory_order_release);
}

void qore_register_sandbox_held_class_descriptor(qore_classid_t cid, q_sandbox_held_described_class_t fn) {
    sandbox_class_descriptor_fn.store(nullptr, std::memory_order_release);
    sandbox_class_descriptor_cid.store(cid, std::memory_order_relaxed);
    sandbox_held_class_descriptor_fn.store(fn, std::memory_order_release);
}

namespace {
//! the limit that a value exceeds (qore_value_limit_desc())
enum class QoreValueLimit {
    //! nested too deeply
    Depth,
    //! too many graph nodes: lists, hashes, objects, closures and call references, each counted once (the walks of
    //! the registration and publication checks and of the marking of a registered value; qore#6947)
    Nodes,
    //! too many values
    Values,
};

//! the remedy of a value that the whole process shares (a registration, a publication, a new value of a registered
//! object) that is refused for its size (qore_value_limit_desc())
const char* const QoreSharedValueLimitRemedy = "keep large or deeply nested data out of a value that the whole "
    "process shares, and create it in the code that uses it, for example when a registered factory creates its "
    "object";

//! Returns the description of a value that exceeds a limit of the check of a value that the whole process shares (a
//! registration, a publication, a change of a registered object, the value of a lazy shared value), with the limits
//! and the remedy (qore#8245); may throw std::bad_alloc
/** The depth is counted below the value itself: the value is at depth 0, and a value with \a max_depth levels of
    nesting below it passes; the count of values includes the value itself.  The walks that also bound the graph
    nodes (\a max_nodes; qore#6947) count every value that they visit, scalars included and a node reached again
    counted again, against \a max_values, and each graph node once against \a max_nodes

    @param limit the limit that the value exceeds
    @param max_depth the deepest nesting that the check follows
    @param max_values the most values that the check visits, over the whole value
    @param what what the value is too large for, ex: \c "checked"
    @param remedy the remedy that follows the limits, or nullptr for a description that a message continues with a
    remedy of its own
    @param subject the value described, followed by the limit that it exceeds
    @param plural true if \a subject names several values (\c "are nested", \c "hold")
    @param max_nodes the most graph nodes that the check visits, over the whole value, or 0 for a check that does not
    bound them (then \a limit is not QoreValueLimit::Nodes)
*/
std::string qore_value_limit_desc(QoreValueLimit limit, size_t max_depth, size_t max_values,
        const char* what = "checked", const char* remedy = QoreSharedValueLimitRemedy,
        const char* subject = "a value that", bool plural = false, size_t max_nodes = 0) {
    assert(limit != QoreValueLimit::Nodes || max_nodes);
    std::string rv = subject;
    switch (limit) {
        case QoreValueLimit::Depth:
            rv += plural ? " are nested too deeply" : " is nested too deeply";
            break;
        case QoreValueLimit::Nodes:
            rv += plural ? " hold too many graph nodes" : " holds too many graph nodes";
            break;
        case QoreValueLimit::Values:
            rv += plural ? " hold too many values" : " holds too many values";
            break;
    }
    rv += " to be ";
    rv += what;
    rv += " (the check follows at most " + std::to_string(max_depth) + " levels of nesting below the value itself";
    if (max_nodes) {
        rv += ", visits at most " + std::to_string(max_nodes) + " graph nodes (lists, hashes, objects, closures and "
            "call references) and at most " + std::to_string(max_values) + " values in all";
    } else {
        rv += " and visits at most " + std::to_string(max_values) + " values in all";
    }
    if (remedy) {
        rv += "; ";
        rv += remedy;
    }
    rv += ")";
    return rv;
}

//! The check of the values of a process-wide registration (qore_sandbox_value_is_detached(); qore#7745)
/** Walks the value and everything that it holds: the elements of lists and hashes, the members of objects at every
    access level (from their internal storage), and the objects of method references; each object and call reference
    is tested for sandbox provenance, restrictions of its creator and code of a sandboxed Program.  Each container,
    object and call reference is visited once, so cycles end; fails closed when the value is nested too deeply or
    holds too many values, when the members of an object cannot be read now, and for a value whose target it cannot
    judge (a reference, a weak reference to a hash or list)
*/
//! set by qore_private_data_values_busy() (qore#7882)
thread_local bool qore_private_data_visit_busy = false;

//! true while a walk calls a private-data visitor, which then keeps the values that a refusing visitor read
//! (QoreDeclarationValuesForCheck::releaseAfterWalk(); qore#6948)
static constinit thread_local bool qore_private_data_visit_keeps = false;
//! the values that the visitor that a walk called last read before it refused the object, released with the walk
static constinit thread_local QoreListNode* qore_private_data_visit_deferred = nullptr;

//! Calls a visitor of private data or of a call reference for a walk, which releases what the visitor read with its
//! other values (qore#6948)
/** \a keep gets the list that the visitor returns, or that it read before it refused the object (see
    QoreDeclarationValuesForCheck::releaseAfterWalk()); its entry is reserved by the caller, so that no allocation
    fails here, and it is removed when there is no list

    @return the list that the visitor returned, or nullptr if it refused the object
*/
template <typename Visitor, typename Holder>
static QoreListNode* qore_call_private_data_visitor(Visitor visitor, Holder* pd, std::vector<QoreValue>& keep) {
    assert(!qore_private_data_visit_deferred);
    QoreListNode* values;
    {
        QoreThreadFlagScope ks(qore_private_data_visit_keeps, true);
        values = visitor(pd);
    }
    QoreListNode* deferred = qore_private_data_visit_deferred;
    qore_private_data_visit_deferred = nullptr;
    if (values) {
        assert(!deferred);
        keep.back() = QoreValue(values);
    } else if (deferred) {
        // released when the walk is, not while the visitor's caller may hold a lock (no_wait)
        keep.back() = QoreValue(deferred);
    } else {
        keep.pop_back();
    }
    return values;
}

//! the walks of the thread that its cancellation or an interrupt or a limit of its code stopped
/** see qore_value_check_stops() */
static thread_local constinit unsigned qore_value_check_stop_count = 0;

#ifdef DEBUG
//! the try-lock of the next publication walk of the thread that reports busy (1 for the first), 0 for none (tests,
//! qore#6945)
thread_local int qore_dbg_publication_busy_n = 0;
//! the top-level publication calls of the thread that run before the one that qore_dbg_publication_busy_n applies to
//! (tests, qore#8245)
thread_local int qore_dbg_publication_busy_skip = 0;
//! true while the thread publishes a value (qore_freeze_published_objects()), so that only its try-locks count
//! (qore#6945)
thread_local bool qore_dbg_publication_active = false;

//! the next governed publication of the thread fails to resolve its publisher (1) or to compare the creators of its
//! detached objects (2), as a failed allocation does; 0 for none (tests, qore#8574)
thread_local int qore_dbg_publication_resolve_fail = 0;

//! returns true for the try-lock of the publication walk that a test makes report busy (qore#6945)
bool qore_dbg_publication_busy_take() {
    if (!qore_dbg_publication_active || qore_dbg_publication_busy_n <= 0) {
        return false;
    }
    return !--qore_dbg_publication_busy_n;
}

//! the code that the registration check of the thread runs with each object whose members it has read, before it
//! checks them, until it is cleared (tests, qore#7882)
thread_local ResolvedCallReferenceNode* qore_dbg_registration_check_hook = nullptr;
//! the checks of the changes of registered objects that the thread made (qore_registered_changes_check(); tests)
thread_local int64 qore_dbg_registered_change_check_count = 0;
//! > 0 if a checkpoint of a check of the values of a governed change in the thread stops it as a limit would:
//! 1 stops on the next checkpoint, n > 1 skips n - 1 checkpoints first (tests, qore#7882, qore#8245)
thread_local int qore_dbg_registered_change_check_stop = 0;

bool qore_dbg_registered_change_check_stop_take() {
    if (!qore_dbg_registered_change_check_stop) {
        return false;
    }
    if (qore_dbg_registered_change_check_stop == 1) {
        qore_dbg_registered_change_check_stop = 0;
        return true;
    }
    --qore_dbg_registered_change_check_stop;
    return false;
}
//! Process-wide override for the graph-node limit of publication and detached-value walks; 0 uses MaxNodes
//! (tests, qore#6947)
std::atomic<size_t> qore_dbg_publication_node_limit_val{0};
//! Process-wide override for the value bound of the registration and publication walks; 0 uses MaxSteps (tests)
std::atomic<size_t> qore_dbg_registration_step_limit_val{0};
//! Process-wide count of publication check walks (tests, qore#6947)
std::atomic<int64> qore_dbg_publication_walk_count_val{0};
#endif

namespace {
//! The cause of a refusal that names the origin of a value (qore#8245): \c arg.cause of the exception of a refused
//! Qore::SandboxManager::checkPublication()
enum QoreRefusedOriginCause : unsigned char {
    QRO_NONE = 0,
    //! the value records the provenance of a sandbox
    QRO_SANDBOX_PROVENANCE,
    //! the value runs the code of a sandboxed Program or is of a class that sandboxed code declared
    QRO_SANDBOXED_CODE,
};

//! Returns the name of a cause, as documented for Qore::SandboxManager::checkPublication()
const char* qore_refused_origin_cause_name(QoreRefusedOriginCause cause) {
    switch (cause) {
        case QRO_SANDBOX_PROVENANCE: return "sandbox-provenance";
        case QRO_SANDBOXED_CODE: return "sandboxed-code";
        default: return nullptr;
    }
}

//! Receives the cause of the last refusal that named the origin of a value on this thread, with the description that
//! it gave, so that a caller takes the cause only for the description that it raises
struct QoreRefusedOriginSink {
    QoreRefusedOriginCause cause = QRO_NONE;
    std::string desc;
};

//! the sink of the current thread's publication check, if any
thread_local QoreRefusedOriginSink* qore_refused_origin_sink = nullptr;

//! Sets the sink of the current thread for the lifetime of the object, and restores the previous one
class QoreRefusedOriginSinkScope {
public:
    QoreRefusedOriginSinkScope(QoreRefusedOriginSink* sink) : prev(qore_refused_origin_sink) {
        qore_refused_origin_sink = sink;
    }

    ~QoreRefusedOriginSinkScope() {
        qore_refused_origin_sink = prev;
    }

    QoreRefusedOriginSinkScope(const QoreRefusedOriginSinkScope&) = delete;
    QoreRefusedOriginSinkScope& operator=(const QoreRefusedOriginSinkScope&) = delete;

private:
    QoreRefusedOriginSink* prev;
};
}

//! Appends to \a desc why a value that a sandbox governs is refused for its origin (qore#8245)
/** Each cause gives the remedy that applies to it: a value that records the provenance of a sandbox is created in
    Qore::SandboxManager::callDetached(); one that runs the code of a sandboxed Program, with code that no sandbox
    governs.  Only a sandbox refuses a value for its origin: the restrictions (parse options) of the code that created
    it or declared its class, without a sandbox, are recorded but refuse nothing, as such code needs no protection.
    May throw std::bad_alloc.

    @param desc the description of the value, to which the cause is appended
    @param provenance true if the value records the provenance of a sandbox, false if it runs the code of a sandboxed
    Program or is of a class that sandboxed code declared
*/
static void qore_append_refused_origin(std::string& desc, bool provenance) {
    QoreRefusedOriginCause cause;
    if (provenance) {
        cause = QRO_SANDBOX_PROVENANCE;
        desc += " that records the provenance of a sandbox (create the value in SandboxManager::callDetached())";
    } else {
        cause = QRO_SANDBOXED_CODE;
        desc += " that runs the code of a sandboxed Program or is of a class that sandboxed code declared (create the "
            "value with code and classes that no sandbox governs)";
    }
    if (qore_refused_origin_sink) {
        qore_refused_origin_sink->desc = desc;
        qore_refused_origin_sink->cause = cause;
    }
}

//! Returns true if the provenance that a value records names a sandbox, false if it records only the restrictions of
//! the code that created it (qore#8245)
/** Restricted code without a sandbox that creates an object of a library class, or a call reference to library code,
    records a provenance with its restrictions and no sandbox (QoreSandboxContext::origin_restrictions, qore#6520)
*/
static bool qore_provenance_names_sandbox(const QoreSandboxContext& ctx) {
    return ctx.manager || ctx.policy_manager || ctx.provenance_manager || ctx.provenance_policy_manager
        || ctx.origin_sandboxed || ctx.capturer_sandboxed || !ctx.program_ids.empty();
}

//! true if \a ctx, the provenance of an object or a call reference, records only the restrictions of the code that
//! created it: no sandbox, no restricted creator, only origin restrictions or the restrictions for the creation of
//! Programs that the creating thread carried (qore#8245: code with restricting parse options and no sandbox); the
//! rule of a publication of host code (ruling (b) of qore#6948) refuses such a creator
static bool qore_provenance_records_restrictions_only(const QoreSandboxContext& ctx) {
    return !qore_provenance_names_sandbox(ctx) && !ctx.restricted
        && (ctx.origin_restrictions || ctx.program_creation.carries());
}

//! true if \a ctx, the provenance or the detached creator of an object, is the code of a trusted sandbox: code that is
//! not restricted, neither by its sandbox nor by its parse options, under no isolation domain (qore#6948)
/** The isolation domain is that of each sandbox that governed the creating code; QoreSandboxContext::isolation is only
    that of a trusted build that the code ran in.  A composition with a member that has a domain, or with members of
    different domains (the mixed domain), has a domain here, and a context that names a sandbox but records none of its
    managers is refused, as its domain is not known (fails closed).  Allocates nothing
*/
static bool qore_provenance_is_trusted_sandbox(const QoreSandboxContext& ctx) {
    if (ctx.restricted || ctx.policy_restricted || ctx.isolation || qore_provenance_records_restrictions_only(ctx)
        || ctx.origin_restrictions.hasAny(qore_restricting_domain_options())) {
        return false;
    }
    bool known = false;
    // (one manager is usually recorded more than once)
    const QoreSandboxManager* last = nullptr;
    for (const QoreSandboxManager* sm : {ctx.manager, ctx.policy_manager, ctx.provenance_manager,
            ctx.provenance_policy_manager}) {
        if (sm && sm != last) {
            last = sm;
            if (QoreSandboxComposition::hasIsolationDomain(sm)) {
                return false;
            }
            known = true;
        }
    }
    return known;
}

//! true if the code of a trusted sandbox created \a obj: a publication of code that no sandbox governs judges it by
//! its class and what it holds, not by its origin (ruling (b) of qore#6948)
/** An object that the code created in SandboxManager::callDetached() records no provenance: the sandboxes that governed
    its creation are judged instead.  The check of a publication and its marking walk both use this rule, so that they
    agree on every object
*/
static bool qore_object_is_trusted_sandbox_made(const QoreObject* obj) {
    const qore_object_private* opriv = qore_object_private::get(*obj);
    const QoreSandboxContext* made_by = opriv->sandbox_provenance;
    if (!made_by && opriv->createdDetached()) {
        made_by = opriv->getDetachedCreator();
    }
    return made_by && qore_provenance_is_trusted_sandbox(*made_by);
}

//! the longest chain of references (a variable that holds a reference to a variable that holds one ...) that the
//! walks follow from a reference that the value holds (qore#9043)
constexpr size_t QoreRegisteredGraphMarkerMaxReferenceChain = 256;

//! true if \a o is frozen (marked as shared) or a constant of the process: an object that a strict publication does
//! not freeze, or that the check of a published value reaches, is accepted only then (qore#8992); the walk of such a
//! check stops only at an object that passed such a check before (see QoreDetachedValueCheck::setCheckedLeaves())
static bool qore_publication_object_is_frozen(const QoreObject& o) {
    const qore_object_private* opriv = qore_object_private::get(o);
    return opriv->process_constant || opriv->isShared();
}

//! Returns true if the private data of the builtin class \a cid, which declares no rule for the walks, holds no
//! values: no Qore value, object or code that the check of a restricted origin would have to read (qore#8245)
/** The check of a restricted origin (QoreDetachedValueCheck::setRestrictedOrigin()) accepts such private data, and
    refuses the private data of every other class with no rule, which can hold values that the check cannot read
    (fails closed).  A class is listed here only if its private data holds only scalars, strings, handles of the
    operating system, its own object or the private data of other classes listed here; the classes whose private data
    declares a rule (\c noQoreValues or a visitor, such as Mutex, Counter, Queue or File) are not listed, as their rule
    decides, and neither are Program and ProgramControl, which the check accepts on their own: their values are their
    global state, which no walk follows.  The rest of the builtin classes with private data and no rule (the
    iterators of lists and hashes, the streams that wrap other streams, Socket, Datasource and the poll operations,
    for example) can hold values and are refused.
*/
static bool qore_private_data_holds_no_values(qore_classid_t cid) {
    return cid == CID_EVENTNOTIFIER || cid == CID_SANDBOXMANAGER || cid == CID_SANDBOXNETWORKLEASE
        || cid == CID_ABSTRACTTHREADRESOURCE || cid == CID_CANCELLATIONSCOPE || cid == CID_HOSTATTESTATION
        || cid == CID_HOSTATTESTATIONSNAPSHOT || cid == CID_REGEXMATCHITERATOR || cid == CID_SCANNER
        || cid == CID_STRINGCHARITERATOR || cid == CID_STRINGITERATOR || cid == CID_STRINGREGEXSPLITITERATOR
        || cid == CID_STRINGSPLITITERATOR;
}

class QoreDetachedValueCheck {
public:
    //! the deepest nesting that is checked
    static constexpr size_t MaxDepth = 256;
    //! the most graph nodes (lists, hashes, objects, call references/closures) that are checked
    static constexpr size_t MaxNodes = 1000000;

    //! returns the active graph-node limit (default MaxNodes; debug builds may lower it for tests)
    static size_t maxNodes() {
#ifdef DEBUG
        size_t lim = qore_dbg_publication_node_limit_val.load(std::memory_order_relaxed);
        if (lim > 0) {
            return lim;
        }
#endif
        return MaxNodes;
    }

    //! the most values (scalars included) that a walk visits in all, a node visited again included
    /** An absolute bound of the work of every walk, independent of the limits of the calling code's sandbox; the
        checkpoint of check(), every 4096 values, applies it with those limits, and so does the checkpoint of the
        walk that marks a value as registered (QoreRegisteredGraphMarker::cancelled()), also for code that no sandbox
        governs, so a walk is refused, with an error that names this bound, at the first checkpoint past it.
        16,000,000 is 16 times the largest walk of a real graph that a publication makes, the eager action set of a
        large REST schema (1,000,667 values, of which 118,340 graph nodes, for the check; 1,029,730 values for the
        walk that marks the same graph as registered), so that such graphs pass with headroom while MaxNodes bounds
        the nodes (qore#6947)
    */
    static constexpr size_t MaxSteps = 16000000;

    //! returns the active value bound (default MaxSteps; debug builds may lower it for tests)
    static size_t maxSteps() {
#ifdef DEBUG
        size_t lim = qore_dbg_registration_step_limit_val.load(std::memory_order_relaxed);
        if (lim > 0) {
            return lim;
        }
#endif
        return MaxSteps;
    }

    //! \a deep: also what objects, closures and the private data of builtin classes hold
    //! \a strict_governed: true for sandbox-governed callers (also refuse non-sandbox parse-option origin restrictions
    //! and builtin private data without a value rule); false for ungoverned callers (still refuse all sandbox
    //! provenance, sandboxed-Program code, and any sandboxed value reached through containers, members, closures,
    //! method references, or builtin value visitors)
    QoreDetachedValueCheck(std::string* desc, bool deep = true, bool strict_governed = true)
            : desc(desc), deep(deep), strict_governed(strict_governed) {
    }

    //! The walk of the check that also collects the objects that it visits, to mark them as registered (qore#7882)
    /** The objects are referenced and added to \a collect, which the caller releases.  The values of the private
        data of a Queue are its contents, which are channel data and not part of the graph: they are checked, but not
        collected.

        @param collect the objects visited
    */
    QoreDetachedValueCheck(QoreRegisteredObjectList& collect, std::string* desc = nullptr,
            bool strict_governed = true)
            : desc(desc), deep(true), strict_governed(strict_governed), collect(&collect) {
    }

    //! Counts the graph nodes that the check visits in \a shared_nodes, and all values visited in \a shared_steps_ptr,
    //! which a walk shares with its other checks, so that MaxNodes bounds all of them together, and checks the limits
    //! of the calling code's sandbox and the cancellation of the thread every 4096 values (see stopped()); for the
    //! checked marking walk (qore#7882, qore#6947)
    void shareBudget(size_t* shared_nodes, size_t* shared_steps_ptr = nullptr) {
        shared_count = shared_nodes;
        shared_steps = shared_steps_ptr;
    }

    //! true if the limits of the calling code's sandbox, or a cancellation of the thread, stopped the check
    bool stopped() const {
        return stopped_by_limit;
    }

    //! Makes the check the check of a publication (qore_freeze_published_objects(); qore#6945)
    /** It then waits for no lock: an object whose members, or a closure whose captured variable, another thread holds
        locked, or private data whose visitor reports a lock held, fails the check as busy (see busy()); the limits
        of the calling code's sandbox (\a governed; for code that no sandbox governs only the cancellation and the
        interrupts of the thread) are checked every 4096 values.

        @param governed true if a sandbox governs the calling code
        @param host true for a publication of code that no sandbox governs (or the trusted build of a lazy value):
        then a reference is followed to the storage that it designates, as the marking walk of a host registration
        follows it (qore#9043), a weak reference to a list or a hash is not followed, as in that walk, and the private
        data of a builtin class with no rule is not read, rather than refused
    */
    void setPublication(bool governed, bool host) {
        no_wait = true;
        publication = true;
        pub_governed = governed;
        pub_host = host;
        host_walk = host;
    }

    //! Makes the check of a publication wait for the locks of objects and of captured variables (qore#9880)
    /** As the check of a registration does; called after setPublication(), only by a thread that holds no such lock.  A
        lock that a private-data visitor finds held still fails the check as busy (see busy())
    */
    void setWaitForLocks() {
        assert(publication && pub_host);
        no_wait = false;
    }

    //! Makes the check the check of a registration of code that no sandbox governs (qore#6948)
    /** It then checks what the marking walk of a host registration marks, as the check of a publication of host code
        does (see setPublication()): a reference is followed to the storage that it designates, a weak reference to a
        list or a hash is not followed, the contents of a queue are read, and the host's own object that a call
        reference is bound to is skipped; the private data of a builtin class with no rule is still refused
    */
    void setHostRegistration() {
        host_walk = true;
    }

    //! Makes the check wait for no lock, as its thread holds the lock of \a obj, which is not read (qore#9346)
    /** For the check of values that a store in the registered object \a obj reaches: the object is registered, and what
        it holds was checked.  A lock that another thread holds fails the check as busy (see busy())
    */
    void setLockedObject(const qore_object_private* obj) {
        no_wait = true;
        locked_obj = obj;
    }

    //! Returns true if sandboxed code created the object, also in SandboxManager::callDetached(), or owns it
    static bool createdBySandboxedCode(const QoreObject* obj) {
        return tenantMade(obj, true);
    }

    //! Returns true if \a v itself, an object or a call reference, passes the test that the check of a registration of
    //! code that no sandbox governs makes of it, not of what it holds; otherwise \a desc describes it (qore#9346); may
    //! throw std::bad_alloc
    static bool passesHostSelfTest(const QoreValue v, std::string& desc) {
        QoreDetachedValueCheck c(&desc, false, false);
        c.setHostRegistration();
        return c.check(v, 0);
    }

    //! Makes an object that passed the check of a published value before a leaf of the walk (qore#8992)
    /** For the check of a published value and the refusals of a strict publication: an object that a whole check of
        the same kind (of code that a sandbox governs, or of code that none governs; see setPublication()) accepted
        before (qore_object_private::isPublicationChecked()) was frozen then, and so was everything that it held; any
        change that could add to what it reaches since (a write of a member of a shared object, a weak reference taken
        to a list or a hash) raised the publication generation, which makes the mark invalid, so what a valid mark's
        object holds is not checked again.  The object is still visited (collected, and refused if it
        records the provenance of a sandbox or runs the code of a sandboxed Program); its members are not.  An object
        that is frozen but never passed a check (one that a registry has just frozen, or one that was frozen before the
        publication) is walked, its members at every access level: freezing an object checks nothing that it holds.
        An object at the root of the value is always walked: only the checked objects below it are leaves.  An object
        below the root that trusted code shared with a vouch (WG_VOUCHED) is read in the check of code that no sandbox
        governs without the members that the vouching class declares: every other member is checked.
    */
    void setCheckedLeaves() {
        checked_leaves = true;
    }

    //! Returns true if \a obj itself passes the test that the check makes of every object, not of what it holds
    /** Refused: an object that records the provenance of a sandbox (but for one of a class of the host or a module
        that the code of a trusted sandbox created; qore#6948), that runs the code of a class of a sandboxed Program,
        which that Program's sandbox governs whoever calls it, or that describes a class (a reflection object of a
        class) declared by sandboxed code, whose code a registry that creates objects of it runs for every later user
        (fails closed for one whose class is not known), or that is a copy that the code of a sandbox made that is not
        trusted or that has an isolation domain (qore#9647).  Allocates nothing.  The marking walk of a publication of
        host code applies it to each object before it marks it, so that a refused publication never marks an object that
        it refuses itself (qore#9012).  The restrictions (parse options) of the code that created the object, without a
        sandbox, refuse nothing (qore#8245)
    */
    static bool objectPassesSelfTest(const QoreObject* obj) {
        // a copy that the code of a sandbox made is judged by that code, as an object that it creates, and by its own
        // provenance, which is that of its source (qore#9647)
        if (qore_object_private::get(*obj)->copiedByTenant()) {
            return false;
        }
        // only a provenance that names a sandbox refuses it, as in checkObject(): one that records only the
        // restrictions of the creating code refuses nothing (qore#8245)
        const QoreSandboxContext* prov_ctx = qore_object_private::get(*obj)->sandbox_provenance;
        if (qore_object_is_trusted_sandbox_made(obj)) {
            // only the class of an object that the code of a trusted sandbox created refuses it, as in checkObject()
            // (qore#6948)
            if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*obj->getClass()), nullptr)) {
                return false;
            }
        } else if ((prov_ctx && qore_provenance_names_sandbox(*prov_ctx)) || qore_object_program_is_sandboxed(obj)) {
            return false;
        }
        if (q_sandbox_described_class_t fn = sandbox_class_descriptor_fn.load(std::memory_order_acquire)) {
            qore_classid_t cid = sandbox_class_descriptor_cid.load(std::memory_order_relaxed);
            if (obj->getClass()->getClass(cid)) {
                const QoreClass* described = fn(obj);
                if (!described || qore_class_declared_by_sandboxed_code(*qore_class_private::get(*described),
                        nullptr)) {
                    return false;
                }
            }
        }
        return true;
    }

    //! Returns true if the call reference \a v itself passes the test that the check makes of every call reference,
    //! not of what it holds
    /** Refused: a reference that records the provenance of a sandbox (the host attestation's tag alone is none;
        qore#8257), or whose code is a sandboxed Program's; the restrictions (parse options) of the code that created
        it, without a sandbox, refuse nothing (qore#8245).  Allocates nothing.  The marking walk of a publication of
        host code applies it to each call reference before it follows it, as objectPassesSelfTest() to each object
        (qore#9012)
    */
    static bool callReferencePassesSelfTest(const QoreValue v) {
        const ResolvedCallReferenceNode* ref = v.get<const ResolvedCallReferenceNode>();
        if (QoreSandboxContext* creation = qore_get_call_reference_provenance(ref)) {
            // only a provenance that names a sandbox refuses it, as in the check (qore#8245)
            const bool refused = !creation->isAttestTagOnly() && qore_provenance_names_sandbox(*creation);
            creation->deref();
            if (refused) {
                return false;
            }
        }
        // the code that the reference runs, and the Program that a call of it enters (qore#9709), as in the check
        return !qore_call_reference_runs_sandboxed_code(ref);
    }

    //! true if a walk of code that no sandbox governs skips the object \a obj that the call reference \a ref is bound
    //! to (the host's own state, which a registration of the callback does not make the registered graph's): the
    //! rule of QoreRegisteredGraphMarker::skipsBoundObject() (qore#7882)
    static bool hostSkipsBoundObject(const QoreValue v, const ResolvedCallReferenceNode* ref, const QoreObject* obj);

    //! Refuses the objects that sandboxed code created, for a decision that marks nothing (qore#6948)
    void setRefuseTenantMade() {
        refuse_tenant_made = true;
    }

    //! true if the check failed because a lock was held (see setPublication())
    //! returns true if the value checked holds each list or hash that a weak reference of it designates through a
    //! strong reference as well, whatever the order in which the check found them (qore#6948); a check of host code
    //! calls it once every value of the registration or publication is checked
    bool checkWeakTargets() {
        for (const void* p : weak_targets) {
            // also refused if another registered value holds it: the mark of its registered graph is not proof, as it
            // stays when the list or hash leaves the graph (qore#9599)
            if (!visited.count(p)) {
                return fail("a weak reference to a hash or a list that the value does not also hold through a strong "
                    "reference");
            }
        }
        // the ones that the values of declarations hold: what the value or the values of the declarations hold
        for (const void* p : decl_weak_targets) {
            if (!visited.count(p) && !decl_visited.count(p)) {
                return fail("a weak reference to a hash or a list that the value does not also hold through a strong "
                    "reference");
            }
        }
        return true;
    }

    bool busy() const {
        return busy_found;
    }

    //! true if the objects that the walk visited may be marked as checked when it passed (qore#8992)
    /** False if the walk read something that can change later without a write of the members of a shared object, so
        that the publication generation would not show the change: an object that was not shared when its members were
        read, a list or a hash that a weak reference designates (changed in place), a variable that a reference or a
        closure designates, or the values of the private data of a builtin class (changed by its methods)
    */
    bool markable() const {
        return !unmarkable;
    }

    //! the state of the calling code stopped the walk
    void setStopped() {
        stopped_by_limit = true;
        ++qore_value_check_stop_count;
    }

    //! Counts a step of the walk, a value visited or a hop of a chain of references, and applies the checkpoint every
    //! 4096 steps; returns false if the walk is refused (bound or stop)
    bool countStep() {
        size_t& s = shared_steps ? *shared_steps : steps;
        // the checkpoint of every walk, every 4096 values that it visits
        if (!(++s % 4096)) {
            // every walk is bounded by the values that it visits in all, whatever the limits of the calling code are
            // (qore#6947)
            if (s > maxSteps()) {
                return failLimit(QoreValueLimit::Values);
            }
            if (shared_count) {
                if (qore_check_cancel(nullptr, "registered object check")) {
                    setStopped();
                    return fail("a value whose check the limits of the sandbox of the calling code stopped");
                }
            } else {
                // every other walk checks the limits of its caller, and the cancellation of the thread (a publication:
                // qore#6945; the check of a registration and the check of the value of a lazy build: qore#6947); a
                // stop refuses the value, and a cancellation found here stays pending for the next cancellation point
#ifdef DEBUG
                // a test stops the check here, as a limit of the sandbox would
                if (qore_dbg_registered_change_check_stop_take()) {
                    setStopped();
                    return fail("a value whose check was stopped at a checkpoint (debug test)");
                }
#endif
                if (publication && !pub_governed ? qore_check_cancel_no_limits("publication check")
                        : qore_check_cancel(nullptr, publication ? "publication check" : "registration check")) {
                    setStopped();
                    return fail("a value whose check the cancellation or an interrupt of the thread, or a limit of "
                        "the sandbox of the calling code, stopped");
                }
            }
        }
        return true;
    }

    //! true if the check failed because of sandbox or restriction provenance (qore#8245)
    bool failedByProvenance() const {
        return failed_by_provenance;
    }

    //! the description of a value that exceeds a limit names the limits without the remedy, for a message that
    //! continues after the description with a remedy of its own (the registered marking walk)
    void setNoLimitRemedy() {
        limit_remedy = nullptr;
    }

    //! the description of a value that exceeds a limit names \a remedy after the limits (a lazy shared value)
    void setLimitRemedy(const char* remedy) {
        assert(remedy);
        limit_remedy = remedy;
    }
    //! Makes the check the check of a registration or publication of code that a sandbox governs (qore#8245)
    /** A callback is then accepted only if it is of a kind that the check knows to be bound to no object (a function
        or a static method), a closure built by code that no sandbox governs, a pseudo-method reference whose value
        passes, or a bound callback or capability whose callback passes and which enters no sandboxed Program (qore#9037): a
        method reference bound to an object (also to a pseudo-method of an object) and a call reference of a class
        that the check does not know are refused (see boundCallback()), also as the callback of a bound callback or
        capability; fails closed
    */
    void setGovernedRegistration() {
        governed_registration = true;
    }

    //! true if the registration rule for a bound or unknown-kind callback failed (see setGovernedRegistration())
    bool boundCallback() const {
        return bound_callback_found;
    }

    //! true if the registration rule for a capability entering a sandboxed Program failed (qore#9037)
    bool sandboxedCapability() const {
        return sandboxed_capability_found;
    }

    //! Makes the check the check of the restricted origin of a value that trusted code registers to run later as its
    //! own code (qore_check_unrestricted_origin_intern(); qore#8245)
    /** It refuses no value for its origin: the restrictions (parse options) of the code that created an object or
        callback, that declared its class or whose code it runs, are recorded but need no protection without a
        sandbox, and the provenance of a sandbox and the code of a sandboxed Program are accepted, as such code is
        checked as itself when it runs (qore#8245).  It answers only whether the value can be checked to the end.
        The walk reaches everything that the value can run with: references (also those that a closure captured) and
        weak references to lists and hashes are followed, the contents of a Queue are read, and the objects that
        closures and method references are bound to are walked, the host's own included.  The private data of a
        builtin class with no rule is accepted only for a class that holds no values
        (qore_private_data_holds_no_values()).  It fails closed: a value nested too deeply or holding too many
        values, a stopped check, a lock that another thread holds and data that cannot be read now refuse it.  No
        lock is waited for, and the cancellation and the interrupts of the thread are checked every 4096 values.
    */
    void setRestrictedOrigin() {
        no_wait = true;
        publication = true;
        pub_governed = false;
        pub_host = false;
        restricted_origin = true;
    }

    //! returns true if the value passes; may throw std::bad_alloc
    bool check(const QoreValue v, size_t depth) {
        if (depth > MaxDepth) {
            return failLimit(QoreValueLimit::Depth);
        }
        if (!countStep()) {
            return false;
        }
        switch (v.getType()) {
            case NT_LIST: {
                const QoreListNode* l = v.get<const QoreListNode>();
                if (seen(l)) {
                    return true;
                }
                if (!countNode()) {
                    return false;
                }
                // changed in place through the weak reference (qore#8992)
                if (qore_weak_designated_container(l)) {
                    unmarkable = true;
                }
                // a walk that collects what it marks marks the list too: code that a sandbox governs then cannot
                // change it through a weak reference (qore#6948)
                if (collect) {
                    qore_container_mark_registered(l);
                }
                ConstListIterator i(static_cast<const QoreListNode*>(readable(l)));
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
                if (!countNode()) {
                    return false;
                }
                // changed in place through the weak reference (qore#8992)
                if (qore_weak_designated_container(h)) {
                    unmarkable = true;
                }
                if (collect) {
                    qore_container_mark_registered(h);
                }
                ConstHashIterator i(static_cast<const QoreHashNode*>(readable(h)));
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
                // a check of host code (a publication or a registration, qore#6948) and the check of a restricted
                // origin follow any reference that the value
                // holds to the storage that it designates, as the marking walk of a host registration does
                // (checkReference(), qore#9043, qore#8245); the other checks refuse it
                if (host_walk || restricted_origin) {
                    if (seen(v.getInternalNode())) {
                        return true;
                    }
                    return checkReference(v.get<const ReferenceNode>(), depth);
                }
                return fail("a reference");
            case NT_WEAKREF_HASH:
            case NT_WEAKREF_LIST:
                // the check of a restricted origin follows a weak reference to the list or hash, if it still exists
                // (qore#8245)
                if (restricted_origin) {
                    return checkWeakContainer(v, depth);
                }
                // the list or hash that it designates cannot be marked, so a change made through another reference to
                // it after the registration or the publication would never be checked: a check of host code accepts
                // it only if the value also holds the list or hash through a strong reference, which it decides once
                // the whole value is checked (checkWeakTargets(); qore#6948); the other checks refuse it
                if (host_walk) {
                    return noteWeakTarget(v);
                }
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

    //! the copies of the values that the check read (the members of objects, the values of private data, the values
    //! that closures captured), referenced until the check is destroyed: the check keeps the addresses of what it
    //! visited, and a copy released before then could be the last reference to a value that another thread replaced
    //! meanwhile, whose address a later value could then have, which the check would take as visited (qore#7882)
    ValueList held;

    //! moves the values of \a v to held, and returns the index of the first one there; may throw std::bad_alloc (the
    //! values not moved yet are then left in \a v, which releases them)
    size_t hold(std::vector<QoreValue>& v) {
        size_t start = held.values.size();
        // pushed one by one, with the vector's geometric growth (an exact reserve for each object would copy the
        // whole vector each time: quadratic); a value is taken from \a v only once it is in held, so that an
        // allocation failure leaves each value referenced once, in one of them
        for (QoreValue& i : v) {
            held.values.push_back(i);
            i = QoreValue();
        }
        v.clear();
        return start;
    }

    //! records the list or hash that a weak reference designates, kept referenced so that its address is not reused
    //! for another node meanwhile; may throw std::bad_alloc
    bool noteWeakTarget(const QoreValue v) {
        held.values.push_back(QoreValue());
        AbstractQoreNode* n = qore_weak_container_target(v);
        if (!n) {
            held.values.pop_back();
            return true;
        }
        held.values.back() = QoreValue(n);
        // the code of a sandbox that made it can hold the list or hash as well, wherever the value holds it (qore#9599)
        if (qore_weak_reference_is_sandbox_made(v)) {
            return fail("a weak reference to a hash or a list that code that a sandbox governs made");
        }
        weak_targets.push_back(n);
        return true;
    }

    //! returns the list or hash \a n, or a copy of it, held until the check is destroyed, if weak references designate
    //! it: another thread can remove the values in it that the check visits (qore#9670); may throw std::bad_alloc
    const AbstractQoreNode* readable(const AbstractQoreNode* n) {
        if (!qore_weak_designated_container(n)) [[likely]] {
            return n;
        }
        // the entry first, so that a failed allocation leaves no reference behind
        held.values.push_back(QoreValue());
        QoreValue copy = qore_weak_designated_snapshot(n, false, nullptr);
        held.values.back() = copy;
        return copy.getInternalNode();
    }

    //! checks the values held from index \a start to \a end
    bool checkHeld(size_t start, size_t end, size_t depth) {
        for (size_t k = start; k < end; ++k) {
            // copied: a nested check can add to held, which can move its elements
            QoreValue v = held.values[k];
            if (!check(v, depth)) {
                return false;
            }
        }
        return true;
    }

    std::string* desc;
    //! true to check what objects, closures and the private data of builtin classes hold (the registration checks and
    //! the detached build of a lazy value); false for the publication of a lazy value that no trusted (governed)
    //! sandbox built, which checks the value, its lists and hashes and their objects and call references only
    bool deep;
    //! true for sandbox-governed callers (also refuse non-sandbox parse-option origin restrictions); false for
    //! ungoverned callers (still refuse all sandbox provenance, sandboxed-Program code, and any builtin private data
    //! without a value rule, while allowing non-sandbox parse-option origin restrictions per qore#6520)
    bool strict_governed;
    //! per-node visit flags: a node visited only under trusted capture (or only inside a Queue's contents) must be
    //! revisited when reached at depth 0 (or where the walk collects objects and captured variables)
    //! (qore#9573)
    enum : uint8_t {
        VISITED_RELAXED = 1,    //!< checked with bound callbacks allowed (trusted capture or non-governed)
        VISITED_STRICT = 2,     //!< checked with bound callbacks refused (governed registration at depth 0)
        VISITED_COLLECTED = 4,  //!< collected into `collect` (outside a Queue's contents)
    };
    //! the containers, objects and call references visited, with the contexts in which each was checked/collected
    std::unordered_map<const void*, uint8_t> visited;
    //! the nodes that the check of the values that declarations hold visited, which are not marked as visited for the
    //! rest of the walk; kept for the whole check, so that a cycle through declarations ends (qore#6948)
    std::unordered_map<const void*, uint8_t> decl_visited;
    //! the lists and hashes that weak references in the values that declarations hold designate (checkWeakTargets())
    std::vector<const void*> decl_weak_targets;
    //! the nesting of the checks of the values that declarations hold
    int decl_level = 0;

    //! the check of the values that declarations hold (qore#6948): collects nothing for the mark and records the
    //! nodes visited apart (decl_visited) in the outermost of nested such checks, whose weak references are checked
    //! there and then dropped; restores the state when it ends, also by an exception
    struct DeclValuesScope {
        QoreDetachedValueCheck& c;
        bool active;
        bool swap_visited;
        size_t weak_start;
        QoreRegisteredObjectList* saved_collect;

        DeclValuesScope(QoreDetachedValueCheck& c, bool active) : c(c), active(active),
                swap_visited(active && !c.decl_level), weak_start(c.weak_targets.size()), saved_collect(c.collect) {
            if (active) {
                c.collect = nullptr;
                ++c.decl_level;
                if (swap_visited) {
                    c.decl_visited.swap(c.visited);
                }
            }
        }

        ~DeclValuesScope() {
            if (active) {
                c.collect = saved_collect;
                --c.decl_level;
                if (swap_visited) {
                    c.decl_visited.swap(c.visited);
                    c.weak_targets.resize(weak_start);
                }
            }
        }
    };
    //! the lists and hashes that weak references designate, for a check of host code (see checkWeakTargets())
    std::vector<const void*> weak_targets;
    size_t count = 0;
    //! the count of graph nodes shared with a walk, or nullptr (see shareBudget())
    size_t* shared_count = nullptr;
    //! all values visited (including scalars), used only for the every-4096 cancel/limit checkpoint
    size_t steps = 0;
    //! shared step counter for the every-4096 cancel/limit checkpoint, or nullptr
    size_t* shared_steps = nullptr;
    //! see stopped()
    bool stopped_by_limit = false;
    //! the objects visited and the variables that closures captured, referenced, if the walk collects them
    //! (qore#7882, qore#7937)
    QoreRegisteredObjectList* collect = nullptr;
    //! true if objects that sandboxed code created are refused (see setRefuseTenantMade())
    bool refuse_tenant_made = false;
    //! true for the check of a publication: no lock is waited for (see setPublication() and setWaitForLocks())
    bool no_wait = false;
    //! the registered object whose lock the thread holds, or nullptr (see setLockedObject())
    const qore_object_private* locked_obj = nullptr;
    //! true for the check of a publication (see setPublication())
    bool publication = false;
    //! for a publication: true if a sandbox governs the calling code
    bool pub_governed = false;
    //! for a publication: true for code that no sandbox governs, or the trusted build of a lazy value
    bool pub_host = false;
    //! true if an object that passed the check of a published value before is a leaf of the walk (see
    //! setCheckedLeaves())
    bool checked_leaves = false;
    //! true for a check of code that no sandbox governs (a publication or a registration): it checks what the marking
    //! walk of a host registration marks (see setHostRegistration())
    bool host_walk = false;
    //! see busy()
    bool busy_found = false;
    //! see markable()
    bool unmarkable = false;
    //! see failedByProvenance()
    bool failed_by_provenance = false;

    //! a lock that another thread holds: the check fails as busy (a publication, qore#6945)
    bool failBusy(const char* what) {
        busy_found = true;
        return fail(what);
    }

    bool failBoundCallback(const char* what) {
        bound_callback_found = true;
        return fail(what);
    }

    bool failSandboxedCapability(const char* what) {
        sandboxed_capability_found = true;
        return fail(what);
    }

    //! returns true if the node was visited already in a context at least as strict as the current one (and collected
    //! if the walk collects here); otherwise records the current context and returns false.  If \a should_collect is
    //! given, sets it to true iff this visit should collect the node (not yet collected, and collecting here).
    /** A node reached inside a trusted closure's capture is checked with bound callbacks allowed: it is visited again
        when reached at depth 0 of a governed registration (to refuse bound callbacks; qore#9573), and collected once
        where the walk collects (the check of the values that declarations hold collects nothing and records its
        visits apart: DeclValuesScope).  Each node is so visited at most three times, and cycles terminate in every
        context.
    */
    bool seen(const void* p, bool* should_collect = nullptr) {
        bool strict = governed_registration && !trusted_capture_depth;
        bool collecting = collect != nullptr;
        uint8_t need = (strict ? (VISITED_STRICT | VISITED_RELAXED) : VISITED_RELAXED)
            | (collecting ? VISITED_COLLECTED : 0);
        uint8_t& flags = visited[p];
        if ((flags & need) == need) {
            return true;
        }
        if (should_collect) {
            *should_collect = collecting && !(flags & VISITED_COLLECTED);
        }
        flags |= need;
        return false;
    }

    //! increments the graph-node counter and fails closed if maxNodes() is exceeded
    bool countNode() {
        size_t& n = shared_count ? *shared_count : count;
        if (++n > maxNodes()) {
            return failLimit(QoreValueLimit::Nodes);
        }
        return true;
    }

    //! a value that fails: refused
    bool fail(const char* what) {
        if (desc) {
            *desc = what;
        }
        return false;
    }

    //! a value that exceeds a limit of the check (its depth, its graph nodes or the values visited; see
    //! limitExceeded()): refused, with the limits and the remedy (unless setNoLimitRemedy() was called); may throw
    //! std::bad_alloc
    bool failLimit(QoreValueLimit limit) {
        limit_exceeded = true;
        exceeded_limit = limit;
        if (desc) {
            *desc = qore_value_limit_desc(limit, MaxDepth, maxSteps(), "checked", limit_remedy, "a value that", false,
                maxNodes());
        }
        return false;
    }

    //! adds an object that the walk visits to the objects that it collects; may throw std::bad_alloc
    void collectObject(const QoreObject* obj) {
        if (collect) {
            // added before it is referenced, so that a failed allocation leaves no reference behind
            collect->objects.push_back(const_cast<QoreObject*>(obj));
            obj->ref();
        }
    }

    //! adds the variables that a closure captured to the ones that the walk collects; may throw std::bad_alloc
    void collectCells(const QoreClosureBase* closure) {
        if (!collect) {
            return;
        }
        const cvv_vec_t* cvec = closure->getCvec();
        if (!cvec) {
            return;
        }
        for (ClosureVarValue* cvv : *cvec) {
            // added before it is referenced, so that a failed allocation leaves no reference behind
            collect->cells.push_back(cvv);
            cvv->ref();
        }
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

    bool hasDisallowedProvenance(const QoreSandboxContext* ctx) const {
        if (!ctx) {
            return false;
        }
        if (strict_governed) {
            return true;
        }
        // ungoverned callers still refuse every value carrying sandbox provenance (managers, restricted flag,
        // isolation, sandboxed origin), while allowing a context that records only non-sandbox parse-option origin
        // restrictions (qore#6520)
        return ctx->manager || ctx->policy_manager || ctx->provenance_manager || ctx->provenance_policy_manager
            || ctx->restricted || ctx->isolation || ctx->in_build || ctx->origin_sandboxed || ctx->capturer_sandboxed
            || ctx->pgm_id || ctx->app_id;
    }

    //! true if sandboxed code created the object: it records the provenance of a sandbox, was created in a sandboxed
    //! Program, or was created by the code of a sandboxed Program that no manager governed, which records no provenance
    //! (or is a copy of such an object); with \a detached also if it was created in SandboxManager::callDetached() or
    //! has a sandbox owner (qore#6948)
    static bool tenantMade(const QoreObject* obj, bool detached) {
        const qore_object_private* opriv = qore_object_private::get(*obj);
        const QoreSandboxContext* ctx = opriv->sandbox_provenance;
        // the restrictions of the creator alone, without a sandbox, make it no tenant (qore#8245)
        if (ctx && qore_provenance_is_sandbox_made(*ctx)) {
            return true;
        }
        return opriv->created_unmanaged_sandboxed || qore_object_program_is_sandboxed(obj)
            || (detached && (opriv->createdDetached() || opriv->getSandboxOwner()));
    }

    //! an object that a sandbox governs for its creator or its code: the description names the cause (qore#8245); may
    //! throw std::bad_alloc
    bool failObjectOrigin(const QoreObject* obj, bool provenance) {
        failed_by_provenance = true;
        failObject(obj);
        if (desc) {
            qore_append_refused_origin(*desc, provenance);
        }
        return false;
    }

    bool checkObject(const QoreObject* obj, size_t depth) {
        if (locked_obj && qore_object_private::get(*obj) == locked_obj) [[unlikely]] {
            return true;
        }
        bool should_collect = false;
        if (seen(obj, &should_collect)) {
            return true;
        }
        if (!countNode()) {
            return false;
        }
        if (should_collect) {
            collectObject(obj);
        }
        // the provenance of a sandbox, or the code of a class of a sandboxed Program, which that Program's sandbox
        // governs whoever calls it; the check of a restricted origin refuses no object for its origin: the provenance
        // of a sandbox and the code of a sandboxed Program are not a restricted origin, and the restrictions (parse
        // options) of the code that created it, without a sandbox, need no protection (qore#8245); it still walks what
        // the object holds
        if (!restricted_origin) {
            // for code that no sandbox governs, an object of a class of the host that tenant code created runs no code
            // that a sandbox governs: only what it holds is judged, below (qore#6948)
            const QoreSandboxContext* prov_ctx = qore_object_private::get(*obj)->sandbox_provenance;
            // a publication of code that no sandbox governs refuses a copy that the code of a sandbox made as it
            // refuses an object that this code creates: the copy records only the provenance of its source (qore#9647)
            if (publication && pub_host && qore_object_private::get(*obj)->copiedByTenant()) {
                return failObjectOrigin(obj, true);
            }
            // a publication of code that no sandbox governs judges an object that trusted sandboxed code created (code
            // that is not restricted, under no isolation domain) of a class of the host or a module by what it holds,
            // as a registration of that code does (ruling (b) of qore#6948: the host registers the types that a
            // trusted sandbox built)
            // an object that the code created in SandboxManager::callDetached() records no provenance: the sandboxes
            // that governed its creation are judged instead, by the same rule (the types of ruling (b) that a trusted
            // sandbox builds detached; one whose creator is not known is refused as before)
            // only a sandbox refuses an object for its origin: a provenance that records only the restrictions (parse
            // options) of the creating code, and the restrictions of the code that created it or declared its class,
            // are recorded but refuse nothing, as code restricted only by parse options, with no sandbox, needs no
            // protection (qore#8245)
            bool host_trusted_made = publication && pub_host && qore_object_is_trusted_sandbox_made(obj);
            if (host_trusted_made || !strict_governed) {
                // the code of a class that sandboxed code declared, which that sandbox governs whoever calls it; the
                // cause is the provenance of the sandbox if the object records it, as below (qore#8245)
                if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*obj->getClass()), nullptr)) {
                    return failObjectOrigin(obj, prov_ctx && qore_provenance_names_sandbox(*prov_ctx));
                }
            } else {
                bool provenance = prov_ctx && qore_provenance_names_sandbox(*prov_ctx);
                bool sandboxed_code = !provenance && qore_object_program_is_sandboxed(obj);
                if (provenance || sandboxed_code) {
                    return failObjectOrigin(obj, provenance);
                }
            }
        }
        // a decision that marks nothing (qore_process_wide_registration_of_allowed()) refuses an object that records
        // the provenance of a sandbox, as before qore#6948, and one that sandboxed code created in
        // SandboxManager::callDetached() or that has a sandbox owner: the registry does not mark it, so a change that
        // the sandboxed code that holds it makes later would not be checked
        if (refuse_tenant_made && tenantMade(obj, true)) {
            return failObject(obj, " created by sandboxed code");
        }
        // an object that describes a class (a reflection object of a class): the class's code, which a registry that
        // creates objects of it runs for every later user; fails closed for one whose class is not known
        if (q_sandbox_held_described_class_t fn = sandbox_held_class_descriptor_fn.load(std::memory_order_acquire)) {
            qore_classid_t cid = sandbox_class_descriptor_cid.load(std::memory_order_relaxed);
            if (obj->getClass()->getClass(cid)) {
                // the Program that declared the class is held while it is read, as it frees the class when it is
                // deleted (qore#6948)
                ReferenceHolder<QoreListNode> unused(new QoreListNode(autoTypeInfo), nullptr);
                QoreDeclarationValuesForCheck dv(**unused);
                const QoreClass* described = fn(obj, dv);
                // the flag that the declaration values set is for a private-data visitor's caller, which this is not
                qore_private_data_visit_decl_values = false;
                if (!described) {
                    failed_by_provenance = true;
                    return failObject(obj, " that describes a class that cannot be identified");
                }
                if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*described), nullptr)) {
                    failed_by_provenance = true;
                    return failObject(obj, " that describes a class that sandboxed code declared (a registry that "
                        "creates objects of the class runs its code for every later user)");
                }
            }
        } else if (sandbox_class_descriptor_fn.load(std::memory_order_acquire)) {
            // a function registered with the function of API 2.4 cannot hold the Program that declared the class
            // while it is read, which that Program frees when it is deleted: its objects are refused (fails closed;
            // qore#6948)
            if (obj->getClass()->getClass(sandbox_class_descriptor_cid.load(std::memory_order_relaxed))) {
                return failObject(obj);
            }
        }
        if (!deep) {
            return true;
        }
        // an object below the value's root that passed the check of a published value of the same kind before is a
        // leaf of the check of a published value (qore#8992): the root itself is always walked, and so is every object
        // that is frozen but never passed such a check (setCheckedLeaves())
        if (checked_leaves && depth) {
            const qore_object_private* opriv = qore_object_private::get(*obj);
            if (opriv->isPublicationChecked(pub_governed)) {
                return true;
            }
            // trusted code vouched for the members that one class of the object declares: the check of code that no
            // sandbox governs reads only the others (WG_VOUCHED, qore#8992)
            if (!pub_governed) {
                qore_vouched_class_ids_t cids;
                if (opriv->getVouchedClassIds(cids)) {
                    return checkObjectContents(obj, depth, &cids);
                }
            }
        }
        return checkObjectContents(obj, depth);
    }

    //! the members and the private data of an object
    /** @param skip_cids if not nullptr, the IDs of the classes whose members trusted code vouched for, which are not
        read (qore#8992)
    */
    bool checkObjectContents(const QoreObject* obj, size_t depth,
            const qore_vouched_class_ids_t* skip_cids = nullptr) {
        // the members at every access level, which the object's methods use for every later caller, and the private
        // data of its builtin classes
        ValueList members;
        PrivateDataList pdl;
        // a publication waits for no lock (qore#6945)
        bool shared_at_read = false;
        int mrc = qore_object_private::get(*obj)->getMemberValuesForCheck(members.values, &pdl.data, no_wait, nullptr,
            skip_cids, &shared_at_read);
        // a change of an object that is not shared (a process constant, or an object shared after this read) raises no
        // publication generation (qore#8992)
        if (!shared_at_read) {
            unmarkable = true;
        }
#ifdef DEBUG
        // a test takes the lock of an object as held by another thread (qore#6945)
        if (!mrc && no_wait && qore_dbg_publication_busy_take()) {
            mrc = QRMV_BUSY;
        }
#endif
        if (mrc) {
            if (mrc == QRMV_BUSY) {
                busy_found = true;
                return failObject(obj, " whose members another thread holds locked");
            }
            return failObject(obj, " whose members cannot be read now");
        }
#ifdef DEBUG
        // a test changes the object here, after its members were read (another thread could do so meanwhile)
        if (qore_dbg_registration_check_hook && deep) {
            ExceptionSink xs;
            ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_registration_check_hook->refRefSelf(), &xs);
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xs);
            args->push(obj->refSelf(), &xs);
            hook->execValue(*args, &xs).discard(&xs);
            args = nullptr;
            hook = nullptr;
            xs.clear();
        }
#endif
        size_t start = hold(members.values);
        if (!checkHeld(start, held.values.size(), depth + 1)) {
            return false;
        }
        // the private data of a builtin class is checked only through its rule: value-free, or the values that its
        // visitor gives; the private data of a class without a rule can hold anything and is refused (fails closed)
        // for every caller, governed or ungoverned (qore#6948)
        std::vector<const AbstractPrivateData*> visited_pd;
        // governed code attached code to the object by name when it was not registered, or is attaching code to it
        // now: no registration accepts it, also one that did not mark it yet, and also as an opaque handle of a
        // sandboxed Program, which a governed parse into it can have made it (qore#9569)
        if (!pdl.data.empty()) {
            std::string attach_desc;
            if (qore_registered_store_governed_attach(obj, &attach_desc)) {
                return failGovernedAttach(obj, attach_desc.empty() ? nullptr : &attach_desc);
            }
        }
        for (const auto& i : pdl.data) {
            q_private_data_values_t visitor = nullptr;
            // a sandboxed Program that code that no sandbox governs registers is an opaque handle: its contents are
            // not read, and not the contents of the registry; whoever calls into it through the registry passes the
            // isolation checks of its entry points (qore#6948); code that a sandbox governs is still refused it, as
            // is a Program that sandboxed code created
            if (!governedCaller() && qore_private_data_is_sandboxed_program(i.first, i.second)
                    && !tenantMade(obj, true)) {
                // code that a sandbox governs stored code or an object in it: no registration accepts it, as after an
                // attach by name (above), and neither does a check that registers nothing (qore#9790)
                std::string store_desc;
                if (!qore_program_private::get(*static_cast<QoreProgram*>(i.second))->acceptAsHandle(false,
                        &store_desc)) {
                    return failGovernedAttach(obj, &store_desc);
                }
                continue;
            }
            int rule = private_data_rule(i.first, visitor);
            // a visitor that is not registrable makes the values readable for the check of code that no sandbox
            // governs only: for governed code the class has no rule (qore#6948)
            if (rule == 3 && governedCaller()) {
                rule = 0;
            }
            // the mutators of a class whose visitor is not registrable store values without the check of a
            // registered object: an object of it that sandboxed code created (and may still hold) could be given
            // code after the registration; refused for code that no sandbox governs too, unless the class has no
            // mutator (a reflection object of a declaration, whose values are checked here; qore#6948)
            if (rule == 3 && tenantMade(obj, true) && !private_data_is_immutable(i.first)) {
                return failObject(obj, " of a builtin class whose changes are not checked, created by sandboxed code");
            }
            // the check of a restricted origin accepts the private data of a class with no rule only if it holds no
            // values (qore#8245), as the check of code that no sandbox governs does: what holds no values reaches
            // nothing that records a sandbox or runs a sandboxed Program's code (qore#6948)
            if (!rule && (restricted_origin || !governedCaller()) && qore_private_data_holds_no_values(i.first)) {
                continue;
            }
            // the check of a restricted origin accepts a Program: its values are its global state, which that check
            // does not follow (the visitor of a Program is for the check of a registration; qore#6948), the code that
            // reaches them is checked as itself when it runs, and its restrictions (parse options), without a sandbox,
            // need no protection (qore#8245)
            if (restricted_origin && (i.first == CID_PROGRAM || i.first == CID_PROGRAMCONTROL)) {
                continue;
            }
            if (!rule) {
                // a publication of host code does not read it, as the marking walk of a host registration does not
                // (qore#6945)
                if (pub_host) {
                    continue;
                }
                // a value that the declarations of a class hold (its static members, ...), which code that no sandbox
                // governs registers: an object that no sandbox made is the module's or the host's own (ex: the
                // programs that module-v8 keeps in the classes of its TypeScript apps), and stays reachable only
                // through the declarations, with the access checks of the language; a sandboxed caller's own
                // registration of the class still refuses it (qore#6948)
                if (decl_level && !governedCaller() && !tenantMade(obj, true)) {
                    continue;
                }
                // the private data of a class that declares no rule cannot be walked: refused (qore#7882)
                if (!failPrivateData(obj, i.first, true)) {
                    return false;
                }
                continue;
            }
            if (rule == 1) {
                continue;
            }
            // virtual private data of a base class is the same as that of the class that it was created for
            if (std::find(visited_pd.begin(), visited_pd.end(), i.second) != visited_pd.end()) {
                continue;
            }
            visited_pd.push_back(i.second);
            // the list is held with the other copies until the check is destroyed (see held); the entry first, so that
            // a failed allocation leaves no reference behind
            held.values.push_back(QoreValue());
            // governed code attached code to the object (also by a parse or a commit that did not make it a sandboxed
            // Program, which the handle rule above takes): no registration accepts it, also one that did not mark it
            // yet; also while such a change is made, as a check that marks nothing is not followed by a walk that
            // finds it (qore#9569, qore#9790)
            std::string attach_desc;
            if (qore_registered_store_governed_attach(obj, &attach_desc, QGAT_ANY)) {
                return failGovernedAttach(obj, attach_desc.empty() ? nullptr : &attach_desc);
            }
            qore_private_data_visit_busy = false;
            qore_private_data_visit_decl_values = false;
            QoreListNode* values;
            {
                // (a publication that waits for the locks of objects waits for no lock of private data, qore#9880)
                QoreThreadFlagScope nw(qore_private_data_visit_no_wait, qore_private_data_visit_no_wait || no_wait
                    || publication);
                // the object is recorded as one that reads the state of its private data (a mutation context, for
                // example), also by a publication, which registers the objects that it reaches as a registration
                // does: a change made to that state through another object is checked against it (qore#6948); a
                // check that registers nothing (checkPublication()) records an object that a change then checks only
                // if it is registered
                QoreVisitObjectScope vo(obj);
                values = qore_call_private_data_visitor(visitor, i.second, held.values);
            }
#ifdef DEBUG
            // a test takes a lock of private data as held by another thread, for a publication that waits for the locks
            // of objects (qore#9880)
            if (values && publication && !no_wait && qore_dbg_publication_busy_take()) {
                values = nullptr;
                qore_private_data_visit_busy = true;
            }
#endif
            // the values that declarations hold are checked, but not collected for the mark: they stay reachable
            // only through the declarations, with the access checks of the language (qore#6948)
            bool decl_values = qore_private_data_visit_decl_values;
            qore_private_data_visit_decl_values = false;
            // the class's methods change them, which raises no publication generation (qore#8992)
            unmarkable = true;
            if (!values) {
                // a visitor that does not wait for a lock that is held: busy for a publication, which can be
                // retried (qore#6945); refused as before for a registration
                if ((publication || locked_obj) && qore_private_data_visit_busy) {
                    busy_found = true;
                }
                return failPrivateData(obj, i.first);
            }
            // the contents of a queue and the values of a visitor that is not registrable are collected with the
            // rest of the graph: a registration marks them, and a publication selects the objects of its classes
            // among them, so that what the check accepts stays protected after it (qore#6948)
            bool ok = true;
            {
                // nor marked as visited for the rest of the walk: one that the graph also holds directly is collected
                // when the walk reaches it there; the nodes that they reach are recorded apart (decl_visited), once
                // for the outermost of nested checks of such values; restored at the end of the scope, also when an
                // exception ends it
                // the contents of a queue are channel data for the check of a published value (setCheckedLeaves()):
                // checked for their origin, but not collected, as they need not be frozen (qore#8992); nor are the
                // values of a visitor that is not registrable, which only makes them readable for the check of the
                // origin (the event queue and the observer of a Datasource, the global variables of a Program, ...):
                // that a builtin object of the host holds an object that is not frozen refuses no publication
                // (qore#6948)
                DeclValuesScope ds(*this, decl_values || (checked_leaves && (i.first == CID_QUEUE || rule == 3)));
                ConstListIterator li(values);
                while (li.next()) {
                    if (!check(li.getValue(), depth + 1)) {
                        ok = false;
                        break;
                    }
                }
                // a weak reference that a declaration's value holds must designate a list or a hash that the values of
                // the declarations or the rest of the value hold, whatever the order in which the check finds them:
                // checkWeakTargets() decides it once the whole value is checked
                if (ok && ds.swap_visited) {
                    decl_weak_targets.insert(decl_weak_targets.end(), weak_targets.begin() + ds.weak_start,
                        weak_targets.end());
                }
            }
            if (!ok) {
                return false;
            }
        }
        return true;
    }

    //! true if a sandbox governs the calling code (see setPublication() for a publication)
    bool governedCaller() const {
        return publication ? pub_governed : strict_governed;
    }

    //! \a no_rule: the class declares no rule, so its private data cannot be walked; otherwise its visitor cannot
    //! read the values now
    bool failPrivateData(const QoreObject* obj, qore_classid_t cid, bool no_rule = false) {
        if (no_rule) {
            private_data_not_walked = true;
        }
        if (desc) {
            const QoreClass* pc = obj->getClass()->getClass(cid);
            *desc = "an object of class '";
            *desc += obj->getClassName();
            if (no_rule) {
                *desc += "' (builtin class '";
                *desc += pc ? pc->getName() : "<unknown>";
                *desc += "')";
            } else {
                *desc += "' with data of builtin class '";
                *desc += pc ? pc->getName() : "<unknown>";
                *desc += "' that cannot be checked";
            }
        }
        return false;
    }

    //! code that a sandbox governs attached code to the object by name when it was not registered: no registration
    //! accepts it (qore#9569; see qore_object_mark_governed_attach())
    bool failGovernedAttach(const QoreObject* obj, const std::string* cause_now = nullptr) {
        if (desc) {
            *desc = "an object of class '";
            *desc += obj->getClassName();
            *desc += "' that code that a sandbox governs attached code to (";
            std::string cause = cause_now ? *cause_now : qore_object_governed_attach_desc(obj);
            *desc += cause.empty() ? std::string("the cause was not kept") : cause;
            *desc += "), which no registration accepts";
        }
        return false;
    }

public:
    //! Returns true if the value was refused for the private data of a builtin class that declares no rule
    //! (qore#7882)
    bool privateDataNotWalked() const {
        return private_data_not_walked;
    }

    //! Returns true if the value was refused for a limit of the check (its depth, its graph nodes or the values
    //! visited; see limit()), which applies whatever the limits of the calling code are (qore#6947)
    bool limitExceeded() const {
        return limit_exceeded;
    }

    //! Returns the limit of the check that refused the value, if limitExceeded()
    QoreValueLimit limit() const {
        assert(limit_exceeded);
        return exceeded_limit;
    }

private:
    //! see limitExceeded()
    bool limit_exceeded = false;
    //! see limit()
    QoreValueLimit exceeded_limit = QoreValueLimit::Depth;
    //! set when the value is refused for the private data of a builtin class that declares no rule
    bool private_data_not_walked = false;
    //! true for the check of a registration of code that a sandbox governs (qore#8245)
    bool governed_registration = false;
    //! set when the value is refused for a callback bound to an object (qore#8245)
    bool bound_callback_found = false;
    //! set when the value is refused for a capability entering a sandboxed Program (qore#9037)
    bool sandboxed_capability_found = false;
    //! more than 0 while the walk checks what a closure captured (its variables and the object that it is bound to)
    //! that code built which no sandbox governs, outside a detached call: that code chose them, so a call reference
    //! bound to an object there that such code also created is not refused as a callback that governed code registers
    //! (see checkCallReference())
    int trusted_capture_depth = 0;
    //! true for the check of a restricted origin (see setRestrictedOrigin())
    bool restricted_origin = false;

    //! For the check of a restricted origin: checks the list or hash that a weak reference designates, if it still
    //! exists (qore#8245); may throw std::bad_alloc
    bool checkWeakContainer(const QoreValue v, size_t depth) {
        // the entry first, so that a failed allocation leaves no reference behind
        held.values.push_back(QoreValue());
        if (v.getType() == NT_WEAKREF_HASH) {
            QoreHashNode* h = v.get<const WeakHashReferenceNode>()->lock();
            if (!h) {
                held.values.pop_back();
                return true;
            }
            held.values.back() = QoreValue(h);
        } else {
            assert(v.getType() == NT_WEAKREF_LIST);
            QoreListNode* l = v.get<const WeakListReferenceNode>()->lock();
            if (!l) {
                held.values.pop_back();
                return true;
            }
            held.values.back() = QoreValue(l);
        }
        // copied: a nested check can add to held, which can move its elements
        QoreValue c = held.values.back();
        return check(c, depth + 1);
    }

    //! For a publication of host code and the check of a restricted origin (qore#8245): checks the storage that a
    //! reference that the value holds designates (one that a closure captured, an element of a list or a hash or a
    //! member of an object), as the marking walk follows it (QoreRegisteredGraphMarker::followReference(); qore#9043)
    bool checkReference(const ReferenceNode* ref, size_t depth) {
        // the variable can be assigned later, which raises no publication generation (qore#8992)
        unmarkable = true;
        // the variables of the chain, so that a cycle ends the check of the chain
        std::vector<const ClosureVarValue*> chain;
        while (true) {
            const ClosureVarValue* cvv = nullptr;
            QoreObject* obj = nullptr;
            const char* what = nullptr;
            switch (qore_reference_root(ref, cvv, obj, what)) {
                case QoreReferenceRoot::Variable:
                    break;
                case QoreReferenceRoot::Object:
                    return checkObject(obj, depth);
                default:
                    if (desc) {
                        *desc = "a reference to ";
                        *desc += what;
                        *desc += ", which cannot be registered";
                    }
                    return false;
            }
            if (std::find(chain.begin(), chain.end(), cvv) != chain.end()) {
                return true;
            }
            if (chain.size() == QoreRegisteredGraphMarkerMaxReferenceChain) {
                return fail("a chain of references that is too long to be followed");
            }
            // each hop is a step of the walk, so that the value bound and the checkpoint count the chains too
            if (!countStep()) {
                return false;
            }
            chain.push_back(cvv);
            QoreValue val;
            int rc = qore_closure_var_value_for_mark(cvv, val, no_wait);
            if (rc == -2) {
                return failBusy("a variable that a reference of the value designates, whose lock another thread "
                    "holds");
            }
            if (rc) {
                return fail("a variable that a reference of the value designates, which cannot be read now");
            }
            // held until the check ends, as the values that a closure captured are; the entry first, so that a failed
            // allocation leaves no reference behind
            try {
                held.values.push_back(QoreValue());
            } catch (...) {
                ExceptionSink xs;
                val.discard(&xs);
                xs.clear();
                throw;
            }
            held.values.back() = val;
            if (val.getType() != NT_REFERENCE) {
                return check(val, depth);
            }
            ref = val.get<const ReferenceNode>();
        }
    }

    //! the remedy that the description of a value that exceeds a limit names; nullptr for none (setNoLimitRemedy(),
    //! setLimitRemedy())
    const char* limit_remedy = QoreSharedValueLimitRemedy;

    //! checks the values that the visitor of a module's call reference class names, as the values of private data
    //! whose visitor is not registrable; the marking walk does not read them
    bool checkModuleCallReference(const ResolvedCallReferenceNode* ref, q_call_reference_values_t visitor,
            size_t depth) {
        // the entry first, so that a failed allocation leaves no reference behind
        held.values.push_back(QoreValue());
        qore_private_data_visit_busy = false;
        qore_private_data_visit_decl_values = false;
        QoreListNode* values;
        {
            QoreThreadFlagScope nw(qore_private_data_visit_no_wait, qore_private_data_visit_no_wait || no_wait
                || publication);
            values = qore_call_private_data_visitor(visitor, ref, held.values);
        }
        bool decl_values = qore_private_data_visit_decl_values;
        qore_private_data_visit_decl_values = false;
        // the code of the module can change them, which raises no publication generation (qore#8992)
        unmarkable = true;
        if (!values) {
            if (publication && qore_private_data_visit_busy) {
                busy_found = true;
            }
            return fail("a call reference of a module whose values cannot be checked");
        }
        DeclValuesScope ds(*this, decl_values || checked_leaves);
        ConstListIterator li(values);
        while (li.next()) {
            if (!check(li.getValue(), depth + 1)) {
                return false;
            }
        }
        if (ds.swap_visited) {
            decl_weak_targets.insert(decl_weak_targets.end(), weak_targets.begin() + ds.weak_start,
                weak_targets.end());
        }
        return true;
    }

    bool checkCallReference(const QoreValue v, size_t depth) {
        const ResolvedCallReferenceNode* ref = v.get<const ResolvedCallReferenceNode>();
        bool should_collect = false;
        if (seen(ref, &should_collect)) {
            return true;
        }
        if (!countNode()) {
            return false;
        }
        // code that a sandbox governs registers no callback bound to an object, whoever created it: the
        // callback would let every later caller reach the object that governed code chose; only a function, a static
        // method or a closure built by code that no sandbox governs (checked below) is registered, and a pseudo-method
        // reference, a bound callback or a capability whose value or callback passes (checked below); the check
        // fails closed: a class that it does not know is refused, as it cannot see what it calls (qore#8245).  What
        // such a closure captured (the object of the method that created it, for example, with the method references
        // that its members hold) was chosen by that code, not by the governed code: a call reference bound to an
        // object there is not refused for that if such code created it too, outside a detached call; one created in a
        // detached call is governed code's choice (it may have stored it in an object of the host), and is refused;
        // an unknown call-reference class is always refused
        if (governed_registration) {
            switch (qore_call_reference_registration_kind(ref)) {
                case QCRK_BOUND_METHOD:
                    if (!trusted_capture_depth || qore_call_reference_created_detached(ref)) {
                        return failBoundCallback("a call reference to a method bound to an object");
                    }
                    break;
                case QCRK_UNKNOWN:
                    return failBoundCallback("a call reference of a kind that the check does not know");
                case QCRK_PSEUDO_METHOD:
                    // a reference to a pseudo-method of an object (\o.className()) is made as a method reference,
                    // refused above; a pseudo-method reference holds plain data, whose value is checked below
                    assert(static_cast<const RunTimePseudoMethodReferenceNode*>(ref)->getValue().getType()
                        != NT_OBJECT);
                    break;
                case QCRK_HOLDER:
                    // A capability can enter a different Program from the one that owns the callback's code.
                    // Its sandbox would govern every later caller, even for a host callback (qore#9037).
                    if (qore_program_is_sandboxed(qore_call_reference_entered_program(ref))) {
                        return failSandboxedCapability("a capability that enters a sandboxed Program");
                    }
                    // A holder must also expose its callback to the walk below.
                    if (!qore_get_call_reference_held_callback(ref)) {
                        return failBoundCallback("a bound callback or capability whose callback the check cannot "
                            "see");
                    }
                    break;
                case QCRK_UNBOUND:
                case QCRK_CLOSURE:
                    break;
            }
        }
        QoreSandboxContext* creation = qore_get_call_reference_provenance(ref);
        // whether a provenance other than the host attestation's tag alone was found that the calling code refuses
        // (hasDisallowedProvenance()), and whether it names a sandbox, read before it is released (qore#8245,
        // qore#6948)
        bool creation_disallowed = false;
        bool creation_sandbox = false;
        if (creation) {
            // the host attestation's tag alone is not a provenance for this check (qore#8257); it is judged after
            // that exception, as for any other caller (qore#6948)
            if (!creation->isAttestTagOnly()) {
                creation_disallowed = hasDisallowedProvenance(creation);
                creation_sandbox = qore_provenance_names_sandbox(*creation);
            }
            creation->deref();
            creation = nullptr;
        }
        // the callback that a capability or bound callback calls (also a system thread capability and the guard of a
        // thread capability, which are not bindings: qore#8245)
        const ResolvedCallReferenceNode* bound = qore_get_call_reference_held_callback(ref);
        // the code that the reference runs: a closure's, function's or method's Program; the code of a bound callback
        // is its callback's, which a deep check judges below on its own (qore#8245: the Program of the wrapper is the
        // one that created its callback, not the one whose code it runs); a call reference whose creating Program is
        // sandboxed also enters that Program on call (qore#9709)
        const QoreProgram* code_pgm = bound && deep ? nullptr : qore_call_reference_code_program(ref);
        const QoreProgram* creator_pgm = bound && deep ? nullptr : qore_call_reference_creator_program(ref);
        // the check of a restricted origin refuses no call reference for its origin, as for an object (see
        // checkObject())
        if (!restricted_origin) {
            // only a sandbox refuses it: a provenance that records only the restrictions (parse options) of the
            // creating code, and the restrictions of the code that created it or that it runs, refuse nothing, as code
            // restricted only by parse options, with no sandbox, needs no protection (qore#8245); code that no sandbox
            // governs is refused only the provenance of a sandbox that hasDisallowedProvenance() refuses it (qore#6520,
            // qore#6948)
            bool provenance = creation_disallowed && creation_sandbox;
            bool sandboxed_code = !provenance && ((code_pgm && qore_program_is_sandboxed(code_pgm))
                || (creator_pgm && qore_program_is_sandboxed(creator_pgm)));
            if (provenance || sandboxed_code) {
                if (desc) {
                    *desc = v.getType() == NT_RUNTIME_CLOSURE ? "a closure" : "a call reference";
                    qore_append_refused_origin(*desc, provenance);
                }
                failed_by_provenance = true;
                return false;
            }
        }
        if (!deep) {
            return true;
        }
        // the values that a closure captured (and the object that it is bound to), which it runs with for every
        // later caller
        if (const QoreClosureBase* closure = dynamic_cast<const QoreClosureBase*>(ref)) {
            // the variables that it captured are marked as registered with the objects, once the walk has passed: a
            // later write to one of them is checked (qore#7937)
            if (should_collect) {
                collectCells(closure);
            }
            // a captured variable can be assigned later, which raises no publication generation (qore#8992)
            if (const cvv_vec_t* cvec = closure->getCvec(); cvec && !cvec->empty()) {
                unmarkable = true;
            }
            ValueList captured;
            // a publication waits for no lock; one of host code follows the references that the closure captured,
            // as its marking walk does (qore#6945, qore#9043)
            const ClosureVarValue* busy_var = nullptr;
            // the bound object of a publication of host code is checked below, by the rule of its marking walk
            // the check of a restricted origin follows the references and walks the bound object too (qore#8245)
            int crc = closure->getCapturedValuesForCheck(captured.values,
                host_walk || restricted_origin ? QoreCapturedReferenceMode::Give : QoreCapturedReferenceMode::Fail,
                no_wait ? &busy_var : nullptr, !host_walk);
            if (crc == -2) {
                return failBusy("a closure whose captured variable another thread holds locked");
            }
            if (crc) {
                return fail("a closure whose captured values cannot be read now");
            }
            size_t start = hold(captured.values);
            // outside the check of a restricted origin, the closure passed the checks of its origin above: code that
            // no sandbox governs and that has no restrictions built it, so what it captured is that code's choice (see
            // trusted_capture_depth), unless it was built in a detached call, which governed code makes; restored
            // however the check ends
            struct TrustedCaptureHelper {
                int& depth;
                bool on;
                TrustedCaptureHelper(int& d, bool o) : depth(d), on(o) {
                    if (on) {
                        ++depth;
                    }
                }
                ~TrustedCaptureHelper() {
                    if (on) {
                        --depth;
                    }
                }
            } trusted_capture(trusted_capture_depth, !restricted_origin && !qore_call_reference_created_detached(ref));
            // a captured reference (given only to a publication of host code and to the check of a restricted origin):
            // check() follows it to the storage that it designates, which the marking walk registers and walks
            // (qore#9043, qore#8245)
            if (!checkHeld(start, held.values.size(), depth + 1)) {
                return false;
            }
            if (host_walk) {
                const QoreObject* bound_obj = closure->getBoundObjectForCheck();
                if (bound_obj && !hostSkipsBoundObject(v, ref, bound_obj) && !checkObject(bound_obj, depth + 1)) {
                    return false;
                }
            }
        }
        // the callback that a capability or bound callback calls
        if (bound) {
            if (!check(QoreValue(const_cast<ResolvedCallReferenceNode*>(bound)), depth + 1)) {
                return false;
            }
        }
        // the values that a call reference of a module's class names
        if (q_call_reference_values_t visitor = call_reference_values_visitor(ref)) {
            return checkModuleCallReference(ref, visitor, depth);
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
        // a publication of host code checks what its marking walk marks: the host's own object that the reference is
        // bound to is skipped by both (qore#6945)
        if (!obj || (host_walk && hostSkipsBoundObject(v, ref, obj))) {
            return true;
        }
        return checkObject(obj, depth + 1);
    }
};

#ifdef DEBUG
//! the code that the marking walk of the thread runs with each object that it marked, before it reads what the object
//! holds; True from it makes the contents be taken as unreadable (tests, qore#7882)
thread_local ResolvedCallReferenceNode* qore_dbg_registration_contents_hook = nullptr;
#endif

//! Opens the output of the mark trace (qore#7882): QORE_REGISTERED_MARK_TRACE set to \c 1 or \c stderr logs to
//! stderr, to another value to the file of that name (appended); nullptr if it is not set or the file cannot be opened
static FILE* qore_registered_mark_trace_open() {
    const char* v = getenv("QORE_REGISTERED_MARK_TRACE");
    if (!v || !*v || !strcmp(v, "0")) {
        return nullptr;
    }
    if (!strcmp(v, "1") || !strcmp(v, "stderr")) {
        return stderr;
    }
    // created readable and writable by the owner only, whatever the umask: it names the classes and members of the
    // host.  A symbolic link is not followed (also /dev/stderr and /dev/fd/N, which are links: only "1" and "stderr"
    // log to the standard error output), and the file is opened without waiting, so that a FIFO cannot block the
    // initialization of the library; anything but a regular file is refused.  The file is the library's own: never on
    // a standard descriptor number (qore#8540)
    int fd = qore_move_internal_descriptor(open(v, O_CREAT | O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK,
        0600));
    if (fd < 0) {
        if (errno == ELOOP) {
            fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: refused: '%s' is a symbolic link: the mark trace is off\n",
                v);
        } else if (errno == ENXIO) {
            // a FIFO with no reader: opened without waiting, it cannot be opened for writing
            fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: refused: '%s' is not a regular file: the mark trace is "
                "off\n", v);
        } else {
            fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: cannot open '%s' (%s): the mark trace is off\n", v,
                strerror(errno));
        }
        return nullptr;
    }
    struct stat st;
    if (fstat(fd, &st)) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: cannot stat '%s' (%s): the mark trace is off\n", v,
            strerror(errno));
        close(fd);
        return nullptr;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: refused: '%s' is not a regular file: the mark trace is off\n",
            v);
        close(fd);
        return nullptr;
    }
    // appends to a regular file are made as usual
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0 && (fl & O_NONBLOCK)) {
        fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    }
    // an existing file keeps its owner and permissions: a warning for each way in which others can reach the log
    if (st.st_uid != geteuid()) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: warning: '%s' is owned by another user (uid %u)\n", v,
            (unsigned)st.st_uid);
    }
    if (st.st_mode & (S_IRGRP | S_IROTH)) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: warning: '%s' is readable by its group or by others (mode %03o): "
            "the log names the classes and members of the host\n", v, (unsigned)(st.st_mode & 0777));
    }
    if (st.st_mode & (S_IWGRP | S_IWOTH)) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: warning: '%s' is writable by its group or by others (mode %03o): "
            "others can add to or change the log\n", v, (unsigned)(st.st_mode & 0777));
    }
    FILE* f = fdopen(fd, "a");
    if (!f) {
        fprintf(stderr, "QORE_REGISTERED_MARK_TRACE: cannot open '%s' (%s): the mark trace is off\n", v,
            strerror(errno));
        close(fd);
    }
    return f;
}

//! where the marking walks log each object that they mark, or nullptr: the mark trace, for the audit of the roots of
//! the registered graphs of a process (QORE_REGISTERED_MARK_TRACE; qore#7882); set once, before any walk runs, and
//! tested only on the marking path
static FILE* const qore_registered_mark_trace = qore_registered_mark_trace_open();

#ifdef DEBUG
//! true if the host marking walks of the thread ignore qore_object_private::created_detached (tests, qore#7882)
thread_local bool qore_dbg_ignore_created_detached = false;
//! true if the governed and checked marking walks of the thread skip bound objects as host walks do (tests, qore#7882)
thread_local bool qore_dbg_skip_in_any_walk = false;
//! true if the host marking walks of the thread ignore the registration test of a bound object (tests, qore#7882)
thread_local bool qore_dbg_ignore_object_test = false;
}

void qore_dbg_set_ignore_created_detached(bool ignore) {
    qore_dbg_ignore_created_detached = ignore;
}

void qore_dbg_set_skip_in_any_walk(bool skip) {
    qore_dbg_skip_in_any_walk = skip;
}

void qore_dbg_set_ignore_object_test(bool ignore) {
    qore_dbg_ignore_object_test = ignore;
}

namespace {
#endif

//! the rule of a walk of code that no sandbox governs for the object that a call reference is bound to; see
//! QoreRegisteredGraphMarker::skipsBoundObject() (qore#7882); a publication of host code skips the same objects
//! (qore#6945)
bool QoreDetachedValueCheck::hostSkipsBoundObject(const QoreValue v, const ResolvedCallReferenceNode* ref,
        const QoreObject* obj) {
    if (QoreSandboxContext* creation = qore_get_call_reference_provenance(ref)) {
        // the host attestation's tag alone is not a provenance for this check, as in checkCallReference() (qore#8257):
        // the tests below still refuse a reference that restricted code authored
        const bool tag_only = creation->isAttestTagOnly();
        creation->deref();
        if (!tag_only) {
            return false;
        }
    }
    // a reference created in a detached call is not the host's own either
    if (qore_call_reference_created_detached(ref)) {
        return false;
    }
    if (!qore_callable_origin_restrictions_po(v).empty()) {
        return false;
    }
    if (qore_call_reference_runs_sandboxed_code(ref)) {
        return false;
    }
    const qore_object_private* opriv = qore_object_private::get(*obj);
    bool created_detached = opriv->createdDetached();
#ifdef DEBUG
    if (qore_dbg_ignore_created_detached) {
        created_detached = false;
    }
#endif
    // (an object that a sandbox owns records the provenance of its creation too, or was created in a detached
    // call: the owner is set only for a creation that recorded either, and an object is transferred to a
    // sandboxed caller only if it was created while that caller was served; the test is kept as it is cheap and
    // fails safe)
    if (opriv->getSandboxOwner() || created_detached) {
        return false;
    }
#ifdef DEBUG
    if (qore_dbg_ignore_object_test) {
        return true;
    }
#endif
    QoreDetachedValueCheck check(nullptr, false);
    return check.check(QoreValue(const_cast<QoreObject*>(obj)), 0);
}

//! The walk that marks the whole graph of a value before host code stores it in a registered object, or registers it
//! (qore#7882)
/** The invariant that it keeps: an object counts as registered and done (WG_REGISTERED without
    WG_REGISTERED_PENDING) only when every object that it holds, directly or not, is marked and done too.  Each
    object found is marked with the pending bit before what it holds is read (mark-first), so that a change that
    governed code makes to it from then on is checked; its contents are read with its own lock, and every object that
    they hold, through lists, hashes, closures and call references, is marked and read in turn.  An object that is
    registered and still pending (being walked by another thread, or left by a walk that failed) is read again.

    The walk ends when the graph is marked, or fails at the first part that it cannot read or at its bound, and the
    caller then does not make the change (SANDBOX-REGISTRATION-ERROR):
    - more values visited in all than QoreDetachedValueCheck::MaxSteps (16,000,000, scalars included, a node reached
      again counted again), at the first checkpoint past it, for every walk, also one of code that no sandbox governs
      (a registration, a store in a registered object, a hand-out of one of its values: qore#6947); a checked walk is
      also bounded by its graph nodes (QoreDetachedValueCheck::MaxNodes), as the check of a governed registration is;
    - a lock that the thread holds itself (the members of an object, or a variable that a closure captured);
    - private data whose visitor cannot read it now (the visitors of the logger classes, whose locks are held while
      Qore code runs, do not wait for them; the visitors that wait for a lock are those whose lock is held only
      briefly, with no Qore code run and no lock of an object waited for: LazySharedValue and LazySharedMap, the event
      argument of File (not the lock that a read holds while it blocks));
    - an allocation failure, or any other C++ exception;
    - a cancellation or an interrupt of the thread (checked every 4096 objects and values read);
    - for code that a sandbox governs, its sandbox call budget or memory limit (for code that no sandbox governs, the
      walk is library work, which the limits of the governed code that called the host code do not stop:
      qore_check_cancel_no_limits()).
    The objects that it marked before it failed stay marked, with the pending bit (over-marking: code that a sandbox
    governs cannot change them, and the next walk that reaches them reads them).

    A reference that the value holds anywhere (an element of a list or a hash, a member of an object, a value that a
    closure captured) is followed by a walk that is not checked to the storage that it designates, which is registered
    and walked (followReference(); storage that cannot be registered fails the walk), and refused by a checked walk
    (qore#9043).  A weak reference to a list or a hash is not followed: the storage that it designates is not part of
    the graph (see the audit guide).  The private data of a builtin class
    with no rule is not read; the contents of a queue are channel data and not read.  Every node visited is kept
    referenced until the walk is released, so that an address that it saw is not reused for another node meanwhile.

    The pending bits of the objects that it read are cleared only once the whole graph is marked: until then, another
    walk that reaches one of them reads it again rather than taking it as done, as this walk could still fail; a walk
    that fails leaves them set.

    The extra memory that it uses: an entry of the set of visited nodes (about 40 bytes) and a kept reference (16
    bytes, up to 32 with the growth of the vector) for each object, list, hash and call reference that it visits, an
    entry of the queue of objects to read (8 bytes, up to 16) while an object waits to be read and of the list of
    objects read (8 bytes, up to 16), and the values of the object being read (16 bytes each); with \a no_wait (see
    run()), the values read are kept until the walk is released, 16 bytes each.  So about 100 bytes for each object
    and 70 for each list or hash, plus 16 bytes for each value read while the thread holds a lock.
*/
class QoreRegisteredGraphMarker : public QoreRegisteredMarkWalk {
public:
    //! \a governed: the walk is made for code that a sandbox governs, whose limits stop it; \a checked: every object
    //! that it marks or reads (not one that is done), and every call reference that it finds, must pass the tests that
    //! a governed registration makes (see qore_registered_mark_walk_new())
    //! \a what and \a class_name: the registration or change that the walk is made for, for the mark trace
    //! \a publication: the walk of a publication of host code, which marks no object that fails the publication's
    //! test of the object itself (QoreDetachedValueCheck::objectPassesSelfTest(); qore#9012)
    QoreRegisteredGraphMarker(bool governed, bool checked, const char* what = nullptr,
            const char* class_name = nullptr, bool publication = false) : governed(governed), checked(checked),
            publication(publication) {
        if (qore_registered_mark_trace) [[unlikely]] {
            if (what) {
                trace_what = what;
            }
            if (class_name) {
                trace_what += " an object of class '";
                trace_what += class_name;
                trace_what += "'";
            }
        }
    }
    QoreRegisteredGraphMarker(const QoreRegisteredGraphMarker&) = delete;
    QoreRegisteredGraphMarker& operator=(const QoreRegisteredGraphMarker&) = delete;

    ~QoreRegisteredGraphMarker() override {
        ExceptionSink xs;
        release(&xs);
        // an exception of a destructor that a released value runs is not the walk's
        xs.clear();
    }

    //! the walk is made for a store of code that no sandbox governs in a registered object or variable: it reads and
    //! tests what the check of a registration of that code does (qore#9346); also for a value that a registered object
    //! hands out, whatever code asks for it: \a governed then only gives the walk the limits of the caller's sandbox
    void setHostStore() {
        assert(!checked && !publication);
        host_store = true;
    }

    void addValue(const QoreValue v) override {
        roots.push_back(QoreValue());
        roots.back() = v.refSelf();
    }

    //! gives the walk the registered object \a obj that a store of \a member, or a merge of the members of the hashes
    //! of \a values (\a member nullptr), changes with no lock held: its members are read when the walk ends, under its
    //! lock, as those of a locked object are (see acceptWeakTargetsOfLockedObject() and acceptWeakTargetsOfOriginal());
    //! the caller keeps the object, \a member and \a values until then (qore#9599)
    void acceptWeakTargetsOfStore(const qore_object_private* obj, const char* member, const QoreValue* values,
            size_t count) {
        store_obj = obj;
        store_member = member;
        store_values = values;
        store_count = count;
    }

    //! the values that stores recorded on the pins of the objects marked are given to \a out once they are read,
    //! referenced (qore#9569)
    void setRecordedOut(std::vector<QoreValue>* out) {
        recorded_out = out;
    }

    int run(const qore_object_private* locked, bool no_wait) noexcept override {
        assert(!blocked_obj && !blocked_cvv);
        this->locked = locked;
        this->no_wait = no_wait || locked;
        if (fail.reason != QRMR_NONE) {
            return -1;
        }
        // the private-data visitors that read variables wait for no lock either (qore#6948)
        QoreThreadFlagScope nw(qore_private_data_visit_no_wait, qore_private_data_visit_no_wait || this->no_wait);
        try {
            // the values given first
            while (!roots.empty()) {
                std::vector<QoreValue> one;
                one.push_back(roots.back());
                current_root = roots.back().getInternalNode();
                int rc = walkContents(one);
                if (rc < 0) {
                    return -1;
                }
                if (rc > 0) {
                    // a captured variable whose lock another thread holds: the value is walked again once the caller
                    // has waited for it
                    return 1;
                }
                // the reference is kept with the visited nodes
                keep.push_back(QoreValue());
                keep.back() = roots.back();
                roots.pop_back();
            }
            current_root = nullptr;
            while (!objects.empty()) {
                // a checked walk counted the object when it found it
                if (cancelled(!checked)) {
                    return -1;
                }
                // the reference of the queue entry is moved to the visited nodes, with no allocation after the entry
                // leaves the queue
                size_t kept = keep.size();
                keep.push_back(QoreValue());
                QoreObject* obj = objects.back();
                objects.pop_back();
                keep.back() = QoreValue(obj);
                int rc = readObject(obj);
                if (rc < 0) {
                    return -1;
                }
                if (rc > 0) {
                    // another thread holds the lock of the object, or of a variable that a closure that it holds
                    // captured (readObject() records which): it is queued again, and the caller waits for the lock
                    // with no lock held; its reference goes back to the queue entry, so that a wait with many attempts
                    // adds no references
                    objects.push_back(obj);
                    keep[kept] = keep.back();
                    keep.pop_back();
                    return 1;
                }
            }
            // a weak reference to a list or a hash whose target the walk did not reach through a strong reference
            // refuses the value (qore#6948)
            if (!checkWeakTargets()) {
                return -1;
            }
        } catch (...) {
            setFailure(QRMR_OUT_OF_MEMORY, nullptr);
            return -1;
        }
        // the whole graph is marked: every object that the walk read is done now, as everything that it holds is
        // marked and read, by this walk or by another one that cleared its bit; until now they were left pending, so
        // that another walk does not take one of them as done while this one could still fail
        for (qore_object_private* opriv : read_objs) {
            opriv->clearRegisteredContentsPending();
        }
        read_objs.clear();
        return 0;
    }

    void waitBlocked() noexcept override {
        if (blocked_pd) {
            // the lock of the private data cannot be waited for here, as this thread can hold it itself: a pause that
            // grows, whose number QoreRegisteredWaitBound bounds (qore#9346)
            blocked_pd = false;
            qore_usleep(pd_pause_us);
            if (pd_pause_us < 50000) {
                pd_pause_us *= 2;
            }
            ExceptionSink xs;
            blocked_obj->deref(&xs);
            blocked_obj = nullptr;
            xs.clear();
        } else if (blocked_obj) {
            qore_object_private::get(*blocked_obj)->waitForUnlocked();
            ExceptionSink xs;
            blocked_obj->deref(&xs);
            blocked_obj = nullptr;
            // the walk keeps the object referenced: no destructor runs here
            xs.clear();
        } else if (blocked_cvv) {
            // the closure that captured it is kept referenced with the visited nodes
            QoreVarRWLock& l = const_cast<QoreVarRWLock&>(static_cast<const QoreVarRWLock&>(blocked_cvv->rml));
            qore_var_rwlock_ops(&l).rdlock();
            l.unlock();
            blocked_cvv = nullptr;
        }
    }

    bool blockedByPrivateData() const override {
        return blocked_pd;
    }

    std::string blockedDesc() const override {
        if (blocked_pd) {
            return std::string("the private data of an object of class '") + blocked_obj->getClassName() + "'";
        }
        if (blocked_obj) {
            return std::string("an object of class '") + blocked_obj->getClassName() + "'";
        }
        return "a variable that a closure of the value captured";
    }

    const QoreRegisteredMarkFailure& failure() const override {
        return fail;
    }

    void release(ExceptionSink* xsink) noexcept override {
        for (QoreValue& v : roots) {
            v.discard(xsink);
        }
        roots.clear();
        for (QoreObject* o : objects) {
            o->deref(xsink);
        }
        objects.clear();
        for (QoreValue& v : keep) {
            v.discard(xsink);
        }
        keep.clear();
        retry_kept.clear();
        captured_log.clear();
        for (AbstractPrivateData* pd : keep_pd) {
            pd->deref(xsink);
        }
        keep_pd.clear();
        for (auto& i : pin_values) {
            for (QoreValue& v : i.second) {
                v.discard(xsink);
            }
        }
        pin_values.clear();
        if (blocked_obj) {
            blocked_obj->deref(xsink);
            blocked_obj = nullptr;
        }
        blocked_pd = false;
        blocked_cvv = nullptr;
    }

private:
    //! the values to walk first, referenced
    std::vector<QoreValue> roots;
    //! the objects marked and queued to be read, referenced
    std::vector<QoreObject*> objects;
    //! the nodes visited, and with \a locked the values read, referenced until the walk is released
    std::vector<QoreValue> keep;
    //! the private data read with \a locked, referenced until the walk is released
    std::vector<AbstractPrivateData*> keep_pd;
    //! the values that stores of builtin methods of other threads recorded on the pins of the objects marked, which
    //! they store in them, referenced: read as contents of the object when it is read (qore#9569)
    std::unordered_map<const QoreObject*, std::vector<QoreValue>> pin_values;
    //! if not nullptr, gets the references of pin_values once the object has been read (qore#9569)
    std::vector<QoreValue>* recorded_out = nullptr;
    //! the objects read, whose pending bit is cleared once the whole graph is marked (they are referenced in keep)
    std::vector<qore_object_private*> read_objs;
    std::unordered_set<const void*> visited;
    //! the lists and hashes that weak references of the walk designate (kept referenced in keep; see
    //! checkWeakTargets())
    std::vector<const void*> weak_targets;
    //! as weak_targets, for the weak references that code that a sandbox governs made (qore#9599)
    std::vector<const void*> sandbox_weak_targets;
    //! the member of the locked object whose change the walk checks, whose other members may hold the targets of weak
    //! references strongly (acceptWeakTargetsOfLockedObject())
    std::string weak_holder_member;
    bool weak_holder_set = false;
    //! the value that the change replaces, which the caller keeps referenced (see acceptWeakTargetsOfOriginal())
    QoreValue original;
    //! further values that it replaces: apart, so that a change of one value allocates no memory for it
    std::vector<QoreValue> more_originals;
    //! the registered object that a store or a merge made with no lock held changes, or nullptr (see
    //! acceptWeakTargetsOfStore())
    const qore_object_private* store_obj = nullptr;
    //! the member that the store changes, or nullptr for a merge: the keys of the hashes of store_values
    const char* store_member = nullptr;
    //! the values that the store or merge was given, which the caller keeps until the walk ends
    const QoreValue* store_values = nullptr;
    size_t store_count = 0;
    //! the object whose lock another thread holds, referenced, see run()
    QoreObject* blocked_obj = nullptr;
    //! the variable that a closure captured whose lock another thread holds (the closure is kept referenced), see
    //! run()
    const ClosureVarValue* blocked_cvv = nullptr;
    //! the containers and call references that the walk of the contents of one value or object visited, which are
    //! visited again if it is walked again (see walkContents()), or nullptr
    std::vector<const void*>* seen_log = nullptr;
    //! the storage of the log of walkContents(), reused
    std::vector<const void*> log_storage;
    //! the values that a closure captured which walkContents() kept since it was last called (with no_wait), so
    //! that a walk that it makes again keeps none of them twice (see retry_kept)
    std::vector<const void*> captured_log;
    //! the nodes kept by an attempt of walkContents() that stopped for a captured variable's lock (and so visited
    //! again when the values are walked again), which are kept once only: a retry does not keep them again, so that
    //! the memory of the walk does not grow with each retry
    std::unordered_set<const void*> retry_kept;
    //! the object whose write lock the thread holds while the walk runs, or nullptr; see run()
    const qore_object_private* locked = nullptr;
    //! true if the thread holds a lock while the walk runs, so that it waits for no lock; see run()
    bool no_wait = false;
    QoreRegisteredMarkFailure fail;
    size_t steps = 0;
    size_t nodes = 0;
    //! the mark trace (qore#7882): the registration or change that the walk is made for
    std::string trace_what;
    //! the mark trace: for each node that the walk reached, the node that it was reached from and how (the first
    //! path only); filled only when the trace is on
    std::unordered_map<const void*, std::pair<const void*, std::string>> trace_edges;
    //! true for a walk for code that a sandbox governs
    bool governed;
    //! true for a walk that applies the tests of a governed registration to what it newly marks
    bool checked;
    //! true for the walk of a publication of host code, which applies the publication's test of an object itself to
    //! each object before it marks it (qore#9012)
    bool publication;
    //! see setHostStore()
    bool host_store = false;
    //! true if the lock of the private data of blocked_obj is held (see waitBlocked()), not the object's
    bool blocked_pd = false;
    //! the next pause of waitBlocked() for the lock of private data in microseconds
    int64 pd_pause_us = 500;
    //! for a checked walk: the check of the contents of the queues that it reads, created when the first one is read
    std::unique_ptr<QoreDetachedValueCheck> queue_check;
    //! the description of the value that queue_check refused
    std::string queue_desc;
    //! the root value whose graph the walk reads now, to tell an object that is refused itself from one that it holds
    const void* current_root = nullptr;

    //! for a checked walk: returns true if the contents of the queue \a pd of \a obj (channel data, which no walk
    //! marks), or the values that the declarations that a reflection object designates hold (which the walk does not
    //! mark: QoreDeclarationValuesForCheck; qore#6948), pass the tests of a governed registration in full
    bool queuePassesRegistrationTest(const QoreObject* obj, AbstractPrivateData* pd, q_private_data_values_t visitor) {
        if (!visitor) {
            return true;
        }
        // one check for all the queues that the walk reads, which shares the walk's counts: the bounds of the nodes
        // and of the values of a registration (QoreDetachedValueCheck::maxNodes() and maxSteps()) apply to the whole
        // walk, as they do to the whole value of a registration, and the limits of the governed caller stop it
        // (qore#7882, qore#6947)
        if (!queue_check) {
            queue_check.reset(new QoreDetachedValueCheck(&queue_desc, true));
            queue_check->shareBudget(&nodes, &steps);
            // the description is continued by the failure's message (qore_registered_mark_failure_desc())
            queue_check->setNoLimitRemedy();
        }
        // the copy of the contents is kept with the visited nodes until the walk is released, as the check keeps the
        // addresses of what it visited (a list released here could be allocated again at the same address for the
        // contents of the next queue, which the check would then take as visited); the entry first, so that a failed
        // allocation leaves no reference behind
        keep.push_back(QoreValue());
        qore_private_data_visit_busy = false;
        QoreListNode* values = qore_call_private_data_visitor(visitor, pd, keep);
        int rc;
        if (!values) {
            rc = -1;
        } else {
            rc = queue_check->check(QoreValue(values), 0) ? 0 : 1;
        }
        if (!rc) {
            return true;
        }
        // a visitor that found a lock held (the walk waits for none: qore_private_data_visit_no_wait): busy, and the
        // change can be made again
        if (qore_private_data_visit_busy) {
            setFailure(QRMR_PRIVATE_DATA_BUSY, obj);
            return false;
        }
        if (rc < 0) {
            setFailure(QRMR_PRIVATE_DATA, obj);
            return false;
        }
        if (queue_check->stopped()) {
            setFailure(QRMR_CANCELLED, nullptr);
            return false;
        }
        // a limit of the check, which the walk shares (qore#6947)
        if (queue_check->limitExceeded()) {
            switch (queue_check->limit()) {
                case QoreValueLimit::Depth:
                    setFailure(QRMR_TOO_DEEP, nullptr);
                    return false;
                case QoreValueLimit::Nodes:
                    setFailure(QRMR_TOO_MANY_NODES, nullptr);
                    return false;
                case QoreValueLimit::Values:
                    setFailure(QRMR_TOO_MANY_VALUES, nullptr);
                    return false;
            }
        }
        setFailure(QRMR_NOT_DETACHED, obj);
        try {
            fail.class_name = queue_desc;
        } catch (...) {
        }
        return false;
    }

    //! for a store of host code: returns true if the object or call reference \a v passes the test that a registration
    //! of that code makes of the value itself; records the failure otherwise (qore#9346)
    bool passesHostStoreTest(const QoreValue v) {
        std::string desc;
        if (QoreDetachedValueCheck::passesHostSelfTest(v, desc)) {
            return true;
        }
        setStoreRefused(v.getInternalNode(), std::move(desc));
        return false;
    }

    //! for a store of host code: records a value that a registration of that code refuses (qore#9346)
    void setStoreRefused(const void* node, std::string&& desc) {
        bool recorded = fail.reason == QRMR_NONE;
        setFailure(QRMR_STORE_REFUSED, nullptr);
        if (recorded) {
            fail.class_name = std::move(desc);
            fail.self = node == current_root;
        }
    }

    //! for a store of host code: adds the values that the private data \a pd of the builtin class \a cid of \a obj
    //! holds to \a values, by the rules of the check of a registration of that code (qore#9346)
    /** The values of every class with a visitor are read and are marked with the graph, but for the contents of a queue
        that the graph holds and of the event queue of a datasource or a pool, which are channel data and neither
        checked nor marked (qore#7882; qore_private_data_visit_marks()); the values that the declarations of a
        reflection object hold are checked, but not marked, as they stay reachable only through the declarations.
        Refused, as by a registration: an object of a class whose changes are not checked that sandboxed code created,
        as that code can still change it.  Private data with no rule cannot be read: it
        is refused if sandboxed code created the object, and accepted otherwise, as the host chose what it holds (the
        error of a governed registration that such an object refuses names the store of host code as the remedy)

        @return 0 if read, -1 if refused (see setFailure()), 1 if the lock of the private data is held and the walk
        waits for no lock (blocked_pd)
    */
    int readStoredPrivateData(QoreObject* obj, qore_classid_t cid, AbstractPrivateData* pd,
            std::vector<QoreValue>& values, std::vector<const AbstractPrivateData*>& visited_pd) {
        q_private_data_values_t visitor = nullptr;
        int rule = private_data_rule(cid, visitor);
        if (rule == 1 || (!rule && qore_private_data_holds_no_values(cid))) {
            return 0;
        }
        if ((!rule || (rule == 3 && !private_data_is_immutable(cid)))
                && QoreDetachedValueCheck::createdBySandboxedCode(obj)) {
            setStoreRefused(obj, std::string("an object of class '") + obj->getClassName() + "' of a builtin class "
                "whose changes are not checked, created by sandboxed code");
            return -1;
        }
        if (!rule) {
            return 0;
        }
        // virtual private data of a base class is the same as that of the class that it was created for
        if (std::find(visited_pd.begin(), visited_pd.end(), pd) != visited_pd.end()) {
            return 0;
        }
        visited_pd.push_back(pd);
        // the entry is added first, so that an allocation failure leaves no list unreleased
        values.push_back(QoreValue());
        qore_private_data_visit_busy = false;
        qore_private_data_visit_decl_values = false;
        QoreListNode* pd_values;
        {
            QoreThreadFlagScope fs(qore_private_data_visit_for_store, true);
            QoreVisitObjectScope vo(obj);
            pd_values = qore_call_private_data_visitor(visitor, pd, values);
        }
        bool decl_values = qore_private_data_visit_decl_values;
        qore_private_data_visit_decl_values = false;
#ifdef DEBUG
        // a test takes the lock of the private data as held
        if (pd_values && no_wait && qore_dbg_registration_walk_busy_now(true)) {
            pd_values = nullptr;
            qore_private_data_visit_busy = true;
        }
#endif
        if (!pd_values) {
            if (qore_private_data_visit_busy && no_wait) {
                return setBlockedPrivateData(obj);
            }
            setFailure(qore_private_data_visit_busy ? QRMR_PRIVATE_DATA_BUSY : QRMR_PRIVATE_DATA, obj);
            return -1;
        }
        if (!decl_values) {
            return 0;
        }
        // moved from the values that are marked to the visited nodes, as the check keeps the addresses that it visits
        keep.push_back(QoreValue());
        keep.back() = values.back();
        values.pop_back();
        std::string desc;
        // a check of its own for each object: one that stopped for a lock visited values that it did not check
        QoreDetachedValueCheck c(&desc, true, false);
        c.setHostRegistration();
        c.shareBudget(&nodes, &steps);
        c.setNoLimitRemedy();
        if (no_wait) {
            c.setLockedObject(locked);
        }
        if (c.check(QoreValue(pd_values), 0) && c.checkWeakTargets()) {
            return 0;
        }
        if (c.busy()) {
            return setBlockedPrivateData(obj);
        }
        if (c.stopped()) {
            setFailure(QRMR_CANCELLED, nullptr);
            return -1;
        }
        setStoreRefused(obj, std::move(desc));
        return -1;
    }

    //! the walk stops for the lock of the private data of \a obj (see waitBlocked()); returns 1
    int setBlockedPrivateData(QoreObject* obj) {
        assert(!blocked_obj);
        blocked_obj = obj;
        obj->ref();
        blocked_pd = true;
        return 1;
    }

    //! for a checked walk: returns true if \a v passes the detached-value provenance tests of an object or
    //! call reference itself (not of what it holds, which the walk reaches in turn); records the failure otherwise.
    //! Does not apply the governed callback-kind rules (qore#8245, qore#9037): a pending-object read completes
    //! host-made content, which governed code cannot modify with a call reference.
    bool passesRegistrationTest(const QoreValue v, const QoreObject* obj) {
        std::string desc;
        QoreDetachedValueCheck check(&desc, false);
        // the description is continued by the failure's message (qore_registered_mark_failure_desc())
        check.setNoLimitRemedy();
        if (check.check(v, 0)) {
            return true;
        }
        setFailure(QRMR_NOT_DETACHED, obj);
        try {
            fail.class_name = desc;
            // the object that the walk was made for is refused itself
            fail.self = obj && obj == current_root;
        } catch (...) {
        }
        return false;
    }

    //! the mark trace: records that the walk reached \a child from \a parent through \a label (the first path only)
    void traceEdge(const QoreValue child, const void* parent, const char* label, const char* name = nullptr)
            noexcept {
        if (!child.hasNode()) {
            return;
        }
        try {
            std::string l(label);
            if (name) {
                l += name;
            }
            trace_edges.emplace(child.getInternalNode(), std::make_pair(parent, std::move(l)));
        } catch (...) {
        }
    }

    //! the mark trace: logs that the walk marked \a obj, with the registration or change that the walk is made for and
    //! the path from the value walked to it
    void traceMark(const QoreObject* obj) noexcept {
        try {
            std::vector<const std::string*> labels;
            std::unordered_set<const void*> on_path;
            const void* p = QoreValue(const_cast<QoreObject*>(obj)).getInternalNode();
            while (labels.size() < 256 && on_path.insert(p).second) {
                auto i = trace_edges.find(p);
                if (i == trace_edges.end()) {
                    break;
                }
                labels.push_back(&i->second.second);
                p = i->second.first;
            }
            std::string line = "QORE_REGISTERED_MARK_TRACE: marked an object of class '";
            line += obj->getClassName();
            line += "' for: ";
            line += trace_what.empty() ? "<unknown>" : trace_what;
            line += "; path: <value>";
            for (auto i = labels.rbegin(), e = labels.rend(); i != e; ++i) {
                line += **i;
            }
            line += "\n";
            // one write of the whole line, which the stream's lock keeps whole with other threads' lines
            fputs(line.c_str(), qore_registered_mark_trace);
            fflush(qore_registered_mark_trace);
        } catch (...) {
        }
    }

    //! records the first reason why the walk cannot finish
    void setFailure(QoreRegisteredMarkReason reason, const QoreObject* obj) noexcept {
        if (fail.reason != QRMR_NONE) {
            return;
        }
        fail.reason = reason;
        if (obj) {
            try {
                fail.class_name = obj->getClassName();
            } catch (...) {
            }
        }
    }

    //! for the walk of a publication of host code: records the refusal of the object \a obj, or else of the call
    //! reference described by \a ref_desc, with the description of the value refused in fail.class_name (qore#9012)
    void setPublicationFailure(const QoreObject* obj, const char* ref_desc) noexcept {
        if (fail.reason != QRMR_NONE) {
            return;
        }
        fail.reason = QRMR_NOT_DETACHED;
        try {
            if (obj) {
                fail.class_name = std::string("an object of class '") + obj->getClassName() + "'";
            } else {
                fail.class_name = ref_desc;
            }
        } catch (...) {
        }
    }

    //! true if the thread is cancelled or interrupted, or, for governed code, at a limit of its sandbox; checked
    //! every 4096 steps
    //! \a count: false for a step that does not visit a value (the read of an object that was counted when it was found),
    //! so that a checked walk counts each value once, as the check of a registration does
    bool cancelled(bool count = true) {
        if (!count) {
            return false;
        }
        // a checked walk is bounded as a governed registration is: by the graph nodes that it visits in all
        if (checked && nodes > QoreDetachedValueCheck::maxNodes()) {
            setFailure(QRMR_TOO_MANY_NODES, nullptr);
            return true;
        }
        if (++steps % 4096) {
            return false;
        }
        // every walk, also one of code that no sandbox governs (a registration, a store in a registered object, the
        // hand-out of a value of a registered object), is bounded at its checkpoints by the values that it visits in
        // all, the contents of the queues that a checked walk checks included, as the check of a registration is
        // (qore#6947)
        if (steps > QoreDetachedValueCheck::maxSteps()) {
            setFailure(QRMR_TOO_MANY_VALUES, nullptr);
            return true;
        }
        if (governed ? qore_check_cancel(nullptr, "registered object marking")
                : qore_check_cancel_no_limits("registered object marking")) {
            ++qore_value_check_stop_count;
            setFailure(QRMR_CANCELLED, nullptr);
            return true;
        }
        return false;
    }

    //! records the list or hash that a weak reference designates, kept referenced (so that its address is not reused
    //! for another node while the walk runs), for checkWeakTargets(); may throw std::bad_alloc
    void noteWeakTarget(const QoreValue v) {
        keep.push_back(QoreValue());
        AbstractQoreNode* n = qore_weak_container_target(v);
        if (!n) {
            keep.pop_back();
            return;
        }
        keep.back() = QoreValue(n);
        (qore_weak_reference_is_sandbox_made(v) ? sandbox_weak_targets : weak_targets).push_back(n);
    }

    //! returns true if the walk reached the list or hash that each weak reference that it found designates through a
    //! strong reference as well: it is then marked as the rest of the graph is, whatever the order in which the
    //! references were found; or, for a change of a member of a registered object (see
    //! acceptWeakTargetsOfLockedObject()), if another member of the object holds it through a strong reference; or, for
    //! a change of a registered value, if the value had a weak reference to it before the change (see
    //! acceptWeakTargetsOfOriginal()) and the change of a member does not drop it; records the failure otherwise
    //! (qore#6948).  A list or a hash that only another registered value holds is refused: its mark
    //! (qore_weak_target_mark_registered()) is not proof that a registered graph holds it, as the mark stays when it
    //! leaves the graph (qore#9599); may throw std::bad_alloc
    bool checkWeakTargets() {
        std::unordered_set<const void*> held;
        // the lists and hashes of the member that the change replaces, which it drops
        std::unordered_set<const void*> dropped;
        // the lists and hashes that weak references of the value designated before the change
        std::unordered_set<const void*> designated;
        bool read = false;
        // reads the three sets once, only if a weak reference needs them
        auto read_sets = [&] () -> bool {
            if (read) {
                return true;
            }
            read = true;
            return readHolderSets(held, dropped, designated);
        };
        // one that code that a sandbox governs made: that code can hold the list or hash as well, so that the value
        // holds it is not enough; accepted only if the value had a weak reference to it already
        for (const void* p : sandbox_weak_targets) {
            if (!read_sets() || !designated.count(p) || dropped.count(p)) {
                setFailure(QRMR_WEAK_SANDBOX_MADE, nullptr);
                return false;
            }
        }
        for (const void* p : weak_targets) {
            if (visited.count(p)) {
                continue;
            }
            if (!read_sets()) {
                setFailure(QRMR_WEAK_TARGET, nullptr);
                return false;
            }
            if (held.count(p) || (designated.count(p) && !dropped.count(p))) {
                continue;
            }
            setFailure(QRMR_WEAK_TARGET, nullptr);
            return false;
        }
        return true;
    }

    void acceptWeakTargetsOfLockedObject(const std::string& member) override {
        weak_holder_member = member;
        weak_holder_set = true;
    }

    void acceptWeakTargetsOfOriginal(const QoreValue v, bool more) override {
        if (more) {
            more_originals.push_back(v);
            return;
        }
        original = v;
        more_originals.clear();
    }

    //! returns true if the change replaces the member \a key of the object that readHolders() reads
    bool replacesMember(const char* key) const {
        if (!store_obj) {
            return weak_holder_member == key;
        }
        if (store_member) {
            return !strcmp(store_member, key);
        }
        for (size_t i = 0; i < store_count; ++i) {
            if (store_values[i].getType() == NT_HASH && store_values[i].get<const QoreHashNode>()->existsKey(key)) {
                return true;
            }
        }
        return false;
    }

    //! reads the sets that checkWeakTargets() compares the targets with: \a held and \a dropped, see readHolders();
    //! \a designated: the targets of the weak references of the values that the change replaces; false to refuse the
    //! value; may throw std::bad_alloc
    bool readHolderSets(std::unordered_set<const void*>& held, std::unordered_set<const void*>& dropped,
            std::unordered_set<const void*>& designated) {
        if (store_obj) {
            // the walk holds no lock.  A member that another thread changes after this and before the store has the
            // same result as one that it changes after the store
            QoreSafeVarRWReadLocker sl(store_obj->rml);
            return store_obj->status != OS_DELETED && readHolders(store_obj, held, dropped, &designated);
        }
        if (weak_holder_set && locked && !readHolders(locked, held, dropped)) {
            return false;
        }
        return readOriginalWeakTargets(designated);
    }

    //! adds the lists and hashes that the members of \a o that the change does not replace hold through strong
    //! references of lists and hashes to \a held, also those of its private:internal members,
    //! and those of the members that it replaces to \a dropped, with those of a member of another class context that
    //! has the same name (refused, fail-closed); \a designated, if not nullptr, gets the targets of the weak
    //! references of the members replaced.  The thread holds the object's lock: its members are read in place, and no
    //! object is entered.  False if they are nested too deeply or too many (refused, fail-closed); may throw
    //! std::bad_alloc
    bool readHolders(const qore_object_private* o, std::unordered_set<const void*>& held,
            std::unordered_set<const void*>& dropped, std::unordered_set<const void*>* designated = nullptr) {
        // the values are borrowed, also from lists and hashes that weak references designate: other threads change none
        // of those meanwhile (qore#9670); the walk runs no code, and takes no lock
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        std::vector<std::pair<const AbstractQoreNode*, size_t>> todo;
        std::vector<std::pair<const AbstractQoreNode*, size_t>> todo_dropped;
        auto add = [this, &todo, &todo_dropped, designated] (const QoreHashNode* h) {
            ConstHashIterator i(h);
            while (i.next()) {
                const QoreValue v = i.get();
                bool replaced = replacesMember(i.getKey());
                if (v.getType() == NT_LIST || v.getType() == NT_HASH) {
                    (replaced ? todo_dropped : todo).emplace_back(v.getInternalNode(), 0);
                } else if (replaced && designated) {
                    addWeakTarget(v, *designated);
                }
            }
        };
        if (o->data) {
            add(o->data);
        }
        if (o->internal_data) {
            o->internal_data->forEach([&add] (qore_classid_t, const QoreHashNode* h) {
                add(h);
                return false;
            });
        }
        return readHeldContainers(todo, held) && readHeldContainers(todo_dropped, dropped, designated);
    }

    //! adds the lists and hashes that the values that the change replaces (acceptWeakTargetsOfOriginal()) designate
    //! through weak references, in themselves or in the lists and hashes that they hold through strong references, to
    //! \a targets; false if they are nested too deeply or too many (refused, fail-closed); may throw std::bad_alloc
    bool readOriginalWeakTargets(std::unordered_set<const void*>& targets) {
        // as in readHolders()
        QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
        std::vector<std::pair<const AbstractQoreNode*, size_t>> todo;
        auto add = [&todo, &targets] (const QoreValue v) {
            if (v.getType() == NT_LIST || v.getType() == NT_HASH) {
                todo.emplace_back(v.getInternalNode(), 0);
            } else {
                addWeakTarget(v, targets);
            }
        };
        add(original);
        for (const QoreValue& v : more_originals) {
            add(v);
        }
        std::unordered_set<const void*> read;
        return readHeldContainers(todo, read, &targets);
    }

    //! adds the list or hash that \a v designates, if it is a weak reference to one, to \a targets: compared by address
    //! only, with targets that the walk keeps referenced
    static void addWeakTarget(const QoreValue v, std::unordered_set<const void*>& targets) {
        if (v.getType() == NT_WEAKREF_LIST) {
            targets.insert(v.get<const WeakListReferenceNode>()->borrow());
        } else if (v.getType() == NT_WEAKREF_HASH) {
            targets.insert(v.get<const WeakHashReferenceNode>()->borrow());
        }
    }

    //! adds the lists and hashes of \a todo and those that they hold through strong references of lists and hashes to
    //! \a held, and, if \a targets is not nullptr, the lists and hashes that weak references in them designate to
    //! \a targets; false if they are nested too deeply or too many; may throw std::bad_alloc
    static bool readHeldContainers(std::vector<std::pair<const AbstractQoreNode*, size_t>>& todo,
            std::unordered_set<const void*>& held, std::unordered_set<const void*>* targets = nullptr) {
        size_t count = 0;
        while (!todo.empty()) {
            const AbstractQoreNode* n = todo.back().first;
            size_t depth = todo.back().second;
            todo.pop_back();
            if (!held.insert(n).second) {
                continue;
            }
            if (++count > QoreDetachedValueCheck::maxNodes() || depth > QoreDetachedValueCheck::MaxDepth) {
                return false;
            }
            auto add = [&todo, depth, targets] (const QoreValue e) {
                if (e.getType() == NT_LIST || e.getType() == NT_HASH) {
                    todo.emplace_back(e.getInternalNode(), depth + 1);
                } else if (targets) {
                    addWeakTarget(e, *targets);
                }
            };
            if (n->getType() == NT_LIST) {
                ConstListIterator li(static_cast<const QoreListNode*>(n));
                while (li.next()) {
                    add(li.getValue());
                }
            } else {
                ConstHashIterator hi(static_cast<const QoreHashNode*>(n));
                while (hi.next()) {
                    add(hi.get());
                }
            }
        }
        return true;
    }

    //! returns true if the node was visited already; keeps it referenced otherwise
    bool seen(const QoreValue v) {
        const void* p = v.getInternalNode();
        if (seen_log) {
            seen_log->push_back(p);
        }
        if (!visited.insert(p).second) {
            if (seen_log) {
                seen_log->pop_back();
            }
            return true;
        }
        ++nodes;
        // kept already by an attempt that stopped for a lock (see retry_kept)
        if (!retry_kept.empty() && retry_kept.count(p)) {
            return false;
        }
        // the entry first, so that a failed allocation leaves no reference behind
        keep.push_back(QoreValue());
        keep.back() = v.refSelf();
        return false;
    }

    //! returns the list or hash \a n, or a copy of it, kept with the values visited, if weak references designate it:
    //! another thread can remove the values in it that the walk visits later (qore#9670); may throw std::bad_alloc
    const AbstractQoreNode* readable(const AbstractQoreNode* n) {
        if (!qore_weak_designated_container(n)) [[likely]] {
            return n;
        }
        // the entry first, so that a failed allocation leaves no reference behind
        keep.push_back(QoreValue());
        QoreValue copy = qore_weak_designated_snapshot(n, false, nullptr);
        keep.back() = copy;
        return copy.getInternalNode();
    }

    //! moves a value that a closure captured to the visited nodes, unless an attempt that stopped for a lock kept it
    //! already (see retry_kept), and returns the value kept
    QoreValue keepCaptured(QoreValue& c) {
        if (!c.needsRef()) {
            QoreValue rv = c;
            c = QoreValue();
            return rv;
        }
        // An inline enum owns its declaration. Its base value can have no node, or share one with another value.
        const void* p = c.isEnum() ? static_cast<const void*>(c.getEnumMember()) : c.getInternalNode();
        if (!retry_kept.empty() && retry_kept.count(p)) {
            // the walk keeps another reference to it: this one is not the last
            QoreValue rv = c;
            ExceptionSink xs;
            c.discard(&xs);
            c = QoreValue();
            xs.clear();
            return rv;
        }
        if (seen_log) {
            captured_log.push_back(p);
        }
        keep.push_back(QoreValue());
        keep.back() = c;
        c = QoreValue();
        return keep.back();
    }

    //! a value read that is released when the walk is released if the thread holds a lock (\a no_wait), as its
    //! release can run a destructor; released now otherwise
    void releaseRead(QoreValue& v) {
        if (!v.needsRef()) {
            return;
        }
        if (no_wait) {
            keep.push_back(QoreValue());
            keep.back() = v;
            v = QoreValue();
            return;
        }
        ExceptionSink xs;
        v.discard(&xs);
        v = QoreValue();
        xs.clear();
    }

    //! marks an object, with the pending bit, and queues it to be read; nothing for an object that is registered and
    //! done, a constant of the whole process, or the object whose lock the thread holds (\a locked: the change of
    //! its member is what the walk is made for; its other contents are read by the walk that marks it done)
    /** The object is marked with the values that the builtin methods of other threads that pin it are storing in it
        recorded, which are read with its contents (qore_registered_store_mark(); qore#9569): the walk waits for no
        store

        @return 0 if marked (or nothing to mark), -1 if the walk cannot finish (see setFailure())
    */
    int markObject(const QoreObject* cobj) {
        if (!cobj) {
            return 0;
        }
        QoreObject* obj = const_cast<QoreObject*>(cobj);
        qore_object_private* opriv = qore_object_private::get(*obj);
        if (opriv->process_constant || (opriv->isRegistered() && !opriv->isRegisteredContentsPending())
                || opriv == locked) {
            return 0;
        }
        if (!visited.insert(obj).second) {
            return 0;
        }
        // no walk marks an object of a class that sandboxed code declared, which no registration accepts, also one
        // of host code (ruling (a) of qore#6948): a store of host code in a registered object refuses it as a
        // registration does
        if (qore_class_declared_by_sandboxed_code(*qore_class_private::get(*obj->getClass()), nullptr)) {
            setFailure(QRMR_SANDBOX_CLASS, obj);
            fail.self = obj == current_root;
            return -1;
        }
        ++nodes;
        // a checked walk marks or reads no object that a governed registration would refuse, also one that another
        // walk marked and left pending, which it would make done (qore#7882)
        if (checked && !passesRegistrationTest(QoreValue(obj), obj)) {
            return -1;
        }
        // a store of host code in a registered object: the test that a registration of that code makes of the object
        // itself (qore#9346)
        if (host_store && !passesHostStoreTest(QoreValue(obj))) {
            return -1;
        }
        // a handle of a sandboxed Program that code that no sandbox governs registers is not marked: the check
        // accepted it as an opaque handle, and its contents are the Program's own (qore#6948).  The decision does not
        // depend on whether its lock is free now: the walk waits for a lock of another thread when it may wait, and
        // fails as busy otherwise, as for any lock that it cannot wait for
        if (!checked) {
            // not one that code that a sandbox governs attached code to by name when it was not registered, nor one
            // that it is attaching code to now; tested under the lock of the entry of the pin table, as the pins are
            // when the object is marked, and before the wait below, so that no walk waits for such a change
            // (qore#9569)
            std::string attach_desc;
            if (qore_registered_store_governed_attach(obj, &attach_desc)) [[unlikely]] {
                setGovernedAttachFailure(obj, attach_desc.empty() ? nullptr : &attach_desc);
                return -1;
            }
            // with no lock held, the walk waits for the lock of another thread, however often it is taken (qore#6948)
            int handle = opriv->isSandboxedProgramHandle(!no_wait, &attach_desc);
            if (handle < 0) {
                setFailure(QRMR_BUSY, obj);
                return -1;
            }
            // one that code that a sandbox governs stored code or an object in (qore#9790)
            if (handle == 2) [[unlikely]] {
                setGovernedAttachFailure(obj, attach_desc.empty() ? nullptr : &attach_desc);
                return -1;
            }
            // a store of host code: a registration of that code refuses a Program that sandboxed code created, as that
            // code can still change it (qore#9346); one that the host created and gave a sandbox is accepted
            if (handle && host_store && QoreDetachedValueCheck::createdBySandboxedCode(obj)) [[unlikely]] {
                setStoreRefused(obj, std::string("an object of class '") + obj->getClassName() + "' of a builtin class "
                    "whose changes are not checked, created by sandboxed code");
                return -1;
            }
            if (handle) {
                // again for a handle, as such a change can have started while the walk waited for the lock; one of
                // another object is tested when it is marked (qore#9569).  The Program is not marked as registered,
                // but as a handle that a registration accepted: governed code attaches nothing to it by name from
                // then on (qore#9790)
                if (qore_registered_store_governed_attach(obj, &attach_desc, QGAT_MARK_HANDLE)) [[unlikely]] {
                    setGovernedAttachFailure(obj, attach_desc.empty() ? nullptr : &attach_desc);
                    return -1;
                }
                // kept referenced with the visited nodes, as below
                keep.push_back(QoreValue());
                obj->ref();
                keep.back() = QoreValue(obj);
                return 0;
            }
        }
        // the walk of a publication of host code marks no object that the publication refuses itself (one that
        // governed code attached between the publication's first check and this walk): the walk stops before it marks
        // it, and the publication is refused, so that a refused publication leaves no mark on a sandbox's object or on
        // what it holds; the objects marked before stay marked (over-marking, fails closed), and none is unmarked, as
        // another thread can rely on a mark once it is set (qore#9012)
        if (publication && !QoreDetachedValueCheck::objectPassesSelfTest(obj)) {
            setPublicationFailure(obj, nullptr);
            return -1;
        }
        // an object that holds nothing that the walk reads (no members, and private data whose contents it does not
        // read, such as a queue's) is done at once, so that it never stays pending (qore#7882); not with the contents
        // hook of a test, nor for a checked walk, which reads the contents of a queue too, nor for a Program: a
        // builtin method can attach code to it by name (QoreRegisteredAttach), which the read of the object refuses if
        // code that a sandbox governs made it (qore#9569)
        // the values that stores of other threads recorded on their pins (filled before the object is marked)
        std::vector<QoreValue> recorded;
        struct MarkArg {
            bool shortcut;
            const std::vector<QoreValue>& recorded;
            bool (*needs_read)(qore_classid_t);
            bool done = false;
        } arg{!checked && !obj->getClass()->getClass(CID_PROGRAM)
#ifdef DEBUG
            && !qore_dbg_registration_contents_hook
#endif
            , recorded, host_store ? private_data_store_needs_read : private_data_needs_read};
        // the entries first, so that a failed allocation leaves nothing marked and no reference behind: the queue
        // entry if the object is to be read, the entry of the visited nodes if it is done at once
        objects.push_back(nullptr);
        if (arg.shortcut) {
            keep.reserve(keep.size() + 1);
        }
        // marked with the lock of the entry of the pin table held, which a store takes to test the mark and to record
        // its values: a store that records its values after this sees the mark and checks them, and the values that
        // the stores of other threads recorded before are read with the contents of the object (qore#6948,
        // qore#9569)
        std::string attach_desc;
        int rc = qore_registered_store_mark(obj, true, [] (qore_object_private* opriv, void* a) {
            MarkArg& arg = *static_cast<MarkArg*>(a);
            // an object that a store is storing values in is read
            if (arg.shortcut && arg.recorded.empty()
                    && opriv->markRegisteredIfNothingToRead(arg.needs_read)) {
                arg.done = true;
                return;
            }
            opriv->setRegisteredContentsPending();
        }, &arg, &recorded, &attach_desc);
        if (rc) {
            objects.pop_back();
            if (rc == -4) {
                setGovernedAttachFailure(obj, attach_desc.empty() ? nullptr : &attach_desc);
            } else if (rc == -5) {
                setFailure(QRMR_OUT_OF_MEMORY, obj);
            } else {
                setFailure(QRMR_STORE_PENDING, obj);
            }
            return -1;
        }
        if (!recorded.empty()) {
            // the object is queued to be read (not done at once): the values are read with its contents
            assert(!arg.done);
            try {
                std::vector<QoreValue>& pv = pin_values[obj];
                pv.insert(pv.end(), recorded.begin(), recorded.end());
            } catch (...) {
                ExceptionSink xs;
                for (QoreValue& v : recorded) {
                    v.discard(&xs);
                }
                xs.clear();
                // the queue entry is set below, so that the object, which is marked, is released with the walk
                obj->ref();
                objects.back() = obj;
                setFailure(QRMR_OUT_OF_MEMORY, obj);
                return -1;
            }
        }
        if (arg.done) {
            objects.pop_back();
            // kept referenced with the visited nodes, as every node visited is, so that its address is not reused for
            // another object while the walk runs (no allocation: reserved above)
            obj->ref();
            keep.push_back(QoreValue(obj));
            if (qore_registered_mark_trace) [[unlikely]] {
                traceMark(obj);
            }
            return 0;
        }
        obj->ref();
        objects.back() = obj;
        if (qore_registered_mark_trace) [[unlikely]] {
            traceMark(obj);
        }
        return 0;
    }

    //! records that code that a sandbox governs attached code to \a obj by name when it was not registered, or is
    //! attaching it now (\a desc: the description of that change; qore#9569)
    void setGovernedAttachFailure(const QoreObject* obj, const std::string* desc = nullptr) {
        setFailure(QRMR_GOVERNED_ATTACH, obj);
        if (fail.reason == QRMR_GOVERNED_ATTACH) {
            try {
                fail.cause = desc ? *desc : qore_object_governed_attach_desc(obj);
            } catch (...) {
            }
        }
    }

    //! Walks values (the contents of an object, or a value given), marking every object found
    /** @return 0 if walked, -1 if the walk cannot finish (see setFailure()), 1 if a variable that a closure captured
        is locked by another thread while the thread holds a lock (no_wait; blocked_cvv): the containers and call
        references that this walk visited are then visited again when the values are walked again (the objects
        found stay marked and queued)
    */
    int walkContents(const std::vector<QoreValue>& start) {
        // the log is needed only when the walk can stop for a lock (no_wait); its storage is reused
        std::vector<const void*>* log = nullptr;
        if (no_wait) {
            log_storage.clear();
            captured_log.clear();
            log = &log_storage;
        }
        seen_log = log;
        struct LogHelper {
            std::vector<const void*>*& seen_log;
            ~LogHelper() {
                seen_log = nullptr;
            }
        } log_helper{seen_log};
        // the work list of the contents: the elements of lists and hashes and the values of closures and call
        // references; the objects found are marked and queued
        std::vector<QoreValue> work(start.rbegin(), start.rend());
        while (!work.empty()) {
            if (cancelled()) {
                return -1;
            }
            QoreValue v = work.back();
            work.pop_back();
            switch (v.getType()) {
                case NT_LIST: {
                    if (seen(v)) {
                        break;
                    }
                    // a list of the graph that a weak reference designates: a write through the weak reference
                    // applies the rule of its owner (qore#8936)
                    qore_weak_target_mark_registered_if_pinned(v);
                    // marked as the objects are: code that a sandbox governs cannot change it through a weak reference
                    // (qore#6948)
                    qore_container_mark_registered(v.getInternalNode());
                    // read after it was marked: a change through a weak reference that starts later applies the rule
                    ConstListIterator i(static_cast<const QoreListNode*>(readable(v.getInternalNode())));
                    while (i.next()) {
                        work.push_back(i.getValue());
                        if (qore_registered_mark_trace) [[unlikely]] {
                            traceEdge(i.getValue(), v.getInternalNode(), "[",
                                (std::to_string(i.index()) + "]").c_str());
                        }
                    }
                    break;
                }
                case NT_HASH: {
                    if (seen(v)) {
                        break;
                    }
                    // as for a list
                    qore_weak_target_mark_registered_if_pinned(v);
                    qore_container_mark_registered(v.getInternalNode());
                    ConstHashIterator i(static_cast<const QoreHashNode*>(readable(v.getInternalNode())));
                    while (i.next()) {
                        work.push_back(i.get());
                        if (qore_registered_mark_trace) [[unlikely]] {
                            traceEdge(i.get(), v.getInternalNode(), "{",
                                (std::string(i.getKey()) + "}").c_str());
                        }
                    }
                    break;
                }
                case NT_OBJECT: {
                    int rc = markObject(v.get<const QoreObject>());
                    if (rc < 0) {
                        return -1;
                    }
                    if (rc > 0) {
                        retryLater(log);
                        return 1;
                    }
                    break;
                }
                case NT_WEAKREF: {
                    const QoreObject* wobj = v.get<const WeakReferenceNode>()->get();
                    if (wobj && qore_registered_mark_trace) [[unlikely]] {
                        traceEdge(QoreValue(const_cast<QoreObject*>(wobj)), v.getInternalNode(), " (weak)");
                    }
                    int rc = markObject(wobj);
                    if (rc < 0) {
                        return -1;
                    }
                    if (rc > 0) {
                        retryLater(log);
                        return 1;
                    }
                    break;
                }
                case NT_REFERENCE: {
                    // a checked walk refuses it, as a governed registration does
                    if (checked) {
                        passesRegistrationTest(v, nullptr);
                        return -1;
                    }
                    // any reference that the value holds (an element of a list or a hash, a member of an object, a
                    // value that a closure captured, or the value of a variable that a reference designates): the
                    // storage that it designates is registered and walked, so that a later write to it is checked
                    // (qore#9043)
                    if (seen(v)) {
                        break;
                    }
                    int rc = followReference(v.get<const ReferenceNode>(), work);
                    if (rc < 0) {
                        return -1;
                    }
                    if (rc > 0) {
                        retryLater(log);
                        return 1;
                    }
                    break;
                }
                case NT_WEAKREF_HASH:
                case NT_WEAKREF_LIST:
                    // a checked walk refuses it, as a governed registration does
                    if (checked) {
                        passesRegistrationTest(v, nullptr);
                        return -1;
                    }
                    // not followed: the list or hash that it designates cannot be marked, so it is accepted only if
                    // the walk also reaches it through a strong reference, which is decided once the whole graph is
                    // walked (checkWeakTargets(); qore#6948)
                    noteWeakTarget(v);
                    break;
                case NT_FUNCREF:
                case NT_RUNTIME_CLOSURE: {
                    if (seen(v)) {
                        break;
                    }
                    if (checked && !passesRegistrationTest(v, nullptr)) {
                        return -1;
                    }
                    // no walk marks a closure or call reference that runs the code of a sandboxed Program, which no
                    // registration accepts, also one that host code stores in a registered object: the same rule as
                    // for an object of a class that sandboxed code declared (qore#6948)
                    if (runsSandboxedCode(v)) {
                        setFailure(QRMR_SANDBOX_CODE, nullptr);
                        fail.self = v.getInternalNode() == current_root;
                        return -1;
                    }
                    // a store of host code: as for an object (qore#9346)
                    if (host_store && !passesHostStoreTest(v)) {
                        return -1;
                    }
                    // the walk of a publication of host code follows no call reference that the publication refuses
                    // itself, as it marks no such object: what only the reference holds is not marked (qore#9012)
                    if (publication && !QoreDetachedValueCheck::callReferencePassesSelfTest(v)) {
                        setPublicationFailure(nullptr,
                            v.getType() == NT_RUNTIME_CLOSURE ? "a closure" : "a call reference");
                        return -1;
                    }
                    int rc = walkCallReference(v, work);
                    if (rc < 0) {
                        return -1;
                    }
                    if (rc > 0) {
                        retryLater(log);
                        return 1;
                    }
                    break;
                }
                default:
                    break;
            }
        }
        return 0;
    }

    //! After an attempt of walkContents() that stopped for a variable's lock (no_wait): the containers and call
    //! references that it visited (\a log) are visited again when the values are walked again; what it kept stays
    //! kept, once
    void retryLater(const std::vector<const void*>* log) {
        assert(log);
        for (const void* p : *log) {
            visited.erase(p);
            retry_kept.insert(p);
        }
        for (const void* p : captured_log) {
            retry_kept.insert(p);
        }
    }

    //! Returns true if the call reference \a v runs the code of a sandboxed Program (a closure's, function's or
    //! method's Program; qore#6948), or enters a sandboxed Program that created it (qore#9709)
    static bool runsSandboxedCode(const QoreValue v) {
        return qore_call_reference_runs_sandboxed_code(v.get<const ResolvedCallReferenceNode>());
    }

    //! Returns true if the walk does not follow the edge from the call reference \a v to the object that it is bound
    //! to, \a obj (the object of a method reference, or the object that a closure is bound to; qore#7882)
    /** The value of a registration that is a callback is its code; the object that a host callback is bound to is its
        context, and holds the host's own state (an application or process object), which a registration of the
        callback does not make the registered graph's.  The edge is skipped only by a walk of code that no sandbox
        governs (a registration of the host, or a store of the host in a registered object) and by the walk of a value
        that a registered object hands out, whatever code asks for it (setHostStore()), never by another walk of
        governed code or a checked walk (a governed registration accepts only references with no provenance, created
        in a detached call, and marks their objects), and only if:
        - the reference records no provenance and no origin restrictions, was not created in a detached call
          (qore_call_reference_created_detached()), and its code is not a sandboxed Program's
        - the object passes the check of the object itself (no provenance that names a sandbox, no class of a
          sandboxed Program; the restrictions of its creator, without a sandbox, refuse nothing: qore#8245)
        - no sandbox owns the object
        - the object was not created in a detached call (qore_object_private::created_detached)

        A host that hands such an object to sandboxed code is responsible for it, as for references (qore#8185).  The
        other values that a closure captured, and the callback of a bound callback, are still followed.
    */
    bool skipsBoundObject(const QoreValue v, const ResolvedCallReferenceNode* ref, const QoreObject* obj) {
        if (((governed && !host_store) || checked)
#ifdef DEBUG
                && !qore_dbg_skip_in_any_walk
#endif
                ) {
            return false;
        }
        return QoreDetachedValueCheck::hostSkipsBoundObject(v, ref, obj);
    }

    //! records a reference whose storage cannot be registered (QRMR_REFERENCE): \a storage describes it (a string
    //! literal)
    void setReferenceFailure(const char* storage) noexcept {
        if (fail.reason != QRMR_NONE) {
            return;
        }
        setFailure(QRMR_REFERENCE, nullptr);
        fail.reference_storage = storage;
    }

    //! Follows a reference that the value holds to the storage that it designates, through any chain of references
    //! (qore#9043)
    /** The reference is one that a closure captured, or an element of a list or a hash, or a member of an object,
        anywhere in the graph (also in the value of a variable that another reference designates).  A closure-bound
        variable (the root of a reference to a local variable, or to an element, a key or a member of its value) is
        registered (ClosureVarValue::setRegistered()) before its value is read, as a captured variable is, so that
        every later write to it, also through another reference to it, is checked by the rule of a registered
        variable; its whole value is walked.  If it holds a reference itself, that reference is followed in turn.  The
        object of a reference to a member of an object is marked, also if a closure is bound to it (the reference makes
        the member part of the value).  Any other storage (a global, thread-local or static class variable, the
        temporary variable of a builtin) cannot be registered: the walk fails (fails closed).

        @return 0 if followed, -1 if the walk cannot finish (see setFailure()), 1 if the lock of a variable of the
        chain is held by another thread while the thread holds a lock (no_wait; blocked_cvv), or a store of another
        thread pins the object of a member that it designates (blocked_obj)
    */
    int followReference(const ReferenceNode* ref, std::vector<QoreValue>& work) {
        // the variables of the chain, so that a cycle ends the walk of the chain
        std::vector<const ClosureVarValue*> chain;
        while (true) {
            const ClosureVarValue* cvv = nullptr;
            QoreObject* obj = nullptr;
            const char* desc = nullptr;
            switch (qore_reference_root(ref, cvv, obj, desc)) {
                case QoreReferenceRoot::Variable:
                    break;
                case QoreReferenceRoot::Object:
                    if (qore_registered_mark_trace) [[unlikely]] {
                        traceEdge(QoreValue(obj), ref, " -> <the object of a member that a reference designates>");
                    }
                    return markObject(obj);
                default:
                    setReferenceFailure(desc);
                    return -1;
            }
            if (std::find(chain.begin(), chain.end(), cvv) != chain.end()) {
                return 0;
            }
            if (chain.size() == QoreRegisteredGraphMarkerMaxReferenceChain) {
                setReferenceFailure("a variable through a chain of references that is too long to be followed");
                return -1;
            }
            // each hop is a step of the walk, so that the value bound and the checkpoint count the chains too
            if (cancelled()) {
                return -1;
            }
            chain.push_back(cvv);
            // registered before its value is read, so that a write that the read does not see is checked
            cvv->setRegistered();
            // the value read is referenced; released if keepCaptured() fails to take it (an allocation failure)
            struct ReadHolder {
                QoreValue val;
                ~ReadHolder() {
                    if (val.needsRef()) {
                        ExceptionSink xs;
                        val.discard(&xs);
                        xs.clear();
                    }
                }
            } read;
            int rc = qore_closure_var_value_for_mark(cvv, read.val, no_wait);
            if (rc == -2) {
                // waited for with no lock held, and the value is walked again
                blocked_cvv = cvv;
                return 1;
            }
            if (rc) {
                setFailure(QRMR_CLOSURE_LOCKED, nullptr);
                return -1;
            }
            // kept with the visited nodes, as the values that a closure captured are; keepCaptured() clears read.val
            // once it holds it
            QoreValue kept = keepCaptured(read.val);
            if (kept.getType() != NT_REFERENCE) {
                work.push_back(kept);
                if (qore_registered_mark_trace) [[unlikely]] {
                    traceEdge(work.back(), ref, " -> <the variable that a reference designates>");
                }
                return 0;
            }
            ref = kept.get<const ReferenceNode>();
        }
    }

    //! adds what a call reference holds to \a work; returns -1 if part of it cannot be read, 1 if a store of another
    //! thread pins the object that it is bound to (blocked_obj; see markObject()), or if a captured
    //! variable's lock is held by another thread (see walkContents())
    int walkCallReference(const QoreValue v, std::vector<QoreValue>& work) {
        const ResolvedCallReferenceNode* ref = v.get<const ResolvedCallReferenceNode>();
        if (const QoreClosureBase* closure = dynamic_cast<const QoreClosureBase*>(ref)) {
            // the captured values are referenced; each one is moved to the visited nodes, and the ones left are
            // released if an allocation fails
            struct CapturedHolder {
                std::vector<QoreValue> values;
                ~CapturedHolder() {
                    ExceptionSink xs;
                    for (QoreValue& c : values) {
                        c.discard(&xs);
                    }
                    xs.clear();
                }
            } captured;
            // a captured reference is given and followed by walkContents(), to the variable or object that it
            // designates (qore#9043); with a lock held, a variable whose lock another thread holds is waited for with no lock
            // held
            const ClosureVarValue* busy = nullptr;
            // the variables that the closure captured are registered before their values are read, so that a write
            // that the read did not see is checked (qore#7937)
            if (const cvv_vec_t* cvec = closure->getCvec()) {
                for (const ClosureVarValue* cvv : *cvec) {
                    cvv->setRegistered();
                }
            }
            // (a checked walk reads the references too, and refuses them)
            // the object that the closure is bound to is left out, and followed below by the rule of bound objects
            int rc = closure->getCapturedValuesForCheck(captured.values,
                checked ? QoreCapturedReferenceMode::Fail : QoreCapturedReferenceMode::Give, no_wait ? &busy : nullptr,
                false);
            if (rc == -2) {
                // the values read before the variable whose lock another thread holds are kept with the visited
                // nodes, so that none of them is released with the lock that the thread holds (one of them can be the
                // last reference to a value that another thread replaced meanwhile); once only over the retries
                for (QoreValue& c : captured.values) {
                    keepCaptured(c);
                }
                blocked_cvv = busy;
                return 1;
            }
            for (QoreValue& c : captured.values) {
                work.push_back(keepCaptured(c));
                if (qore_registered_mark_trace) [[unlikely]] {
                    traceEdge(work.back(), v.getInternalNode(), " -> <a value that a closure captured>");
                }
            }
            // a captured reference (given only to a walk that is not checked) is followed by walkContents() from the
            // work list, as any reference of the value is: the storage that it designates is registered and walked,
            // so that a later write to it is checked as a write of a captured variable is (qore#9043)
            if (rc) {
                // a checked walk reads the references too: a captured reference makes the read fail, as it makes the
                // check of a governed registration fail, which it reports the same way
                if (checked) {
                    setFailure(QRMR_NOT_DETACHED, nullptr);
                    try {
                        fail.class_name = "a closure whose captured values cannot be read now (a reference, or a "
                            "variable whose lock the thread holds)";
                    } catch (...) {
                    }
                    return -1;
                }
                setFailure(QRMR_CLOSURE_LOCKED, nullptr);
                return -1;
            }
        }
        // the callback of a bound callback or capability, which the check follows too (qore#8245)
        if (const ResolvedCallReferenceNode* bound = qore_get_call_reference_held_callback(ref)) {
            work.push_back(QoreValue(const_cast<ResolvedCallReferenceNode*>(bound)));
            if (qore_registered_mark_trace) [[unlikely]] {
                traceEdge(work.back(), v.getInternalNode(), " -> <the callback of a bound callback or capability>");
            }
        }
        // the object that the code runs with: the object of a method reference, or the object that a closure is bound
        // to, which the walk follows unless skipsBoundObject()
        const QoreObject* bound_obj = nullptr;
        if (const QoreClosureBase* closure = dynamic_cast<const QoreClosureBase*>(ref)) {
            bound_obj = closure->getBoundObjectForCheck();
        } else if (const RunTimeObjectMethodReferenceNode* mr
                = dynamic_cast<const RunTimeObjectMethodReferenceNode*>(ref)) {
            bound_obj = mr->getObject();
        } else if (const RunTimeResolvedMethodReferenceNode* rmr
                = dynamic_cast<const RunTimeResolvedMethodReferenceNode*>(ref)) {
            bound_obj = rmr->getObject();
        } else if (const MethodCallReferenceNode* mcr = dynamic_cast<const MethodCallReferenceNode*>(ref)) {
            bound_obj = mcr->getObject();
        } else if (const RunTimePseudoMethodReferenceNode* pmr
                = dynamic_cast<const RunTimePseudoMethodReferenceNode*>(ref)) {
            work.push_back(pmr->getValue());
            if (qore_registered_mark_trace) [[unlikely]] {
                traceEdge(work.back(), v.getInternalNode(), " -> <the value of a pseudo-method reference>");
            }
        }
        if (bound_obj && !skipsBoundObject(v, ref, bound_obj)) {
            if (qore_registered_mark_trace) [[unlikely]] {
                traceEdge(QoreValue(const_cast<QoreObject*>(bound_obj)), v.getInternalNode(),
                    " -> <the object that a call reference is bound to>");
            }
            // 1: a store of another thread pins it (blocked_obj), as for a captured variable
            return markObject(bound_obj);
        }
        return 0;
    }

    //! returns true if the contents of the object are taken as unreadable now (tests)
    bool unreadableForTest(QoreObject* obj) {
#ifdef DEBUG
        // a hook that returns True makes the contents be taken as unreadable
        if (qore_dbg_registration_contents_hook) {
            ExceptionSink xs;
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xs);
            args->push(obj->refSelf(), &xs);
            ValueHolder rv(qore_dbg_registration_contents_hook->execValue(*args, &xs), &xs);
            bool unreadable = rv->getAsBool();
            rv = QoreValue();
            xs.clear();
            return unreadable;
        }
#endif
        return false;
    }

    //! Reads what a marked (pending) object holds and marks every object found; its pending bit is cleared once the
    //! whole graph is marked (see run())
    /** @return 0 if read, -1 if it cannot be read (see setFailure()), 1 if another thread holds its lock, or the lock
        of a variable that a closure that it holds captured, while the thread holds a lock (no_wait), so that the walk
        does not wait for it here (blocked_obj or blocked_cvv is set)
    */
    int readObject(QoreObject* obj) {
        qore_object_private* opriv = qore_object_private::get(*obj);
        // done by another walk since it was queued
        if (opriv->isRegistered() && !opriv->isRegisteredContentsPending()) {
            return 0;
        }
        if (unreadableForTest(obj)) {
            setFailure(QRMR_PRIVATE_DATA, obj);
            return -1;
        }
        std::vector<QoreValue> values;
        std::vector<std::pair<qore_classid_t, AbstractPrivateData*>> pd;
        struct ReadHolder {
            QoreRegisteredGraphMarker& walk;
            std::vector<QoreValue>& values;
            std::vector<std::pair<qore_classid_t, AbstractPrivateData*>>& pd;
            ~ReadHolder() {
                for (QoreValue& v : values) {
                    walk.releaseReadNoThrow(v);
                }
                for (auto& i : pd) {
                    walk.releasePrivateDataNoThrow(i.second);
                }
            }
        } read_holder{*this, values, pd};
        // the names of the members, for the mark trace only
        std::vector<std::string> names;
        // no builtin method stores a value in it that it did not check: the object was marked once no store pinned it,
        // and every store that checks it after that sees the mark (qore_registered_store_mark(); qore#6948,
        // qore#9569).  Code that a sandbox governs attached code to it before it was marked: the mark of this walk
        // refused it, but a governed registration marks the objects that its check walked before its second check
        // refuses such an object (QoreRegisteredObjectList::markPending()), which can leave it pending
        if (qore_object_private::get(*obj)->hasGovernedAttach()) [[unlikely]] {
            setGovernedAttachFailure(obj);
            return -1;
        }
        // with a lock held, the walk waits for no lock here (see run())
        int rc = opriv->getMemberValuesForCheck(values, &pd, no_wait,
            qore_registered_mark_trace ? &names : nullptr);
#ifdef DEBUG
        // a test takes the lock of the first object read with a lock held as held by another thread, once
        if (!rc && no_wait && (qore_dbg_registration_walk_busy_once() || qore_dbg_registration_walk_busy_now(false)
                || qore_dbg_publication_busy_take())) {
            rc = QRMV_BUSY;
        }
#endif
        if (rc) {
            if (rc == QRMV_BUSY) {
                blocked_obj = obj;
                obj->ref();
                return 1;
            }
            setFailure(rc == QRMV_SELF_LOCKED ? QRMR_SELF_LOCKED : QRMR_OUT_OF_MEMORY, obj);
            return -1;
        }
        // the values that stores of other threads recorded on their pins when the walk marked the object, which they
        // store in it: read as its contents, as they may not be stored yet (qore#9569); the walk keeps its references
        // until the object has been read, as it is read again if the walk of its contents stops for a lock
        auto pin_i = pin_values.empty() ? pin_values.end() : pin_values.find(obj);
        bool has_pin_values = pin_i != pin_values.end();
        if (has_pin_values) {
            try {
                values.reserve(values.size() + pin_i->second.size());
            } catch (...) {
                setFailure(QRMR_OUT_OF_MEMORY, obj);
                return -1;
            }
            // released with the values read
            for (const QoreValue& v : pin_i->second) {
                values.push_back(v.refSelf());
            }
        }
        std::vector<const AbstractPrivateData*> visited_pd;
        for (const auto& i : pd) {
            // a store of host code reads what the check of a registration of that code does (qore#9346)
            if (host_store) {
                int vrc = readStoredPrivateData(obj, i.first, i.second, values, visited_pd);
                if (vrc) {
                    return vrc;
                }
                continue;
            }
            q_private_data_values_t visitor = nullptr;
            int rule = private_data_rule(i.first, visitor);
            // the walk reads only the private data of a registrable class: a class whose visitor is not registrable
            // has no rule here (qore#6948), but for the mutation contexts of a datasource or a pool, which the walk of
            // code that no sandbox governs reads as the check of its registration does (private_data_host_mark_reads())
            if (rule == 3) {
                rule = !checked && private_data_host_mark_reads(i.first) ? 2 : 0;
            }
            // the contents of a queue are channel data, not part of the graph; a checked walk checks them as a
            // governed registration does (qore#7882)
            if (i.first == CID_QUEUE) {
                if (checked && !queuePassesRegistrationTest(obj, i.second, visitor)) {
                    return -1;
                }
                continue;
            }
            // private data with no rule cannot be read: a checked walk refuses it, as a governed registration does
            if (!rule && checked) {
                bool recorded = fail.reason == QRMR_NONE;
                setFailure(QRMR_NO_RULE, obj);
                // the builtin class too, as the check of a registration names it, if this is the failure recorded
                if (recorded) {
                    try {
                        const QoreClass* pc = obj->getClass()->getClass(i.first);
                        fail.class_name += "' (builtin class '";
                        fail.class_name += pc ? pc->getName() : "<unknown>";
                        fail.class_name += "')";
                    } catch (...) {
                    }
                }
                return -1;
            }
            // a class with no rule (0) or a value-free class (1): nothing to read
            if (rule != 2) {
                continue;
            }
            if (std::find(visited_pd.begin(), visited_pd.end(), i.second) != visited_pd.end()) {
                continue;
            }
            visited_pd.push_back(i.second);
            // the entry is added first, so that an allocation failure leaves no list unreleased
            values.push_back(QoreValue());
            qore_private_data_visit_busy = false;
            qore_private_data_visit_decl_values = false;
            QoreListNode* pd_values;
            {
                QoreThreadFlagScope fm(qore_private_data_visit_for_mark, true);
                QoreVisitObjectScope vo(obj);
                // the list is released with the values read
                pd_values = qore_call_private_data_visitor(visitor, i.second, values);
            }
            bool decl_values = qore_private_data_visit_decl_values;
            qore_private_data_visit_decl_values = false;
            if (!pd_values) {
                setFailure(qore_private_data_visit_busy ? QRMR_PRIVATE_DATA_BUSY : QRMR_PRIVATE_DATA, obj);
                return -1;
            }
            // a checked walk checks the values that the declarations that a reflection object designates hold in
            // full, as it neither marks nor reaches them (QoreDeclarationValuesForCheck; qore#6948); the values read
            // are kept until the walk is released, as no value is released while the walk runs
            if (decl_values && checked && !queuePassesRegistrationTest(obj, i.second, visitor)) {
                return -1;
            }
        }
        if (qore_registered_mark_trace) [[unlikely]] {
            const void* parent = QoreValue(obj).getInternalNode();
            std::string cls = std::string(" -> ") + obj->getClassName();
            for (size_t i = 0, e = values.size(); i < e; ++i) {
                if (i < names.size()) {
                    traceEdge(values[i], parent, (cls + ".").c_str(), names[i].c_str());
                } else {
                    traceEdge(values[i], parent, (cls + " <private data>").c_str());
                }
            }
        }
        // every object that the contents hold is marked
        rc = walkContents(values);
        if (rc) {
            if (rc > 0) {
                // a captured variable that another thread holds (blocked_cvv): the object is read again
                return 1;
            }
            return -1;
        }
        // found again: the walk of the contents can have added entries, which a rehash invalidates the iterator for
        if (has_pin_values) {
            pin_i = pin_values.find(obj);
            assert(pin_i != pin_values.end());
            if (recorded_out) {
                // moved, with the allocation first; the check that follows the walk checks them (qore#9569)
                recorded_out->insert(recorded_out->end(), pin_i->second.begin(), pin_i->second.end());
            } else {
                for (QoreValue& v : pin_i->second) {
                    releaseReadNoThrow(v);
                }
            }
            pin_values.erase(pin_i);
        }
        read_objs.push_back(opriv);
        return 0;
    }

public:
    //! see releaseRead(); raises no C++ exception (an allocation failure releases the value now)
    void releaseReadNoThrow(QoreValue& v) noexcept {
        try {
            releaseRead(v);
        } catch (...) {
            ExceptionSink xs;
            v.discard(&xs);
            v = QoreValue();
            xs.clear();
        }
    }

    //! a reference of private data read, released when the walk is released if the thread holds a lock; raises no C++
    //! exception
    void releasePrivateDataNoThrow(AbstractPrivateData* pd) noexcept {
        if (no_wait) {
            try {
                keep_pd.push_back(pd);
                return;
            } catch (...) {
            }
        }
        ExceptionSink xs;
        pd->deref(&xs);
        xs.clear();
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

//! Returns true if a sandbox with an isolation domain (or a mixed one) governs the caller (qore#7882)
/** Fails closed: true if the sandboxes cannot be resolved (may throw std::bad_alloc)
*/
bool qore_caller_under_isolation_domain() {
    struct ContextHolder {
        QoreSandboxContext* ctx;
        ~ContextHolder() {
            ctx->deref();
        }
    } holder{new QoreSandboxContext(false)};
    const QoreSandboxContext* ctx = holder.ctx;
    std::string domain = qore_caller_isolation_domain();
    if (!domain.empty()) {
        return true;
    }
    for (const QoreSandboxManager* sm : {ctx->manager, ctx->policy_manager, ctx->provenance_manager,
            ctx->provenance_policy_manager}) {
        if (sm && QoreSandboxComposition::foldIsolationDomain(sm, domain)) {
            return true;
        }
    }
    return false;
}

//! The decision of the process-wide registration checks (qore#7745): 0 allowed, 1 refused to restricted code, 2
//! refused under an isolation domain, 3 a value refused (\a desc set), 4 the sandboxes cannot be resolved, 5 a value
//! refused for the private data of a builtin class that declares no rule, which cannot be walked (\a desc set;
//! qore#7882); with \a publication (qore_freeze_published_objects(), qore#6945) the check of the values waits for no
//! lock: 7 a lock held by another thread (\a desc set), 8 the check was stopped (\a desc set); 11 a callback bound to
//! an object or of an unknown kind that governed code registers (\a desc set; qore#8245); 12 a capability of a
//! sandboxed Program that governed code registers (\a desc set; qore#9037); 13 a value refused at a
//! bound of the check, its depth, its graph nodes or the values that it visited (\a desc set, a description of its
//! own for each bound; qore#6947)
int qore_process_wide_registration_decision(const QoreValue* values, size_t count, std::string* desc,
        QoreRegisteredObjectList* collect, bool* governed, bool publication, bool refuse_tenant_made) {
    assert(values || !count);
    // restricted code, or code that acts for it, is refused whatever it registers; fails closed
    if (qore_caller_is_restricted()) {
        return 1;
    }
    try {
        bool sandboxed = qore_caller_registration_governed();
        if (sandboxed) {
            if (governed) {
                *governed = true;
            }
            // code that a sandbox with an isolation domain governs registers nothing that every Program shares, also no
            // setting that stores no value
            if (!qore_caller_detach_admitted()) {
                return 2;
            }
        } else if (publication) {
            // the publication of code that no sandbox governs, or the check of one: the caller makes the same check of
            // the values next (qore_publication_check()), so they are not walked here too (qore#6947, qore#6948)
            return 0;
        } else if (!count) {
            // data-only settings and removals (no value registered) remain allowed for ungoverned callers
            return 0;
        }
        // any caller (ungoverned or trusted-governed) may register only values that carry no sandbox provenance and no
        // code of a sandboxed Program, which would bring the sandbox's code, interrupts, or limits to every later user
        // of the process-wide registry (qore#7745, qore#6948); the objects that the walk visits are collected to be
        // marked as registered once it has passed (qore#7882): the mark covers exactly what the check walked
        std::unique_ptr<QoreDetachedValueCheck> check(collect
            ? new QoreDetachedValueCheck(*collect, desc, sandboxed)
            : new QoreDetachedValueCheck(desc, true, sandboxed));
        if (publication) {
#ifdef DEBUG
            qore_dbg_publication_walk_count_val.fetch_add(1, std::memory_order_relaxed);
#endif
            check->setPublication(true, false);
        } else if (!sandboxed) {
            check->setHostRegistration();
        }
        if (refuse_tenant_made) {
            check->setRefuseTenantMade();
        }
        // only code that a sandbox governs is refused a callback bound to an object (qore#8245)
        if (sandboxed) {
            check->setGovernedRegistration();
        }
        for (size_t i = 0; i < count; ++i) {
            if (!check->check(values[i], 0)) {
                if (check->busy()) {
                    return 7;
                }
                if (check->stopped()) {
                    return 8;
                }
                if (check->sandboxedCapability()) {
                    return 12;
                }
                if (check->limitExceeded()) {
                    return 13;
                }
                if (check->boundCallback()) {
                    return 11;
                }
                return check->privateDataNotWalked() ? 5 : 3;
            }
        }
        // a weak reference to a list or a hash of a check of host code (qore#6948)
        if (!check->checkWeakTargets()) {
            return 3;
        }
    } catch (std::bad_alloc&) {
        // fails closed
        return 4;
    }
    return 0;
}
}

bool qore_provenance_refuses_host_publication(const QoreSandboxContext& ctx) {
    return qore_provenance_names_sandbox(ctx) && !qore_provenance_is_trusted_sandbox(ctx);
}

unsigned qore_value_check_stops() {
    return qore_value_check_stop_count;
}

bool qore_sandbox_value_is_detached(const QoreValue v, std::string* desc, bool deep, bool governed,
        bool* bound_callback, bool* sandboxed_capability) {
    QoreDetachedValueCheck check(desc, deep);
    if (governed) {
        check.setGovernedRegistration();
    }
    bool rv = check.check(v, 0);
    if (bound_callback) {
        *bound_callback = !rv && check.boundCallback();
    }
    if (sandboxed_capability) {
        *sandboxed_capability = !rv && check.sandboxedCapability();
    }
    return rv;
}

bool qore_sandbox_value_is_detached(const QoreValue v, std::string& desc, bool deep, const char* limit_remedy,
        bool* provenance_failure, bool governed, bool* bound_callback, bool* sandboxed_capability,
        bool* stopped) {
    QoreDetachedValueCheck check(&desc, deep);
    check.setLimitRemedy(limit_remedy);
    if (governed) {
        check.setGovernedRegistration();
    }
    bool rv = check.check(v, 0);
    if (provenance_failure) {
        *provenance_failure = !rv && check.failedByProvenance();
    }
    if (bound_callback) {
        *bound_callback = !rv && check.boundCallback();
    }
    if (sandboxed_capability) {
        *sandboxed_capability = !rv && check.sandboxedCapability();
    }
    if (stopped) {
        *stopped = !rv && check.stopped();
    }
    return rv;
}

void QoreRegisteredObjectList::release(ExceptionSink* xsink) {
    if (objects.empty() && cells.empty()) {
        return;
    }
    ExceptionSink xs;
    for (QoreObject* o : objects) {
        o->deref(xsink ? xsink : &xs);
    }
    objects.clear();
    for (ClosureVarValue* c : cells) {
        c->deref(xsink ? xsink : &xs);
    }
    cells.clear();
    // an exception of a destructor that a released object runs is not the caller's when there is no sink
    xs.clear();
}

namespace {
//! marks an object of a governed registration as registered, with its contents still to be read, unless it is
//! registered already: one that is done holds only objects that are done (qore#7882)
void qore_registered_mark_pending(qore_object_private* opriv, void*) {
    if (!opriv->isRegistered()) {
        opriv->setRegisteredContentsPending();
    }
}

//! marks \a o as qore_registered_mark_pending() does; returns 0 if marked, else a code of qore_registration_raise(),
//! with \a desc set
int qore_registered_object_mark_pending(QoreObject* o, std::string* desc) {
    // marked under the lock of the entry of the pin table, so that a store that records its values after this sees the
    // mark and checks them; the values that stores of other threads recorded before, and the changes that governed
    // code is attaching to the object by name, are seen by the walk that the marks are followed by, which reads the
    // object again (qore#6948, qore#9569)
    int rc = qore_registered_store_mark(o, false, qore_registered_mark_pending, nullptr);
    if (!rc) [[likely]] {
        return 0;
    }
    if (desc) {
        *desc = "an object of class '";
        *desc += o->getClassName();
        *desc += rc == -5
            ? "' that could not be marked (out of memory)"
            : "' in which a builtin method is storing a value that it did not check, as the object was not registered "
                "then (busy: the store runs the code that made this change; the change can be made again once it has "
                "ended)";
    }
    return 3;
}
}

int QoreRegisteredObjectList::markPending(std::string* desc) {
    // a captured variable is registered from now on: a write that the second walk does not see is checked, as the
    // write of a member of a pending object is (qore#7937)
    for (const ClosureVarValue* c : cells) {
        c->setRegistered();
    }
    for (QoreObject* o : objects) {
        if (int rc = qore_registered_object_mark_pending(o, desc)) {
            return rc;
        }
    }
    return 0;
}

void QoreRegisteredObjectList::markDone() {
    for (QoreObject* o : objects) {
        qore_object_private* opriv = qore_object_private::get(*o);
        opriv->setRegistered();
        opriv->clearRegisteredContentsPending();
    }
}

namespace {
//! Returns true if an object passes the tests of the registration check that concern the object itself: no sandbox
//! provenance, no restrictions of its creator, no code of a sandboxed Program, and no class of such a Program that it
//! describes (qore#7882)
/** A registered object is not trusted for being registered: a graph that the host registered can hold an object that
    governed code created, which governed code must not attach elsewhere because it is registered (fails closed)
*/
bool qore_registered_object_is_detached(const QoreObject* obj, std::string* desc) {
    QoreDetachedValueCheck check(desc, false);
    return check.check(QoreValue(const_cast<QoreObject*>(obj)), 0);
}

//! The check of the values that code that a sandbox governs stores in an object that a process-wide registration
//! accepted (qore#7882)
/** Plain data passes: the values of lists and hashes are checked, scalars pass.  An object passes only if it is
    registered too and passes the registration check's tests of the object itself, or if it is a constant of the whole
    process, which no code changes; it is not walked further: its own rule covers what it holds.  Anything else is
    refused: an object that is not registered (also through a weak reference), a closure or call reference, a
    reference, a weak reference to a list or hash, and a value that is nested too deeply or holds too many values to
    be checked (fails closed).

    The values are read in place: no weak reference designates a list or a hash that they hold, as the callers copy
    those first (qore_weak_target_detach(), QoreBuiltinArgs), so no other thread changes them meanwhile (qore#9670).
*/
class QoreRegisteredValueCheck {
public:
    static constexpr size_t MaxDepth = 256;
    static constexpr size_t MaxValues = 1000000;

    //! \a xsink: if not nullptr, the limits of the calling code's sandbox and the cancellation of the thread are
    //! checked every 4096 values, and a stop raises its exception there (see stopped())
    //! \a plain_only: no object passes (qore#9790)
    QoreRegisteredValueCheck(std::string* desc, ExceptionSink* xsink = nullptr, bool plain_only = false) : desc(desc),
            xsink(xsink), plain_only(plain_only) {
    }

    //! true if a limit or a cancellation stopped the check (its exception was raised)
    bool stopped() const {
        return stopped_by_limit;
    }

    //! returns true if \a v passes as data; each list and hash is visited once over all the values that the check is
    //! given (the caller keeps them referenced while it runs), and MaxValues bounds them all together
    bool check(const QoreValue v, size_t depth) {
        if (depth > MaxDepth) {
            return failLimit(QoreValueLimit::Depth);
        }
        if (++count > MaxValues) {
            return failLimit(QoreValueLimit::Values);
        }
        if (xsink && !(count % 4096)) {
#ifdef DEBUG
            // a test stops the check here, as a limit of the sandbox would
            if (qore_dbg_registered_change_check_stop_take()) {
                xsink->raiseException("DEBUG-CHANGE-CHECK-STOP", "registered object change check: stopped at a "
                    "checkpoint (debug test)");
                stopped_by_limit = true;
                return fail("a value whose check was stopped");
            }
#endif
            if (qore_check_cancel(xsink, "registered object change check")) {
                stopped_by_limit = true;
                return fail("a value whose check was stopped");
            }
        }
        switch (v.getType()) {
            case NT_LIST: {
                if (!visited.insert(v.getInternalNode()).second) {
                    return true;
                }
                ConstListIterator i(v.get<const QoreListNode>());
                while (i.next()) {
                    if (!check(i.getValue(), depth + 1)) {
                        return false;
                    }
                }
                return true;
            }
            case NT_HASH: {
                if (!visited.insert(v.getInternalNode()).second) {
                    return true;
                }
                ConstHashIterator i(v.get<const QoreHashNode>());
                while (i.next()) {
                    if (!check(i.get(), depth + 1)) {
                        return false;
                    }
                }
                return true;
            }
            case NT_OBJECT:
                return checkObject(v.get<const QoreObject>());
            case NT_WEAKREF: {
                const QoreObject* obj = v.get<const WeakReferenceNode>()->get();
                return !obj || checkObject(obj);
            }
            case NT_REFERENCE:
            case NT_WEAKREF_HASH:
            case NT_WEAKREF_LIST:
                return fail("a reference");
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                return fail(v.getType() == NT_RUNTIME_CLOSURE ? "a closure" : "a call reference");
            default:
                return true;
        }
    }

    //! returns true if \a obj passes: it is a constant of the whole process, or registered, done and detached
    bool checkObject(const QoreObject* obj) {
        if (plain_only) {
            if (desc) {
                *desc = "an object of class '";
                *desc += obj->getClassName();
                *desc += "'";
            }
            return false;
        }
        const qore_object_private* opriv = qore_object_private::get(*obj);
        if (opriv->process_constant) {
            return true;
        }
        // an object whose contents are still to be read (marked by a walk that failed, or that is still running) can
        // hold objects that are not marked: it is refused as one that is not registered (fails closed; qore#7882)
        if (opriv->isRegisteredContentsPending()) {
            if (desc) {
                *desc = "an object of class '";
                *desc += obj->getClassName();
                *desc += "' that is registered, but whose contents are not all marked as registered yet";
            }
            return false;
        }
        if (opriv->isRegistered()) {
            std::string odesc;
            if (qore_registered_object_is_detached(obj, &odesc)) {
                return true;
            }
            if (desc) {
                // the description of the registration check names the cause (qore#8245)
                *desc = "a registered object that the registration check refuses: ";
                *desc += odesc;
            }
            return false;
        }
        if (desc) {
            *desc = "an object of class '";
            *desc += obj->getClassName();
            *desc += "' that is not registered";
        }
        return false;
    }

private:
    std::string* desc;
    ExceptionSink* xsink;
    //! no object passes (qore#9790)
    bool plain_only;
    size_t count = 0;
    bool stopped_by_limit = false;
    //! the lists and hashes visited
    std::unordered_set<const void*> visited;

    bool fail(const char* what) {
        if (desc) {
            *desc = what;
        }
        return false;
    }

    //! a value that exceeds a limit of the check: refused, with the limits and the remedy; may throw std::bad_alloc
    bool failLimit(QoreValueLimit limit) {
        if (desc) {
            *desc = qore_value_limit_desc(limit, MaxDepth, MaxValues);
        }
        return false;
    }
};

//! Collects the objects (strongly held) and code that a value holds, also in its lists and hashes, for the drop rule
//! of a change of a registered object; the constants of the whole process are left out (qore#7882)
/** Each list and hash is visited once (a value whose lists are shared would otherwise cost one visit for each path
    to them), and the values visited are bounded as for the check of the new value (MaxValues), over all the
    collections that share a count; with a sink, the caller's sandbox limits and the cancellation of the thread are
    checked every 4096 values.  A value that is too deep or too large to be compared (see bound()), or whose collection
    is stopped, is taken as one that drops what it held (nullptr in the set; fails closed), and the change is refused
    with a description of the bound (qore#6947).  The caller holds the value referenced while it runs, so no address
    that it visits is reused.
*/
class QoreRegisteredHeldCollector {
public:
    //! the copies of the lists and hashes that weak references designate, by the original (see getReadable())
    typedef std::unordered_map<const AbstractQoreNode*, const AbstractQoreNode*> copy_map_t;

    //! \a xsink: for the exception of a limit or a cancellation that stops the collection, if not nullptr;
    //! \a shared_count: the count of values that the collections of one change share (the bound applies to all of
    //! them), or nullptr
    //! \a held: for the rule of lent objects (qore#9701), or nullptr: weak references are collected too, as the objects
    //! that they designate, and a list or a hash that a weak reference designates, which another thread can change, is
    //! read in a copy (qore_weak_designated_snapshot()) that \a held gets: the caller keeps it until the nodes have
    //! been compared, and releases it with no lock held
    //! \a copies: the copies in \a held, given if \a held is: the collections of one change share them, so that a list
    //! or a hash that both the current and the new value hold is read in one state
    QoreRegisteredHeldCollector(std::unordered_set<const void*>& nodes, ExceptionSink* xsink = nullptr,
            size_t* shared_count = nullptr, QoreWeakTargetHolder* held = nullptr, copy_map_t* copies = nullptr)
            : nodes(nodes), xsink(xsink), count(shared_count ? *shared_count : own_count), held(held),
            copies(copies) {
        assert(!held == !copies);
    }

    //! true if a limit or a cancellation stopped the collection (its exception was raised if there was a sink)
    bool stoppedByLimit() const {
        return stopped_by_limit;
    }

    //! true if the value exceeds a limit of the comparison: it is nested too deeply, or the count of values exceeds
    //! the bound (see limit())
    bool exceeded() const {
        return exceeded_limit;
    }

    //! the limit that the value exceeds, if exceeded()
    QoreValueLimit limit() const {
        return exceeded_kind;
    }

    void collect(const QoreValue v, size_t depth) {
        if (depth > QoreRegisteredValueCheck::MaxDepth) {
            exceed(QoreValueLimit::Depth);
            return;
        }
        if (++count > QoreRegisteredValueCheck::MaxValues) {
            exceed(QoreValueLimit::Values);
            return;
        }
        // with no sink, no limit is checked (the caller raised an exception already, or wants no limit checked)
        if (xsink && !(count % 4096)) {
#ifdef DEBUG
            // a test stops the collection here, as a limit of the sandbox would
            if (qore_dbg_registered_change_check_stop_take()) {
                xsink->raiseException("DEBUG-CHANGE-CHECK-STOP", "registered object change check: stopped at a "
                    "checkpoint of the drop rule (debug test)");
                nodes.insert(nullptr);
                stopped = true;
                stopped_by_limit = true;
                return;
            }
#endif
            if (qore_check_cancel(xsink, "registered object change check")) {
                nodes.insert(nullptr);
                stopped = true;
                stopped_by_limit = true;
                return;
            }
        }
        switch (v.getType()) {
            case NT_LIST: {
                if (!visited.insert(v.getInternalNode()).second) {
                    break;
                }
                const AbstractQoreNode* n = getReadable(v.getInternalNode());
                if (!n) {
                    break;
                }
                ConstListIterator i(static_cast<const QoreListNode*>(n));
                while (!stopped && i.next()) {
                    collect(i.getValue(), depth + 1);
                }
                break;
            }
            case NT_HASH: {
                if (!visited.insert(v.getInternalNode()).second) {
                    break;
                }
                const AbstractQoreNode* n = getReadable(v.getInternalNode());
                if (!n) {
                    break;
                }
                ConstHashIterator i(static_cast<const QoreHashNode*>(n));
                while (!stopped && i.next()) {
                    collect(i.get(), depth + 1);
                }
                break;
            }
            case NT_OBJECT: {
                const QoreObject* obj = v.get<const QoreObject>();
                if (!qore_object_private::get(*obj)->process_constant) {
                    nodes.insert(obj);
                }
                break;
            }
            // a weak reference does not hold its object: it is neither held by an old value (a change that drops it
            // detaches nothing) nor by a new value (a change that replaces a strong reference with a weak one drops
            // the object)
            case NT_WEAKREF:
                if (held) {
                    const QoreObject* obj = v.get<const WeakReferenceNode>()->get();
                    if (!qore_object_private::get(*obj)->process_constant) {
                        nodes.insert(obj);
                    }
                }
                break;
            case NT_REFERENCE:
            case NT_WEAKREF_HASH:
            case NT_WEAKREF_LIST:
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                nodes.insert(v.getInternalNode());
                break;
            default:
                break;
        }
    }

private:
    std::unordered_set<const void*>& nodes;
    ExceptionSink* xsink;
    std::unordered_set<const void*> visited;
    size_t own_count = 0;
    size_t& count;
    QoreWeakTargetHolder* held;
    copy_map_t* copies;
    bool stopped = false;
    bool stopped_by_limit = false;
    //! see exceeded()
    bool exceeded_limit = false;
    //! see limit()
    QoreValueLimit exceeded_kind = QoreValueLimit::Depth;

    //! Returns the list or hash to read for \a n: \a n itself, or a copy of one that a weak reference designates (see
    //! the constructor), or nullptr if it cannot be copied, which stops the collection as a limit does
    const AbstractQoreNode* getReadable(const AbstractQoreNode* n) {
        if (!held || !qore_weak_designated_container(n)) [[likely]] {
            return n;
        }
        // the entries first, so that a failed allocation leaves no reference behind
        const AbstractQoreNode*& copy = (*copies)[n];
        if (copy) {
            return copy;
        }
        QoreValue& entry = held->add();
        ExceptionSink own_xsink;
        entry = qore_weak_designated_snapshot(n, false, xsink ? xsink : &own_xsink);
        if (!entry.hasNode()) {
            // with no sink, the caller raised an exception already
            own_xsink.clear();
            nodes.insert(nullptr);
            stopped = true;
            stopped_by_limit = true;
            return nullptr;
        }
        copy = entry.getInternalNode();
        return copy;
    }

    //! the value exceeds a limit of the comparison: it is taken as one that drops what it held (fails closed)
    void exceed(QoreValueLimit kind) {
        nodes.insert(nullptr);
        stopped = true;
        exceeded_limit = true;
        exceeded_kind = kind;
    }
};

#ifdef DEBUG
//! the code that the next registration check of the thread runs between its walk and its mark, or the next walk of
//! what the objects that host code attaches to a registered object hold runs before it (qore#7882)
thread_local ResolvedCallReferenceNode* qore_dbg_registration_mark_hook = nullptr;
//! the code that the governed registration checks of the thread run after each walk after the first, before they mark
//! the objects done or walk again, until it is cleared (tests, qore#7882)
thread_local ResolvedCallReferenceNode* qore_dbg_registration_second_walk_hook = nullptr;
#endif
}

int qore_registered_caller_decision() {
    try {
        // code that is not governed (qore_caller_registration_governed()): unchanged; fails closed: governed if the
        // sandbox cannot be resolved
        if (!qore_caller_registration_governed()) {
            return 0;
        }
        // code under an isolation domain would change what the code of other domains uses; not the host code of a
        // policy barrier (a capability of SandboxManager::createSystemPolicyCall(), or
        // SandboxManager::callWithSystemPolicy()) that such code called: it runs with the authority of the host, so
        // the isolation domain of its caller does not govern the change.  Only the code of the barrier itself
        // (qore_sandbox_policy_elevated()): code of a sandboxed Program that it calls back, and code that sandboxed
        // code created, is under the domain again.  Its values are still checked, as for trusted (governed) code:
        // the caller can give them to it
        if (qore_caller_under_isolation_domain() && !qore_sandbox_policy_elevated()) {
            return -1;
        }
        // code that a sandbox governs, trusted (governed) or restricted: value-checked (the shared-object rule
        // refuses restricted code a change of a shared object first, see qore_object_private::registeredCallerDecision())
    } catch (std::bad_alloc&) {
        // fails closed
        return -1;
    }
    return 1;
}

namespace {
#ifdef DEBUG
//! clears the debug stop flag when a check ends, also one that reached no checkpoint (tests, qore#7882)
struct QoreDbgChangeCheckStopReset {
    ~QoreDbgChangeCheckStopReset() {
        qore_dbg_registered_change_check_stop = 0;
    }
};
#endif

int qore_registered_values_check_intern(const QoreValue* values, size_t count, bool attach, std::string* desc,
        ExceptionSink* xsink);
}

int qore_registered_values_check(const QoreValue* values, size_t count, bool attach, std::string* desc,
        ExceptionSink* xsink) {
#ifdef DEBUG
    QoreDbgChangeCheckStopReset stop_reset;
#endif
    return qore_registered_values_check_intern(values, count, attach, desc, xsink);
}

namespace {
int qore_registered_values_check_intern(const QoreValue* values, size_t count, bool attach, std::string* desc,
        ExceptionSink* xsink) {
    // one check for all the values, which visits each list and hash once and bounds them all together
    QoreRegisteredValueCheck check(desc, xsink);
    for (size_t i = 0; i < count; ++i) {
        const QoreValue& v = values[i];
        bool ok;
        if (attach) {
            if (v.getType() != NT_OBJECT) {
                if (desc) {
                    *desc = v.isNothing() ? "no value" : "a value that is not an object";
                }
                return -1;
            }
            ok = check.checkObject(v.get<const QoreObject>());
        } else {
            ok = check.check(v, 0);
        }
        if (!ok) {
            return check.stopped() ? -2 : -1;
        }
    }
    return 0;
}
}

int qore_plain_args_check(const QoreListNode* args, std::string* desc, ExceptionSink* xsink) {
    if (!args) {
        return 0;
    }
#ifdef DEBUG
    QoreDbgChangeCheckStopReset stop_reset;
#endif
    QoreRegisteredValueCheck check(desc, xsink, true);
    ConstListIterator i(args);
    while (i.next()) {
        const QoreValue v = i.getValue();
        if (v.hasNode() && !check.check(v, 0)) {
            return check.stopped() ? -2 : -1;
        }
    }
    return 0;
}

int qore_registered_changes_check(const QoreValue* old_values, const QoreValue* new_values, size_t count,
        std::string* desc, ExceptionSink* xsink) {
#ifdef DEBUG
    ++qore_dbg_registered_change_check_count;
    QoreDbgChangeCheckStopReset stop_reset;
#endif
    // the new values: plain data, or registered (detached) objects, in one check for all of them
    if (int rc = qore_registered_values_check_intern(new_values, count, false, desc, xsink)) {
        return rc;
    }
    // an object, or code, that the old value of a member held and that the new value of the same member drops is
    // detached from the registered object: an attach-class change, which passes only if the new value is itself a
    // registered object.  Each member is compared with its own new value, as the members of a change can be written
    // one at a time, and a change that fails after it wrote some of them keeps them (a merge refused for a later
    // member's type).  The collections of the old values share one count of values and those of the new values
    // another, each bounded as the value of a registration is (a member whose value holds up to the registration's
    // bound can be changed), with the caller's limits checked; a member whose new value is the same node as its old
    // value is unchanged and drops nothing (a merge of the values that the members hold already)
    size_t old_count = 0;
    size_t new_count = 0;
    for (size_t i = 0; i < count; ++i) {
        const QoreValue& nv = new_values[i];
        const QoreValue& ov = old_values[i];
        if (nv.getType() == NT_OBJECT && qore_object_private::get(*nv.get<const QoreObject>())->isRegistered()) {
            continue;
        }
        if (nv.hasNode() && nv.getInternalNode() == ov.getInternalNode()) {
            continue;
        }
        std::unordered_set<const void*> old_nodes;
        // the limit that the current value exceeds, if it does
        bool old_exceeded;
        QoreValueLimit old_limit;
        // the values that the current values of the members before this one hold
        size_t old_count_before = old_count;
        {
            // the values are borrowed, also from lists and hashes that weak references designate: other threads change
            // none of those meanwhile (qore#9670); a copy could not be released here, as the caller can hold a lock
            QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
            QoreRegisteredHeldCollector c(old_nodes, xsink, &old_count);
            c.collect(old_values[i], 0);
            if (c.stoppedByLimit()) {
                return -2;
            }
            old_exceeded = c.exceeded();
            old_limit = c.limit();
        }
        if (old_exceeded) {
            if (desc) {
                // the current value is the cause, not the new one: code that a sandbox governs cannot change it as
                // it is, and the remedy is for code that no sandbox governs, which changes the member without this
                // rule; a count of values that only the current values of several members exceed together is
                // remedied by changing fewer members at a time
                bool together = false;
                if (old_limit == QoreValueLimit::Values && old_count_before) {
                    // check whether the member's current value alone exceeds MaxValues, with the same cancellation
                    // and sandbox-limit checks as the other walks
                    std::unordered_set<const void*> alone;
                    QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
                    QoreRegisteredHeldCollector c(alone, xsink);
                    c.collect(old_values[i], 0);
                    if (c.stoppedByLimit()) {
                        return -2;
                    }
                    together = !c.exceeded();
                }
                if (together) {
                    *desc = qore_value_limit_desc(QoreValueLimit::Values, QoreRegisteredValueCheck::MaxDepth,
                        QoreRegisteredValueCheck::MaxValues, "compared with their new values", "change fewer members "
                        "at a time, or code that no sandbox governs can change the members", "new values for members "
                        "whose current values together", true);
                } else {
                    *desc = qore_value_limit_desc(old_limit, QoreRegisteredValueCheck::MaxDepth,
                        QoreRegisteredValueCheck::MaxValues, "compared with its new value", "code that no sandbox "
                        "governs can change the member", count == 1 ? "a new value, as the member's current value"
                        : "a new value for a member whose current value");
                }
            }
            return -1;
        }
        if (old_nodes.empty()) {
            continue;
        }
        std::unordered_set<const void*> new_nodes;
        // the limit that stopped the collection of the new value, if any: what it collected before the limit is
        // still compared, and an object of the current value that it did not reach refuses the change with the limit
        // (qore#6947)
        bool new_exceeded;
        QoreValueLimit new_limit;
        {
            QoreWeakReadGuard guard(qore_weak_ever_pinned.load(std::memory_order_seq_cst));
            QoreRegisteredHeldCollector c(new_nodes, xsink, &new_count);
            c.collect(nv, 0);
            if (c.stoppedByLimit()) {
                return -2;
            }
            new_exceeded = c.exceeded();
            new_limit = c.limit();
        }
        for (const void* n : old_nodes) {
            // a current value that exceeds a limit was refused above, and a stopped collection returned; a new
            // value that exceeds one is refused below, for an object of the current value that it did not reach
            assert(n);
            if (!n) {
                // fails closed
                if (desc) {
                    *desc = "a new value for a member whose current value cannot be compared with it";
                }
                return -1;
            }
            if (new_nodes.find(n) == new_nodes.end()) {
                // not reached by a collection that a limit stopped: the change cannot be compared
                if (new_exceeded) {
                    if (desc) {
                        // the new values of the members of the change share the bound of their collection
                        *desc = count == 1
                            ? qore_value_limit_desc(new_limit, QoreRegisteredValueCheck::MaxDepth,
                                QoreRegisteredValueCheck::MaxValues, "compared with the member's current value")
                            : qore_value_limit_desc(new_limit, QoreRegisteredValueCheck::MaxDepth,
                                QoreRegisteredValueCheck::MaxValues, "compared with their current values",
                                "change fewer members at a time, or keep large or deeply nested data out of a value "
                                "that the whole process shares", "the new values of the members, which", true);
                    }
                    return -1;
                }
                if (desc) {
                    *desc = "a value that drops an object or code that the member held";
                }
                return -1;
            }
        }
    }
    return 0;
}

int qore_lent_changes_check(const QoreValue* old_values, const QoreValue* new_values, size_t count,
        QoreWeakTargetHolder& held, std::string* desc, ExceptionSink* xsink) {
#ifdef DEBUG
    QoreDbgChangeCheckStopReset stop_reset;
#endif
    // the lists and hashes that weak references designate are read in one copy each: another thread can change them
    // between the two collections
    QoreRegisteredHeldCollector::copy_map_t copies;
    // the collections of the new values share one count of values, and those of the old values another
    size_t old_count = 0;
    size_t new_count = 0;
    for (size_t i = 0; i < count; ++i) {
        const QoreValue& nv = new_values[i];
        const QoreValue& ov = old_values[i];
        // plain data without elements (nearly every write), or the value that the member holds already
        if (!nv.hasNode() || nv.getInternalNode() == ov.getInternalNode()) {
            continue;
        }
        std::unordered_set<const void*> new_nodes;
        {
            QoreRegisteredHeldCollector c(new_nodes, xsink, &new_count, &held, &copies);
            c.collect(nv, 0);
            if (c.stoppedByLimit()) {
                return -2;
            }
            if (c.exceeded()) {
                if (desc) {
                    *desc = qore_value_limit_desc(c.limit(), QoreRegisteredValueCheck::MaxDepth,
                        QoreRegisteredValueCheck::MaxValues, "checked for code and objects");
                }
                return -1;
            }
        }
        if (new_nodes.empty()) {
            continue;
        }
        // what the member holds already may be stored in it again.  A current value that exceeds a limit gives what was
        // collected before it: code or an object that was not reached refuses the change (fails closed)
        std::unordered_set<const void*> old_nodes;
        {
            QoreRegisteredHeldCollector c(old_nodes, xsink, &old_count, &held, &copies);
            c.collect(ov, 0);
            if (c.stoppedByLimit()) {
                return -2;
            }
        }
        for (const void* n : new_nodes) {
            if (old_nodes.find(n) == old_nodes.end()) {
                if (desc) {
                    *desc = "code, a reference or an object that the member did not hold";
                }
                return -1;
            }
        }
    }
    return 0;
}

void qore_private_data_values_busy() {
    qore_private_data_visit_busy = true;
}

QoreRegisteredMarkWalk* qore_registered_mark_walk_new(bool governed, bool checked, const char* what,
        const char* class_name, bool host_store) {
    QoreRegisteredGraphMarker* rv = new QoreRegisteredGraphMarker(governed, checked, what, class_name);
    if (host_store) {
        rv->setHostStore();
    }
    return rv;
}

bool QoreRegisteredWaitBound::mayWait(const QoreRegisteredMarkWalk& walk) {
    int64 now = q_clock_getmillis();
    if (start < 0) {
        start = now;
    }
    if (!walk.blockedByPrivateData()) {
        pd_start = -1;
    } else if (pd_start < 0) {
        pd_start = now;
    }
    return now - start < MaxWaitMs && (pd_start < 0 || now - pd_start < MaxPrivateDataWaitMs);
}

std::string qore_registered_mark_failure_desc(const QoreRegisteredMarkFailure& fail) {
    switch (fail.reason) {
        case QRMR_SELF_LOCKED:
            return "the thread holds the lock of an object of class '" + fail.class_name + "' itself";
        case QRMR_PRIVATE_DATA:
            return "the private data of an object of class '" + fail.class_name + "' cannot be read now";
        case QRMR_PRIVATE_DATA_BUSY:
            // the visitor cannot tell which thread holds the lock: the thread itself holds it while it runs code with
            // it held (a logger's appender, for one), and then cannot make the change until it releases it
            return "busy: the lock of the private data of an object of class '" + fail.class_name + "' is held, by "
                "another thread, or by this thread while it runs code with that lock held";
        case QRMR_CLOSURE_LOCKED:
            return "the thread holds the lock of a variable that a closure of the value captured";
        case QRMR_CANCELLED:
            return "the thread was cancelled or interrupted, or reached a limit of the sandbox of the calling code";
        case QRMR_BUSY:
            return "busy: another thread holds the lock of " + fail.class_name + ", and the thread holds a lock that "
                "it cannot release to wait for it";
        case QRMR_CHANGED:
            return "changed meanwhile";
        case QRMR_CONCURRENT:
            return "busy: another walk marks the object now; the change can be made again";
        case QRMR_NOT_DETACHED:
            return (fail.self ? "it is " : "it holds ") + fail.class_name + ", which a registration by code that a "
                "sandbox governs does not accept (it records the provenance of a sandbox, runs the code of a sandboxed "
                "Program, or cannot be checked); a store of host code that reaches the object marks it";
        case QRMR_NO_RULE:
            // class_name: "<class>' (builtin class '<builtin class>')"
            return "the private data of an object of class '" + fail.class_name + " has no rule for the "
                "registration checks, so what it holds cannot be checked, and a registration by code that a sandbox "
                "governs does not accept it; a store of host code that reaches the object marks it";
        case QRMR_SANDBOX_CLASS:
            return (fail.self ? "it is an object of class '" : "it holds an object of class '") + fail.class_name
                + "', which sandboxed code declared: no registration accepts it, as its methods run the code of a "
                "sandboxed Program";
        case QRMR_SANDBOX_CODE:
            return std::string(fail.self ? "it is" : "it holds") + " a closure or call reference that runs the code of "
                "a sandboxed Program: no registration accepts it, as it would run that code for every user of the "
                "registry";
        case QRMR_WEAK_TARGET:
            return "the value holds a weak reference to a hash or a list that it does not also hold through a strong "
                "reference, so the hash or list cannot be marked as registered, and a change made to it through "
                "another reference would not be checked; a weak reference is accepted only to a hash or a list of the "
                "value itself or, for a write of a member of a registered object, of another member of the object";
        case QRMR_WEAK_SANDBOX_MADE:
            return "the value holds a weak reference to a hash or a list that code that a sandbox governs made: that "
                "code can hold the hash or list as well, and a change made to it through the weak reference or another "
                "reference would not be checked";
        case QRMR_REFERENCE:
            return std::string("the value holds a reference to ") + (fail.reference_storage
                ? fail.reference_storage : "storage that cannot be determined") + " (as an element, a member, or "
                "a reference that a closure captured), which cannot be marked as registered, so a later write to it "
                "would not be checked; only a reference to a local variable, or to a member of an object, can be "
                "registered";
        // a limit of the walk (qore#6947), with the limits; the message of the error continues after it
        case QRMR_TOO_DEEP:
            return qore_value_limit_desc(QoreValueLimit::Depth, QoreDetachedValueCheck::MaxDepth,
                QoreDetachedValueCheck::maxSteps(), "marked as registered", nullptr, "a value that", false,
                QoreDetachedValueCheck::maxNodes());
        case QRMR_TOO_MANY_NODES:
            return qore_value_limit_desc(QoreValueLimit::Nodes, QoreDetachedValueCheck::MaxDepth,
                QoreDetachedValueCheck::maxSteps(), "marked as registered", nullptr, "a value that", false,
                QoreDetachedValueCheck::maxNodes());
        case QRMR_TOO_MANY_VALUES:
            return qore_value_limit_desc(QoreValueLimit::Values, QoreDetachedValueCheck::MaxDepth,
                QoreDetachedValueCheck::maxSteps(), "marked as registered", nullptr, "a value that", false,
                QoreDetachedValueCheck::maxNodes());
        case QRMR_STORE_PENDING:
            return "busy: a builtin method is storing a value in an object of class '" + fail.class_name + "' that it "
                "did not check, as the object was not registered then: a method of this thread, whose store runs the "
                "code that made this change; the change can be made again once that store has ended";
        case QRMR_GOVERNED_ATTACH:
            return "it holds an object of class '" + fail.class_name + "' that code that a sandbox governs attached "
                "code to (an import, a module load or a parse into it), or is attaching code to or removing code from "
                "now, when it was not registered, which no registration accepts, as the registry would then hold that "
                "code: " + (fail.cause.empty()
                ? std::string("the cause was not kept") : fail.cause);
        case QRMR_STORE_REFUSED:
            return std::string(fail.self ? "it is " : "it holds ") + fail.class_name + ", which no registration accepts, "
                "so it cannot be stored in what a registration accepted either";
        case QRMR_WAIT_TIMEOUT:
            return "busy: the thread waited too long for locks of the new value that are held, the last one that of "
                + fail.class_name;
        case QRMR_LVALUE_LOCKED:
            return "the object was registered while the change was set up, with the lock of the lvalue that holds it "
                "taken, which the walk cannot run with; the change can be made again";
        case QRMR_OUT_OF_MEMORY:
        default:
            return "out of memory";
    }
}

void qore_registered_raise_mark_error(const QoreRegisteredMarkFailure& fail, const char* what,
        const char* class_name, ExceptionSink* xsink) noexcept {
    try {
        // a write computed from the member's value that another writer of the member raced with: no marking failed
        if (fail.reason == QRMR_CHANGED) {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s an object of class '%s': the change was "
                "not made: changed meanwhile: another thread changed the member while the thread waited, with the "
                "object's lock released, for the lock of %s, and the change was computed from the value that the "
                "member held before; writers of the same member of a registered object must be serialized",
                what, class_name ? class_name : "<unknown>", fail.class_name.c_str());
            return;
        }
        std::string desc = qore_registered_mark_failure_desc(fail);
        // a bound of the walk, which applies whatever the limits of the calling code are: the error names the bound
        // (qore#6947)
        if (qore_registered_mark_failure_is_bound(fail.reason)) {
            if (class_name) {
                xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s an object of class '%s' with %s: the "
                    "change was not made, as a process-wide registration accepted the object", what, class_name,
                    desc.c_str());
            } else {
                xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s; nothing was registered", what,
                    desc.c_str());
            }
            return;
        }
        // a lock that another thread holds: the change can be made again once it is released
        if (fail.reason == QRMR_BUSY || fail.reason == QRMR_WAIT_TIMEOUT) {
            desc += "; the change was not made and can be made again";
        } else if (fail.reason == QRMR_PRIVATE_DATA_BUSY) {
            desc += "; the change was not made and can be made again once that lock is released, which a thread "
                "that holds it itself must do first";
        }
        if (class_name) {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s an object of class '%s': the change was "
                "not made, as a process-wide registration accepted the object, and the objects of the new value "
                "cannot all be marked as registered: %s", what, class_name, desc.c_str());
        } else {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s: the objects of the value cannot all be "
                "marked as registered: %s", what, desc.c_str());
        }
    } catch (...) {
        xsink->outOfMemory();
    }
}

namespace {
//! The body of qore_sandbox_mark_registered_values(); \a publication: see QoreRegisteredGraphMarker (qore#9012)
int qore_mark_registered_values_intern(const QoreValue* values, size_t count, bool governed,
        QoreRegisteredMarkFailure& fail, ExceptionSink* xsink, bool no_wait, bool checked, const char* what,
        const char* class_name, bool publication, std::vector<QoreValue>* recorded = nullptr,
        bool host_store = false, const QoreRegisteredStoreTarget& target = {}) noexcept {
    try {
        QoreRegisteredGraphMarker* marker = new QoreRegisteredGraphMarker(governed, checked, what, class_name,
            publication);
        std::unique_ptr<QoreRegisteredMarkWalk> walk(marker);
        if (host_store) {
            marker->setHostStore();
        }
        marker->setRecordedOut(recorded);
        if (target.obj) {
            assert(!no_wait);
            marker->acceptWeakTargetsOfStore(target.obj, target.member, values, count);
        }
        for (size_t i = 0; i < count; ++i) {
            walk->addValue(values[i]);
        }
        // with no lock held, the walk waits for the locks that it reads
        int rc = walk->run(nullptr, no_wait);
        if (rc > 0) {
            // the thread holds a lock that it cannot release here: it does not wait for another thread's
            fail.reason = QRMR_BUSY;
            fail.class_name = walk->blockedDesc();
        } else if (rc) {
            fail = walk->failure();
        }
        walk->release(xsink);
        return rc ? -1 : 0;
    } catch (...) {
        fail.reason = QRMR_OUT_OF_MEMORY;
        return -1;
    }
}
}

int qore_sandbox_mark_registered_values(const QoreValue* values, size_t count, bool governed,
        QoreRegisteredMarkFailure& fail, ExceptionSink* xsink, bool no_wait, bool checked, const char* what,
        const char* class_name, std::vector<QoreValue>* recorded, bool host_store) noexcept {
    return qore_mark_registered_values_intern(values, count, governed, fail, xsink, no_wait, checked, what,
        class_name, false, recorded, host_store);
}

int qore_registered_mark_before_store(const QoreValue* values, size_t count, bool governed, const char* what,
        const char* class_name, ExceptionSink* xsink, const QoreRegisteredStoreTarget& target, bool no_wait,
        bool task) noexcept {
    QoreRegisteredMarkFailure fail;
    // a store of code that no sandbox governs in a registered object makes the check of its registration (qore#9346);
    // an exempted submission of work does not, as its task records the sandbox of the caller that the code acts for,
    // and runs under it (qore#8245)
    if (qore_mark_registered_values_intern(values, count, governed, fail, xsink, no_wait, false, what, class_name,
            false, nullptr, !governed && !task, target)) {
        qore_registered_raise_mark_error(fail, what, class_name, xsink);
        return -1;
    }
    return 0;
}

//! the walks after the first that a governed registration makes while governed code attaches objects to its value
//! before it refuses it (qore#7882)
static constexpr int QoreRegistrationMaxRounds = 8;

namespace {
//! describes an object that is not frozen for the exception of a refused publication (qore#8992); may throw
//! std::bad_alloc
void qore_publication_unfrozen_desc(const QoreObject& o, std::string& desc) {
    desc = "an object of class '";
    desc += o.getClassName();
    desc += "'";
}

//! A publication (qore_freeze_published_objects(); qore#6945)
/** The registration of the value (as qore_check_process_wide_registration_of() makes it, waiting for no lock) and the
    shared mark of every object of a selected class that the value reaches, set last
*/
struct QorePublication {
    //! the IDs of the classes selected
    const qore_classid_t* cids;
    //! the number of classes selected
    size_t cid_count;
    //! true for the process-shared commit of a lazy value: the build is trusted, so the calling code's admission does
    //! not apply (the get() of any caller commits it)
    bool trusted_build;
    //! true if code that a sandbox governs publishes the value (or created the lazy value that is committed): only
    //! the objects that its own sandbox created detached are frozen (see select())
    bool governed_creator;
    //! with governed_creator: the sandboxes whose detached creations are frozen (qore#8574), referenced,
    //! or nullptr (a selected detached object refuses the publication then): those of the calling code, captured
    //! once when the publication starts, or for the commit of a lazy value (trusted_build), those of its creator (the
    //! get() of any caller commits it)
    QoreSandboxContext* publisher = nullptr;
    //! the managers of publisher, resolved once for every object of the publication; publisher keeps them alive
    QoreSandboxCreatorMatcher matcher{nullptr};
    //! the objects of the selected classes, referenced; shared-marked once everything else has succeeded
    QoreRegisteredObjectList selected;
    //! true for a strict publication (qore#8992): an object that the value reaches and that the publication does not
    //! freeze must be frozen (shared) or a constant of the process (see select())
    bool strict = false;
    //! true for a publication of host code that waits for the locks of the objects and of the captured variables that
    //! the value reaches, as a registration does (qore#9880)
    bool wait_locks = false;
    //! for a strict publication: the objects that the value reaches up to the frozen objects that it reaches, as the
    //! check of a published value walks it (qore#8992), referenced; the strict refusals of select() apply only to them,
    //! as the members of a frozen object are governed by the rules of shared objects
    QoreRegisteredObjectList strict_reach;
    //! the objects of strict_reach, for select()
    std::unordered_set<const QoreObject*> strict_reach_set;
    //! true if the walk of strict_reach was the walk of code that a sandbox governs (qore#8992)
    bool strict_reach_governed = false;
    //! true if the walk of strict_reach may mark the objects that it visited as checked (qore#8992)
    bool strict_reach_markable = false;
#ifdef DEBUG
    //! true if a test makes the comparison of every creator fail, as a failed allocation does (qore#8574)
    bool dbg_compare_fails = false;
#endif

    //! \a creator: with \a trusted_build and \a governed_creator, the sandboxes of the lazy value's creator
    QorePublication(const qore_classid_t* cids, size_t cid_count, bool trusted_build, bool governed_creator,
            const QoreSandboxContext* creator)
            : cids(cids), cid_count(cid_count), trusted_build(trusted_build), governed_creator(governed_creator) {
#ifdef DEBUG
        // a test makes the publisher fail to resolve, or the creators fail to compare, as a failed allocation does;
        // taken by the next publication of the thread, governed or not
        int dbg_fail = qore_dbg_publication_resolve_fail;
        qore_dbg_publication_resolve_fail = 0;
#endif
        if (!governed_creator) {
            return;
        }
#ifdef DEBUG
        if (dbg_fail == 1) {
            return;
        }
        dbg_compare_fails = dbg_fail == 2;
#endif
        if (trusted_build) {
            if (creator) {
                publisher = const_cast<QoreSandboxContext*>(creator);
                publisher->ref();
            }
        } else {
            // the sandboxes of the calling code, as an object that it created now would record them
            try {
                publisher = new QoreSandboxContext(false);
            } catch (std::bad_alloc&) {
                // the creators cannot be compared: a selected detached object refuses the publication (fails closed)
            }
        }
        matcher = QoreSandboxCreatorMatcher(publisher);
    }

    ~QorePublication() {
        if (publisher) {
            publisher->deref();
        }
    }

    QorePublication(const QorePublication&) = delete;
    QorePublication& operator=(const QorePublication&) = delete;

    //! How \a o, which was created detached, relates to the publisher (qore#8574; see
    //! QoreSandboxCreatorMatcher::match())
    /** Its detached creator (see qore_object_private::detached_creator; not the owner: host code that a detached call
        runs creates objects that no sandbox owns) and, if a sandbox owns it, its owner are compared with the
        publisher (a copy that the publisher made of another sandbox's object takes that sandbox as its owner; such a
        copy also records a sandbox's provenance, which the check of the value refuses before the selection, so the
        owner is a second line): refused if either is refused, another tenant's if either is, else the publisher's
    */
    QoreSandboxCreatorRelation publisherRelation(const QoreObject& o) const {
#ifdef DEBUG
        // as for an object with no recorded creator
        if (dbg_compare_fails) {
            return matcher.match(nullptr);
        }
#endif
        const qore_object_private* opriv = qore_object_private::get(o);
        QoreSandboxCreatorRelation rv = matcher.match(opriv->getDetachedCreator());
        if (rv == QoreSandboxCreatorRelation::Refuse) {
            return rv;
        }
        const QoreSandboxContext* owner = opriv->getSandboxOwner();
        if (owner) {
            QoreSandboxCreatorRelation owner_rv = matcher.match(owner);
            if (owner_rv != QoreSandboxCreatorRelation::Same) {
                return owner_rv;
            }
        }
        return rv;
    }

    //! true if the object is of a selected class: its class, or a base class, has the ID of a selected class (never
    //! the equality of the classes, which a look-alike class of another Program could satisfy); a base class at
    //! every access level, also one inherited through a private:internal base class (the flattened list of base
    //! classes, which the access-checking form of QoreClass::getClass() does not search past such a base)
    bool selects(const QoreObject* obj) const {
        const QoreClass* cls = obj->getClass();
        for (size_t i = 0; i < cid_count; ++i) {
            if (cls->getClass(cids[i])) {
                return true;
            }
        }
        return false;
    }

    //! true if a strict publication refuses \a o, which it does not freeze: \a o is reached by the value up to the
    //! frozen objects that the value reaches (see strict_reach), and is not frozen itself (qore#8992)
    bool strictRefuses(const QoreObject& o) const {
        return strict && strict_reach_set.find(&o) != strict_reach_set.end() && !qore_publication_object_is_frozen(o);
    }

    //! adds the objects of the selected classes among \a objs to selected; may throw std::bad_alloc
    /** @param objs the objects of the value
        @param governed true for the publication of code that a sandbox governs (or of a lazy value that such code
        created), which freezes only the objects that its own sandbox created detached (in
        SandboxManager::callDetached() or in the detached build; qore#8574): an object of the host, or of another
        tenant's sandbox, that such code can reach is registered, but not frozen, so that such code cannot take the
        changes of every other user of the object away; a detached object whose creator cannot be compared with the
        publisher refuses the publication (see QoreSandboxCreatorMatcher::match())
        @param desc set to the description of the object that refuses the publication

        With strict, an object that the publication does not freeze must be frozen (shared) or a constant of the
        process already: one of an unselected class, and, in a governed publication, one of a selected class that the
        publishing sandbox did not create detached (the host's, or another tenant's); the publication would leave it
        registered but changeable, and every caller that gets the value would share it (qore#8992); the check is made
        before any shared mark, so a refusal marks nothing as shared

        @return 0 for OK, or 9 or 14 (a code of qore_registration_raise()) if an object refuses the publication
    */
    int select(const std::vector<QoreObject*>& objs, bool governed, std::string& desc) {
        for (QoreObject* o : objs) {
            if (!selects(o)) {
                if (strictRefuses(*o)) {
                    qore_publication_unfrozen_desc(*o, desc);
                    return 14;
                }
                continue;
            }
            if (governed) {
                // an object that was not created detached is the host's: the check of the value refuses an object
                // that records the provenance of a sandbox
                if (!qore_object_private::get(*o)->createdDetached()) {
                    if (strictRefuses(*o)) {
                        qore_publication_unfrozen_desc(*o, desc);
                        return 14;
                    }
                    continue;
                }
                QoreSandboxCreatorRelation rel = publisherRelation(*o);
                if (rel == QoreSandboxCreatorRelation::Other) {
                    if (strictRefuses(*o)) {
                        qore_publication_unfrozen_desc(*o, desc);
                        return 14;
                    }
                    continue;
                }
                if (rel == QoreSandboxCreatorRelation::Refuse) {
                    desc = "an object of class '";
                    desc += o->getClassName();
                    desc += "'";
                    return 9;
                }
            }
            // the entry first, so that a failed allocation leaves no reference behind
            selected.objects.push_back(nullptr);
            o->ref();
            selected.objects.back() = o;
        }
        return 0;
    }

    //! sets the shared mark of the objects selected (an atomic bit each, no lock)
    void share() {
        for (QoreObject* o : selected.objects) {
            qore_object_private::get(*o)->setShared();
        }
    }
};

//! The start of a check of a published value that may mark the objects that it accepts as checked (qore#8992)
/** Gives the publication generation (gen) before the check reads anything, and raises qore_publication_open_gen to it:
    a change made later, or one made before that the check did not see, raises the generation
    (qore_publication_note_change()), and the marks that the check sets record the generation of its start, which is
    then not valid.  A check of restricted code marks nothing (qore_publication_mark_checked()) and so does not raise
    qore_publication_open_gen: its checks cannot make changes raise the generation.
*/
class QorePublicationCheckScope {
public:
    QorePublicationCheckScope() : gen(qore_publication_generation.load(std::memory_order_seq_cst)),
            may_mark(!qore_caller_is_restricted()) {
        if (may_mark) {
            uint64_t open = qore_publication_open_gen.load(std::memory_order_seq_cst);
            while (open < gen && !qore_publication_open_gen.compare_exchange_weak(open, gen,
                    std::memory_order_seq_cst)) {
            }
        }
        // a weak reference taken to a container after this fence raises the generation, and one taken before it is
        // seen by the walk (qore_publication_note_weak_holder())
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }

    //! the publication generation when the check started
    const uint64_t gen;
    //! true if the check may mark the objects that it accepts: false for a check of restricted code, decided once, so
    //! that a check that did not raise qore_publication_open_gen never marks
    const bool may_mark;
};

//! Records that every object of \a objs passed the whole check of a published value that started at the publication
//! generation \a gen (qore#8992); see qore_object_private::pub_checked
/** Each mark is set after the check accepted the whole value, and is valid only while the generation is unchanged: a
    check made meanwhile in another thread either sees the mark of an object whose graph a completed check accepted,
    and stops at it, or does not see it, and walks the object.  Only shared objects are marked: a change of one raises
    the generation (qore_object_private::noteSharedChange()); a process constant that is not shared is walked again.
*/
static void qore_publication_mark_checked(const QoreRegisteredObjectList& objs, bool governed,
        const QorePublicationCheckScope& scope) {
    // restricted code records no check: a check that it made could otherwise make an object a leaf of the later checks
    // of other code, also of code that no sandbox governs, while the class code of the shared object, which the
    // restricted code can call in an update scope, adds to it what that later check would refuse (qore#8992); decided
    // once, when the check started (QorePublicationCheckScope::may_mark)
    if (!scope.may_mark) {
        return;
    }
    uint64_t gen = scope.gen;
    for (QoreObject* o : objs.objects) {
        assert(qore_publication_object_is_frozen(*o));
        qore_object_private* opriv = qore_object_private::get(*o);
        if (opriv->isShared()) {
            opriv->setPublicationChecked(governed, gen);
        }
    }
}

//! The check of a publication (qore#6945): returns 0 if \a values pass, else a code of
//! qore_process_wide_registration_decision() (3, 5, 7, 8, 13 or 4), with \a desc set; collects the objects that it
//! visits in \a collect if not nullptr; \a wait_locks: see QorePublication::wait_locks
int qore_publication_check(const QoreValue* values, size_t count, bool governed, QoreRegisteredObjectList* collect,
        std::string& desc, bool checked_leaves = false, bool* markable = nullptr, bool wait_locks = false) {
#ifdef DEBUG
    qore_dbg_publication_walk_count_val.fetch_add(1, std::memory_order_relaxed);
#endif
    try {
        std::unique_ptr<QoreDetachedValueCheck> check(collect ? new QoreDetachedValueCheck(*collect, &desc)
            : new QoreDetachedValueCheck(&desc));
        check->setPublication(governed, !governed);
        if (wait_locks && !governed) {
            check->setWaitForLocks();
        }
        if (checked_leaves) {
            check->setCheckedLeaves();
        }
        for (size_t i = 0; i < count; ++i) {
            if (!check->check(values[i], 0)) {
                if (check->busy()) {
                    return 7;
                }
                if (check->stopped()) {
                    return 8;
                }
                if (check->limitExceeded()) {
                    return 13;
                }
                return check->privateDataNotWalked() ? 5 : 3;
            }
        }
        // a weak reference to a list or a hash of a check of host code (qore#6948)
        if (!check->checkWeakTargets()) {
            return 3;
        }
        if (markable) {
            *markable = check->markable();
        }
    } catch (std::bad_alloc&) {
        return 4;
    }
    return 0;
}

//! Collects the objects that a strict publication's refusals apply to (QorePublication::strict_reach; qore#8992): the
//! walk of the check of a published value, which stops at the frozen objects that the value reaches; returns a code of
//! qore_registration_raise(), 0 if the walk passed (nothing is collected for a publication that is not strict)
static int qore_publication_strict_reach(const QoreValue* values, size_t count, bool governed, QorePublication& pub,
        std::string& desc) {
    if (!pub.strict) {
        return 0;
    }
    pub.strict_reach.release(nullptr);
    pub.strict_reach_set.clear();
    pub.strict_reach_governed = governed;
    pub.strict_reach_markable = false;
    int rc = qore_publication_check(values, count, governed, &pub.strict_reach, desc, true, &pub.strict_reach_markable,
        pub.wait_locks);
    if (rc) {
        return rc;
    }
    try {
        for (const QoreObject* o : pub.strict_reach.objects) {
            pub.strict_reach_set.insert(o);
        }
    } catch (std::bad_alloc&) {
        return 4;
    }
    return 0;
}

//! Raises the exception of a refused registration or publication: \a rc is a code of
//! qore_process_wide_registration_decision(), 6 for a value that kept changing, 9 for a governed publication of a
//! detached object whose creator cannot be compared with the publisher (qore#8574), 11 for a callback that code
//! that a sandbox governs cannot register (qore#8245), 12 for a capability of a sandboxed Program that such code
//! cannot register (qore#9037), 13 for a value refused at a bound of the check (qore#6947), 14 for an object that the
//! publication does not freeze and that is not frozen, 15 for one that the walk of a strict publication's reach
//! finds after the shared marks were set, 16 for another refusal of that walk (qore#8992), or 17 for a publication of
//! host code that its marking walk refused (qore#9012)
/** \a cause, if given, is the cause of a refusal for the origin of a value (\a rc 3), which the exception gives as
    \c arg.cause (qore#8245); \a governed is false for the first check of a registration of code that no sandbox
    governs, whose refusal does not name a sandbox (qore#6948)
*/
void qore_registration_raise(int rc, const char* what, const std::string& desc, bool publication,
        ExceptionSink* xsink, const char* cause = nullptr, bool governed = true) {
    switch (rc) {
        case 1:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that is restricted or acts for restricted code "
                "cannot %s: a process-wide registry or setting is shared by the code of every Program in the process",
                what);
            return;
        case 2:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox with an isolation domain governs "
                "cannot %s: a process-wide registry or setting is shared by the code of every Program in the process",
                what);
            return;
        case 3:
            // the description names the cause of the refusal and its remedy (qore#8245)
            if (publication) {
                QoreValue arg;
                if (cause) {
                    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
                    arg = h;
                    h->setKeyValue("cause", new QoreStringNode(cause), nullptr);
                }
                xsink->raiseExceptionArg("SANDBOX-REGISTRATION-ERROR", arg, "cannot %s with %s: a published value is "
                    "shared by the code of every Program in the process; nothing was marked as shared", what,
                    desc.c_str());
                return;
            }
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "%scannot %s with %s: a process-wide registry is "
                "shared by the code of every Program in the process", governed ? "code that a sandbox governs " : "",
                what, desc.c_str());
            return;
        case 6:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s: the value "
                "kept changing while it was checked (objects were attached to it between %d checks); the objects "
                "checked stay registered with their contents still to be read (pending), and the registration can be "
                "made again once the value no longer changes", what,
                QoreRegistrationMaxRounds + 1);
            return;
        case 5:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "%scannot %s with %s: its private data cannot be "
                "walked, so the registration check cannot see what it holds; a process-wide registry is shared by the "
                "code of every Program in the process", governed ? "code that a sandbox governs " : "", what,
                desc.c_str());
            return;
        case 7:
            // a lock that another thread holds: the publication waits for none (qore#6945), or for none of private
            // data (qore#9880)
            xsink->raiseException("SANDBOX-REGISTRATION-BUSY", "cannot %s: busy: %s; the publication waits for no "
                "lock of internal data, nothing was marked as shared, and it can be made again once the lock is "
                "released", what,
                desc.c_str());
            return;
        case 8:
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s: the check of the value was stopped: %s; "
                "%s", what, desc.c_str(), publication ? "nothing was marked as shared" : "nothing was registered");
            return;
        case 13:
            // a bound of the check, which applies whatever the limits of the calling code are: the error names the
            // bound (qore#6947)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s; %s", what, desc.c_str(),
                publication ? "nothing was marked as shared" : "nothing was registered");
            return;
        case 9:
            // a governed publication of a detached object that it can neither freeze nor leave to another tenant
            // (qore#8574)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s: it was created in a detached call, "
                "and the sandboxes that created it cannot be compared with those of the publishing code (no creator "
                "is recorded, the publisher's sandbox cannot be resolved, or the two share only some of their "
                "sandboxes), so the publication can neither freeze it nor leave it to another sandbox; nothing was "
                "marked as shared", what, desc.c_str());
            return;
        case 11:
            // a callback bound to an object or of an unknown kind that governed code registers (qore#8245)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s with %s: a "
                "registered callback is called by the code of every Program in the process, which would reach the "
                "object that it is bound to, or what a callback of a kind that the check does not know holds; register "
                "a function, a static method or a closure built in trusted code%s",
                what, desc.c_str(), publication ? "; nothing was marked as shared" : "");
            return;
        case 12:
            // a capability that enters a sandboxed Program registered by governed code (qore#9037)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s with %s: a "
                "registered capability is called by the code of every Program in the process, and that Program's "
                "sandbox would govern every later caller; create the capability in code that no sandbox governs%s",
                what, desc.c_str(), publication ? "; nothing was marked as shared" : "");
            return;
        case 14:
            // an object that the publication does not freeze and that is not frozen, in a strict publication or the
            // check of a published value (qore#8992)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s that is not frozen: the "
                "publication does not freeze it (it is of no class that the publication freezes, or the publishing "
                "sandbox did not create it), and it is neither shared nor a constant of the process; a "
                "published value is shared by the code of every Program in the process, so every object that it "
                "reaches must be frozen: share the object first (SandboxManager::shareObject()), or do not hold it; "
                "nothing was marked as shared", what, desc.c_str());
            return;
        case 15:
            // as 14, found by the walk of a strict publication's reach after its shared marks were set (qore#8992)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s that is not frozen: the value "
                "was changed while it was published, and it reaches the object, which the publication does not "
                "freeze and which is neither shared nor a constant of the process; the objects of the classes that the "
                "publication freezes stay marked as shared, but the value must not be published", what, desc.c_str());
            return;
        case 16:
            // another refusal (3, 5, 7, 8, 13) of the walk of a strict publication's reach after its shared marks were set
            // (qore#8992): the marks stay, unlike the refusals before them
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s: the check of the value after the objects "
                "of the classes that the publication freezes were marked as shared refused it (%s); they stay marked "
                "as shared, but the value must not be published", what, desc.c_str());
            return;
        case 17:
            // a publication of host code refused by its marking walk (qore#9012): the objects that it marked before
            // the refusal stay registered (never shared)
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s with %s that records the provenance "
                "of a sandbox, is of a class that sandboxed code declared, or runs the code of a sandboxed "
                "Program, or that cannot be checked: a published value is shared by the code of every Program in "
                "the process; nothing was published or marked as shared, but the objects of the value that were "
                "marked as registered before the refusal stay registered", what, desc.c_str());
            return;
        default:
            xsink->outOfMemory();
            return;
    }
}

//! The values of a registration or a publication that are checked once their graph is marked: the values given, and
//! those that stores of builtin methods of other threads recorded on the pins of the objects marked (qore#9569)
/** A store records what it will put in the object that it pins (see QoreRegisteredStore): the marks cover it, but the
    check of the object does not see it until the store has ended.  It is checked here in the same way, also if it is
    then not stored (fails closed)
*/
struct QoreRegistrationValues {
    //! the values given (not referenced), followed by the recorded ones (referenced)
    std::vector<QoreValue> all;
    //! the values recorded that were not added to \c all yet, referenced
    std::vector<QoreValue> recorded;

    QoreRegistrationValues(const QoreValue* values, size_t count, ExceptionSink* xsink)
            : all(values, values + count), given(count), xsink(xsink) {
    }

    QoreRegistrationValues(const QoreRegistrationValues&) = delete;
    QoreRegistrationValues& operator=(const QoreRegistrationValues&) = delete;

    ~QoreRegistrationValues() {
        for (size_t i = given; i < all.size(); ++i) {
            all[i].discard(xsink);
        }
        for (QoreValue& v : recorded) {
            v.discard(xsink);
        }
    }

    //! adds the values recorded since the last call; returns true if there were any (may throw std::bad_alloc)
    bool addRecorded() {
        if (recorded.empty()) [[likely]] {
            return false;
        }
        all.insert(all.end(), recorded.begin(), recorded.end());
        recorded.clear();
        return true;
    }

private:
    const size_t given;
    ExceptionSink* xsink;
};

//! Checks the marked graph of a registration or a publication of code that no sandbox governs again (qore#6948)
/** The marking walk does not reach every value that the check accepts (the contents of a queue, the values of a
    visitor that is not registrable, an object attached after the walk read its container): each walk of the check
    collects the objects and the captured variables of the graph, and those that are not registered yet are marked
    (an object with the graph that it holds), until a walk finds only registered ones, so that what the check accepts
    is protected from then on; a change made before a mark is seen by the walk that follows it.  A value that keeps
    changing is refused.

    @param values the values to check; those that stores recorded on the pins of the objects marked are added

    @param final_list the objects and variables of the last walk (referenced; the caller releases them)

    @param wait_locks for a publication: see QorePublication::wait_locks

    @return 0 for OK, a code of qore_registration_raise() (\a desc is set), or -1 if an exception was raised
*/
static int qore_host_recheck_marked(const char* what, QoreRegistrationValues& values, bool publication,
        std::string& desc, QoreRegisteredObjectList& final_list, ExceptionSink* xsink, bool wait_locks = false) {
    // the objects and variables that a walk found already: each is marked once, and the walks end when one finds no
    // other (an object that the marking walk leaves unmarked, as it marks no object of some builtin classes, is not
    // marked again); the objects are kept referenced, so that their addresses are not reused
    std::unordered_set<const void*> handled;
    QoreRegisteredObjectList kept;
    struct KeptHolder {
        QoreRegisteredObjectList& kept;
        ExceptionSink* xsink;
        ~KeptHolder() {
            kept.release(xsink);
        }
    } kept_holder{kept, xsink};
    try {
        for (int round = 0; ; ++round) {
            final_list.release(xsink);
            values.addRecorded();
            int rc = publication
                ? qore_publication_check(values.all.data(), values.all.size(), false, &final_list, desc, false,
                    nullptr, wait_locks)
                : qore_process_wide_registration_decision(values.all.data(), values.all.size(), &desc, &final_list);
            if (rc) {
                return rc;
            }
            size_t new_values = 0;
            for (ClosureVarValue* c : final_list.cells) {
                if (handled.insert(c).second) {
                    kept.cells.push_back(nullptr);
                    c->ref();
                    kept.cells.back() = c;
                    if (!c->isRegistered()) {
                        c->setRegistered();
                        ++new_values;
                    }
                }
            }
            std::vector<QoreValue> unmarked;
            for (QoreObject* o : final_list.objects) {
                if (handled.insert(o).second) {
                    kept.objects.push_back(nullptr);
                    o->ref();
                    kept.objects.back() = o;
                    // a constant of the process (ex: a reflection object of a type) is never marked, nor walked by the
                    // marking walk: no walk of the check is needed after it
                    const qore_object_private* op = qore_object_private::get(*o);
                    if (!op->isRegistered() && !op->process_constant) {
                        // final_list keeps it referenced
                        unmarked.push_back(QoreValue(o));
                    }
                }
            }
            new_values += unmarked.size();
            if (!new_values) {
                return 0;
            }
            if (round == QoreRegistrationMaxRounds) {
                return 6;
            }
            if (unmarked.empty()) {
                continue;
            }
            QoreRegisteredMarkFailure fail;
            if (qore_sandbox_mark_registered_values(unmarked.data(), unmarked.size(), false, fail, xsink,
                    publication, false, what, nullptr, &values.recorded)) {
                if (*xsink) {
                    return -1;
                }
                if (publication && (fail.reason == QRMR_BUSY || fail.reason == QRMR_PRIVATE_DATA_BUSY
                        || fail.reason == QRMR_CONCURRENT || fail.reason == QRMR_STORE_PENDING)) {
                    desc = qore_registered_mark_failure_desc(fail);
                    return 7;
                }
                qore_registered_raise_mark_error(fail, what, nullptr, xsink);
                return -1;
            }
        }
    } catch (std::bad_alloc&) {
        return 4;
    }
}

//! The publication of code that no sandbox governs, or the trusted build of a lazy value (qore#6945)
/** The value is checked first, before any mark (an object or callback that records the provenance of a sandbox, or of
    a class that sandboxed code declared, is refused; origin restrictions without a sandbox refuse nothing: qore#8245),
    then its graph is marked as
    registered (mark-first), then the registered graph is checked again, which collects the objects of the selected
    classes: an object that was attached between the first check and the marks is checked too.  Waits for no lock,
    except with QorePublication::wait_locks.
*/
int qore_publication_host(const char* what, const QoreValue* values, size_t count, QorePublication& pub,
        ExceptionSink* xsink) {
    std::string desc;
    int rc = qore_publication_check(values, count, false, nullptr, desc, false, nullptr, pub.wait_locks);
    if (rc) {
        qore_registration_raise(rc, what, desc, true, xsink);
        return -1;
    }
#ifdef DEBUG
    // a test changes the value here, between the check and the marks (qore#7882 hook)
    qore_dbg_run_registration_mark_hook(xsink);
    if (*xsink) {
        return -1;
    }
#endif
    // the marking walk tests each object that it would mark as the check does (the object itself), and stops before
    // it marks one that fails: an object that the publication refuses, attached since the check, is never marked, nor
    // what it holds (qore#9012)
    QoreRegisteredMarkFailure fail;
    QoreRegistrationValues marked(values, count, xsink);
    int mark_rc;
    {
        // the lock of private data is not waited for, also when those of objects are (qore#9880)
        QoreThreadFlagScope nw(qore_private_data_visit_no_wait, true);
        mark_rc = qore_mark_registered_values_intern(values, count, false, fail, xsink, !pub.wait_locks, false, what,
            nullptr, true, &marked.recorded);
    }
    if (mark_rc) {
        if (*xsink) {
            return -1;
        }
        switch (fail.reason) {
            case QRMR_NOT_DETACHED:
                // refused as by the check: an object or call reference that the publication does not accept
                try {
                    qore_registration_raise(17, what, fail.class_name, true, xsink);
                } catch (...) {
                    xsink->outOfMemory();
                }
                break;
            // no registration accepts these, so the walk refuses them before the test of the publication (qore#6948);
            // the refusal is the same one: the objects marked before stay registered
            case QRMR_SANDBOX_CLASS:
            case QRMR_SANDBOX_CODE:
                try {
                    qore_registration_raise(17, what, fail.reason == QRMR_SANDBOX_CLASS
                        ? "an object of class '" + fail.class_name + "'" : std::string("a closure or call reference"),
                        true, xsink);
                } catch (...) {
                    xsink->outOfMemory();
                }
                break;
            case QRMR_BUSY:
            case QRMR_PRIVATE_DATA_BUSY:
            case QRMR_CONCURRENT:
            case QRMR_STORE_PENDING:
                try {
                    qore_registration_raise(7, what, qore_registered_mark_failure_desc(fail), true, xsink);
                } catch (...) {
                    xsink->outOfMemory();
                }
                break;
            // a bound of the walk (qore#6947)
            case QRMR_TOO_DEEP:
            case QRMR_TOO_MANY_NODES:
            case QRMR_TOO_MANY_VALUES:
                try {
                    qore_registration_raise(13, what, qore_registered_mark_failure_desc(fail), true, xsink);
                } catch (...) {
                    xsink->outOfMemory();
                }
                break;
            default:
                qore_registered_raise_mark_error(fail, what, nullptr, xsink);
                break;
        }
        return -1;
    }
    // the graph is registered: what a sandbox governs can add only data and registered objects from now on, so this
    // check sees the graph that is published; it collects its objects for the selection
    QoreRegisteredObjectList walked;
    rc = qore_host_recheck_marked(what, marked, true, desc, walked, xsink, pub.wait_locks);
    if (rc < 0) {
        walked.release(xsink);
        return -1;
    }
    if (!rc) {
        // (not the values that stores recorded: they become private data, which need not be frozen, as the contents of a
        // Queue)
        rc = qore_publication_strict_reach(values, count, false, pub, desc);
    }
    if (!rc) {
        try {
            rc = pub.select(walked.objects, pub.governed_creator, desc);
        } catch (std::bad_alloc&) {
            rc = 4;
        }
    }
    walked.release(xsink);
    if (rc) {
        qore_registration_raise(rc, what, desc, true, xsink);
        return -1;
    }
    return *xsink ? -1 : 0;
}

//! The registration of values (qore_check_process_wide_registration_of()), or with \a pub a publication
//! (qore_freeze_published_objects(); qore#6945), which waits for no lock and collects the objects of the selected
//! classes in \a pub
int qore_process_wide_registration_of_intern(const char* what, const QoreValue* values, size_t count,
        ExceptionSink* xsink, QorePublication* pub) {
    assert(what);
    assert(xsink);
    std::string desc;
    // the objects of the values that the check walked (qore#7882)
    QoreRegisteredObjectList walked;
    bool governed = false;
    // the process-shared commit of a lazy value is the trusted build's, whoever called get(): no admission of the
    // calling code (qore#6945)
    int rc = pub && pub->trusted_build ? 0
        : qore_process_wide_registration_decision(values, count, &desc, &walked, &governed, (bool)pub);
    if (!rc) {
        if (!governed) {
            walked.release(xsink);
            // a publication of host code: checked, marked and checked again, waiting for no lock (qore#6945) unless
            // it is one that waits (qore#9880)
            if (pub) {
                return qore_publication_host(what, values, count, *pub, xsink);
            }
            // a registration of code that no sandbox governs marks the graph of its values too: what governed code
            // created and kept a reference to is checked as for a registration of its own; fails closed if the graph
            // cannot be marked in full (the objects marked stay marked).  The marked graph is then checked again,
            // which marks what the marking walk does not reach, so that a change made between the first check and
            // the marks is checked too (qore#6948)
            QoreRegistrationValues marked(values, count, xsink);
            QoreRegisteredMarkFailure fail;
            if (qore_sandbox_mark_registered_values(values, count, false, fail, xsink, false, false, what, nullptr,
                    &marked.recorded)) {
                qore_registered_raise_mark_error(fail, what, nullptr, xsink);
                return -1;
            }
            QoreRegisteredObjectList final_list;
            rc = qore_host_recheck_marked(what, marked, false, desc, final_list, xsink);
            final_list.release(xsink);
            if (rc < 0) {
                return -1;
            }
            if (rc) {
                qore_registration_raise(rc, what, desc, false, xsink, nullptr, false);
                return -1;
            }
            return *xsink ? -1 : 0;
        }
#ifdef DEBUG
        if (qore_dbg_registration_mark_hook) {
            ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_registration_mark_hook, xsink);
            qore_dbg_registration_mark_hook = nullptr;
            hook->execValue(nullptr, xsink).discard(xsink);
            if (*xsink) {
                walked.release(xsink);
                return -1;
            }
        }
#endif
        // the objects are marked first, with their contents still to be read (WG_REGISTERED_PENDING), and then the
        // values are checked again: an object that governed code changed after the first walk read it and before the
        // mark was set is seen by the second walk, and once the mark is set every change by governed code is checked,
        // so the second walk is final.  Only the objects that the second walk read and accepted are then done; the
        // others, and all of them if the second walk refuses the registration, stay pending (fails closed): governed
        // code cannot attach a pending object elsewhere, and the next walk that reaches one reads it (qore#7882)
        rc = walked.markPending(&desc);
        if (rc) {
            // fails closed: the objects marked stay pending
            walked.release(xsink);
            qore_registration_raise(rc, what, desc, (bool)pub, xsink);
            return -1;
        }
        // an object that the second walk finds that the first did not (governed code attached it after the first
        // walk read its container) was not registered while the second walk read it, so a change made to it after
        // that read was not checked: it is marked pending too, and the values are walked again, until a walk finds
        // only objects that were marked before it read them (qore#7882).  A value that keeps changing is refused
        std::unordered_set<const QoreObject*> marked;
        QoreRegisteredObjectList added;
        QoreRegisteredObjectList again;
        try {
            marked.reserve(walked.objects.size());
            for (const QoreObject* o : walked.objects) {
                marked.insert(o);
            }
            for (int round = 0; ; ++round) {
                again.release(xsink);
                rc = qore_process_wide_registration_decision(values, count, &desc, &again, nullptr,
                    (bool)pub);
                if (rc) {
                    break;
                }
#ifdef DEBUG
                // runs after each walk after the first, until it is cleared
                if (qore_dbg_registration_second_walk_hook) {
                    ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_registration_second_walk_hook->refRefSelf(),
                        xsink);
                    hook->execValue(nullptr, xsink).discard(xsink);
                    if (*xsink) {
                        rc = -1;
                        break;
                    }
                }
#endif
                size_t new_objects = 0;
                // a variable that a closure of the value captured that the first walk did not see (governed code
                // attached the closure between the walks) is marked now, and the values are walked again, as for a
                // new object (qore#7937)
                for (ClosureVarValue* c : again.cells) {
                    if (!c->isRegistered()) {
                        c->setRegistered();
                        ++new_objects;
                    }
                }
                for (QoreObject* o : again.objects) {
                    if (marked.insert(o).second) {
                        // kept referenced with the others until the end, so that its address is not reused
                        added.objects.push_back(nullptr);
                        o->ref();
                        added.objects.back() = o;
                        rc = qore_registered_object_mark_pending(o, &desc);
                        if (rc) {
                            break;
                        }
                        ++new_objects;
                    }
                }
                if (rc) {
                    break;
                }
                if (!new_objects) {
                    // every object of the value was marked before this walk read it: the walk is final; a
                    // publication selects the objects of its classes in the final graph (qore#6945)
                    if (pub) {
                        // a refusal leaves the objects pending (fails closed)
                        rc = qore_publication_strict_reach(values, count, true, *pub, desc);
                        if (!rc) {
                            rc = pub->select(again.objects, true, desc);
                        }
                        if (rc) {
                            break;
                        }
                    }
                    again.markDone();
                    break;
                }
                if (round == QoreRegistrationMaxRounds) {
                    rc = 6;
                    break;
                }
            }
        } catch (std::bad_alloc&) {
            // fails closed: the objects marked stay pending
            rc = 4;
        }
        again.release(xsink);
        added.release(xsink);
        walked.release(xsink);
        if (rc < 0) {
            return -1;
        }
        if (!rc) {
            return 0;
        }
    } else {
        walked.release(xsink);
    }
    qore_registration_raise(rc, what, desc, (bool)pub, xsink, nullptr, governed);
    return -1;
}
}

int qore_check_process_wide_registration_of(const char* what, const QoreValue* values, size_t count,
        ExceptionSink* xsink) {
    return qore_process_wide_registration_of_intern(what, values, count, xsink, nullptr);
}

#ifdef DEBUG
namespace {
//! The debug hooks of a publication, or of the check of one, apply to this call only (tests); the state of an
//! enclosing publication (a hook that runs Qore code that publishes) is restored (qore#6945)
struct DbgPublicationScope {
    bool active = qore_dbg_publication_active;
    int busy_n = qore_dbg_publication_busy_n;
    int stop = qore_dbg_registered_change_check_stop;
    //! true for a top-level call that runs before the one that the busy try-lock applies to (qore#8245)
    bool skipped = false;

    DbgPublicationScope() {
        qore_dbg_publication_active = true;
        if (!active && busy_n > 0 && qore_dbg_publication_busy_skip > 0) {
            --qore_dbg_publication_busy_skip;
            qore_dbg_publication_busy_n = 0;
            skipped = true;
        }
    }

    ~DbgPublicationScope() {
        qore_dbg_publication_active = active;
        qore_dbg_publication_busy_n = active || skipped ? busy_n : 0;
        qore_dbg_registered_change_check_stop = active ? stop : 0;
    }
};
}
#endif

int qore_freeze_published_objects_intern(const QoreValue value, const qore_classid_t* cids, size_t count,
        bool trusted_build, bool governed_creator, const QoreSandboxContext* creator, bool strict,
        ExceptionSink* xsink, const char* what, bool wait_locks) {
    assert(xsink);
    assert(what);
    assert(cids || !count);
#ifdef DEBUG
    DbgPublicationScope dbg_scope;
#endif
    // code that a sandbox governs, unless this is the trusted commit of a lazy value, whose creator decides
    QorePublication pub(cids, count, trusted_build, trusted_build ? governed_creator : qore_caller_registration_governed(),
        trusted_build ? creator : nullptr);
    pub.strict = strict;
    pub.wait_locks = wait_locks;
    if (qore_process_wide_registration_of_intern(what, &value, 1, xsink, &pub)) {
        return -1;
    }
    // everything succeeded: the shared marks are set last, so that a refused publication marks nothing as shared
    pub.share();
    // the objects were shared: releasing the last reference to an object that another thread dropped meanwhile may run
    // a destructor that raises, and its exception is not the caller's
    pub.selected.release(nullptr);
    if (pub.strict) {
        // the reach of a strict publication was walked apart from the walk that selected the objects, and before they
        // were frozen: code that changed an object of the value after that walk and before the shared marks were set
        // could have added an object that is not frozen.  The objects of the selected classes cannot be changed now
        // by code that a sandbox governs, so the reach is walked again: a value that reaches an object that is not
        // frozen now is refused, and the objects that the publication marked stay shared (fails closed; the caller
        // gets the exception and publishes nothing) (qore#8992)
        std::string desc;
        QorePublicationCheckScope check_scope;
        int rc = qore_publication_strict_reach(&value, 1, pub.strict_reach_governed, pub, desc);
        if (!rc) {
            try {
                for (const QoreObject* o : pub.strict_reach.objects) {
                    if (!qore_publication_object_is_frozen(*o)) {
                        qore_publication_unfrozen_desc(*o, desc);
                        rc = 15;
                        break;
                    }
                }
            } catch (std::bad_alloc&) {
                rc = 4;
            }
        }
        if (!rc) {
            // every object that the value reaches, up to the objects that passed a check before, is frozen and passed
            // the check: they are leaves of the next check (qore#8992)
            if (pub.strict_reach_markable) {
                qore_publication_mark_checked(pub.strict_reach, pub.strict_reach_governed, check_scope);
            }
        } else if (rc != 15 && rc != 4) {
            // a busy object, a limit or another refusal of the walk: raised as refused after the marks were set, not
            // with the message of a refusal that marked nothing
            rc = 16;
        }
        // as pub.selected above: an exception of a destructor that releasing an object runs is not the caller's
        pub.strict_reach.release(nullptr);
        if (rc) {
            qore_registration_raise(rc, what, desc, true, xsink);
            return -1;
        }
    }
    return 0;
}

int qore_check_publication_intern(const QoreValue value, ExceptionSink* xsink) {
    assert(xsink);
#ifdef DEBUG
    DbgPublicationScope dbg_scope;
#endif
    // the walks of qore_process_wide_registration_of_intern() for a publication before its first mark, and nothing
    // after them: the admission of the calling code and, for code that a sandbox governs, its check of the value, which
    // collects the objects that it visits as there (the objects are only referenced, and released below); for code
    // that no sandbox governs, the first check of qore_publication_host()
    std::string desc;
    QoreRegisteredObjectList walked;
    bool governed = false;
    // the cause of a refusal for the origin of the value, given as arg.cause of the exception (qore#8245)
    // (the checks return 4 for a std::bad_alloc that recording the cause raises)
    QoreRefusedOriginSink sink;
    int rc;
    {
        QoreRefusedOriginSinkScope sink_scope(&sink);
        rc = qore_process_wide_registration_decision(&value, 1, &desc, &walked, &governed, true);
        walked.release(xsink);
        if (!rc && !governed) {
            rc = qore_publication_check(&value, 1, false, nullptr, desc);
        }
    }
    if (rc) {
        // the cause is that of the description raised, which the last refusal for an origin gave
        const char* cause = rc == 3 && sink.cause != QRO_NONE && sink.desc == desc
            ? qore_refused_origin_cause_name(sink.cause)
            : nullptr;
        qore_registration_raise(rc, "publish a value", desc, true, xsink, cause);
        return -1;
    }
    return *xsink ? -1 : 0;
}

int qore_check_published_objects_intern(const QoreValue value, ExceptionSink* xsink) {
    assert(xsink);
#ifdef DEBUG
    DbgPublicationScope dbg_scope;
#endif
    // the walk of a publication of the calling code (governed or not), with its refusals; it collects the objects
    // that it visits (those that a publication's selection sees), which are only referenced, and released below
    std::string desc;
    QoreRegisteredObjectList walked;
    bool governed = qore_caller_is_sandboxed();
    QorePublicationCheckScope check_scope;
    bool markable = false;
    // an object that passed such a check before is a leaf of the walk; one that is only frozen is walked (qore#8992)
    int rc = qore_publication_check(&value, 1, governed, &walked, desc, true, &markable);
    if (!rc) {
        try {
            for (const QoreObject* o : walked.objects) {
                if (!qore_publication_object_is_frozen(*o)) {
                    qore_publication_unfrozen_desc(*o, desc);
                    rc = 14;
                    break;
                }
            }
        } catch (std::bad_alloc&) {
            rc = 4;
        }
    }
    if (!rc) {
        // the whole check passed: every object that it visited is frozen, and so is everything that it holds, up to
        // the objects that passed a check before; they are leaves of the next check (qore#8992).  Set only now, so
        // that a refused check marks nothing: a check made again walks the value again
        if (markable) {
            qore_publication_mark_checked(walked, governed, check_scope);
        }
    }
    // as in the strict publication: an exception of a destructor that releasing an object runs (its last reference
    // dropped meanwhile by another thread) is not the caller's, and must not refuse a value that passed the check
    walked.release(nullptr);
    if (rc) {
        qore_registration_raise(rc, "publish a value", desc, true, xsink);
        return -1;
    }
    return *xsink ? -1 : 0;
}

int qore_check_published_objects(const QoreValue value, ExceptionSink* xsink) {
    return qore_check_published_objects_intern(value, xsink);
}

int qore_check_unrestricted_origin_intern(const QoreValue value, ExceptionSink* xsink) {
    assert(xsink);
    std::string desc;
    // no value is refused for its origin here (qore#8245): 0: passed, 5: private data that cannot be read, 7: a lock
    // held, 8: stopped, 9: another value that cannot be checked
    int rc = 0;
    try {
        QoreDetachedValueCheck check(&desc);
        check.setRestrictedOrigin();
        if (!check.check(value, 0)) {
            if (check.busy()) {
                rc = 7;
            } else if (check.stopped()) {
                rc = 8;
            } else if (check.privateDataNotWalked()) {
                rc = 5;
            } else {
                rc = 9;
            }
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    if (!rc) {
        return *xsink ? -1 : 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "the value cannot be checked (%s%s), so it is refused: code "
        "that is not restricted does not run a value that it cannot check as its own code", desc.c_str(),
        rc == 5 ? ", whose private data cannot be read"
            : (rc == 7 ? ", as another thread holds a lock that the check needs" : ""));
    return -1;
}

int qore_freeze_published_objects(const QoreValue value, const QoreClass** classes, size_t count,
        ExceptionSink* xsink) {
    return qore_freeze_published_objects(value, classes, count, false, xsink);
}

int qore_freeze_published_objects(const QoreValue value, const QoreClass** classes, size_t count, bool strict,
        ExceptionSink* xsink) {
    assert(xsink);
    assert(classes || !count);
    std::vector<qore_classid_t> cids;
    try {
        cids.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            assert(classes[i]);
            if (classes[i]) {
                cids.push_back(classes[i]->getID());
            }
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    return qore_freeze_published_objects_intern(value, cids.data(), cids.size(), false, false, nullptr, strict, xsink);
}

int qore_resolve_publication_classes(const QoreListNode* paths, std::vector<qore_classid_t>& cids,
        ExceptionSink* xsink) {
    assert(xsink);
    // resolved once, in the calling code's Program
    QoreProgram* pgm = getProgram();
    try {
        ConstListIterator i(paths);
        while (i.next()) {
            const QoreValue v = i.getValue();
            if (v.getType() != NT_STRING) {
                xsink->raiseException("UNKNOWN-CLASS", "a class path to select the objects to freeze must be a "
                    "string; got type '%s'", v.getFullTypeName());
                return -1;
            }
            // a short string is held inline, with no node
            QoreStringValueHelper path(v, QCS_DEFAULT, xsink);
            if (*xsink) {
                return -1;
            }
            const QoreClass* cls = pgm ? pgm->findClass(path->c_str(), xsink) : nullptr;
            if (*xsink) {
                return -1;
            }
            if (!cls) {
                xsink->raiseException("UNKNOWN-CLASS", "cannot resolve class '%s' to select the objects to freeze",
                    path->c_str());
                return -1;
            }
            cids.push_back(cls->getID());
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    return 0;
}

#ifdef DEBUG
void qore_dbg_publication_busy_next(int n, int skip) {
    qore_dbg_publication_busy_n = n > 0 ? n : 0;
    qore_dbg_publication_busy_skip = n > 0 && skip > 0 ? skip : 0;
}

void qore_dbg_publication_resolve_fail_next(int what) {
    qore_dbg_publication_resolve_fail = what == 1 || what == 2 ? what : 0;
}

void qore_dbg_publication_node_limit(int64 limit) {
    qore_dbg_publication_node_limit_val.store(limit > 0 ? static_cast<size_t>(limit) : 0,
        std::memory_order_relaxed);
}

void qore_dbg_registration_step_limit(int64 limit) {
    qore_dbg_registration_step_limit_val.store(limit > 0 ? static_cast<size_t>(limit) : 0,
        std::memory_order_relaxed);
}

int64 qore_dbg_publication_walk_count(bool reset) {
    if (reset) {
        return qore_dbg_publication_walk_count_val.exchange(0, std::memory_order_relaxed);
    }
    return qore_dbg_publication_walk_count_val.load(std::memory_order_relaxed);
}
#endif

#ifdef DEBUG
void qore_dbg_registered_change_check_stop_next(int skip) {
    qore_dbg_registered_change_check_stop = skip > 0 ? skip + 1 : 1;
}

int64 qore_dbg_registered_change_check_count_get() {
    return qore_dbg_registered_change_check_count;
}

void qore_dbg_set_registration_check_hook(ResolvedCallReferenceNode* hook) {
    if (qore_dbg_registration_check_hook) {
        ExceptionSink xsink;
        qore_dbg_registration_check_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_registration_check_hook = hook;
}

void qore_dbg_set_registration_second_walk_hook(ResolvedCallReferenceNode* hook) {
    if (qore_dbg_registration_second_walk_hook) {
        ExceptionSink xsink;
        qore_dbg_registration_second_walk_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_registration_second_walk_hook = hook;
}

void qore_dbg_set_registration_mark_hook(ResolvedCallReferenceNode* hook) {
    if (qore_dbg_registration_mark_hook) {
        ExceptionSink xsink;
        qore_dbg_registration_mark_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_registration_mark_hook = hook;
}

bool qore_dbg_run_registration_mark_hook(ExceptionSink* xsink) {
    if (!qore_dbg_registration_mark_hook) {
        return false;
    }
    ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_registration_mark_hook, xsink);
    qore_dbg_registration_mark_hook = nullptr;
    hook->execValue(nullptr, xsink).discard(xsink);
    return true;
}

namespace {
std::atomic<bool> qore_dbg_registered_store_fails{false};
thread_local bool qore_dbg_registration_walk_busy = false;
//! the code that the next lvalue write of a registered object of the thread runs while it waits, see
//! qore_dbg_set_registered_write_wait_hook()
thread_local ResolvedCallReferenceNode* qore_dbg_registered_write_wait_hook = nullptr;
//! see qore_dbg_set_registered_write_commit_hook()
thread_local ResolvedCallReferenceNode* qore_dbg_registered_write_commit_hook = nullptr;

//! sets a hook, which owns \a hook
void qore_dbg_set_write_hook(ResolvedCallReferenceNode*& var, ResolvedCallReferenceNode* hook) {
    if (var) {
        ExceptionSink xsink;
        var->deref(&xsink);
        xsink.clear();
    }
    var = hook;
}

//! runs a hook once
void qore_dbg_run_write_hook(ResolvedCallReferenceNode*& var, ExceptionSink* xsink) {
    if (var) {
        ReferenceHolder<ResolvedCallReferenceNode> hook(var, xsink);
        var = nullptr;
        hook->execValue(nullptr, xsink).discard(xsink);
    }
}
}

void qore_dbg_set_registered_write_wait_hook(ResolvedCallReferenceNode* hook) {
    qore_dbg_set_write_hook(qore_dbg_registered_write_wait_hook, hook);
}

void qore_dbg_run_registered_write_wait_hook(ExceptionSink* xsink) {
    qore_dbg_run_write_hook(qore_dbg_registered_write_wait_hook, xsink);
}

void qore_dbg_set_registered_write_commit_hook(ResolvedCallReferenceNode* hook) {
    qore_dbg_set_write_hook(qore_dbg_registered_write_commit_hook, hook);
}

void qore_dbg_run_registered_write_commit_hook(ExceptionSink* xsink) {
    qore_dbg_run_write_hook(qore_dbg_registered_write_commit_hook, xsink);
}

void qore_dbg_set_registration_walk_busy_once() {
    qore_dbg_registration_walk_busy = true;
}

//! see qore_dbg_set_registration_walk_busy_for()
static constinit thread_local int64 qore_dbg_registration_walk_busy_until = 0;
static constinit thread_local bool qore_dbg_registration_walk_busy_pd = false;

void qore_dbg_set_registration_walk_busy_for(int64 ms, bool private_data) {
    qore_dbg_registration_walk_busy_until = ms > 0 ? q_clock_getmillis() + ms : 0;
    qore_dbg_registration_walk_busy_pd = private_data;
}

bool qore_dbg_registration_walk_busy_now(bool private_data) {
    if (!qore_dbg_registration_walk_busy_until || private_data != qore_dbg_registration_walk_busy_pd
        || q_clock_getmillis() >= qore_dbg_registration_walk_busy_until) {
        return false;
    }
    if (!private_data) {
        // the lock that is taken as held is free: the walk's wait for it ends at once, unlike one for a held lock
        qore_usleep(1000);
    }
    return true;
}

bool qore_dbg_registration_walk_busy_once() {
    bool rv = qore_dbg_registration_walk_busy;
    qore_dbg_registration_walk_busy = false;
    return rv;
}

void qore_dbg_set_registered_store_fails() {
    qore_dbg_registered_store_fails.store(true, std::memory_order_relaxed);
}

bool qore_dbg_registered_store_fails_once() {
    return qore_dbg_registered_store_fails.exchange(false, std::memory_order_relaxed);
}

void qore_dbg_set_registration_contents_hook(ResolvedCallReferenceNode* hook) {
    if (qore_dbg_registration_contents_hook) {
        ExceptionSink xsink;
        qore_dbg_registration_contents_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_registration_contents_hook = hook;
}
#endif

bool qore_process_wide_registration_of_allowed(const QoreValue* values, size_t count) {
    // the decision marks nothing, so an object that sandboxed code created is refused for every caller: such code
    // could change it after a registry stored it, with no check (qore#6948)
    return !qore_process_wide_registration_decision(values, count, nullptr, nullptr, nullptr, false, true);
}

int qore_process_wide_registration_of_decision(const QoreValue* values, size_t count, std::string& desc) {
    // as qore_process_wide_registration_of_allowed(), which it differs from only in giving the cause: it marks nothing
    // either (qore#6948)
    return qore_process_wide_registration_decision(values, count, &desc, nullptr, nullptr, false, true);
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
    // for the code that loads library code; code that may not read external information is governed too
    // (qore_caller_registration_governed())
    if (!qore_caller_registration_governed()) {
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
        qore_program_private::get(*const_cast<QoreProgram*>(pgm))
            ->getCreatorSandboxRefsOrPending(creator, creator_policy);
    }
    if (policy) {
        *policy = creator_policy;
    } else if (creator_policy) {
        creator_policy->deref();
    }
    return creator;
}

bool qore_program_lost_sandbox(const QoreProgram* pgm) {
    return !pgm || qore_program_private::get(*const_cast<QoreProgram*>(pgm))->lostSandbox();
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
//! sets errno when it is destroyed, if it was given a value
/** It is declared before every other object of a function and is therefore destroyed after them: releasing memory can
    change errno, which only POSIX.1-2024 rules out for free()
*/
class ErrnoOnReturn {
public:
    DLLLOCAL ErrnoOnReturn() = default;
    ErrnoOnReturn(const ErrnoOnReturn&) = delete;
    ErrnoOnReturn& operator=(const ErrnoOnReturn&) = delete;

    DLLLOCAL ~ErrnoOnReturn() {
        if (is_set) {
            errno = err;
        }
    }

    DLLLOCAL void set(int e) {
        err = e;
        is_set = true;
    }

private:
    int err = 0;
    bool is_set = false;
};

//! opens a directory by an absolute path without following any link in it
/** Each component is opened relative to the one before it with O_NOFOLLOW, so that a component that is or has become
    a link is refused (ELOOP), as is one that is no longer a directory (ENOTDIR)

    @return the descriptor, or -1 with errno set
*/
static int open_dir_nofollow(const std::string& dir) {
    ErrnoOnReturn on_return;
    const int dflags = qore_dir_lookup_flags;
    assert(!dir.empty() && dir[0] == '/');
    int fd;
    do {
        fd = qore_move_internal_descriptor(open("/", dflags & ~O_NOFOLLOW));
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
                nfd = qore_move_internal_descriptor(openat(fd, comp.c_str(), dflags));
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
                on_return.set(err);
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
    if (!qore_isdigit(*p)) {
        return false;
    }
    while (qore_isdigit(*p)) {
        ++p;
    }
    return !*p;
}

// raises the refusal of a path that cannot be resolved for another reason than the path in place of the policy's own;
// another exception of the check, such as a cancellation, is raised as it is
static void raise_unresolved(const char* name, const QoreAccessProbe& probe, ExceptionSink& policy_xsink,
        ExceptionSink* xsink) {
    if (probe.isRefused()) {
        policy_xsink.clear();
        q_deny_unresolved(name, xsink);
    } else {
        xsink->assimilate(policy_xsink);
    }
}

// pins a descriptor alias for reading its status: the descriptor is duplicated, and the policy is checked for the
// file of the duplicate, which the operation then uses (pin.dirfd, with an empty leaf)
static int pin_descriptor_alias(QoreSandboxManager* sm, const char* name, int mode, bool query,
        QoreSandboxPinnedPath& pin, ExceptionSink* xsink) {
    if ((!query && (mode & (QSEC_WRITE | QSEC_CREATE | QSEC_DELETE))) || !q_is_literal_descriptor_alias(name)) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: a descriptor alias cannot be "
            "changed under a security policy", qore_msg_path(name).c_str());
        return -1;
    }
    int fd;
    for (int flags : {O_RDONLY, O_WRONLY}) {
        do {
            fd = qore_move_internal_descriptor(open(name, flags | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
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
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: it refers to a descriptor whose "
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
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: the file it refers to cannot be "
            "resolved", qore_msg_path(name).c_str());
        return -1;
    }
    pin.canon = canon;
    pin.procfs = q_procfs_fd(fd);
    if (sm && !QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, pin.canon.c_str(), name, mode, pin.procfs,
            xsink)) {
        return -1;
    }
    q_dbg_fs_swap_point(name);
    return 0;
}

//! pins a path as q_sandbox_pin_path() does; without a manager (\a sm is nullptr), no policy is checked
/** With \a descriptor (only without a manager), a path that reaches a descriptor whose file has no path (a procfs
    descriptor link of a pipe or socket) or a descriptor alias, which a pinned directory cannot represent, sets it and
    returns -3 without an error, so that the caller uses the path by its name (qore#8548)

    With \a path_error, it is set if the exception raised is the error of a path that cannot be resolved, in a place
    that the policy allows: pin.canon and pin.procfs have that place then, so that other policies can be asked for it
*/
static int q_pin_path_intern(QoreSandboxManager* sm, const char* name, int mode, bool entry,
        QoreSandboxPinnedPath& pin, ExceptionSink* xsink, bool lookup = false, bool os_errno = false,
        bool swap_point = true, bool* descriptor = nullptr, bool* path_error = nullptr);
#endif

int q_sandbox_pin_path(QoreSandboxManager& sm, const char* name, int mode, bool entry, QoreSandboxPinnedPath& pin,
        ExceptionSink* xsink, bool lookup) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -2;
#else
    return q_pin_path_intern(&sm, name, mode, entry, pin, xsink, lookup);
#endif
}

#ifndef _Q_WINDOWS
static int q_pin_path_intern(QoreSandboxManager* sm, const char* name, int mode, bool entry,
        QoreSandboxPinnedPath& pin, ExceptionSink* xsink, bool lookup, bool os_errno, bool swap_point,
        bool* descriptor, bool* path_error) {
    ErrnoOnReturn on_return;
    assert(pin.dirfd < 0);
    assert(!descriptor || !sm);
    // a refusal counts for the sandbox whose policy is asked, also one that is raised here with a text of its own
    std::optional<QoreAccessDeciderHelper> decider;
    if (sm) {
        decider.emplace(*sm);
    }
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
        // with os_errno, an error of the operating system that resolving the path meets is returned in errno instead
        // of an exception (the module API, qore#8548); the path is resolved with a sink of its own in every case, as
        // the caller's sink can hold an exception already, which is no failure of the resolution (qore#8669)
        ExceptionSink resolve_xsink;
        ExceptionSink* rxsink = &resolve_xsink;
        QoreCanonFailure failure;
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
                on_return.set(EINVAL);
                return -2;
            }
            canon_parent = resolver.canonicalize(dir.c_str(), rxsink, &failure);
        } else {
            // the object that the name reaches: every component is resolved; a name that requires a directory is
            // checked to reach one, and its trailing '/' is not given to the operation, as it would make the operation
            // follow a link that replaced the directory afterwards
            pin.dir_required = q_name_requires_dir(name);
            std::string canon = resolver.canonicalize(name, rxsink, &failure);
            if (!*rxsink) {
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
        if (resolve_xsink) {
            // without a policy, a descriptor without a path is used by its name
            if (descriptor && failure.descriptor) {
                resolve_xsink.clear();
                *descriptor = true;
                return -3;
            }
            if (failure.os_err) {
                // the policy is asked first for the place where the error was met, as the error tells what is there
                // (an error for the current directory has no place, and tells nothing of the path)
                if (sm && !failure.place.empty()) {
                    if (failure.unknown) {
                        resolve_xsink.clear();
                        q_deny_unresolved(name, xsink);
                        return -1;
                    }
                    if (entry) {
                        failure.place += failure.place == "/" ? pin.leaf : "/" + pin.leaf;
                    }
                    if (q_is_path_error(failure.os_err)) {
                        if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, failure.place.c_str(), name,
                                mode, failure.procfs, xsink)) {
                            resolve_xsink.clear();
                            return -1;
                        }
                    } else {
                        ExceptionSink policy_xsink;
                        // the refusal is raised again with another text
                        QoreAccessProbe probe(policy_xsink);
                        if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, failure.place.c_str(), name,
                                mode, failure.procfs, &policy_xsink)) {
                            resolve_xsink.clear();
                            raise_unresolved(name, probe, policy_xsink, xsink);
                            return -1;
                        }
                    }
                    if (path_error) {
                        pin.canon = failure.place;
                        pin.procfs = failure.procfs;
                        *path_error = true;
                    }
                }
                if (os_errno) {
                    resolve_xsink.clear();
                    on_return.set(failure.os_err);
                    return -2;
                }
            }
            // a denial (a descriptor without a path) or an error of the resolution is raised
            xsink->assimilate(resolve_xsink);
            // the caller can ask for the kind of the error also without os_errno
            on_return.set(failure.os_err);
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
        if (descriptor) {
            *descriptor = true;
            return -3;
        }
        int rc = pin_descriptor_alias(sm, name, mode, query, pin, xsink);
        if (rc) {
            // an error for the descriptor itself tells nothing of a place
            on_return.set(errno);
            pin.canon.clear();
        }
        return rc;
    }

    // the directory is pinned: the operation acts in it, whatever its path reaches afterwards
    pin.dirfd = open_dir_nofollow(canon_parent);
    if (pin.dirfd < 0) {
        // a component that is a link (it became one after the path was resolved) denies the operation; one that is
        // not a directory (ENOTDIR) is the error of the operation, as without a policy
        const int err = errno;
        if (err == ELOOP) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                "Access to '%s' denied: the path changed while it was "
                "checked", qore_msg_path(name).c_str());
            return -1;
        }
        // the policy is asked first, as the error tells what is in the place
        pin.procfs = q_procfs_path(pin.canon);
        if (sm) {
            if (q_is_path_error(err)) {
                if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, pin.canon.c_str(), name, mode,
                        pin.procfs, xsink)) {
                    return -1;
                }
            } else {
                // such as no descriptor left: the denial has the text of a path that cannot be resolved for the same
                // reason, so that it does not tell if the directory is there
                ExceptionSink policy_xsink;
                // the refusal is raised again with another text
                QoreAccessProbe probe(policy_xsink);
                if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, pin.canon.c_str(), name, mode,
                        pin.procfs, &policy_xsink)) {
                    raise_unresolved(name, probe, policy_xsink, xsink);
                    return -1;
                }
            }
        }
        on_return.set(err);
        return -2;
    }

    // the policy is checked for the canonical path pinned, without resolving it again: the directory was opened along
    // it without following a link, so the decision applies to the directory pinned; the error names the path as given
    pin.procfs = q_procfs_at(pin.dirfd, pin.leaf.c_str());
#ifdef __APPLE__
    bool stored_name = true;
    if (entry) {
        // the last component was not resolved: the policy is asked for its name as it is stored
        std::string stored;
        stored_name = q_policy_entry_name(pin.dirfd, pin.leaf, stored);
        if (!stored_name) {
            stored = pin.leaf;
        }
        pin.canon = canon_parent == "/" ? "/" + stored : canon_parent + "/" + stored;
    }
#endif
    if (sm && !QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, pin.canon.c_str(), name, mode, pin.procfs,
            xsink)) {
        return -1;
    }
#ifdef __APPLE__
    // raised only if the policy allows the name given, so that the text tells nothing of a path that it denies
    if (sm && !stored_name) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: the name under which it is stored cannot be found out",
            qore_msg_path(name).c_str());
        return -1;
    }
#endif
    if (pin.dir_required) {
        if (entry) {
            // a name ending with '/' keeps it for an operation on an entry (that does not follow a link with it), to
            // which the operating system applies its rules
            pin.leaf += '/';
        } else if (pin.leaf != ".") {
            struct stat sbuf;
            if (fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW)) {
                on_return.set(errno);
                return -2;
            }
            if (!S_ISDIR(sbuf.st_mode)) {
                on_return.set(ENOTDIR);
                return -2;
            }
        }
    }

    // test hook: a concurrent change of the file system after the path was pinned (the module API makes it after
    // its own steps)
    if (swap_point) {
        q_dbg_fs_swap_point(name);
    }
    return 0;
}
#endif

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
        fd = qore_move_internal_descriptor(openat(dirfd, leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC));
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

int q_sandbox_pinned_has_acl(QoreSandboxManager& sm, const char* name, bool follow, bool& has_acl,
        ExceptionSink* xsink) {
    has_acl = false;
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#elif defined(__linux__)
    QoreSandboxPinnedPath pin;
    if (q_sandbox_pin_path(sm, name, QSEC_READ, !follow, pin, xsink, true)) {
        return -1;
    }
    if (pin.alias) {
        return q_fd_has_acl(pin.dirfd, has_acl);
    }
#ifdef O_PATH
    // reach the pinned entry without following a link and without opening the object
    // (same pattern as q_fchmodat_nofollow(); avoids side effects on devices and FIFOs)
    int fd;
    do {
        fd = qore_move_internal_descriptor(openat(pin.dirfd, pin.leaf.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return -1;
    }
    ON_BLOCK_EXIT(close, fd);
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        return -1;
    }
    if (S_ISLNK(sbuf.st_mode)) {
        if (follow) {
            // the object was replaced by a link after it was pinned
            errno = ELOOP;
            return -1;
        }
        // symbolic links cannot hold POSIX ACLs on Linux
        return 0;
    }
    // without procfs /proc/self/fd, refuse rather than race or open the object for reading
    struct statfs sfs;
    if (statfs("/proc/self/fd", &sfs) || sfs.f_type != PROC_SUPER_MAGIC) {
        errno = ENOTSUP;
        return -1;
    }
    char proc_path[64];
    snprintf(proc_path, sizeof proc_path, "/proc/self/fd/%d", fd);
    return q_linux_path_xattr_has_acl(proc_path, S_ISDIR(sbuf.st_mode), true, has_acl);
#else
    // without O_PATH, refuse rather than race or open the object for reading
    errno = ENOTSUP;
    return -1;
#endif
#elif defined(__APPLE__)
    QoreSandboxPinnedPath pin;
    if (q_sandbox_pin_path(sm, name, QSEC_READ, !follow, pin, xsink, true)) {
        return -1;
    }
    if (pin.alias) {
        // the pinned object is the alias descriptor itself; read its ACL from the open descriptor
        // (no read permission is required on an already-open descriptor)
        return q_fd_has_acl(pin.dirfd, has_acl);
    }
    // Read the ACL without opening the object.  Unlike Linux O_PATH, macOS open(O_EVTONLY) still enforces
    // read permission (EACCES on a mode-0000 file even for the owner), so a plain file with no read access
    // could not be queried.  getattrlistat() reads the extended-security attribute directly: it stays relative
    // to the pinned directory descriptor (no unchecked full-path lookup) and needs no read permission.  The
    // extended-security attribute carries a kauth_filesec blob whose layout (magic, two 16-byte GUIDs, then the
    // kauth_acl entry count) is stable on disk and in the getattrlist ABI; the KERNEL-only struct definitions
    // are not available in userspace, so the fixed offsets below are read explicitly and guarded by the magic.
    static const unsigned KFS_MAGIC = 0x012cc16dU;          // KAUTH_FILESEC_MAGIC
    static const unsigned KFS_NOACL = 0xffffffffU;          // KAUTH_FILESEC_NOACL (acl_entrycount sentinel)
    static const size_t KFS_ENTRYCOUNT_OFF = 36;            // magic(4) + fsec_owner(16) + fsec_group(16)
    struct attrlist al;
    memset(&al, 0, sizeof(al));
    al.bitmapcount = ATTR_BIT_MAP_COUNT;
    // ATTR_CMN_RETURNED_ATTRS tells us exactly which attributes the filesystem returned (so an unsupported
    // extended-security attribute is distinguished from an empty one); it is always returned first
    al.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_OBJTYPE | ATTR_CMN_EXTENDED_SECURITY;
    // FSOPT_NOFOLLOW: never follow the leaf.  When follow is true and the leaf is now a symbolic link, the
    // object was replaced after it was pinned: refuse with ELOOP (matching the Linux O_NOFOLLOW branch and the
    // previous O_NOFOLLOW open).  When follow is false, report the link's own extended security (as O_SYMLINK did).
    char buf[8192];
    int rc;
    do {
        rc = getattrlistat(pin.dirfd, pin.leaf.c_str(), &al, buf, sizeof(buf), FSOPT_NOFOLLOW);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        // a filesystem that does not support the extended-security attribute has no ACL; any other error
        // (permissions on the directory, I/O, a vanished entry) propagates
        if (errno == ENOTSUP || errno == EOPNOTSUPP) {
            has_acl = false;
            return 0;
        }
        return -1;
    }
    // walk the fixed-field region in bitmap order, guided by the returned-attributes set; any field
    // we cannot read within the returned length, or a rights answer we cannot parse, is an error
    const char* p = buf;
    uint32_t total;
    memcpy(&total, p, sizeof(total));
    p += sizeof(total);
    // the length must at least cover itself and the returned-attributes set, and fit the buffer
    if (total < sizeof(total) + sizeof(attribute_set_t) || total > sizeof(buf)) {
        errno = EIO;
        return -1;
    }
    attribute_set_t returned;
    memcpy(&returned, p, sizeof(returned));
    p += sizeof(returned);
    // the result never depends on the caller's initial value: default to "no ACL" (also the answer
    // when no extended security is reported); an answer we cannot read is an error below, not "no ACL"
    has_acl = false;
    fsobj_type_t objtype = VNON;
    if (returned.commonattr & ATTR_CMN_OBJTYPE) {
        if (p + sizeof(objtype) > buf + total) {
            errno = EIO;
            return -1;
        }
        memcpy(&objtype, p, sizeof(objtype));
        p += sizeof(objtype);
    } else if (follow) {
        // without the object type the swapped-link check cannot be made
        errno = EIO;
        return -1;
    }
    if (follow && objtype == VLNK) {
        // the object was replaced by a link after it was pinned
        errno = ELOOP;
        return -1;
    }
    if (returned.commonattr & ATTR_CMN_EXTENDED_SECURITY) {
        if (p + sizeof(attrreference_t) > buf + total) {
            errno = EIO;
            return -1;
        }
        // attr_dataoffset is relative to the attribute reference's own position in the buffer
        const char* sec_ref_pos = p;
        attrreference_t sec_ref;
        memcpy(&sec_ref, p, sizeof(sec_ref));
        p += sizeof(sec_ref);
        if (sec_ref.attr_length != 0) {
            // attr_length == 0 means no ACL; validate the blob in integers before forming a pointer:
            // long enough for the entry count, a non-negative offset, and wholly within the length
            if (sec_ref.attr_length < KFS_ENTRYCOUNT_OFF + sizeof(uint32_t)
                || sec_ref.attr_dataoffset < 0
                || (uint64_t)(sec_ref_pos - buf) + (uint64_t)sec_ref.attr_dataoffset
                    + sec_ref.attr_length > total) {
                errno = EIO;
                return -1;
            }
            const char* blob = sec_ref_pos + sec_ref.attr_dataoffset;
            uint32_t magic;
            memcpy(&magic, blob, sizeof(magic));
            if (magic != KFS_MAGIC) {
                errno = EIO;
                return -1;
            }
            uint32_t entrycount;
            memcpy(&entrycount, blob + KFS_ENTRYCOUNT_OFF, sizeof(entrycount));
            // zero entries counts as none, matching q_apple_check_acl_result()
            has_acl = (entrycount != KFS_NOACL && entrycount > 0);
        }
    }
    return 0;
#else
    // other platforms: perform the same sandbox-pinned existence check as hstat(), then return false
    struct stat sbuf;
    return q_sandbox_pinned_stat(sm, name, follow, sbuf, xsink);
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
    int fd = qore_move_internal_descriptor(openat(pin.dirfd, pin.leaf.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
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
    int fd = qore_move_internal_descriptor(openat(pin.dirfd, pin.leaf.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW
        | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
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
        acc &= QORE_OPEN_ACCESS_MODE;
        // a descriptor of the access mode 3 (O_WRONLY|O_RDWR) can neither be read nor written
        if (((amode & R_OK) && acc != O_RDONLY && acc != O_RDWR)
            || ((amode & W_OK) && acc != O_WRONLY && acc != O_RDWR)) {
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
    int fd = qore_move_internal_descriptor(openat(pin.dirfd, pin.leaf.c_str(),
        ((amode & W_OK) ? ((amode & R_OK) ? O_RDWR : O_WRONLY) : O_RDONLY) | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY
        | O_CLOEXEC));
    if (fd < 0) {
        return -1;
    }
    close(fd);
    return 0;
#endif
}

QoreListNode* qore_single_value_iterator_check_values(AbstractPrivateData* pd) {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        QoreValue v = static_cast<SingleValueIterator*>(pd)->getValue();
        if (!v.isNothing()) {
            rv->push(v, nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_list_iterator_check_values(AbstractPrivateData* pd) {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        if (const QoreListNode* l = static_cast<QoreListIterator*>(pd)->getList()) {
            rv->push(l->listRefSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_hash_iterator_check_values(AbstractPrivateData* pd) {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        if (const QoreHashNode* h = static_cast<QoreHashIterator*>(pd)->getHash()) {
            rv->push(h->hashRefSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_hash_list_iterator_check_values(AbstractPrivateData* pd) {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        if (const QoreHashNode* h = static_cast<QoreHashListIterator*>(pd)->getHash()) {
            rv->push(h->hashRefSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_treemap_check_values(AbstractPrivateData* pd) {
    return static_cast<TreeMapData*>(pd)->getValuesForCheck();
}

#ifndef _Q_WINDOWS
int q_sandbox_pin_path_managers(const std::vector<QoreSandboxManager*>& managers, const char* name, int mode,
        bool entry, QoreSandboxPinnedPath& pin, ExceptionSink* xsink) {
    // the path is pinned with the first policy (the canonical path does not depend on the policy), and the canonical
    // path pinned is checked with the others, so that every policy judges the path pinned (qore#7518)
    ErrnoOnReturn on_return;
    ExceptionSink first_xsink;
    bool path_error = false;
    int rc = q_pin_path_intern(managers.empty() ? nullptr : managers[0], name, mode, entry, pin, &first_xsink, false,
        false, true, nullptr, &path_error);
    const int err = errno;
    // an error of the system, or of a path that cannot be resolved, is only given if every policy allows its place
    if (rc && !path_error && (rc != -2 || pin.canon.empty())) {
        xsink->assimilate(first_xsink);
        on_return.set(err);
        return rc;
    }
    // the same text as with the first policy for an error that is not one of the path
    const bool unresolved = rc && !q_is_path_error(err);
    for (size_t i = 1; i < managers.size(); ++i) {
        ExceptionSink policy_xsink;
        // a refusal counts for the sandbox that decides, and once if it is raised again with another text
        QoreAccessDeciderHelper decider(*managers[i]);
        std::optional<QoreAccessProbe> probe;
        if (unresolved) {
            probe.emplace(policy_xsink);
        }
        if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*managers[i], pin.canon.c_str(), name,
                mode, pin.procfs, &policy_xsink)) {
            first_xsink.clear();
            if (probe) {
                raise_unresolved(name, *probe, policy_xsink, xsink);
            } else {
                xsink->assimilate(policy_xsink);
            }
            return -1;
        }
    }
    xsink->assimilate(first_xsink);
    on_return.set(err);
    return rc;
}
#endif

int q_pinned_name_check(const char* name) {
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..") || strchr(name, '/')
#ifdef _Q_WINDOWS
            || strchr(name, '\\') || strchr(name, ':')
#endif
        ) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int q_pinned_faccessat(int dirfd, const char* leaf, int amode) {
#ifdef _Q_WINDOWS
    errno = ENOSYS;
    return -1;
#else
    // the access of the object is checked without opening it (which has side effects on devices and FIFOs)
    if (!faccessat(dirfd, leaf, amode, AT_EACCESS | AT_SYMLINK_NOFOLLOW)) {
        return 0;
    }
    if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP && errno != EOPNOTSUPP) {
        return -1;
    }
    if (amode == F_OK) {
        struct stat sbuf;
        return fstatat(dirfd, leaf, &sbuf, AT_SYMLINK_NOFOLLOW) ? -1 : 0;
    }
    // without a check of access that does not follow a link, the object is opened for the access without following a
    // link, blocking or making a terminal the controlling terminal; the descriptor, closed at once, never takes a
    // standard descriptor number either (qore#8540)
    int fd;
    do {
        fd = qore_move_internal_descriptor(openat(dirfd, leaf,
            ((amode & W_OK) ? ((amode & R_OK) ? O_RDWR : O_WRONLY) : O_RDONLY)
            | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return -1;
    }
    close(fd);
    return 0;
#endif
}

//------------------------------------------------------------------------------
// Pinned paths of the module API (qore#8548)
//------------------------------------------------------------------------------

//! the position of the last separator of the directories of a path, or std::string::npos; '\\' is one on Windows,
//! and so is the ':' of a drive-relative path ("C:x.csv", a file in the current directory of drive C)
static size_t q_pinned_path_last_sep(const std::string& path) {
#ifdef _Q_WINDOWS
    size_t sep = path.find_last_of("/\\");
    if (sep == std::string::npos && path.size() >= 2 && path[1] == ':'
            && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))) {
        return 1;
    }
    return sep;
#else
    return path.rfind('/');
#endif
}

struct QorePinnedPath {
    //! the pinned directory and the name of the file in it (dirfd >= 0 on POSIX)
    QoreSandboxPinnedPath pin;
    //! the canonical path of the directory pinned
    std::string canon_dir;
    //! the path as given, which errors name
    std::string given;
    //! the directory part of the path as given, with its trailing '/' (empty if none), which errors of the other files
    //! of the directory name
    std::string given_dir;
    //! the access that the path was pinned for (QSEC_*)
    int mode = 0;
    //! the policy that the path was checked with, which checks the other files of the directory, or nullptr (a
    //! reference is held)
    QoreSandboxManager* sm = nullptr;
    //! the generation of the work that pinned the path (runtime_get_thread_generation(): unique in the process for a
    //! thread and for each work item that a pooled or reused thread runs for other code), which the policy checks of
    //! the other files of the directory are made in; 0 on a thread that Qore does not know
    uint64_t work_gen = 0;
    //! true if the file of the path was a link when it was pinned (without QORE_PIN_RESOLVE_LEAF_LINK)
    bool leaf_link = false;
    //! true if the path was pinned for operations with the entry itself (QORE_PIN_ENTRY), which do not open it
    bool entry_only = false;
    //! true if the policy does not allow a rename from or to the path, as it denies a path below it
    bool move_denied = false;
    //! true if the path is not pinned and the operations use it by its name: always on Windows; on POSIX, without a
    //! policy, a path that reaches a descriptor whose file has no path (a pipe or a socket, as /dev/stdout can), which
    //! a pinned directory cannot represent
    bool by_name =
#ifdef _Q_WINDOWS
        true;
#else
        false;
#endif

    DLLLOCAL QorePinnedPath() = default;

    DLLLOCAL ~QorePinnedPath() {
        if (sm) {
            // the error of the operation is kept for the caller
            int err = errno;
            sm->deref(nullptr);
            errno = err;
        }
    }

    QorePinnedPath(const QorePinnedPath&) = delete;
    QorePinnedPath& operator=(const QorePinnedPath&) = delete;

    //! the name of a file of the directory as errors give it
    DLLLOCAL std::string displayName(const char* name) const {
        return name ? given_dir + name : given;
    }

    //! the name of a file of the directory that the operations use
    DLLLOCAL const char* opName(const char* name) const {
        return name ? name : pin.leaf.c_str();
    }

    //! true if the name is the entry of a path that was pinned for operations with the entry itself
    DLLLOCAL bool isEntryOnly(const char* name) const {
        // the name as given: where the path is not pinned, there is no other
        return entry_only && (!name || !given.compare(given_dir.size(), std::string::npos, name));
    }

    //! raises a denial, or sets errno without an exception sink; returns -1
    DLLLOCAL int deny(const char* name, int err, const char* why, ExceptionSink* xsink) const {
        // also without a sink: the refusal is counted
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, "Access to '%s' denied: %s",
            qore_msg_path(displayName(name).c_str()).c_str(), why);
        errno = err;
        return -1;
    }

    //! the denial of a file that is a link, which is not followed; returns -1
    DLLLOCAL int linkError(const char* name, ExceptionSink* xsink) const {
        return deny(name, ELOOP, (!name && !leaf_link) ? "the path changed while it was checked"
            : "it is a symbolic link, which a pinned path does not follow", xsink);
    }

    //! checks a rename of a file of the directory (from or to \a name) as check() does, and that the policy denies no
    //! path below it
    DLLLOCAL int checkMove(const char* name, int need, ExceptionSink* xsink) const {
        if (check(name, need, need | QSEC_PIN_TREE, xsink)) {
            return -1;
        }
        return !name && move_denied
            ? deny(name, EACCES, "the security policy does not permit renaming it", xsink)
            : 0;
    }

    //! checks an operation on a file of the directory: for the file of the path, the access that the path was
    //! pinned for (\a need); for another file, its name and the policy for \a policy_need; returns 0 for OK, -1 for
    //! an error (an exception is raised, or errno is set)
    DLLLOCAL int check(const char* name, int need, int policy_need, ExceptionSink* xsink) const {
        if (name && q_pinned_name_check(name)) {
            return -1;
        }
        if (!name && (need & ~mode)) {
            std::string acc;
            if (need & ~mode & QSEC_READ) acc += "read,";
            if (need & ~mode & QSEC_WRITE) acc += "write,";
            if (need & ~mode & QSEC_DELETE) acc += "delete,";
            if (need & ~mode & QSEC_CREATE) acc += "create,";
            if (!acc.empty()) {
                acc.pop_back();
            }
            std::string why = "the path was not pinned for " + acc + " access";
            return deny(name, EACCES, why.c_str(), xsink);
        }
        if (!name || !sm) {
            return 0;
        }
        // the other files of the directory are checked with the policy of the code that pinned the path, in its
        // work, as the messages and the decisions of the policy depend on the code that the thread runs: a pooled
        // thread that runs a work item of other code does not pass, nor does a thread that Qore does not know
        if (!work_gen || runtime_get_thread_generation() != work_gen) {
            return deny(name, EACCES, "another file of a pinned path is checked on the thread that pinned the path",
                xsink);
        }
        ExceptionSink local_xsink;
        bool ok;
        if (by_name) {
            // a path that is not pinned (Windows): the file is checked by the name that the operation uses, which
            // the policy resolves as the operation does
            std::string path = displayName(name);
            ok = sm->checkFilesystemAccess(path.c_str(), policy_need, xsink ? xsink : &local_xsink);
        } else {
#ifdef __APPLE__
            std::string stored;
            bool stored_name = q_policy_entry_name(pin.dirfd, name, stored);
            if (!stored_name) {
                stored = name;
            }
#else
            const char* stored = name;
#endif
            std::string canon = canon_dir == "/" ? std::string("/") + stored : canon_dir + "/" + stored;
            ok = QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, canon.c_str(),
                displayName(name).c_str(), policy_need, q_procfs_at(pin.dirfd, name), xsink ? xsink : &local_xsink);
#ifdef __APPLE__
            // raised only if the policy allows the name given, as in q_pin_path_intern()
            if (ok && !stored_name) {
                return deny(name, EACCES, "the name under which it is stored cannot be found out", xsink);
            }
#endif
        }
        if (!ok) {
            if (!xsink) {
                local_xsink.clear();
            }
            errno = EACCES;
            return -1;
        }
        return 0;
    }
};

//! the flags that qore_pinned_path_open() accepts
static constexpr int QORE_PINNED_OPEN_FLAGS = QORE_OPEN_ACCESS_MODE | O_CREAT | O_EXCL | O_TRUNC | O_APPEND
#ifdef O_NONBLOCK
    | O_NONBLOCK
#endif
#ifdef O_NOCTTY
    | O_NOCTTY
#endif
#ifdef O_CLOEXEC
    | O_CLOEXEC
#endif
#ifdef O_NOFOLLOW
    | O_NOFOLLOW
#endif
#ifdef O_SYNC
    | O_SYNC
#endif
#ifdef O_DSYNC
    | O_DSYNC
#endif
#ifdef O_LARGEFILE
    | O_LARGEFILE
#endif
#ifdef O_BINARY
    | O_BINARY
#endif
    ;

// true if a path names a directory: it ends with a separator, or its last component is '.' or '..', or it is empty
static bool q_pin_path_names_dir(const char* path) {
    std::string p(path);
    if (p.empty()) {
        return true;
    }
    size_t sep = q_pinned_path_last_sep(p);
    if (sep == p.size() - 1) {
        return true;
    }
    const char* leaf = path + (sep == std::string::npos ? 0 : sep + 1);
    return !strcmp(leaf, ".") || !strcmp(leaf, "..");
}

QorePinnedPath* qore_pin_path(const char* path, int mode, int flags, ExceptionSink* xsink) {
    assert(path && xsink);
    // the internal QSEC_PIN_QUERY and any other bit are refused
    // an access is needed: a path pinned for none could serve no operation on its file
    // an entry that is used itself cannot be resolved as well
    if (!mode || (mode & ~QSEC_ALL) || (flags & ~(QORE_PIN_RESOLVE_LEAF_LINK | QORE_PIN_TREE | QORE_PIN_ENTRY))
            || ((flags & QORE_PIN_ENTRY) && (flags & QORE_PIN_RESOLVE_LEAF_LINK))) {
        errno = EINVAL;
        return nullptr;
    }
    // the access that the path pinned is checked with
    int pin_mode = (flags & QORE_PIN_TREE) ? mode | QSEC_PIN_TREE : mode;
    if (q_pin_path_names_dir(path)) {
        errno = *path ? EISDIR : ENOENT;
        return nullptr;
    }
#ifndef _Q_WINDOWS
    ErrnoOnReturn on_return;
#endif
    std::unique_ptr<QorePinnedPath> rv(new QorePinnedPath);
    rv->given = path;
    rv->mode = mode;
    rv->entry_only = flags & QORE_PIN_ENTRY;
    rv->work_gen = runtime_get_thread_generation();
    {
        size_t sep = q_pinned_path_last_sep(rv->given);
        if (sep != std::string::npos) {
            rv->given_dir = rv->given.substr(0, sep + 1);
        }
    }

    {
        // the policy of the calling code, which fails closed for governed code without a policy (qore#6942)
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh) {
#ifdef _Q_WINDOWS
            // the path is not pinned: this is the only check
            if (!smh->checkFilesystemAccess(path, pin_mode, xsink)) {
                return nullptr;
            }
#else
            // this check follows a link at the path; what lies below is checked for the path pinned, as the link itself
            // has nothing below it.  For an operation with the entry, only the path pinned is checked
            if (!(flags & QORE_PIN_ENTRY) && !smh->checkFilesystemAccess(path, mode, xsink)) {
                return nullptr;
            }
#endif
            rv->sm = smh.get();
            rv->sm->ref();
        }
    }

#ifndef _Q_WINDOWS
    // the directory holding the file is pinned; the file is pinned by its name in it
    QoreSandboxPinnedPath& pin = rv->pin;
    // without a policy, a path that reaches a descriptor whose file has no path (a pipe or a socket, as /dev/stdout
    // can) is used by its name, as without the module API; with a policy it is denied, as the policy cannot judge
    // the file
    bool descriptor = false;
    bool* descp = rv->sm ? nullptr : &descriptor;
    int rc = q_pin_path_intern(rv->sm, path, pin_mode, true, pin, xsink, false, true, false, descp);
    int err = errno;
    if (!rc && !pin.alias) {
        struct stat sbuf;
        if (!fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW) && S_ISLNK(sbuf.st_mode)) {
            if (flags & QORE_PIN_RESOLVE_LEAF_LINK) {
                // the chain of links is resolved once: the directory holding the file at its end (which need not
                // exist) and its name are pinned and checked, as an open that follows a link (core File, qore#7518)
                QoreSandboxPinnedPath opin;
                rc = q_pin_path_intern(rv->sm, path, pin_mode, false, opin, xsink, false, true, false, descp);
                err = errno;
                if (!rc) {
                    std::swap(pin.dirfd, opin.dirfd);
                    pin.leaf.swap(opin.leaf);
                    pin.canon.swap(opin.canon);
                    pin.alias = opin.alias;
                    pin.dir_required = opin.dir_required;
                    pin.procfs = opin.procfs;
                }
            } else {
                // a link at the path is not followed, whatever it reaches (also a descriptor without a path, which
                // is used by its name only with QORE_PIN_RESOLVE_LEAF_LINK)
                rv->leaf_link = true;
            }
        }
    }
    if (rc == -3) {
        assert(descriptor && !rv->sm);
        // the path is used by its name: nothing is pinned
        if (pin.dirfd >= 0) {
            close(pin.dirfd);
            pin.dirfd = -1;
        }
        pin.leaf.clear();
        pin.canon.clear();
        rv->by_name = true;
        return rv.release();
    }
    if (rc == -1) {
        return nullptr;
    }
    if (rc) {
        // an error of the operating system
        on_return.set(err);
        return nullptr;
    }
    if (pin.alias) {
        // a descriptor alias names the file of a descriptor, which a pinned path does not keep
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: a descriptor alias cannot be "
            "pinned", qore_msg_path(path).c_str());
        return nullptr;
    }
    if (pin.leaf == "." || pin.leaf.empty() || pin.leaf.find('/') != std::string::npos) {
        // a link that reaches a directory such as '/'
        on_return.set(EISDIR);
        return nullptr;
    }
    {
        size_t sep = pin.canon.rfind('/');
        assert(sep != std::string::npos);
        rv->canon_dir = sep ? pin.canon.substr(0, sep) : std::string("/");
    }
    // test hook: a concurrent change of the file system after the path was pinned
    q_dbg_fs_swap_point(path);
#endif
    if (rv->sm && (mode & (QSEC_DELETE | QSEC_CREATE))) {
        ExceptionSink xsink2;
        // a question: the refusal counts when the rename is refused
        QoreAccessProbe probe(xsink2);
#ifdef _Q_WINDOWS
        rv->move_denied = !rv->sm->checkFilesystemAccess(path, mode | QSEC_PIN_TREE, &xsink2);
#else
        rv->move_denied = !QoreSandboxComposition::checkCanonicalFilesystemAccess(*rv->sm, pin.canon.c_str(), path,
            mode | QSEC_PIN_TREE, pin.procfs, &xsink2);
#endif
        // only a denial is an answer; any other error, such as a cancellation, is raised
        if (rv->move_denied && !probe.isRefused()) {
            xsink->assimilate(xsink2);
            return nullptr;
        }
        xsink2.clear();
    }
    return rv.release();
}

//! the name of a file of the directory of a path that is used by its name (see QorePinnedPath::by_name)
static std::string q_pinned_by_name(const QorePinnedPath* pin, const char* name) {
    assert(pin->by_name);
    return name ? pin->given_dir + name : pin->given;
}

#ifdef _Q_WINDOWS
//! sets errno for the error of a call of the Windows API; returns -1
static int q_pinned_windows_error(DWORD err) {
    switch (err) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
            errno = ENOENT;
            break;
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS:
            errno = EEXIST;
            break;
        case ERROR_NOT_SAME_DEVICE:
            errno = EXDEV;
            break;
        case ERROR_INVALID_NAME:
        case ERROR_INVALID_PARAMETER:
            errno = EINVAL;
            break;
        case ERROR_DIRECTORY:
            errno = ENOTDIR;
            break;
        case ERROR_WRITE_PROTECT:
            errno = EROFS;
            break;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            errno = ENOSPC;
            break;
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            errno = EACCES;
            break;
        default:
            errno = EIO;
            break;
    }
    return -1;
}
#endif

#ifndef _Q_WINDOWS
//! true if the error of an open with O_NOFOLLOW means that the file is a link: ELOOP, or EMLINK on FreeBSD
static bool q_pinned_link_errno(int err) {
#ifdef __FreeBSD__
    if (err == EMLINK) {
        return true;
    }
#endif
    return err == ELOOP;
}
#endif

int qore_pinned_path_check(const QorePinnedPath* pin, const char* name, int mode, ExceptionSink* xsink) {
    assert(pin);
    if (mode & ~QSEC_ALL) {
        errno = EINVAL;
        return -1;
    }
    return pin->check(name, mode, mode, xsink);
}

#ifndef _Q_WINDOWS
//! the directory and the name of a file of a pinned path for a call relative to a directory: the pinned directory
//! and a single name, or the current directory and the path by its name (see QorePinnedPath::by_name)
class QorePinnedAtName {
public:
    DLLLOCAL QorePinnedAtName(const QorePinnedPath* pin, const char* name) {
        if (pin->by_name) {
            dirfd = AT_FDCWD;
            path = q_pinned_by_name(pin, name);
        } else {
            dirfd = pin->pin.dirfd;
            path = pin->opName(name);
        }
    }

    QorePinnedAtName(const QorePinnedAtName&) = delete;
    QorePinnedAtName& operator=(const QorePinnedAtName&) = delete;

    //! the descriptor of the directory (AT_FDCWD for a path used by its name)
    int dirfd;
    //! the name in the directory, or the path used by its name
    std::string path;
};
#endif

int qore_pinned_path_open(const QorePinnedPath* pin, const char* name, int flags, int mode, ExceptionSink* xsink) {
    assert(pin);
    if ((flags & ~QORE_PINNED_OPEN_FLAGS) || (flags & QORE_OPEN_ACCESS_MODE) == QORE_OPEN_ACCESS_MODE) {
        errno = EINVAL;
        return -1;
    }
    if (pin->isEntryOnly(name)) {
        return pin->deny(name, EACCES, "the path was pinned for an operation with the entry itself, which does not "
            "open it", xsink);
    }
    int acc = flags & QORE_OPEN_ACCESS_MODE;
    int need = 0;
    if (acc == O_RDONLY || acc == O_RDWR) {
        need |= QSEC_READ;
    }
    if (acc != O_RDONLY || (flags & (O_TRUNC | O_APPEND))) {
        need |= QSEC_WRITE;
    }
    if (flags & O_CREAT) {
        need |= QSEC_CREATE;
    }
    if (pin->check(name, need, need, xsink)) {
        return -1;
    }
#ifdef O_NOCTTY
    flags |= O_NOCTTY;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    int fd;
#ifndef _Q_WINDOWS
    QorePinnedAtName at(pin, name);
    // a path used by its name follows links, as the name does without the module API, unless the caller passed
    // O_NOFOLLOW
    if (!pin->by_name) {
        flags |= O_NOFOLLOW;
    }
    do {
        fd = openat(at.dirfd, at.path.c_str(), flags, mode);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0 && !pin->by_name && q_pinned_link_errno(errno)) {
        return pin->linkError(name, xsink);
    }
    // the module's file never takes a standard descriptor number (qore#8548)
    fd = q_move_from_standard_descriptor(fd);
#else
    fd = ::open(q_pinned_by_name(pin, name).c_str(), flags, mode);
#endif
    return fd;
}

int qore_pinned_path_unlink(const QorePinnedPath* pin, const char* name, ExceptionSink* xsink) {
    assert(pin);
    if (pin->check(name, QSEC_DELETE, QSEC_DELETE, xsink)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    QorePinnedAtName at(pin, name);
    return unlinkat(at.dirfd, at.path.c_str(), 0) ? -1 : 0;
#else
    return unlink(q_pinned_by_name(pin, name).c_str()) ? -1 : 0;
#endif
}

int qore_pinned_path_rename(const QorePinnedPath* pin, const char* from, const char* to, ExceptionSink* xsink) {
    assert(pin);
    // the file renamed leaves its name
    if (pin->checkMove(from, QSEC_DELETE, xsink)) {
        return -1;
    }
    if (to && q_pinned_name_check(to)) {
        return -1;
    }
    // a file with the new name is replaced, as for Qore::rename()
    bool exists;
#ifndef _Q_WINDOWS
    QorePinnedAtName fat(pin, from), tat(pin, to);
    struct stat sbuf;
    exists = !fstatat(tat.dirfd, tat.path.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW);
#else
    struct _stat sbuf;
    exists = !_stat(q_pinned_by_name(pin, to).c_str(), &sbuf);
#endif
    int need = QSEC_WRITE | QSEC_CREATE | (exists ? QSEC_DELETE : 0);
    if (pin->checkMove(to, need, xsink)) {
        return -1;
    }
    // test hook: a file that gets the new name after the check
    q_dbg_fs_swap_point(pin->displayName(to).c_str());
#ifndef _Q_WINDOWS
    if (!exists) {
        // the name was free when it was checked: it is taken without replacing a file that got it since, whose
        // deletion was not checked
        if (!q_renameat_no_replace(fat.dirfd, fat.path.c_str(), tat.dirfd, tat.path.c_str())) {
            return 0;
        }
        int err = errno;
        if (err == EEXIST) {
            // a file got the name: its replacement needs the deletion too
            need |= QSEC_DELETE;
            if (pin->checkMove(to, need, xsink)) {
                return -1;
            }
        } else if (!q_rename_no_replace_call_unsupported(fat.dirfd, fat.path.c_str(), err)) {
            errno = err;
            return -1;
        }
        // without the call (or with a file that got the name), the file is renamed replacing the target
    }
    return renameat(fat.dirfd, fat.path.c_str(), tat.dirfd, tat.path.c_str()) ? -1 : 0;
#else
    std::string f = q_pinned_by_name(pin, from), t = q_pinned_by_name(pin, to);
    // a file that got the name after the check is not replaced without the check of its deletion
    if (MoveFileExA(f.c_str(), t.c_str(), exists ? MOVEFILE_REPLACE_EXISTING : 0)) {
        return 0;
    }
    DWORD err = GetLastError();
    if (!exists && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
        need |= QSEC_DELETE;
        if (pin->checkMove(to, need, xsink)) {
            return -1;
        }
        if (MoveFileExA(f.c_str(), t.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return 0;
        }
        err = GetLastError();
    }
    return q_pinned_windows_error(err);
#endif
}

int qore_pinned_path_access(const QorePinnedPath* pin, const char* name, int amode, ExceptionSink* xsink) {
    assert(pin);
    if (amode & ~(R_OK | W_OK)) {
        errno = EINVAL;
        return -1;
    }
    // on some systems, the file is opened for this
    if (amode && pin->isEntryOnly(name)) {
        return pin->deny(name, EACCES, "the path was pinned for an operation with the entry itself, which does not "
            "use its content", xsink);
    }
    int need = ((amode & R_OK) ? QSEC_READ : 0) | ((amode & W_OK) ? QSEC_WRITE : 0);
    if (pin->check(name, need, need ? need : QSEC_READ, xsink)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    QorePinnedAtName at(pin, name);
    if (pin->by_name) {
        // a path used by its name follows links
        return faccessat(at.dirfd, at.path.c_str(), amode, AT_EACCESS) ? -1 : 0;
    }
    // a link is not followed: it gives no access to the file that it reaches
    struct stat sbuf;
    if (fstatat(at.dirfd, at.path.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW)) {
        return -1;
    }
    if (S_ISLNK(sbuf.st_mode)) {
        return pin->linkError(name, xsink);
    }
    return q_pinned_faccessat(at.dirfd, at.path.c_str(), amode);
#else
    return _access(q_pinned_by_name(pin, name).c_str(), amode) ? -1 : 0;
#endif
}

int qore_pinned_path_stat(const QorePinnedPath* pin, const char* name, struct stat* buf, ExceptionSink* xsink) {
    assert(pin && buf);
    // the status of the file of the path needs no access; another file is checked with the policy for reading
    if (pin->check(name, 0, QSEC_READ, xsink)) {
        return -1;
    }
#ifndef _Q_WINDOWS
    QorePinnedAtName at(pin, name);
    // a path used by its name follows links
    return fstatat(at.dirfd, at.path.c_str(), buf, pin->by_name ? 0 : AT_SYMLINK_NOFOLLOW) ? -1 : 0;
#else
    return stat(q_pinned_by_name(pin, name).c_str(), buf) ? -1 : 0;
#endif
}

int qore_pinned_path_dirfd(const QorePinnedPath* pin) {
    assert(pin);
    return pin->by_name ? -1 : pin->pin.dirfd;
}

const char* qore_pinned_path_leaf(const QorePinnedPath* pin) {
    assert(pin);
    return pin->by_name ? pin->given.c_str() : pin->pin.leaf.c_str();
}

void qore_pinned_path_free(QorePinnedPath* pin) {
    delete pin;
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
                // (not the relief that a capability declared: the snapshot is for an operation that runs later, which
                // the capability does not relieve (qore#8624))
                code &= ~qore_uncontrolled_api_library_relief(getProgram(), false);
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
static bool qore_snapshot_failed(QoreAccessKind kind, ExceptionSink* xsink) {
    qore_raise_access_refusal(xsink, kind, "the restrictions of the code that created the object could not be "
        "recorded (out of memory): access denied");
    return false;
}

//! returns the policy manager that a check of the snapshot applies (referenced, or nullptr), or raises a refusal of
//! \a kind and returns false if the check must be refused
/** A snapshot of a sandboxed command issuer whose capture has no sandbox (the handler ran in the context of a target
    Program that no sandbox governs) cannot apply the issuer's policy: refused (fail closed); so is a check for which
    the policy manager cannot be resolved for lack of memory
*/
static bool qore_snapshot_policy(const qore_caller_restriction_snapshot_private& priv, QoreAccessKind kind,
        QoreSandboxManager*& pm, ExceptionSink* xsink) {
    pm = nullptr;
    if (priv.sandboxed && !priv.capture.isSandboxed()) {
        qore_raise_access_refusal(xsink, kind, "the code that created the object is sandboxed, and its sandbox was not "
            "captured: access denied");
        return false;
    }
    try {
        pm = priv.capture.getPolicyManagerRef();
    } catch (std::bad_alloc&) {
        qore_raise_access_refusal(xsink, kind, "the policy of the code that created the object could not be "
            "resolved (out of memory): access denied");
        return false;
    }
    return true;
}

bool QoreCallerRestrictionSnapshot::checkFilesystemAccess(const char* path, int mode, ExceptionSink* xsink) const {
    assert(xsink);
    if (!priv) {
        return qore_snapshot_failed(QoreAccessKind::Filesystem, xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_FILESYSTEM) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: the code that created the object is "
            "restricted from file-system access (PO_NO_FILESYSTEM)", path ? path : "<unknown>");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, QoreAccessKind::Filesystem, policy, xsink)) {
        return false;
    }
    ReferenceHolder<QoreSandboxManager> pm(policy, xsink);
    return !pm || pm->checkFilesystemAccess(path, mode, xsink);
}

bool QoreCallerRestrictionSnapshot::checkNetworkAccess(const char* hostname, const struct sockaddr* addr,
        socklen_t len, int proto, ExceptionSink* xsink) const {
    assert(xsink);
    if (!priv) {
        return qore_snapshot_failed(QoreAccessKind::Network, xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_NETWORK) {
        // a host that can hold credentials is masked (qore#8827)
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "network access%s%s denied: the code that created the object "
            "is restricted from network access (PO_NO_NETWORK)", hostname ? " to " : "",
            hostname ? qore_msg_host_text(hostname).c_str() : "");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, QoreAccessKind::Network, policy, xsink)) {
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
        return qore_snapshot_failed(QoreAccessKind::Network, xsink);
    }
    if (priv->getRestrictedClasses() & QDOM_NETWORK) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
            "network bind denied: the code that created the object is "
            "restricted from network access (PO_NO_NETWORK)");
        return false;
    }
    QoreSandboxManager* policy;
    if (!qore_snapshot_policy(*priv, QoreAccessKind::Network, policy, xsink)) {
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

//! The state of a QoreDeclarationValuesForCheck: the list and the declarations already visited (qore#6948)
class qore_declaration_values_private {
public:
    QoreListNode& values;
    std::unordered_set<const void*> visited;
    //! the Programs held against the release of their declarations (counted in their values_visitors)
    std::vector<qore_program_private*> held;
    //! the depth of the walk: a deeper chain of declarations is refused, not walked
    int depth = 0;

    DLLLOCAL qore_declaration_values_private(QoreListNode& values) : values(values) {
        qore_private_data_visit_decl_values = true;
    }

    DLLLOCAL ~qore_declaration_values_private() {
        for (qore_program_private* priv : held) {
            AutoLocker al(priv->tlock);
            if (!--priv->values_visitors && priv->values_closed) {
                priv->values_cond.broadcast();
            }
        }
    }

    //! Holds the declarations of \a pgm (and its data) against their release by del() until the object is destroyed,
    //! as qore_program_check_values() does; returns -1 if the Program has started releasing them
    DLLLOCAL int holdProgram(QoreProgram* pgm) {
        if (!pgm) {
            return 0;
        }
        qore_program_private* priv = qore_program_private::get(*pgm);
        held.reserve(held.size() + 1);
        AutoLocker al(priv->tlock);
        if (priv->values_closed) {
            return -1;
        }
        ++priv->values_visitors;
        held.push_back(priv);
        return 0;
    }

    //! true if the walk reaches a declaration of user code with no Program held (\a sys: of the library)
    /** The contents of a declaration of user code (the constants, static and global variables, members and default
        values) are deleted with the data of the Programs that share it; a Program that the walk holds keeps the
        declarations that it shares (and the declarations that they name, which it shares too) from being deleted
        while the walk reads them (holdProgram()).  A declaration of user code that the walk reaches with no Program
        held (a Type made by builtin code with no source Program, for one) could be deleted while it is read: it is
        refused (qore#6948)
    */
    DLLLOCAL bool unheldUserDeclaration(bool sys) const {
        return !sys && held.empty();
    }

    //! Counts the depth of the walk while it is in scope
    class DepthGuard {
    public:
        DLLLOCAL DepthGuard(qore_declaration_values_private& dv) : dv(dv) {
            ++dv.depth;
        }
        DLLLOCAL ~DepthGuard() {
            --dv.depth;
        }
        //! true if the walk is too deep: the declaration is refused
        DLLLOCAL bool tooDeep() const {
            return dv.depth > 256;
        }
    private:
        qore_declaration_values_private& dv;
    };

    //! Returns true if \a p is visited for the first time
    DLLLOCAL bool visit(const void* p) {
        return visited.insert(p).second;
    }

    //! Adds a value that holds a node, which is referenced
    /** Not for the marking walk of a registration: the values that a declaration holds are reachable through the
        declaration itself (and through the reflection getters only with the access checks of the language), so a
        registration of an object that designates it makes no new value reachable, and they are not marked; the
        provenance checks still apply (qore#6948)
    */
    DLLLOCAL void addValue(QoreValue v) {
        if (qore_private_data_visit_for_mark) {
            v.discard(nullptr);
            return;
        }
        if (v.hasNode()) {
            values.push(v, nullptr);
        } else {
            v.discard(nullptr);
        }
    }

    //! Adds a default value that is a value, not code, with a reference
    DLLLOCAL void addDefault(const QoreValue& v) {
        if (!qore_private_data_visit_for_mark && v.hasNode() && !v.needsEval()) {
            values.push(v.refSelf(), nullptr);
        }
    }

    //! Returns -1 if the Program that declared code is sandboxed or has been deleted (its provenance cannot be
    //! decided), 0 if it is not, or for code that no Program declared
    DLLLOCAL static int checkDeclaringProgram(const QoreProgram* pgm, qore_program_id_t id) {
        if (!pgm) {
            return 0;
        }
        bool sandboxed = true;
        // the Program is read under the read lock of the registry, which it leaves before it is freed
        if (!qore_program_private::runWithRegisteredPrograms({{pgm, id}}, [&]() {
                sandboxed = qore_program_is_sandboxed(pgm);
                return true;
            })) {
            return -1;
        }
        return sandboxed ? -1 : 0;
    }

    DLLLOCAL int addClass(const QoreClass* cls) {
        if (!cls) {
            return 0;
        }
        const qore_class_private* qc = qore_class_private::get(*cls);
        if (!visit(qc)) {
            return 0;
        }
        DepthGuard dg(*this);
        if (dg.tooDeep() || qore_class_declared_by_sandboxed_code(*qc, nullptr) || unheldUserDeclaration(qc->sys)) {
            return -1;
        }
        // the constants of the class
        for (auto& i : qc->constlist.cnemap) {
            if (qore_private_data_visit_for_mark) {
                break;
            }
            addValue(reinterpret_cast<const QoreExternalConstant*>(i.second)->getReferencedValue());
        }
        // the static variables of a builtin class hold the values that the host gave them (as for
        // QoreClassList::getStaticVarValuesForCheck())
        if (!qc->sys) {
            for (auto& vi : qc->vars.member_list) {
                const QoreVarInfo* var = vi.second;
                // a value kept in the storage of a module cannot be read without running its code
                if (var->get_cb) {
                    return -1;
                }
                // the marking walk reads no value (see addValue())
                if (!qore_private_data_visit_for_mark) {
                    QoreValue v;
                    QoreVarRWLock& l = const_cast<QoreVarRWLock&>(static_cast<const QoreVarRWLock&>(var->rwl));
                    // a check whose thread may hold the lock of an object waits for no lock
                    // (qore_private_data_visit_no_wait): busy
                    if (qore_private_data_visit_no_wait) {
                        if (qore_var_rwlock_ops(&l).tryrdlock()) {
                            qore_private_data_visit_busy = true;
                            return -1;
                        }
                    } else {
                        qore_var_rwlock_ops(&l).rdlock();
                    }
                    // as for a global variable: a weak reference designates its target
                    v = Var::evalHeldValue(var->val);
                    l.unlock();
                    addValue(v);
                }
                if (addType(var->getTypeInfo())) {
                    return -1;
                }
            }
            // the types of the members, and the methods: their default values and the types of their signatures,
            // as for a Type, a NormalMethod or a Function of the class (a builtin class has none of user code)
            for (auto& mi : qc->members.getList()) {
                if (addType(mi.second->getTypeInfo())) {
                    return -1;
                }
            }
            for (auto& mi : qc->hm) {
                if (addFunction(qore_method_private::get(*mi.second)->getFunction())) {
                    return -1;
                }
            }
            for (auto& mi : qc->shm) {
                if (addFunction(qore_method_private::get(*mi.second)->getFunction())) {
                    return -1;
                }
            }
        }
        if (qc->scl) {
            for (auto& bc : *qc->scl) {
                if (bc->sclass && addClass(bc->sclass)) {
                    return -1;
                }
            }
        }
        return 0;
    }

    DLLLOCAL int addTypedHashDecl(const TypedHashDecl* hd) {
        if (!hd || !visit(hd)) {
            return 0;
        }
        DepthGuard dg(*this);
        const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
        if (dg.tooDeep() || unheldUserDeclaration(hp->isSystem())) {
            return -1;
        }
        qore_program_id_t id;
        const QoreProgram* pgm = hp->getSourceProgram(id);
        if (checkDeclaringProgram(pgm, id)) {
            return -1;
        }
        for (auto& i : hp->getMembers().member_list) {
            const HashDeclMemberInfo* mem = i.second;
            addDefault(mem->exp);
            if (addType(mem->getTypeInfo())) {
                return -1;
            }
        }
        return 0;
    }

    DLLLOCAL int addFunction(const QoreFunction* f) {
        if (!f || !visit(f)) {
            return 0;
        }
        DepthGuard dg(*this);
        if (dg.tooDeep()) {
            return -1;
        }
        for (const AbstractQoreFunctionVariant* v : f->getVariantList()) {
            const UserVariantBase* uv = v->getUserVariantBase();
            if (uv && (unheldUserDeclaration(false) || checkDeclaringProgram(uv->pgm, uv->pgm_id))) {
                return -1;
            }
            const AbstractFunctionSignature* sig = v->getSignature();
            if (sig) {
                for (const QoreValue& dv : sig->getDefaultArgList()) {
                    addDefault(dv);
                }
                for (const QoreTypeInfo* pti : sig->getTypeList()) {
                    if (addType(pti)) {
                        return -1;
                    }
                }
                if (addType(sig->getReturnTypeInfo())) {
                    return -1;
                }
            }
        }
        return 0;
    }

    DLLLOCAL int addMethod(const QoreMethod* m) {
        if (!m) {
            return 0;
        }
        if (addClass(m->getClass())) {
            return -1;
        }
        return addFunction(qore_method_private::get(*m)->getFunction());
    }

    DLLLOCAL int addNamespace(const QoreNamespace* ns) {
        if (!ns || !visit(ns)) {
            return 0;
        }
        DepthGuard dg(*this);
        if (dg.tooDeep() || unheldUserDeclaration(false)) {
            return -1;
        }
        // the Program whose namespace tree holds it declared its constants and global variables: a sandboxed one
        // could give a global variable code after the registration, as the values are checked, not marked; refused
        // as a class, hashdecl or function variant that it declared is (qore#6948)
        if (const QoreProgram* pgm = qore_ns_private::get(*ns)->getProgram()) {
            if (checkDeclaringProgram(pgm, pgm->getProgramId())) {
                return -1;
            }
        }
        {
            QoreNamespaceConstantIterator i(*ns);
            while (i.next() && !qore_private_data_visit_for_mark) {
                addValue(i.get().getReferencedValue());
            }
        }
        {
            QoreNamespaceGlobalVarIterator i(*ns);
            while (i.next() && !qore_private_data_visit_for_mark) {
                QoreValue v;
                if (reinterpret_cast<const Var*>(&i.get())->evalForCheck(v, qore_private_data_visit_no_wait)) {
                    qore_private_data_visit_busy = true;
                    return -1;
                }
                addValue(v);
            }
        }
        {
            QoreNamespaceClassIterator i(*ns);
            while (i.next()) {
                if (addClass(&i.get())) {
                    return -1;
                }
            }
        }
        {
            QoreNamespaceTypedHashIterator i(*ns);
            while (i.next()) {
                if (addTypedHashDecl(&i.get())) {
                    return -1;
                }
            }
        }
        {
            QoreNamespaceFunctionIterator i(*ns);
            while (i.next()) {
                if (addFunction(reinterpret_cast<const QoreFunction*>(&i.get()))) {
                    return -1;
                }
            }
        }
        {
            QoreNamespaceNamespaceIterator i(*ns);
            while (i.next()) {
                if (addNamespace(&i.get())) {
                    return -1;
                }
            }
        }
        return 0;
    }

    DLLLOCAL int addType(const QoreTypeInfo* ti) {
        DepthGuard dg(*this);
        if (dg.tooDeep()) {
            return -1;
        }
        return qore_type_for_each_declaration(ti, [this](const QoreClass* qc, const TypedHashDecl* hd) -> int {
            return qc ? addClass(qc) : addTypedHashDecl(hd);
        });
    }
};

QoreDeclarationValuesForCheck::QoreDeclarationValuesForCheck(QoreListNode& values)
        : priv(new qore_declaration_values_private(values)) {
}

QoreDeclarationValuesForCheck::~QoreDeclarationValuesForCheck() {
    delete priv;
}

void QoreDeclarationValuesForCheck::releaseAfterWalk(QoreListNode* values) {
    if (!values) {
        return;
    }
    if (qore_private_data_visit_keeps && !qore_private_data_visit_deferred) {
        qore_private_data_visit_deferred = values;
        return;
    }
    ExceptionSink xsink;
    values->deref(&xsink);
    xsink.clear();
}

int QoreDeclarationValuesForCheck::holdProgram(QoreProgram* pgm) {
    return priv->holdProgram(pgm);
}

int QoreDeclarationValuesForCheck::addClass(const QoreClass* cls) {
    return priv->addClass(cls);
}

int QoreDeclarationValuesForCheck::addTypedHashDecl(const TypedHashDecl* hd) {
    return priv->addTypedHashDecl(hd);
}

int QoreDeclarationValuesForCheck::addFunction(const QoreExternalFunction* f) {
    return priv->addFunction(reinterpret_cast<const QoreFunction*>(f));
}

int QoreDeclarationValuesForCheck::addMethod(const QoreMethod* m) {
    return priv->addMethod(m);
}

int QoreDeclarationValuesForCheck::addNamespace(const QoreNamespace* ns) {
    return priv->addNamespace(ns);
}

int QoreDeclarationValuesForCheck::addType(const QoreTypeInfo* ti) {
    return priv->addType(ti);
}
