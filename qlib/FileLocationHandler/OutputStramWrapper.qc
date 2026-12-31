# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file OutputStreamWrapper.qc module for returning file data from a URL-like location string

/*  FileLocationHandler Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
*/

#! Contains all public definitions in the FileLocationHandler module
public namespace FileLocationHandler {
#! The state of an output stream
/** It is shared by the wrapper object, all copies of it, as they share the stream, and the thread that transfers the
    data, if any.  It must not refer to the stream or to a wrapper: the thread would keep a stream alive then that was
    dropped without @ref OutputStreamWrapper::close() "close()", and its transfer would never end.

    No code of the caller is called while the lock is held.  A write does not take the lock, as the data can be written
    in small parts: it increments @ref writers and then reads @ref check, and @ref beginClose() sets @ref check and then
    reads @ref writers.  So either the write is seen there, or it calls @ref checkWrite(), which waits for the result.
    As long as nothing has happened but writes, the wrapper counts them itself, which is faster; see
    @ref takeWriters()
*/
class OutputStreamState {
    public {
        #! The number of writes that are running
        /** A write whose stream ends the thread stays counted: nobody knows whether all its data were written, so they
            are never completed
        */
        int writers = 0;

        #! Whether a write must call @ref checkWrite() before it writes
        bool check = False;

        #! Whether the stream refuses other threads before it does anything
        bool thread_bound;

        #! Larger than any number of writes; see @ref takeWriters()
        const Taken = 1000000000;
    }

    private:internal {
        #! Protects all other members
        Mutex lck();

        #! The number of wrapper objects: only the last one can drop the stream; see @ref OutputStreamUser
        int wrappers = 0;

        #! The number of running writes that were taken over from the wrapper that had counted them; see @ref takeWriters()
        /** They are included in @ref writers
        */
        int taken = 0;

        #! Whether writes were running with a wrapper when it was destroyed: they are not counted any more when they end
        bool interrupted = False;

        #! Whether the data are being completed
        bool completing = False;

        #! Whether the data were completed with close()
        bool completed = False;

        #! The first error of a write(): the data are incomplete, so close() must not complete them
        *hash<ExceptionInfo> write_error;

        #! The error of the background transfer, if any
        *hash<ExceptionInfo> transfer_error;

        #! The reason why the stream was cancelled
        *hash<ExceptionInfo> cancel_error;

        #! The reason of a cancellation while the data were being completed: it counts only if they are not completed
        *hash<ExceptionInfo> pending_error;
    }

    constructor(bool thread_bound) {
        self.thread_bound = thread_bound;
    }

    #! Adds a wrapper
    addWrapper() {
        lock();
        on_exit lck.unlock();
        ++wrappers;
    }

    #! Removes a wrapper that is destroyed
    /** Writes that the wrapper has counted itself, and that are running, cannot reach this object any more when they end.
        Nobody knows then whether all their data were written: the other wrappers cannot complete the data

        @param own the number of writes that the wrapper has counted itself, negative if it was taken over; 0 for a copy

        @return @ref True if it was the last one and the stream was neither completed nor cancelled
    */
    bool removeWrapper(int own) {
        lock();
        on_exit lck.unlock();
        if (own < 0 ? taken : own) {
            interrupted = True;
            write_error = write_error ?? OutputStreamState::getError("STREAM-INTERRUPTED-ERROR",
                "an output stream object was destroyed while data were written with it");
            check = True;
        }
        return !--wrappers && !completed && !cancel_error;
    }

    #! Raises an exception if no data can be written
    /** @throw OUTPUT-STREAM-BUSY-ERROR the data are being completed

        @note if the data are complete, the stream decides whether it takes more
    */
    checkWrite() {
        lock();
        on_exit lck.unlock();
        checkCancelledUnlocked();
        if (completed) {
            return;
        }
        if (completing) {
            throw "OUTPUT-STREAM-BUSY-ERROR", "cannot write to the output stream, as it is being closed";
        }
        if (write_error) {
            hash<ExceptionInfo> ex = getCauseUnlocked(write_error);
            throw ex.err, ex.desc, ex.arg;
        }
    }

    #! Records the error of a write
    /** @param ex the error; if the stream has refused another thread, the data stay as they are

        @return the exception to raise
    */
    hash<ExceptionInfo> failWrite(hash<ExceptionInfo> ex) {
        lock();
        on_exit lck.unlock();
        if (cancel_error) {
            return cancel_error;
        }
        if (completed || (thread_bound && ex.err == "STREAM-THREAD-ERROR")) {
            return ex;
        }
        write_error = write_error ?? ex;
        check = True;
        return getCauseUnlocked(write_error);
    }

    #! Takes over the number of running writes from a wrapper that has counted them itself
    /** The number of the wrapper is read and made negative in one step.  A write that began before is counted here from
        then on, and finds the negative number when it ends; one that begins later finds it at once.  This method has no
        effect if it was called before.  Only one wrapper ever counts itself: a copy never does

        @param own the number of the wrapper
    */
    takeWriters(reference<int> own) {
        lock();
        on_exit lck.unlock();
        if (own >= 0) {
            taken = (own -= Taken) + Taken;
            writers += taken;
        }
    }

    #! Ends a write that was taken over while it was running
    endTakenWrite() {
        lock();
        on_exit lck.unlock();
        --taken;
        --writers;
    }

    #! Ends a write that was taken over and has failed, and raises its error
    failTakenWrite(hash<ExceptionInfo> ex) {
        ex = failWrite(ex);
        endTakenWrite();
        throw ex.err, ex.desc, ex.arg;
    }

    #! Ends a write that was counted, if no data can be written; see @ref checkWrite()
    checkCountedWrite() {
        on_error --writers;
        checkWrite();
    }

