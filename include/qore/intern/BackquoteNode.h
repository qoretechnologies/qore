/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    BackquoteNode.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_BACKQUOTENODE_H

#define _QORE_BACKQUOTENODE_H

class BackquoteNode : public ParseNode {
public:
    char* str;

    DLLLOCAL BackquoteNode(const QoreProgramLocation* loc, char* c_str);

    DLLLOCAL virtual ~BackquoteNode();

    // get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
    // the ExceptionSink is only needed for QoreObject where a method may be executed
    // use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
    // returns -1 for exception raised, 0 = OK
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const;
    // if del is true, then the returned QoreString * should be deleted, if false, then it must not be
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const;

protected:
    //! optionally evaluates the argument
    /** return value requires a deref(xsink) if needs_deref is true
        @see AbstractQoreNode::eval()
    */
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        parse_context.typeInfo = stringTypeInfo;
        return 0;
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return stringTypeInfo;
    }
};

DLLLOCAL QoreStringNode *backquoteEval(const char* cmd, int& rc, ExceptionSink* xsink);

#ifdef DEBUG
//! the pipe of the output of a command held by qore_dbg_backquote_hold_arm() (qore#8641)
struct DLLLOCAL QoreDbgBackquotePipe {
    //! the descriptors: [0] the end for reading, [1] the end for writing
    int fds[2] = {-1, -1};
    //! true if the end is close-on-exec (FD_CLOEXEC)
    bool cloexec[2] = {false, false};
    //! the inode of the pipe, as /proc/<pid>/fd shows it ("pipe:[<inode>]")
    int64 ino = 0;
};

//! makes the next backquoteEval() that starts a process with posix_spawn() or fork() wait after it created the pipe
//! of the output and before it starts the command, until qore_dbg_backquote_release() (for the tests; qore#8641)
DLLLOCAL void qore_dbg_backquote_hold_arm();

//! waits until a thread is held by qore_dbg_backquote_hold_arm(), or the hold is released without one; returns true
//! and the pipe of the held thread if one is held
DLLLOCAL bool qore_dbg_backquote_wait_held(QoreDbgBackquotePipe& pipe);

//! releases the thread held by qore_dbg_backquote_hold_arm(), if any, and disarms the hold
DLLLOCAL void qore_dbg_backquote_release();
#endif

#ifndef _Q_WINDOWS
#include <sys/types.h>
#include <sys/wait.h>

//! the result of qore_wait_child_process()
enum class QoreChildWaitResult {
    EXITED,         //!< the process ended; its wait status is available
    WAIT_FAILED,    //!< waitid() or waitpid() failed with the errno value given; no exception is raised
    //! an exception was raised: the wait was cancelled or could not be made; the process has been killed, and it has
    //! been reaped unless waiting for it failed
    RAISED,
};

//! waits for a child process to end; the wait can be cancelled
/** The calling thread blocks until the process ends or the thread is cancelled, or its Program is interrupted by its
    SandboxManager; there is no polling: a helper thread blocks in waitid() until the process has ended, without
    reaping it, and wakes the caller, and cancellation wakes the caller through its interruptible condition wait.

    When the wait is cancelled, or the helper thread cannot be started, \a kill_target (the process, or its process
    group as a negative number) is killed with SIGKILL as with qore_kill_child_process(), the process is reaped unless
    waiting for it failed, and an exception is raised.

    @param pid the child process to wait for
    @param kill_target the argument for kill() to terminate the process: \a pid or the process group as -pgid
    @param status the wait status of the process if QoreChildWaitResult::EXITED is returned
    @param wait_errno the errno value of waitid() or waitpid() if QoreChildWaitResult::WAIT_FAILED is returned
    @param err the exception code raised if the helper thread cannot be started
    @param xsink for the exception raised

    @return the result of the wait
*/
DLLLOCAL QoreChildWaitResult qore_wait_child_process(pid_t pid, pid_t kill_target, int& status, int& wait_errno,
        const char* err, ExceptionSink* xsink);

//! kills a child process, or the process group that it leads, with SIGKILL and reaps the child process
/** When \a kill_target is the process group, every process in the group is killed: on Linux, the signal reaches every
    process in the group, including one being created at that moment; on macOS, where a process being created does
    not receive it, the group is killed again after the child process has ended, before it is reaped, each time
    other processes in the group end, until no process but the child is left in the group or none has ended for two
    seconds (see qore_kill_child_process_group() in BackquoteNode.cpp); elsewhere, the group is killed once more after
    the child process has ended.

    @param pid the child process
    @param kill_target the argument for kill() to terminate the process: \a pid or the process group that it leads as
    -pid
*/
DLLLOCAL void qore_kill_child_process(pid_t pid, pid_t kill_target);

//! reaps a child process, blocking until it ends; waitpid() is retried when interrupted by a signal
/** @return 0 if the process was reaped and \a status is set, -1 if waitpid() failed (errno is set)
*/
DLLLOCAL int qore_reap_child_process(pid_t pid, int& status);

//! returns the exit code of a shell command from the status of the process that waitpid() reaped (qore#7912)
/** The exit status of a process that exited, else 128 + the number of the signal that ended it, as a shell reports a
    command that a signal ended: the code does not depend on whether \c /bin/sh ran the command in a child of its own
    (dash, bash) or in its own process (busybox \c sh, which executes the last command of \c -c in place of the
    shell); -1 for any other status (backquote(), system())
*/
DLLLOCAL inline int qore_child_exit_code(int status) {
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return -1;
}
#endif

#endif
