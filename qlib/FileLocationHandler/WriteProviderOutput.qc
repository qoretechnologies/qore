# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file WriteProviderOutput.qc output helper for whole-document write data providers

/*  WriteProviderOutput.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Mutable write-tracking state held by @ref WriteProviderOutput
/** Held as a separate object so @ref WriteProviderOutput::runWrite() can keep a local reference if stream or callback
    code deletes the owning @ref WriteProviderOutput during a write.
*/
class WriteProviderOutputState {
    public {
        #! Monotonic count of created records (pending count is @ref created_seq - @ref cleared_seq)
        int created_seq = 0;

        #! High-water mark of @ref created_seq written, reported by exception, or cleared via setDone()
        int cleared_seq = 0;

        #! Number of in-flight writes (prevents an inner write from clearing @ref error during an outer write)
        int active_writes = 0;

        #! The error of write(), writeData(), or writeStream(), if it failed or was interrupted
        *hash<ExceptionInfo> error;
    }
}

#! Manages the output destination and pending-record tracking of a write data provider that writes its data as a whole
/** A write data provider that buffers records in memory and writes the complete document on @c commit() or
    @c finishCreate() can delegate output preparation, sandbox/URL-mode binding, writing, error retention, and
    lost-record checks to this class.

    The output is a location, a @ref Qore::OutputStream "OutputStream", or neither (when the provider only returns data
    via @c getData() or @c finishCreate()).

    Two modes are supported:
    - **Single-use mode** (@c repeatable = @ref False, the default): wraps a location in
      @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream" so that the creator's access policy and
      working directory are bound at construction (and a confined local file is opened immediately), and @ref write()
      consumes the destination once, opening it before the caller serializes its data and cancelling it on error or
      thread termination.
    - **Repeatable mode** (@c repeatable = @ref True, or created with @ref forDeferred()): prepares a location with
      @ref FileLocationHandler::FileLocationHandler::prepareOutputStreamForLocation()
      "FileLocationHandler::prepareOutputStreamForLocation()" and records the creator's @ref url_parse_modes
      "URL parse mode" as a floor, so @ref writeData() can write complete binary payloads to a location repeatedly and
      @ref writeStream() can write to a caller-supplied stream.  For a path changed by a derived class or restored by
      deserialization, only the creator's URL parse mode is kept as a floor; the location is opened with the access
      policy of the code that writes.

    When writing to a local file location fails or is interrupted, cancellation removes the incomplete file; an
    existing file at the path is emptied when the location is opened and is gone after a failed write (it is not
    restored).

    @par Example: Single-use streaming writer
    @code{.py}
WriteProviderOutput output(path);
output.recordCreated();
output.write(sub (Qore::OutputStream os) {
    os.write(serialize_document());
});
    @endcode

    @par Example: Repeatable whole-buffer writer
    @code{.py}
WriteProviderOutput output(path, NOTHING, True);
output.recordCreated();
output.writeData(binary("[]"), path);
    @endcode

    @note This class is for library code that implements write data providers. Library code that accepts a location
    from its caller checks it first, as for
    @ref FileLocationHandler::FileLocationHandler::getOutputStreamForLocation() "getOutputStreamForLocation()".

    @since %FileLocationHandler 3.28
*/
public final class WriteProviderOutput {
    private:internal {
        #! Serializes single-use location claim in @ref write()
        Mutex lck();

        #! Single-use deferred output stream for a location (when repeatable is False)
        *ProviderOutputStream location;

        #! Repeatable opener for a prepared location (when repeatable is True)
        *code<OutputStreamWrapper()> opener;

        #! The location string that @ref opener was prepared for
        *string prepared_path;

        #! The URL parse mode of the code that created (or deserialized) this output
        UrlParseMode creator_url_mode = get_url_parse_mode();

        #! Caller-provided output stream, if any
        *Qore::OutputStream stream;

        #! Whether the output can be written repeatedly via @ref writeData() / @ref writeStream()
        bool repeatable = False;

        #! Whether a single-use location has already been consumed by @ref write()
        bool consumed = False;

        #! Whether there is a location or a stream
        bool has_output = False;

        #! Mutable write-tracking state (counts, active write depth, and retained error)
        WriteProviderOutputState state();

        #! The number of exceptions that were active when this output was created and still are
        /** They do not lead to its destruction: it is created and destroyed while they unwind, for example in an
            \c on_error statement.
        */
        int exception_count = active_exception_count();

        #! The thread that created this output; @ref exception_count applies only to it
        int exception_tid = gettid();
    }