    #! Ends a write that was counted and has failed, and raises its error
    failCountedWrite(hash<ExceptionInfo> ex) {
        ex = failWrite(ex);
        --writers;
        throw ex.err, ex.desc, ex.arg;
    }

    #! Must be called before the data are completed; if nothing is returned, @ref endClose() must follow
    /** @return the error of a write, if any: the data must not be completed

        @throw OUTPUT-STREAM-BUSY-ERROR data are being written or completed
        @throw OUTPUT-STREAM-CLOSED-ERROR the data are complete
    */
    *hash<ExceptionInfo> beginClose() {
        lock();
        on_exit lck.unlock();
        checkCancelledUnlocked();
        if (completed) {
            throw "OUTPUT-STREAM-CLOSED-ERROR", "the output stream has already been closed";
        }
        # before the writers are counted; see the description of the class
        check = True;
        if (completing || (writers && !interrupted)) {
            check = completing || write_error;
            throw "OUTPUT-STREAM-BUSY-ERROR", sprintf("cannot close the output stream, as it is being %s; call "
                "cancel() to give up the data", completing ? "closed already" : "written to");
        }
        if (write_error) {
            return getCauseUnlocked(write_error);
        }
        completing = True;
    }

    #! Ends the completion of the data
    /** @param ok whether the data are complete

        @return the reason to cancel the stream for, if it was cancelled in the meantime and the data are not complete
    */
    *hash<ExceptionInfo> endClose(bool ok) {
        lock();
        on_exit lck.unlock();
        completing = False;
        *hash<ExceptionInfo> rv = remove pending_error;
        if (ok) {
            completed = True;
            return;
        }
        cancel_error = rv;
        # a write can have failed meanwhile: one of the completion itself, or one that the stream did not refuse
        check = exists rv || exists write_error;
        return rv;
    }

    #! Records a cancellation
    /** @return @ref True if the stream must be cancelled; @ref False if the data were completed, if they are being
        completed or if it was cancelled before
    */
    bool beginCancel(hash<ExceptionInfo> ex) {
        lock();
        on_exit lck.unlock();
        if (completed || cancel_error) {
            return False;
        }
        if (completing) {
            pending_error = pending_error ?? ex;
            return False;
        }
        cancel_error = ex;
        check = True;
        return True;
    }

    #! Raises the reason of the cancellation or the error of the background transfer, if any
    checkResult() {
        lock();
        on_exit lck.unlock();
        # a cancellation that only says that the pipe was broken has the error of the transfer as its reason
        *hash<ExceptionInfo> ex = cancel_error.err == "BROKEN-PIPE-ERROR" ? getCauseUnlocked(cancel_error)
            : cancel_error ?? transfer_error;
        if (ex) {
            throw ex.err, ex.desc, ex.arg;
        }
    }

    #! Returns @ref True if the background transfer has caused the given error of a write
    bool isTransferError(hash<ExceptionInfo> ex) {
        lock();
        on_exit lck.unlock();
        return ex.err == "BROKEN-PIPE-ERROR" || ex.err == transfer_error.err;
    }

    #! Returns @ref True if the data were completed
    bool isCompleted() {
        lock();
        on_exit lck.unlock();
        return completed;
    }

    #! Returns @ref True if a write failed
    bool writeFailed() {
        lock();
        on_exit lck.unlock();
        return exists write_error;
    }

    #! Records the error of the background transfer
    setTransferError(hash<ExceptionInfo> ex) {
        lock();
        on_exit lck.unlock();
        transfer_error = ex;
    }

    #! Returns an error
    static hash<ExceptionInfo> getError(string err, string desc) {
        return <ExceptionInfo>{
            "type": "User",
            "err": err,
            "desc": desc,
        };
    }

    #! Acquires the lock
    /** This is no point at which a cancelled thread is stopped: the state must also be updated in such a thread, and
        closing a local file is no such point either
    */
    private:internal lock() {
        if (lck.trylock()) {
            defer_thread_cancel(\waitForLock());
        }
    }

    private:internal waitForLock() {
        lck.lock();
    }

    private:internal checkCancelledUnlocked() {
        if (cancel_error) {
            throw cancel_error.err, cancel_error.desc, cancel_error.arg;
        }
    }

    #! Returns the error of the background transfer in place of the error of a write that it has caused
    /** The pipe of a background transfer that has failed only reports that it is broken, or the error of the transfer
        without its argument
    */
    private:internal hash<ExceptionInfo> getCauseUnlocked(hash<ExceptionInfo> ex) {
        return transfer_error && (ex.err == "BROKEN-PIPE-ERROR" || ex.err == transfer_error.err) ? transfer_error : ex;
    }
}

#! Counts one wrapper object in the state of its stream
/** The destructor of a wrapper is not called if a copy() method of a derived class fails after the one of the wrapper
    has counted the copy.  This object is complete then, so it takes the copy out of the count when the members of the
    copy are released.
*/
class OutputStreamUser {
    private:internal {
        #! The state that has counted the wrapper; none after @ref end()
        *OutputStreamState state;
    }

    constructor(OutputStreamState state) {
        state.addWrapper();
        self.state = state;
    }

    copy() {
        throw "COPY-ERROR", "OutputStreamUser objects cannot be copied";
    }

    destructor() {
        # no write has been made with the copy.  If the original was deleted meanwhile, nothing is left that could drop
        # the stream: it is only released
        end(0);
    }

