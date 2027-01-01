/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_atomic_file.cpp

    The output file of the DataFrame writers, which replaces its target only when it was written completely

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "df_atomic_file.h"

#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreNeverDestroyed.h"

#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <exception>
#include <mutex>
#include <random>
#include <string>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace QoreDataFrameNS {

DataFrameAtomicFile::~DataFrameAtomicFile() {
    if (fd != -1) {
        ::close(fd);
    }
    if (!tmp_name.empty()) {
        // the temporary file is removed in the pinned directory, where it was made
        qore_pinned_path_unlink(pin.get(), tmp_name.c_str(), nullptr);
    }
}

int DataFrameAtomicFile::pinTarget(const std::string& path, int mode, ExceptionSink* xsink) {
    // a link at the path is followed when the path is pinned, as open() followed it; the file at the end of the links
    // is checked with the policy, and no link is followed afterwards (qore#8548)
    QorePinnedPath* p = qore_pin_path(path.c_str(), mode, QORE_PIN_RESOLVE_LEAF_LINK, xsink);
    int err = errno;
    pin = QorePinnedPathHolder(p);
    if (!p) {
        if (*xsink) {
            return -1;
        }
        return raiseError(xsink, "cannot open file '%s' for writing", err);
    }
    return 0;
}

#ifdef DEBUG
// never destroyed: code run at exit can set or clear the hook (#8548; a std::mutex is destroyed at exit with libc++)
static QoreNeverDestroyed<std::mutex> g_atomic_open_hook_mtx_storage;
static std::mutex& g_atomic_open_hook_mtx = g_atomic_open_hook_mtx_storage.value;
static ResolvedCallReferenceNode* g_atomic_open_hook = nullptr;

QoreValue f_dbg_atomic_file_set_open_hook(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    if (!qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR",
            "DataFrame::dbg_atomic_file_set_open_hook() is not allowed under sandbox lockdown");
        return QoreValue();
    }
    QoreValue v = get_param_value(params, 0);
    ResolvedCallReferenceNode* new_cb = nullptr;
    if (!v.isNullOrNothing()) {
        new_cb = v.get<ResolvedCallReferenceNode>();
        new_cb->ref();
    }
    ResolvedCallReferenceNode* old_cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_atomic_open_hook_mtx);
        old_cb = g_atomic_open_hook;
        g_atomic_open_hook = new_cb;
    }
    if (old_cb) {
        old_cb->deref(xsink);
    }
    return QoreValue();
}

// the number of temporary files that commit() synced
static std::atomic<int64> g_atomic_file_syncs{0};

QoreValue f_dbg_atomic_file_get_sync_count(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    return g_atomic_file_syncs.load();
}

void df_atomic_file_clear_debug_hooks() {
    ResolvedCallReferenceNode* old_cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_atomic_open_hook_mtx);
        old_cb = g_atomic_open_hook;
        g_atomic_open_hook = nullptr;
    }
    if (old_cb) {
        ExceptionSink xsink;
        old_cb->deref(&xsink);
    }
}

//! calls the one-shot debug hook of open(), if one is set; returns -1 if it raised an exception
static int run_atomic_open_hook(ExceptionSink* xsink) {
    ResolvedCallReferenceNode* cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_atomic_open_hook_mtx);
        cb = g_atomic_open_hook;
        g_atomic_open_hook = nullptr;
    }
    if (!cb) {
        return 0;
    }
    ValueHolder rv(cb->execValue(nullptr, xsink), xsink);
    cb->deref(xsink);
    return *xsink ? -1 : 0;
}
#endif

//! checks that a descriptor opened through the pinned path is the file that the path reached when it was checked
static int checkSameFile(int fd, const struct stat& st, const std::string& target, ExceptionSink* xsink) {
    struct stat fst;
    if (::fstat(fd, &fst)) {
        int err = errno;
        xsink->raiseException("DATAFRAME-IO-ERROR", "cannot open file '%s' for writing: %s", target.c_str(),
            strerror(err));
        return -1;
    }
    if ((fst.st_mode & S_IFMT) != (st.st_mode & S_IFMT) || fst.st_dev != st.st_dev || fst.st_ino != st.st_ino) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: the path changed while it was "
            "checked", target.c_str());
        return -1;
    }
    return 0;
}