    #! Creates the output helper
    /** @param path the output location, if any; checked with the access policy of the calling code
        @param stream the caller-provided output stream, if any
        @param repeatable if @ref False (default), wraps \a path in a single-use
        @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream" for @ref write(); if @ref True, prepares
        a repeatable opener with
        @ref FileLocationHandler::FileLocationHandler::prepareOutputStreamForLocation()
        "prepareOutputStreamForLocation()" for @ref writeData() / @ref writeStream()

        @throw WRITE-PROVIDER-OUTPUT-ERROR both \a path and \a stream were given
        @throw FILESYSTEM-ACCESS-DENIED the file-system policy in force does not allow a local file location
        @throw PERMISSION-DENIED the parse options in force do not allow the location's functional domain
        @throw LOCATION-ERROR \a path has an unknown scheme or cannot be used as a location
    */
    constructor(*string path, *Qore::OutputStream stream, bool repeatable = False) {
        if (exists path && exists stream) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "cannot provide both a path and an output stream";
        }
        if (exists path) {
            if (repeatable) {
                bool local = False;
                opener = FileLocationHandler::prepareOutputStreamForLocation(path, \local);
                prepared_path = path;
            } else {
                location = new ProviderOutputStream(path);
            }
        }
        self.repeatable = repeatable;
        self.stream = stream;
        has_output = boolean(location || opener || stream);
    }

    #! Creates a repeatable output helper for a deserialized provider without re-running location preparation
    /** The returned helper has no prepared opener and captures the calling code's @ref url_parse_modes
        "URL parse mode" as its floor: @ref writeData() opens the supplied path with the writing code's access policy
        and at least that URL parse mode.

        @param has_location @ref True if the deserialized provider has a configured output path
        @param stream caller-provided output stream, if any

        @return a new @ref WriteProviderOutput instance with zero pending records

        @throw WRITE-PROVIDER-OUTPUT-ERROR both \a has_location and \a stream were given

        @since %FileLocationHandler 3.28
    */
    static WriteProviderOutput forDeferred(bool has_location, *Qore::OutputStream stream) {
        if (has_location && exists stream) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "cannot provide both a location and an output stream";
        }
        WriteProviderOutput rv();
        rv.repeatable = True;
        rv.stream = stream;
        rv.has_output = has_location || exists stream;
        return rv;
    }

    #! Copies a repeatable output helper with fresh pending-record and exception state
    /** @throw COPY-ERROR the source helper is bound to a single-use
        @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream"
    */
    copy(WriteProviderOutput old) {
        if (old.location || (!old.repeatable && old.has_output && !old.stream)) {
            throw "COPY-ERROR", "cannot copy a WriteProviderOutput bound to a single-use ProviderOutputStream";
        }
        state = new WriteProviderOutputState();
        exception_count = active_exception_count();
        exception_tid = gettid();
    }

    #! Returns @ref True if there is a configured location or stream
    bool hasOutput() {
        return has_output;
    }

    #! Records that a record was created and not yet written, returned, or discarded
    recordCreated() {
        if (exception_count) {
            updateExceptionCount();
        }
        ++state.created_seq;
    }

    #! Marks all records created until now as returned or given up and clears any retained write error
    setDone() {
        state.cleared_seq = state.created_seq;
        remove state.error;
    }

    #! Re-raises the error of @ref write(), @ref writeData(), or @ref writeStream() if it failed
    /** Ensures that a subsequent call after a failed or interrupted write does not appear to succeed when buffered
        data are lost.
    */
    checkWritten() {
        if (state.error) {
            throw state.error.err, state.error.desc, state.error.arg;
        }
    }

    #! Writes the complete document to a single-use location or stream using a streaming callback
    /** All errors of the output are raised, including errors of a background transfer.  If writing to a location
        fails or the thread exits during the write, the location is cancelled so the receiver does not treat partial
        data as complete (see @ref filelocationhandler_cancel; cancelling a local file removes the incomplete file
        without restoring any older file), and the error is retained so @ref checkWritten() and any subsequent
        @ref write() call re-raise it.

        The prepared @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream" is consumed on the first
        call and opened before \a write_to is invoked so open failures are reported before serialization begins.
        Calling this method a second time on a single-use location after a successful write raises
        \c WRITE-PROVIDER-OUTPUT-ERROR so subsequent records are not silently lost.

        @param write_to callback invoked with the target @ref Qore::OutputStream "OutputStream" to write the document;
        the callback must not close the stream (closing and background I/O completion are managed by this method)

        @throw WRITE-PROVIDER-OUTPUT-ERROR called on a repeatable helper (use @ref writeData() or @ref writeStream()
        instead), or called more than once on a single-use location after a successful write
    */
    write(code<nothing (Qore::OutputStream)> write_to) {
        updateExceptionCount();
        if (repeatable) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "write() is for single-use outputs; use writeData() or "
                "writeStream() for repeatable outputs";
        }
        if (state.error) {
            checkWritten();
        }
        *ProviderOutputStream os;
        *Qore::OutputStream target_stream = stream;
        bool had_output = has_output;
        if (had_output && !target_stream) {
            AutoLock al(lck);
            if (state.error) {
                checkWritten();
            }
            if (consumed || !location) {
                throw "WRITE-PROVIDER-OUTPUT-ERROR", "single-use output location has already been written";
            }
            consumed = True;
            os = remove location;
        } else if (consumed) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "single-use output location has already been written";
        }
        runWrite(sub () {
            if (os) {
                bool done = False;
                on_exit if (!done) {
                    os.cancel(StreamInterruptedError);
                }
                try {
                    # a location that cannot be opened is reported before the data are made
                    os.open();
                    write_to(os);
                    os.finish();
                    done = True;
                } catch (hash<ExceptionInfo> ex) {
                    done = True;
                    try {
                        os.cancel(ex);
                    } catch (hash<ExceptionInfo> cex) {
                        if (ex.err == "BROKEN-PIPE-ERROR" && cex.err != "OUTPUT-STREAM-BUSY-ERROR") {
                            rethrow;
                        }
                    }
                    rethrow;
                }
            } else if (target_stream) {
                write_to(target_stream);
            } else if (had_output) {
                throw "WRITE-PROVIDER-OUTPUT-ERROR", "single-use output location has already been written";
            }
        });
    }

    #! Writes complete binary data to a repeatable location
    /** If \a path matches the location prepared at construction, the prepared opener is used; otherwise the location
        is opened with the writing code's access policy and at least the creator's @ref url_parse_modes
        "URL parse mode" (covering deserialized providers and derived classes that updated their path).

        Delegates to @ref FileLocationHandler::ProviderOutputStream::writeAll() "ProviderOutputStream::writeAll()" so
        partial uploads are cancelled on failure (removing an incomplete local file without restoring any older file)
        and background transfer errors are raised.

        @param data the complete binary document to write
        @param path the active location string to write to
        @param completed optional callback invoked after the location stream is closed and before waiting for
        background I/O completion

        @throw WRITE-PROVIDER-OUTPUT-ERROR called on a single-use helper (use @ref write() instead, or construct with
        \a repeatable = @ref True)
    */
    writeData(binary data, string path, *code completed) {
        updateExceptionCount();
        if (!repeatable) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "writeData() requires a repeatable WriteProviderOutput; use write() "
                "or construct with repeatable = True";
        }
        runWrite(sub () {
            OutputStreamWrapper os = (exists prepared_path && prepared_path == path && opener)
                ? opener()
                : openChangedPath(path);
            ProviderOutputStream::writeAll(os, data, completed);
        });
    }

    #! Writes complete binary data to a caller-supplied output stream
    /** The caller owns \a target: if writing fails, \a target is not cancelled here (a thread-bound
        @ref FileLocationHandler::OutputStreamWrapper "OutputStreamWrapper" that refuses a foreign thread with
        \c STREAM-THREAD-ERROR remains usable by its owning thread, and a real write error on an
        @ref FileLocationHandler::OutputStreamWrapper "OutputStreamWrapper" is recorded by the wrapper so closing it
        cancels it).  If \a close_stream is @ref True and closing an
        @ref FileLocationHandler::OutputStreamWrapper "OutputStreamWrapper" fails, the wrapper is cancelled so another
        call cannot append data and complete both.

        @param target the output stream to write to
        @param data the complete binary document to write
        @param close_stream if @ref True, closes \a target after writing and, for an
        @ref FileLocationHandler::OutputStreamWrapper "OutputStreamWrapper", cancels it if closing fails and calls
        @ref FileLocationHandler::OutputStreamWrapper::waitForIo() "waitForIo()"
    */
    writeStream(Qore::OutputStream target, binary data, bool close_stream = False) {
        updateExceptionCount();
        if (!repeatable && state.error) {
            checkWritten();
        }
        runWrite(sub () {
            # keep a local reference: code of the stream can delete the owning provider
            Qore::OutputStream s = target;
            s.write(data);
            if (close_stream) {
                if (s instanceof OutputStreamWrapper) {
                    OutputStreamWrapper wrapper = cast<OutputStreamWrapper>(s);
                    {
                        # another call must not add the data again and complete both
                        on_error {
                            wrapper.cancel($1);
                        }
                        wrapper.close();
                    }
                    # raises the error of a transfer in the background
                    wrapper.waitForIo();
                } else {
                    s.close();
                }
            }
        });
    }

    #! Raises an exception if there is an output and created records were not written, returned, or discarded
    /** Intended to be called from the owning provider's destructor.  An exception that ends the scope of the provider
        is allowed to propagate alone without being shadowed by a lost-records error.

        @param err the exception error code to throw
        @param name the provider name or location for the error description (any password is masked with
        @ref Qore::get_masked_url() "get_masked_url()")
        @param lost_count optional caller-computed lost-record count (defaults to the internal pending count tracked
        by @ref recordCreated() / @ref setDone()); useful for providers that maintain an exact snapshot count across
        concurrent calls
    */
    checkLost(string err, string name, *int lost_count) {
        int lost = exists lost_count ? lost_count : (state.created_seq - state.cleared_seq);
        if (lost <= 0 || !has_output
            || active_exception_count() > (gettid() == exception_tid ? exception_count : 0)) {
            return;
        }
        throw err, sprintf("%d record%s created with data provider %y %s lost: the provider was destroyed without a "
            "call to commit() or finishCreate() after the last record was created; call rollback() to discard records",
            lost, lost == 1 ? "" : "s", get_masked_url(name), lost == 1 ? "is" : "are");
    }

    #! Forgets exceptions that were active when this output was created and have been handled since
    /** Providers that compute their own lost-record count rather than calling @ref recordCreated() can call this
        method when records are created or committed so an already-handled outer exception does not hide a later
        exception during unwinding.

        @return the remaining active-exception baseline count (0 once no creation-time exceptions remain active)
    */
    int updateExceptionCount() {
        if (exception_count && gettid() == exception_tid) {
            exception_count = min(exception_count, active_exception_count());
        }
        return exception_count;
    }

    #! Runs a write action under one shared completion/interruption guard; keeps pending records on thread_exit
    private:internal runWrite(code<nothing ()> action) {
        # keep a local reference: code of the stream or the callback can delete this helper during the write
        WriteProviderOutputState st = state;
        int snapshot = st.created_seq;
        if (!st.active_writes) {
            remove st.error;
        }
        ++st.active_writes;
        bool ended = False;
        on_exit {
            --st.active_writes;
            if (!ended) {
                st.error = StreamInterruptedError;
            }
        }
        on_error {
            ended = True;
            # an error of the output is raised here, so that the destructor does not report the records again
            if (snapshot > st.cleared_seq) {
                st.cleared_seq = snapshot;
            }
            st.error = $1;
        }
        action();
        ended = True;
        if (snapshot > st.cleared_seq) {
            st.cleared_seq = snapshot;
        }
        if (st.active_writes == 1) {
            remove st.error;
        }
    }

    #! Opens a location without a prepared opener, applying the creator's URL parse mode as a floor
    private:internal OutputStreamWrapper openChangedPath(string loc) {
        return call_with_url_parse_mode_floor(creator_url_mode, OutputStreamWrapper sub () {
            return FileLocationHandler::getOutputStreamForLocation(loc);
        });
    }
}
}