    #! Takes the wrapper out of the count, if this was not done before
    /** @param own see OutputStreamState::removeWrapper()

        @return @ref True if it was the last one and the stream was neither completed nor cancelled
    */
    bool end(int own) {
        *OutputStreamState st = remove state;
        return st ? st.removeWrapper(own) : False;
    }
}

#! An output stream that writes to a file location
/** Data written are complete only when @ref close() has been called.  If not all data can be written, for example
    because their source fails, call @ref cancel(): the receiver does not get the data written until then as complete.
    @code{.py}
OutputStreamWrapper os = FileLocationHandler::getOutputStreamForLocation(location);
{
    on_error {
        os.cancel($1);
    }
    while (*binary b = source.read(65536)) {
        os.write(b);
    }
    os.close();
}
# raises any error of the transfer
os.waitForIo();
    @endcode

    A stream that is destroyed without @ref close() is not complete for the receiver; see
    @ref filelocationhandler_cancel.

    A copy of the object writes to the same stream: it does not matter which of them is closed or cancelled, and the
    stream is only released when the last one is destroyed.

    @note @ref close() raises \c OUTPUT-STREAM-BUSY-ERROR and has no effect while data are written, by another thread or
    if the stream calls it, and so do @ref OutputStreamWrapper::write() "write()" and @ref close() while the stream is
    closed; the methods @ref cancel() and @ref reportError() can always be called
*/
public class OutputStreamWrapper inherits Qore::OutputStream {
    private:internal {
        #! The output stream object
        Qore::OutputStream stream;

        #! The synchronization WaitGroup
        Qore::Thread::WaitGroup cnt;

        #! The state shared with the copies and the background transfer, if any
        OutputStreamState state;

        #! Has counted this object in @ref state
        OutputStreamUser user;

        #! Whether writes go directly to the stream, for speed
        /** This is so as long as there is only this object, no write has failed and the stream was not cancelled, if
            the stream is thread-bound: it runs no code in %Qore and refuses each other thread, so no call of this object
            can run at the same time but a cancellation, which sets this member to @ref False
        */
        bool direct;

        #! The number of running writes that do not go directly to the stream; negative if @ref state counts them
        /** See OutputStreamState::takeWriters(): this must be called before anything else than a write changes the state
        */
        int writers = 0;

        #! Whether this object is a copy: it has never counted a write itself
        bool copied = False;
    }

    #! Creates the output stream wrapper object
    /** @note code that transfers the data in a background thread should use @ref startTransfer(): a thread that refers
        to the wrapper object, for example to call @ref setIoError(), keeps a stream alive that its user has dropped
        without @ref close()
    */
    constructor(Qore::OutputStream stream, Qore::Thread::WaitGroup cnt) {
        self.stream = stream;
        self.cnt = cnt;
        # these streams check the thread first, and no class can be derived from them
        direct = stream instanceof FileOutputStream || stream instanceof BinaryOutputStream
            || stream instanceof StringOutputStream;
        state = new OutputStreamState(direct);
        user = new OutputStreamUser(state);
    }

    #! Creates another object that writes to the same stream
    /** All objects share the state of the stream.  If one of them is deleted with \c delete while data are written with
        it, the others may not be able to complete the data: @ref close() raises \c STREAM-INTERRUPTED-ERROR then.  This
        is not noticed for a local file or a stream in memory: if such a write fails, it raises its error, but
        @ref close() of a copy succeeds
    */
    copy(OutputStreamWrapper old) {
        # an error or a cancellation of one object counts for all of them, and so does a write that is running
        old.takeWriters();
        direct = False;
        copied = True;
        writers = -OutputStreamState::Taken;
        # the count is given back also if a copy() method of a derived class fails
        user = new OutputStreamUser(state);
    }

    #! Releases the stream if there is no other copy of the object
    /** The state of the stream decides what the receiver gets, also if other code has closed it or still uses it: the
        reader of a @ref Qore::StreamPipe "StreamPipe" only gets an error if the stream is destroyed before it was
        closed
    */
    destructor() {
        if (user.end(copied ? 0 : writers)) {
            try {
                dropImpl();
            } catch (hash<ExceptionInfo> ex) {
                @debug("cannot drop the output stream: %s\n", get_ex_pos(ex));
            }
        }
    }

    #! Returns an output stream whose data are transferred by the given code in a background thread
    /** @param transfer the code that transfers the data; it gets the input stream that returns the data written.  The
        end of the input stream means that the data are complete.  If the output stream is cancelled, reading from the
        input stream raises an exception; the code must not complete the transfer then.  Any exception of the code is
        raised by @ref waitForIo()

        @return the output stream

        @since %FileLocationHandler 3.10
    */
    static OutputStreamWrapper startTransfer(code<nothing(Qore::InputStream)> transfer) {
        StreamPipe pipe(sync_close: False);
        WaitGroup wg();
        wg.add();
        OutputStreamWrapper rv(pipe.getOutputStream(), wg);
        # assigned before the thread is started: a method call in the background expression would be evaluated in the
        # new thread, which would then hold the pipe and with it the output stream
        PipeInputStream is = pipe.getInputStream();
        OutputStreamState st = rv.state;
        background OutputStreamWrapper::runTransfer(transfer, is, st, wg);
        return rv;
    }

    #! Transfers the data; refers neither to the output stream nor to its wrapper
    private:internal static runTransfer(code<nothing(Qore::InputStream)> transfer, PipeInputStream is,
            OutputStreamState st, WaitGroup wg) {
        # done() must be called after the error has been recorded, so that waitForIo() sees it
        on_exit wg.done();
        bool ok = False;
        on_exit if (!ok) {
            # the code has ended the thread
            OutputStreamWrapper::failTransfer(is, st, OutputStreamState::getError("STREAM-INTERRUPTED-ERROR",
                "the transfer of the data was interrupted"));
        }
        try {
            transfer(is);
        } catch (hash<ExceptionInfo> ex) {
            OutputStreamWrapper::failTransfer(is, st, ex);
        }
        ok = True;
    }

