/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_atomic_file.h

    The output file of the DataFrame writers, which replaces its target only when it was written completely

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_DATAFRAME_DF_ATOMIC_FILE_H
#define _QORE_DATAFRAME_DF_ATOMIC_FILE_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <string>


namespace QoreDataFrameNS {

//! The output file of a DataFrame writer: a temporary file in the directory of the target, renamed over it
/** Used by DataFrame::writeCSV() (qore#8509) and DataFrame::writeParquet() (qore#8532); the writer writes the data
    to the descriptor of getFd() and checks every write itself.

    The target is replaced only by commit(): the temporary file is created with \c O_EXCL under a random name in the
    directory of the target, so that rename() replaces the target atomically on the same file system; it is
    written, synced with fsync() and closed, and every step is checked.  Until commit() succeeds, the destructor
    closes and removes the temporary file, whatever the error (an exception, a write error, a cancellation), so the
    target is left unchanged and no temporary file is left.

    - the path is pinned with qore_pin_path() and checked with the filesystem policy of the calling code: the
      directory of the file is held, and the file, the temporary file and the rename are reached relative to it,
      without following a link, so that a change of the file system after the check (a directory of the path or the
      file replaced by a symbolic link, or renamed) cannot make the writer create, write, rename or remove a file
      that the policy does not allow (qore#8548)
    - a symbolic link at the path is followed when the path is pinned: the file that it points to (at the end of a
      chain of links, also a dangling one) is replaced and the link is kept, as open() with truncation wrote through
      it before; the temporary file is made in the directory of that file
    - the permission bits of an existing file are given to the new file; a new file gets the mode 0666 less the
      umask, as with open(); the owner and the group of the new file are those that the process gives a new file
      (an existing file of another owner gets the process's owner)
    - an existing file that the process cannot open for writing is not replaced, as before, although rename() could
      replace it; a file in a directory that the process cannot write is not replaced either, as the temporary file
      cannot be made there
    - the sandbox must allow creating, writing and deleting the temporary file, and writing and deleting an existing
      target, which the rename removes (as for Qore::rename())
    - a file of another owner in a directory with the sticky bit (/tmp) cannot be replaced by an unprivileged
      process: rename() fails with EPERM
    - an existing target that is not a regular file (a device such as \c /dev/null, a FIFO) cannot be replaced by a
      rename, so it is written to directly, as before; it is opened without waiting (a FIFO that no process reads
      is an error, \c ENXIO) and without truncation (which does not change a FIFO or a device, but would truncate
      a regular file that replaced it after the check), and only if it is the file that the path reached when it was
      pinned
    - the file is synced before the rename, so that a crash after the write does not leave an empty or a partial
      file where the rename was persisted before the data; the rename itself is not synced (the directory is not),
      so after a crash the path has either the old or the new file
*/
class DataFrameAtomicFile {
public:
    //! Makes the object; the file is opened by open()
    /** @param tmp_prefix the start of the name of the temporary file (ex: \c ".dataframe-csv-tmp-"), to which
        random characters are appended; it does not depend on the name of the target, which may be as long as a name
        can be, or end in the middle of a multi-byte character if it were cut
    */
    DLLLOCAL DataFrameAtomicFile(const char* tmp_prefix) : tmp_prefix(tmp_prefix) {
    }

    //! Closes the file and removes the temporary file if commit() did not succeed
    DLLLOCAL ~DataFrameAtomicFile();

    DataFrameAtomicFile(const DataFrameAtomicFile&) = delete;
    DataFrameAtomicFile& operator=(const DataFrameAtomicFile&) = delete;

    //! Opens the output file for the target path, which is pinned and checked with the policy of the calling code
    /** Called on the thread of the call that writes the file, as are commit() and the destructor

        @param path the path given to the writer
        @param xsink for an exception (\c DATAFRAME-IO-ERROR, or the exceptions of the sandbox)

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int open(const std::string& path, ExceptionSink* xsink);

    //! Returns the descriptor to write the data to, or -1 if the file is not open
    DLLLOCAL int getFd() const {
        return fd;
    }

    //! Returns the path given, which errors name
    DLLLOCAL const std::string& getTarget() const {
        return target;
    }

    //! Syncs (unless \a sync is false) and closes the file, and renames it over the target
    /** The writer must have written all of its data to getFd() and checked every write.  A path that is not a regular
        file (written directly) is never synced.

        @return 0 for success, -1 if an exception was raised, and the target is then unchanged (a regular file)
    */
    DLLLOCAL int commit(ExceptionSink* xsink, bool sync = true);

    //! Raises DATAFRAME-IO-ERROR with a message that names the target in place of its "%s", and the text of errno
    /** @return -1
    */
    DLLLOCAL int raiseError(ExceptionSink* xsink, const char* msg, int err) const;

private:
    //! the start of the name of the temporary file
    const char* tmp_prefix;
    //! the path given, which errors name
    std::string target;
    //! the pinned path of the target, which the file, the temporary file and the rename are reached through; it is
    //! declared before the descriptor, so that the destructor's removal of the temporary file can use it
    QorePinnedPathHolder pin;
    //! the name of the temporary file in the pinned directory while it exists, empty for a target that is written to
    //! directly
    std::string tmp_name;
    //! the descriptor of the file
    int fd = -1;

    //! Pins the target path for the access given; returns 0 for success, -1 if an exception was raised
    DLLLOCAL int pinTarget(const std::string& path, int mode, ExceptionSink* xsink);
};

#ifdef DEBUG
//! Debug hook: sets a one-shot callback that DataFrameAtomicFile::open() calls after it read the type of the target
//! and before it opens it, so that a test can change the file system there, as a concurrent change would (qore#8548)
DLLLOCAL QoreValue f_dbg_atomic_file_set_open_hook(const QoreListNode* params, RuntimeConfig& rc,
        ExceptionSink* xsink);

//! Debug hook: returns the number of temporary files that DataFrameAtomicFile::commit() synced in the process
DLLLOCAL QoreValue f_dbg_atomic_file_get_sync_count(const QoreListNode* params, RuntimeConfig& rc,
        ExceptionSink* xsink);

//! Clears the debug hook of DataFrameAtomicFile::open() at module teardown
DLLLOCAL void df_atomic_file_clear_debug_hooks();
#endif

} // namespace QoreDataFrameNS

#endif // _QORE_DATAFRAME_DF_ATOMIC_FILE_H