int DataFrameAtomicFile::open(const std::string& path, ExceptionSink* xsink) {
    assert(fd == -1 && tmp_name.empty());
    target = path;
    if (pinTarget(path, QSEC_WRITE | QSEC_CREATE, xsink)) {
        return -1;
    }

    struct stat st;
    bool exists = !qore_pinned_path_stat(pin.get(), nullptr, &st, xsink);
    if (*xsink) {
        return -1;
    }
    if (!exists && errno != ENOENT) {
        return raiseError(xsink, "cannot open file '%s' for writing", errno);
    }
#ifdef DEBUG
    // test hook: a concurrent change of the file system after the type of the file was read
    if (run_atomic_open_hook(xsink)) {
        return -1;
    }
#endif
    if (exists && !S_ISREG(st.st_mode)) {
        // a device, a FIFO or another file that a rename cannot replace is written to directly; a directory fails
        // here with EISDIR, and a link (one that replaced the file after the path was pinned) is denied.  It is opened
        // without waiting, so that a FIFO that no process reads is an error (ENXIO) instead of a wait, and it must be
        // the file that the path reached when it was pinned.  It is opened without O_TRUNC, which does not change a
        // FIFO or a device, but would truncate a regular file that replaced it after the check, before
        // checkSameFile() refuses it
        fd = qore_pinned_path_open(pin.get(), nullptr, O_WRONLY | O_NONBLOCK, 0, xsink);
        if (fd == -1) {
            if (*xsink) {
                return -1;
            }
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        if (checkSameFile(fd, st, target, xsink)) {
            return -1;
        }
        int fl = ::fcntl(fd, F_GETFL);
        if (fl == -1 || ::fcntl(fd, F_SETFL, fl & ~O_NONBLOCK)) {
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        return 0;
    }
    if (exists) {
        // the rename removes the existing file (its inode leaves the directory), so the sandbox must also allow
        // deleting it, as for Qore::rename(), which needs create and delete access to a target that it replaces; the
        // path is pinned again for it, and must still reach the same file
        if (pinTarget(path, QSEC_WRITE | QSEC_CREATE | QSEC_DELETE, xsink)) {
            return -1;
        }
        // a file that the process cannot write is not replaced; it is opened without truncation to check the same
        // permissions (also ACLs) that open() with truncation checked before, and closed at once
        int wfd = qore_pinned_path_open(pin.get(), nullptr, O_WRONLY | O_NONBLOCK, 0, xsink);
        if (wfd == -1) {
            if (*xsink) {
                return -1;
            }
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        int rc = checkSameFile(wfd, st, target, xsink);
        ::close(wfd);
        if (rc) {
            return -1;
        }
    }

    std::mt19937_64 rng;
    try {
        std::random_device rd;
        std::seed_seq seq{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};
        rng.seed(seq);
    } catch (const std::exception& e) {
        xsink->raiseException("DATAFRAME-IO-ERROR", "cannot make a temporary file name for '%s': %s",
            target.c_str(), e.what());
        return -1;
    }
    static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    // the mode of a new file is 0666 less the umask, as with open(); that of an existing file is set below
    mode_t create_mode = exists ? (st.st_mode & 0777) : 0666;
    for (int attempt = 0; attempt < 100; ++attempt) {
        // the temporary file is made in the pinned directory of the target, so that the rename is atomic; its name
        // does not depend on the name of the target, which may be as long as a name can be, or end in the middle of a
        // multi-byte character if it were cut
        std::string name = tmp_prefix;
        for (int i = 0; i < 12; ++i) {
            name += chars[rng() % (sizeof(chars) - 1)];
        }
        // the temporary file is created, written and removed (renamed), all under the policy of the sandbox, which
        // is checked before it is made
        if (qore_pinned_path_check(pin.get(), name.c_str(), QSEC_CREATE | QSEC_WRITE | QSEC_DELETE, xsink)) {
            if (*xsink) {
                return -1;
            }
            return raiseError(xsink, "cannot create a temporary file in the directory of '%s' to write it", errno);
        }
        fd = qore_pinned_path_open(pin.get(), name.c_str(), O_WRONLY | O_CREAT | O_EXCL, create_mode, xsink);
        if (fd != -1) {
            tmp_name = std::move(name);
            break;
        }
        if (*xsink) {
            return -1;
        }
        if (errno != EEXIST) {
            return raiseError(xsink, "cannot create a temporary file in the directory of '%s' to write it", errno);
        }
    }
    if (fd == -1) {
        xsink->raiseException("DATAFRAME-IO-ERROR", "cannot create a temporary file in the directory of '%s' to "
            "write it: every name tried exists", target.c_str());
        return -1;
    }
    // the permission bits of the existing file, which the umask may have cleared on creation
    if (exists && ::fchmod(fd, st.st_mode & 07777)) {
        return raiseError(xsink, "cannot set the mode of the temporary file for '%s'", errno);
    }
    return 0;
}

int DataFrameAtomicFile::commit(ExceptionSink* xsink, bool sync) {
    assert(fd != -1);
    if (sync && !tmp_name.empty()) {
        if (::fsync(fd)) {
            return raiseError(xsink, "error writing file '%s'", errno);
        }
#ifdef DEBUG
        ++g_atomic_file_syncs;
#endif
    }
    int rc = ::close(fd);
    fd = -1;
    if (rc) {
        return raiseError(xsink, "error closing file '%s'", errno);
    }
    if (!tmp_name.empty()) {
        // the temporary file replaces the file of the pinned path in the pinned directory
        if (qore_pinned_path_rename(pin.get(), tmp_name.c_str(), nullptr, xsink)) {
            if (*xsink) {
                return -1;
            }
            return raiseError(xsink, "cannot replace file '%s'", errno);
        }
        tmp_name.clear();
    }
    return 0;
}

int DataFrameAtomicFile::raiseError(ExceptionSink* xsink, const char* msg, int err) const {
    std::string desc(msg);
    size_t pos = desc.find("%s");
    assert(pos != std::string::npos);
    desc.replace(pos, 2, target);
    xsink->raiseException("DATAFRAME-IO-ERROR", "%s: %s", desc.c_str(), strerror(err));
    return -1;
}

} // namespace QoreDataFrameNS