    #! Records the error of the transfer
    private:internal static failTransfer(PipeInputStream is, OutputStreamState st, hash<ExceptionInfo> ex) {
        st.setTransferError(ex);
        # a writer that waits for room in the pipe gets the error
        is.reportError(ex);
    }

    #! Records an exception raised by the background I/O operation.
    /** Called from the background thread in place of silently swallowing
        the exception.  Stored on the wrapper so waitForIo() can rethrow
        it; otherwise the caller sees only a stale read-back from the
        storage layer.

        @param ex the exception hash
    */
    setIoError(hash<ExceptionInfo> ex) {
        state.setTransferError(ex);
    }

    #! Returns the output stream
    Qore::OutputStream getStream() {
        return stream;
    }

    #! Wait for any background I/O to complete; rethrow any captured error
    /** If the background I/O operation raised an exception, waitForIo()
        rethrows it here so the caller sees the real failure instead of
        a stale read-back from the storage layer.

        After @ref cancel(), this method waits until the transfer has been given up and raises the reason given to
        @ref cancel(), or \c STREAM-CANCELLED-ERROR if none was given.

        @note call @ref close() or @ref cancel() before this method: it waits for the end of the data
    */
    waitForIo() {
        OutputStreamState st = state;
        cnt.wait();
        st.checkResult();
    }

    #! Completes the data, closes the output stream and releases all resources.
    /** Any methods called on a closed output stream will throw an exception.

        If the data are transferred in the background, call @ref waitForIo() to get the result: this method does not
        report an error of the transfer, neither one that is already known nor one that made a @ref write() fail before.

        @throw STREAM-CANCELLED-ERROR @ref cancel() was called before without a reason; with a reason, it is raised
        @throw OUTPUT-STREAM-CLOSED-ERROR the data were already completed, also by a copy of the object, and the
        underlying stream cannot be closed again
        @throw OUTPUT-STREAM-BUSY-ERROR the stream is being written to or closed, by another thread or because the
        stream itself calls this method; the call has no effect

        @warning This method always means that the data are complete, as the stream cannot know that their source has
        failed: if this method is called after an error of the source, for example in an \c on_exit statement, the
        receiver gets the partial data as a complete file.  Call @ref cancel() after such an error.

        @note If a @ref write() failed, the data are incomplete: this method then cancels the stream and raises the
        error of the first write that failed, unless the background transfer has caused it
    */
    close() {
        # the stream can destroy this object while it is closed: only local variables are used after that
        OutputStreamState st = state;
        Qore::OutputStream s = stream;
        # two calls are left out if they have no effect, as nothing but writes has happened; beginClose() checks everything
        # again with the lock held.  "check" is True from the first close(), cancel() or failed write on, also one of a
        # copy, and only becomes False again if a close() was refused or has failed: it is never False for complete data
        if (st.check && st.isCompleted()) {
            # the stream decides whether it can be closed again
            s.close();
            return;
        }
        # "direct" is True only if there was no copy, no cancel() and no failed write, as each of them calls
        # takeWriters(); no write was counted here then, so there is nothing to take over
        if (!direct) {
            takeWriters();
        }
        if (*hash<ExceptionInfo> ex = st.beginClose()) {
            cancel(ex);
            if (st.isTransferError(ex)) {
                # write() has raised it, and waitForIo() raises it
                return;
            }
            throw ex.err, ex.desc, ex.arg;
        }
        {
            bool ok = False;
            # also if the stream ends the thread
            on_exit {
                if (*hash<ExceptionInfo> reason = st.endClose(ok)) {
                    try {
                        defer_thread_cancel(sub () { callCancelImpl(reason); });
                    } catch (hash<ExceptionInfo> ex0) {
                        # this object was destroyed; the end of a pipe must not look like the end of the data
                        @debug("cannot cancel the output stream: %s\n", get_ex_pos(ex0));
                        OutputStreamWrapper::cancelPipe(s, reason);
                    }
                }
            }
            completeImpl();
            ok = True;
        }
    }

    #! Ends the stream without completing its data
    /** The receiver does not get the data written until then as complete; what it gets depends on the location: see
        @ref filelocationhandler_cancel.

        This method raises no exception, so that it never hides the error that it is called for, and it is also
        effective in a thread that has been cancelled.  It does not wait for a background transfer: call
        @ref waitForIo() to wait until the transfer has been given up.

        It has no effect if the data were completed with @ref close(), also by a copy of the object, or if the stream
        was cancelled before.  While @ref close() is completing the data, it only has an effect if they are not
        completed.

        @param ex the reason, normally the exception of the source of the data; @ref write(), @ref close() and
        @ref waitForIo() raise it after this call

        @since %FileLocationHandler 3.10
    */
    cancel(*hash<ExceptionInfo> ex) {
        defer_thread_cancel(sub () { cancelIntern(ex ?? OutputStreamWrapper::getCancelError()); });
    }

    #! Ends the stream without completing its data; the same as @ref cancel()
    /** @param exception_info the exception, must contain strings 'err' and 'desc'
    */
    reportError(hash<auto> exception_info) {
        hash<ExceptionInfo> ex = OutputStreamWrapper::getCancelError();
        ex.err = exception_info.err;
        ex.desc = exception_info.desc;
        ex.arg = exception_info.arg;
        cancel(ex);
    }

