/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_atomic_file.cpp

    The output file of the DataFrame writers, which replaces its target only when it was written completely

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "df_atomic_file.h"

#include <qore/QoreSandboxManager.h>

#include <cassert>
#include <cerrno>
#include <cstring>
#include <exception>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace QoreDataFrameNS {

DataFrameAtomicFile::~DataFrameAtomicFile() {
    if (fd != -1) {
        ::close(fd);
    }
    if (!tmp_path.empty()) {
        ::unlink(tmp_path.c_str());
    }
}

int DataFrameAtomicFile::open(const std::string& path, QoreSandboxManager* sm, ExceptionSink* xsink) {
    assert(fd == -1 && tmp_path.empty());
    if (resolveTarget(path, xsink)) {
        return -1;
    }
    // the file at the end of the links was checked by the sandbox, which follows links; it is checked again by its
    // own path, which is the path that is replaced
    if (sm && target != path && !sm->checkFilesystemAccess(target.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return -1;
    }

    struct stat st;
    bool exists = !::stat(target.c_str(), &st);
    if (!exists && errno != ENOENT) {
        return raiseError(xsink, "cannot open file '%s' for writing", errno);
    }
    if (exists && !S_ISREG(st.st_mode)) {
        // a device, a FIFO or another file that a rename cannot replace is written to directly; a directory fails
        // here with EISDIR
        fd = ::open(target.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOCTTY);
        if (fd == -1) {
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        return 0;
    }
    if (exists) {
        // the rename removes the existing file (its inode leaves the directory), so the sandbox must also allow
        // deleting it, as for Qore::rename(), which needs create and delete access to a target that it replaces
        if (sm && !sm->checkFilesystemAccess(target.c_str(), QSEC_WRITE | QSEC_CREATE | QSEC_DELETE, xsink)) {
            return -1;
        }
        // a file that the process cannot write is not replaced; it is opened without truncation to check the same
        // permissions (also ACLs) that open() with truncation checked before, and closed at once
        int wfd = ::open(target.c_str(), O_WRONLY | O_CLOEXEC | O_NOCTTY);
        if (wfd == -1) {
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        ::close(wfd);
    }

    // the temporary file is made in the directory of the target, so that the rename is atomic
    std::string dir;
    size_t slash = target.rfind('/');
    if (slash == std::string::npos) {
        dir = ".";
    } else {
        dir = slash ? target.substr(0, slash) : std::string("/");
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
        // the name does not depend on the name of the target, which may be as long as a name can be, or end in the
        // middle of a multi-byte character if it were cut
        std::string name = dir + "/" + tmp_prefix;
        for (int i = 0; i < 12; ++i) {
            name += chars[rng() % (sizeof(chars) - 1)];
        }
        // the temporary file is created, written and removed (renamed), all under the policy of the sandbox
        if (sm && !sm->checkFilesystemAccess(name.c_str(), QSEC_CREATE | QSEC_WRITE | QSEC_DELETE, xsink)) {
            return -1;
        }
        fd = ::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOCTTY, create_mode);
        if (fd != -1) {
            tmp_path = std::move(name);
            break;
        }
        if (errno != EEXIST) {
            int err = errno;
            xsink->raiseException("DATAFRAME-IO-ERROR", "cannot create a temporary file in the directory of '%s' to "
                "write it: %s", target.c_str(), strerror(err));
            return -1;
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

int DataFrameAtomicFile::commit(ExceptionSink* xsink) {
    assert(fd != -1);
    if (!tmp_path.empty() && ::fsync(fd)) {
        return raiseError(xsink, "error writing file '%s'", errno);
    }
    int rc = ::close(fd);
    fd = -1;
    if (rc) {
        return raiseError(xsink, "error closing file '%s'", errno);
    }
    if (!tmp_path.empty()) {
        if (::rename(tmp_path.c_str(), target.c_str())) {
            return raiseError(xsink, "cannot replace file '%s'", errno);
        }
        tmp_path.clear();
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

//! Sets the target: the path, or the file that a symbolic link at the path points to, at the end of its links
/** A link is resolved with readlink() and not realpath(), so that a dangling link gives the file that it points to,
    which is created, as open() creates it.
*/
int DataFrameAtomicFile::resolveTarget(const std::string& path, ExceptionSink* xsink) {
    target = path;
    // as many links as the system follows in a path (SYMLOOP_MAX is 32 on macOS, 40 on Linux)
    for (int links = 0; ; ++links) {
        struct stat st;
        if (::lstat(target.c_str(), &st)) {
            if (errno == ENOENT) {
                return 0;
            }
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        if (!S_ISLNK(st.st_mode)) {
            return 0;
        }
        if (links == 40) {
            return raiseError(xsink, "cannot open file '%s' for writing", ELOOP);
        }
        std::vector<char> lbuf(st.st_size > 0 ? static_cast<size_t>(st.st_size) + 1 : PATH_MAX);
        ssize_t len = ::readlink(target.c_str(), lbuf.data(), lbuf.size());
        if (len < 0) {
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        if (static_cast<size_t>(len) == lbuf.size()) {
            // the link changed since lstat(); it is not followed
            return raiseError(xsink, "cannot open file '%s' for writing", ENAMETOOLONG);
        }
        std::string link(lbuf.data(), static_cast<size_t>(len));
        if (link.empty() || link[0] == '/') {
            target = std::move(link);
        } else {
            size_t slash = target.rfind('/');
            target = slash == std::string::npos ? link : target.substr(0, slash + 1) + link;
        }
    }
}

} // namespace QoreDataFrameNS