    #! Writes bytes to the output stream
    /**
        @param data the data to write

        @par Example:
        @code{.py}
        os.write(<0405>);
        @endcode

        @throw OUTPUT-STREAM-CLOSED-ERROR the data were already completed, also by a copy of the object, and the
        underlying stream takes no more
        @throw OUTPUT-STREAM-BUSY-ERROR the stream is being closed; the call has no effect

        @note after an exception, the data are incomplete, as a part of them can have been written: this method writes
        nothing more and raises the first exception again, and @ref close() does not complete the data; if it was caused
        by a background transfer that failed, it is the error of the transfer.  Only a call that a stream of a builtin
        class refuses because it belongs to another thread (\c STREAM-THREAD-ERROR) changes nothing: writing can go on
        in the thread of the stream
    */
    write(binary data) {
        # the data can be written in small parts: every statement counts, and every local variable, also in a branch that
        # is not executed
        if (!direct) {
            if (++writers < 0) {
                --writers;
                writeCounted(data, state);
                return;
            }
            try {
                stream.write(data);
            } catch (hash<ExceptionInfo> ex) {
                OutputStreamWrapper::failOwnWrite(self, ex);
            }
            # the stream has the data
            try {
                if (--writers < 0) {
                    state.endTakenWrite();
                }
            } catch (hash<ExceptionInfo> ex) {
                OutputStreamWrapper::failOwnEnd(self, ex);
            }
            return;
        }
        try {
            stream.write(data);
        } catch (hash<ExceptionInfo> ex) {
            OutputStreamWrapper::failDirectWrite(self, ex);
        }
    }

    #! Raises the error of a write that went directly to the stream
    /** @param os the object; none if it was destroyed while it was writing
        @param ex the error
    */
    private:internal static failDirectWrite(*OutputStreamWrapper os, hash<ExceptionInfo> ex) {
        if (os) {
            ex = os.state.failWrite(ex);
            os.takeWriters();
        }
        throw ex.err, ex.desc, ex.arg;
    }

    #! Raises the error of a write that was counted in @ref writers
    /** @param os the object; none if it was destroyed while it was writing: OutputStreamState::removeWrapper() has
        recorded that then
        @param ex the error
    */
    private:internal static failOwnWrite(*OutputStreamWrapper os, hash<ExceptionInfo> ex) {
        if (os) {
            # the write is counted there after that
            os.takeWriters();
            os.state.failTakenWrite(ex);
        }
        throw ex.err, ex.desc, ex.arg;
    }

    #! Raises an error of the end of a write that was successful; ignores that the object was destroyed meanwhile
    private:internal static failOwnEnd(*OutputStreamWrapper os, hash<ExceptionInfo> ex) {
        if (os) {
            throw ex.err, ex.desc, ex.arg;
        }
    }

    #! From now on, writes are counted in @ref state, also those that are running
    private:internal takeWriters() {
        direct = False;
        state.takeWriters(\writers);
    }

    #! Writes data and counts this in the state, as something else than writes has happened before
    /** @param data the data
        @param st the state: the stream can destroy this object while it writes
    */
    private:internal writeCounted(binary data, OutputStreamState st) {
        ++st.writers;
        if (st.check) {
            st.checkCountedWrite();
        }
        try {
            stream.write(data);
        } catch (hash<ExceptionInfo> ex) {
            st.failCountedWrite(ex);
        }
        --st.writers;
    }

    #! Redirects any method calls to the stream
    methodGate(string m) {
        call_object_method_args(stream, m, argv);
    }

    #! Completes the data; called by @ref close()
    /** The default implementation closes the underlying stream.  Reimplement this method instead of @ref close() in a
        class that needs another action to complete the data

        @note To write a last part of the data, write it to the stream that @ref getStream() returns: @ref write() raises
        \c OUTPUT-STREAM-BUSY-ERROR while the data are completed (a stream of a builtin class of which there is no copy
        takes it)

        @since %FileLocationHandler 3.10
    */
    private completeImpl() {
        stream.close();
    }

    #! Ends the underlying stream without completing its data
    /** The default implementation gives the reason to the reader of a @ref Qore::StreamPipe "StreamPipe"; other streams
        are only released.  Reimplement this method in a class whose stream has already stored data

        @param ex the reason

        @note exceptions are ignored

        @since %FileLocationHandler 3.10
    */
    private cancelImpl(hash<ExceptionInfo> ex) {
        OutputStreamWrapper::cancelPipe(stream, ex);
    }

    #! Called when the last wrapper of the stream is destroyed without @ref close() or @ref cancel()
    /** The default implementation has no effect, as other code can still use the stream.  Reimplement this method in a
        class whose stream has already stored data that must not stay

        @since %FileLocationHandler 3.10
    */
    private dropImpl() {
    }

    #! Returns @ref True if a write failed, also one of a copy of the object
    private bool writeFailed() {
        return state.writeFailed();
    }

    #! Returns @ref True if the data were completed with @ref close(), also by a copy of the object
    /** @since %FileLocationHandler 3.10
    */
    bool isCompleted() {
        return state.isCompleted();
    }

    #! Ends the underlying stream, unless the data were completed or it was cancelled before
    private:internal cancelIntern(hash<ExceptionInfo> ex) {
        takeWriters();
        if (state.beginCancel(ex)) {
            callCancelImpl(ex);
        }
    }

    #! Ends the underlying stream; no exception may hide the error that the stream is cancelled for
    private:internal callCancelImpl(hash<ExceptionInfo> ex) {
        try {
            cancelImpl(ex);
        } catch (hash<ExceptionInfo> ex0) {
            @debug("cannot cancel the output stream: %s\n", get_ex_pos(ex0));
        }
    }

    #! Gives the reason to the reader of a @ref Qore::StreamPipe "StreamPipe"; other streams are not changed
    private:internal static cancelPipe(Qore::OutputStream stream, hash<ExceptionInfo> ex) {
        if (stream instanceof PipeOutputStream) {
            cast<PipeOutputStream>(stream).reportError(ex);
        }
    }

    #! Returns the reason of a cancellation for which none was given
    private:internal static hash<ExceptionInfo> getCancelError(string desc = "the output stream was cancelled") {
        return <ExceptionInfo>{
            "type": "User",
            "err": "STREAM-CANCELLED-ERROR",
            "desc": desc,
        };
    }
}

#! An output destination for a write provider that opens it with the first record or explicit finish
/** The writer can emit a header during construction. Until open() the header stays in memory. Dropping
    the provider without starting or finishing output does not create, truncate or upload anything.

    The output is complete only after finish() or close(). If data cannot be written, the output is not complete:
    nothing more is written, and finish() raises the error of the write. A location is cancelled then; what it has if the
    object is destroyed before the output is complete is described in @ref filelocationhandler_cancel.

    The destination belongs to the code that creates the object, also when the object is lent to other code before the
    destination is opened:
    - the creator's access is checked at creation: a caller restricted from the file system or the network is refused,
      and so is a local file that the file-system policy in force does not allow, such as the policy of a
      @ref Qore::SandboxManager "SandboxManager" or the directory of
      @ref Qore::SandboxManager::callWithFilesystemRoot() "SandboxManager::callWithFilesystemRoot()"
    - the destination is opened with the creator's access: the policy of a sandbox that governs the creator applies
      then too; if no sandbox governs the creator, the policy and the parse options of the code that writes the first
      record do not apply
    - the destination is opened at creation if this is in a call that is confined to a directory, also by sandboxed
      code, as the confinement ends with that call: an unused provider makes or empties its file in this case; the same
      holds for a sandboxed creator with @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", for which it
      cannot be told whether a call is confined

    A symbolic link in the path that is changed between the creation and the opening is followed as it is at the
    opening.

    The object can be created, written and completed by different threads, but not by two of them at the same time.

    @note This class is for library code that implements write providers. Library code that uses a location or path that
    its caller gives checks it first, as for
    @ref FileLocationHandler::FileLocationHandler::getOutputStreamForLocation() "getOutputStreamForLocation()"

    @since FileLocationHandler 3.6
*/
public class ProviderOutputStream inherits Qore::OutputStream {
    private:internal {
        #! Opens the destination with the access of the creator
        *code opener;

        #! Runs the opener of a creator that is restricted by its parse options, but governed by no sandbox
        /** The code of such a creator cannot be registered as a system-policy call itself. This one is created when the
            module is loaded; it is only given openers of this class, and nothing outside this class can reach it. The
            restrictions that an opener has itself, such as the sandbox of its creator, still apply. If restricted code
            loads the module first, there is none: the policy of the code that writes the first record applies then
        */
        static *code system_call = ProviderOutputStream::createSystemCall();

        #! The open destination: an OutputStreamWrapper for a location, a File for a literal path
        *object output;

        #! The stream in output, if any; it is assigned to a thread only while the thread uses it
        *Qore::OutputStream stream;

        #! Whether the destination is a local file
        bool local = False;

        #! Whether the writer has been created, so that what it writes opens the destination
        bool started = False;

        #! Whether a sandbox governs the creator
        bool creator_sandboxed = SandboxManager::isSandboxed();

        #! Whether the creator is restricted from what an error can tell about the destination
        bool creator_restricted = SandboxManager::isCallerRestricted(DestinationDomains);

        #! What the writer has written before open()
        binary header = binary();

        #! Whether the destination is open and has the header
        bool opened = False;

        #! No more data can be written
        bool closed = False;

        #! The first error of a write or the error of the completion: the output is not complete
        *hash<ExceptionInfo> error;

        #! For open(), close() and finish(): two threads can write the first record at the same time
        Mutex lck();

        #! The functional domains of a destination
        const DestinationDomains = DOM_FILESYSTEM | DOM_NETWORK | DOM_EXTERNAL_INFO;
    }

    #! Checks a location and binds its handler, options and local path
    constructor(string location) {
        bindOpener(FileLocationHandler::prepareOutputStreamForLocation(location, \local));
    }

    #! Checks a literal file path, without interpreting a scheme, location options or environment variables
    constructor(string path, int flags, *int mode) {
        check_creator_file_access("the path of a write data provider");
        local = True;
        string abs = absolute_path(path) || !path ? path : getcwd2() + DirSep + path;
        check_output_file_policy(abs, flags);
        bindOpener(File sub () {
            return open_output_file(abs, path, File sub (string p) {
                File f();
                f.open2(p, flags, mode);
                return f;
            });
        });
    }

    #! Makes the code that opens the destination run with the access of the creator, or opens it now
    private:internal bindOpener(code c) {
        bool governed = True;
        bool bound = False;
        try {
            list<auto> policies = ProviderOutputStream::getPolicies();
            governed = policies ? True : False;
            bound = governed && ProviderOutputStream::areBound(policies);
        } catch (hash<ExceptionInfo> ex) {
            # sandboxed code with PO_NO_UNCONTROLLED_APIS: the policies cannot be read, so there can be a confinement
        }
        if (governed) {
            # the policy of a call that is confined to a directory ends with that call, and is not bound; the path that
            # was checked can lead elsewhere later, if a directory or link in it is exchanged
            if (!bound) {
                opener = c;
                open();
                return;
            }
            opener = SandboxManager::bindCall(c);
            return;
        }
        opener = ProviderOutputStream::createSystemPolicyCall(c);
        if (!opener) {
            opener = system_call ? auto sub () { return system_call(c); } : c;
        }
    }

    #! Creates the code of system_call
    private:internal static *code createSystemCall() {
        return ProviderOutputStream::createSystemPolicyCall(auto sub (code c) { return c(); });
    }

    #! Returns the code as a system-policy call, or nothing if the creator is restricted
    private:internal static *code createSystemPolicyCall(code c) {
        try {
            # called by name, so that any Program can load the module
            return call_static_method("SandboxManager", "createSystemPolicyCall", c);
        } catch (hash<ExceptionInfo> ex) {
            # the caller uses another way
        }
    }

    #! Returns the file-system and network policies that apply to the calling code; an access must be allowed by all
    private:internal static list<auto> getPolicies() {
        # called by name, so that any Program can load the module
        return call_static_method("SandboxManager", "getGoverningPolicies");
    }

    #! Returns @ref True if each of the policies that apply now still applies to a call that is bound now
    /** Each policy must have an equal one of its own among those that the bound call keeps. A confinement is never kept
        itself, so it only counts as kept if a sandbox with the same policy is; in case of doubt the result is
        @ref False, and the output is opened at once
    */
    private:internal static bool areBound(list<auto> policies) {
        # the system policy hides all policies but those that the bound call brings with it; called by name, so that any
        # Program can load the module
        list<auto> bound = call_static_method("SandboxManager", "callWithSystemPolicy",
            SandboxManager::bindCall(\ProviderOutputStream::getPolicies()));
        foreach auto policy in (policies) {
            bool found = False;
            for (int i = 0; i < bound.size(); ++i) {
                if (bound[i] == policy) {
                    splice bound, i, 1;
                    found = True;
                    break;
                }
            }
            if (!found) {
                return False;
            }
        }
        return True;
    }

    #! Opens the destination once and sends any header the writer prepared
    open() {
        if (opened && !closed && !error) {
            return;
        }
        lock();
        on_exit lck.unlock();
        openIntern();
    }

    #! Acquires the lock
    /** @throw OUTPUT-STREAM-BUSY-ERROR code of the output calls this object while the output is opened or completed
    */
    private:internal lock() {
        if (lck.lockOwner()) {
            throw "OUTPUT-STREAM-BUSY-ERROR", "the output is being opened or completed";
        }
        lck.lock();
    }

    #! Opens the destination with the lock held
    private:internal openIntern() {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        if (closed) {
            throw "STREAM-CLOSED", "the output stream is closed";
        }
        if (opened) {
            return;
        }
        object o;
        try {
            o = opener();
        } catch (hash<ExceptionInfo> ex) {
            if (isLent()) {
                throw ex.err, "the output cannot be opened; the reason is not given, as the destination belongs to the "
                    "code that created the data provider";
            }
            rethrow;
        }
        if (o instanceof OutputStreamWrapper) {
            stream = cast<OutputStreamWrapper>(o).getStream();
        }
        on_exit if (stream) {
            stream.unassignThread();
        }
        if (header.size()) {
            # the output is not used without its header
            bool ok = False;
            on_exit if (!ok && !error) {
                error = ProviderOutputStream::getInterruptedError();
            }
            try {
                ProviderOutputStream::writeTo(o, header);
            } catch (hash<ExceptionInfo> ex) {
                error = ex;
                rethrow;
            }
            ok = True;
        }
        output = o;
        header = binary();
        opened = True;
    }

    #! Returns @ref True if the calling code may not see the destination of the creator
    private:internal bool isLent() {
        return !creator_sandboxed && !creator_restricted
            && (SandboxManager::isSandboxed() || SandboxManager::isLentToRestricted(DestinationDomains));
    }

    #! From now on, writing data opens the destination
    /** Called when the writer has been created and has written its headers. A record that cannot be formatted does not
        open the destination, as nothing is written then
    */
    start() {
        started = True;
    }

    #! Returns @ref True if the destination has been opened, also if it is closed again
    bool isOpened() {
        return opened;
    }

    #! Writes bytes, keeping constructor output until start() or open()
    /** If data cannot be written, each further call raises the error again, and the output cannot be completed

        @throw STREAM-CLOSED the output is complete
        @throw OUTPUT-STREAM-BUSY-ERROR code of the output calls this method while the output is opened or completed;
        the call has no effect
    */
    write(binary data) {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        if (closed) {
            if (lck.lockOwner()) {
                throw "OUTPUT-STREAM-BUSY-ERROR", "cannot write to the output, as it is being completed";
            }
            throw "STREAM-CLOSED", "the output stream is closed";
        }
        if (!opened) {
            if (!started) {
                header += data;
                return;
            }
            open();
        }
        if (stream) {
            stream.reassignThread();
        }
        on_exit if (stream) {
            stream.unassignThread();
        }
        try {
            output.write(data);
        } catch (hash<ExceptionInfo> ex) {
            # a call of the output itself has no effect
            if (!error && ex.err != "OUTPUT-STREAM-BUSY-ERROR") {
                error = ex;
            }
            rethrow;
        }
    }

    #! Closes an open destination and waits for background output
    /** If this fails, or if data could not be written before, a location is cancelled, and each further call raises the
        error again

        @throw OUTPUT-STREAM-BUSY-ERROR code of the output calls this method while the output is written, opened or
        completed; the call has no effect
    */
    close() {
        try {
            lock();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                cancel(ex);
            }
            rethrow;
        }
        on_exit lck.unlock();
        closeIntern();
    }

    #! Closes the destination with the lock held
    private:internal closeIntern() {
        if (error) {
            giveUp(error);
            throw error.err, error.desc, error.arg;
        }
        if (closed) {
            return;
        }
        if (!opened) {
            closed = True;
            return;
        }
        # no effect if another thread writes
        if (stream) {
            stream.reassignThread();
        }
        closed = True;
        # the error is kept, so that a failed output does not look complete when the call is repeated
        bool ok = False;
        on_exit if (!ok && closed && !error) {
            # code of the output has ended the thread
            giveUp(ProviderOutputStream::getInterruptedError());
        }
        try {
            output.close();
            if (output instanceof OutputStreamWrapper) {
                output.waitForIo();
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OUTPUT-STREAM-BUSY-ERROR") {
                # code of the output calls this method while it writes: the running call decides about the data
                closed = False;
                rethrow;
            }
            giveUp(ex);
            rethrow;
        }
        ok = True;
    }

    #! Cancels a location whose output is not complete; has no effect if it was cancelled before
    private:internal giveUp(hash<ExceptionInfo> ex) {
        error = ex;
        if (!(output instanceof OutputStreamWrapper)) {
            return;
        }
        try {
            # a local file is closed
            stream.reassignThread();
        } catch (hash<ExceptionInfo> ex0) {
            # another thread uses it
        }
        cast<OutputStreamWrapper>(output).cancel(ex);
    }

    #! Cancels an open destination whose output is not complete
    /** Has no effect if the destination is not open, was already completed, or was already cancelled.  Runs the
        cancellation under @ref Qore::Thread::defer_thread_cancel() "defer_thread_cancel()" so a cancelled thread still
        cleans up an incomplete output.  If the reason (\a ex, or any prior write error if \a ex is omitted) is a
        \c BROKEN-PIPE-ERROR on a background transfer, calls @ref OutputStreamWrapper::waitForIo() "waitForIo()" after
        cancelling so the transfer error is raised instead and recorded on this stream.

        @param ex the error that caused the cancellation, if any

        @since %FileLocationHandler 3.28
    */
    cancel(*hash<ExceptionInfo> ex) {
        bool broken_pipe = False;
        *OutputStreamWrapper wrapper;
        defer_thread_cancel(sub () {
            lock();
            on_exit lck.unlock();
            if (closed || !opened) {
                return;
            }
            closed = True;
            hash<ExceptionInfo> reason = ex ?? error ?? ProviderOutputStream::getInterruptedError();
            giveUp(reason);
            if (reason.err == "BROKEN-PIPE-ERROR" && output instanceof OutputStreamWrapper) {
                broken_pipe = True;
                wrapper = cast<OutputStreamWrapper>(output);
            }
        });
        if (broken_pipe && wrapper) {
            on_error error = $1;
            wrapper.waitForIo();
        }
    }

    #! Completes even an empty output
    /** If this fails, or if data could not be written before, a location is cancelled, and each further call raises the
        error again. The call has no effect if the output is complete

        @param more if @ref True, a local file stays open until the object is destroyed, so that more records can be
        written; the data written before are in the file

        @throw OUTPUT-STREAM-BUSY-ERROR code of the output calls this method while the output is written, opened or
        completed; the call has no effect
    */
    finish(bool more = False) {
        try {
            lock();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                cancel(ex);
            }
            rethrow;
        }
        on_exit lck.unlock();
        if (!error) {
            if (closed) {
                return;
            }
            openIntern();
        }
        if (error || !more || !local) {
            closeIntern();
        }
    }

    #! Writes all data to an output stream, closes it and waits until background output is complete
    /** If the write or the completion fails, the stream is cancelled, so that the receiver does not take a part of the
        data as complete; see @ref filelocationhandler_cancel.

        @param os the output stream; it must not be used after this call
        @param data the data
        @param completed called when the stream is closed, before the end of background output is waited for: the receiver
        has the complete data then, also if this method raises an error of the background output, such as the answer of a
        server
    */
    static writeAll(OutputStreamWrapper os, binary data, *code completed) {
        ProviderOutputStream::writeTo(os, data);
        {
            bool closed = False;
            # also if code of the output ends the thread
            on_exit if (!closed) {
                os.cancel();
            }
            on_error {
                closed = True;
                os.cancel($1);
            }
            os.close();
            closed = True;
        }
        if (completed) {
            completed();
        }
        os.waitForIo();
    }

    #! Writes data; if this fails, a location is cancelled
    private:internal static writeTo(object o, binary data) {
        if (!(o instanceof OutputStreamWrapper)) {
            o.write(data);
            return;
        }
        OutputStreamWrapper os = cast<OutputStreamWrapper>(o);
        bool ok = False;
        on_exit if (!ok) {
            os.cancel(ProviderOutputStream::getInterruptedError());
        }
        try {
            os.write(data);
        } catch (hash<ExceptionInfo> ex) {
            ok = True;
            os.cancel(ex);
            if (ex.err == "BROKEN-PIPE-ERROR") {
                # raises the error of the transfer, which may not have been known yet
                os.waitForIo();
            }
            rethrow;
        }
        ok = True;
    }

    #! The error of an output if the thread ended in it
    private:internal static hash<ExceptionInfo> getInterruptedError() {
        return StreamInterruptedError;
    }
}

#! The error of an output if the thread ended in it
const StreamInterruptedError = <ExceptionInfo>{
    "err": "STREAM-INTERRUPTED-ERROR",
    "desc": "the output was interrupted and is not complete",
};

#! Refuses a local output file that the file-system policy in force for the calling code does not allow
/** @param path the path that is opened later
    @param flags the flags that it is opened with
*/
sub check_output_file_policy(string path, int flags = O_CREAT) {
    int access = QSEC_WRITE | ((flags & O_CREAT) ? QSEC_CREATE : 0);
    if (path && !SandboxManager::isFilesystemAccessAllowed(path, access)) {
        throw "FILESYSTEM-ACCESS-DENIED", "access to the output file is denied by the file-system policy of the code "
            "that creates the output";
    }
}

#! Opens a local output file; an error gives the path as it was given, not with the current directory
auto sub open_output_file(string path, string given, code c) {
    try {
        return c(path);
    } catch (hash<ExceptionInfo> ex) {
        if (path != given && ex.desc.typeCode() == NT_STRING) {
            rethrow ex.err, replace(ex.desc, path, given), ex.arg;
        }
        rethrow;
    }
}
}
