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
#! Manages the output destination and pending-record tracking of a write data provider that writes its data as a whole
/** A write data provider that buffers records in memory and writes the complete document on @c commit() or
    @c finishCreate() can delegate output preparation, sandbox/URL-mode binding, writing, error retention, and
    lost-record checks to this class.

    The output is a location, a @ref Qore::OutputStream "OutputStream", or neither (when the provider only returns data
    via @c getData() or @c finishCreate()).

    Two location modes are supported:
    - **Single-use mode** (@c repeatable = @ref False, the default): wraps a location in
      @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream" so that the creator's access policy and
      working directory are bound at construction (and a confined local file is opened immediately), and @ref write()
      consumes the destination once, opening it before the caller serializes its data and cancelling it on error.
    - **Repeatable mode** (@c repeatable = @ref True): prepares a location with
      @ref FileLocationHandler::FileLocationHandler::prepareOutputStreamForLocation()
      "FileLocationHandler::prepareOutputStreamForLocation()" and records the creator's @ref url_parse_modes
      "URL parse mode" as a floor, so @ref writeData() can write complete binary payloads repeatedly (and open an
      updated location if a derived class changed the path or after deserialization via @ref forDeferred()).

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

        #! Whether the output location can be written repeatedly
        bool repeatable = False;

        #! Whether there is a location or a stream
        bool has_output = False;

        #! The number of records that were neither written, returned nor given up
        int pending = 0;

        #! The error of @ref write(), if it failed
        *hash<ExceptionInfo> error;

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
        @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream"; if @ref True, prepares a repeatable
        opener with @ref FileLocationHandler::FileLocationHandler::prepareOutputStreamForLocation()
        "prepareOutputStreamForLocation()"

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
    /** The returned helper has no prepared opener: @ref writeData() opens the supplied path with \a url_mode as the
        @ref url_parse_modes "URL parse mode" floor.

        @param has_location @ref True if the deserialized provider has a configured output path
        @param stream caller-provided output stream, if any
        @param url_mode the @ref url_parse_modes "URL parse mode" floor to apply when opening a location

        @return a new @ref WriteProviderOutput instance with zero pending records

        @throw WRITE-PROVIDER-OUTPUT-ERROR both \a has_location and \a stream were given

        @since %FileLocationHandler 3.28
    */
    static WriteProviderOutput forDeferred(bool has_location = True, *Qore::OutputStream stream,
            UrlParseMode url_mode = get_url_parse_mode()) {
        if (has_location && exists stream) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "cannot provide both a location and an output stream";
        }
        WriteProviderOutput rv();
        rv.repeatable = True;
        rv.stream = stream;
        rv.has_output = has_location || exists stream;
        rv.creator_url_mode = url_mode;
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
        pending = 0;
        remove error;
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
        ++pending;
    }

    #! Marks all records created until now as returned or given up and clears any retained write error
    setDone() {
        pending = 0;
        remove error;
    }

    #! Re-raises the error of @ref write() if it failed
    /** Ensures that a subsequent call after a failed write does not appear to succeed when buffered data are lost.
    */
    checkWritten() {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
    }

    #! Writes the complete document to the configured location or stream using a streaming callback
    /** All errors of the output are raised, including errors of a background transfer.  If writing to a location
        fails, the location is cancelled so the receiver does not treat partial data as complete (see
        @ref filelocationhandler_cancel).

        In single-use mode, the prepared @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream" is
        consumed on the first call and opened before \a write_to is invoked so open failures are reported before
        serialization begins.  If a single-use write previously failed, calling this method again re-raises the retained
        error.

        @param write_to callback invoked with the target @ref Qore::OutputStream "OutputStream" to write the document;
        the callback must not close the stream (closing and background I/O completion are managed by this method)

        @throw WRITE-PROVIDER-OUTPUT-ERROR called on a deferred helper created by @ref forDeferred() that has no
        prepared opener (use @ref writeData() with the current path instead)
    */
    write(code<nothing (Qore::OutputStream)> write_to) {
        updateExceptionCount();
        if (repeatable && has_output && !opener && !stream) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "deferred output has no prepared opener; pass the current path to "
                "writeData()";
        }
        if (!repeatable && error) {
            checkWritten();
        }
        # an error of the output is raised here, so that the destructor does not report the records again
        pending = 0;
        remove error;
        on_error {
            error = $1;
        }
        if (location) {
            ProviderOutputStream os = remove location;
            # a location that cannot be opened is reported before the data are made
            os.open();
            bool finished = False;
            bool cancelled = False;
            on_exit if (!finished && !cancelled) {
                os.cancel();
            }
            try {
                write_to(os);
                os.finish();
                finished = True;
            } catch (hash<ExceptionInfo> ex) {
                cancelled = True;
                os.cancel(ex);
                rethrow;
            }
        } else if (opener) {
            OutputStreamWrapper os = opener();
            {
                bool closed = False;
                bool cancelled = False;
                on_exit if (!closed && !cancelled) {
                    os.cancel(<ExceptionInfo>{
                        "err": "STREAM-INTERRUPTED-ERROR",
                        "desc": "the output was interrupted and is not complete",
                    });
                }
                try {
                    write_to(os);
                    os.close();
                    closed = True;
                } catch (hash<ExceptionInfo> ex) {
                    cancelled = True;
                    os.cancel(ex);
                    if (ex.err == "BROKEN-PIPE-ERROR") {
                        # raises the error of the transfer, which may not have been known yet
                        os.waitForIo();
                    }
                    rethrow;
                }
            }
            os.waitForIo();
        } else if (stream) {
            write_to(stream);
        }
    }

    #! Writes complete binary data to a repeatable location or direct stream
    /** If \a current_path matches the location prepared at construction, the prepared opener is used; otherwise the
        location is opened with the creator's @ref url_parse_modes "URL parse mode" as a floor (covering deserialized
        providers and derived classes that updated their path).

        When writing to a location, delegates to
        @ref FileLocationHandler::ProviderOutputStream::writeAll() "ProviderOutputStream::writeAll()" so partial
        uploads are cancelled on failure and background transfer errors are raised.

        @param data the complete binary document to write
        @param current_path the active location string, if any (defaults to the prepared path when omitted)
        @param completed optional callback invoked after the location stream is closed and before waiting for
        background I/O completion (or after writing to a direct stream)
        @param close_stream if @ref True and writing to a direct @ref Qore::OutputStream "OutputStream", closes the
        stream (cancelling and waiting for I/O if it is an @ref FileLocationHandler::OutputStreamWrapper
        "OutputStreamWrapper")

        @throw WRITE-PROVIDER-OUTPUT-ERROR called on a single-use location helper, with \a current_path on a
        single-use helper, or on a deferred location helper without \a current_path
    */
    writeData(binary data, *string current_path, *code completed, bool close_stream = False) {
        updateExceptionCount();
        if (!repeatable && (location || exists current_path || (has_output && !stream))) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "writeData() cannot be used with a single-use location; use write() "
                "or construct WriteProviderOutput with repeatable = True";
        }
        *string target_path = exists current_path ? current_path : prepared_path;
        if (has_output && !exists target_path && !stream) {
            throw "WRITE-PROVIDER-OUTPUT-ERROR", "deferred output has no prepared path; pass current_path to "
                "writeData()";
        }
        if (!repeatable && error) {
            checkWritten();
        }
        pending = 0;
        remove error;
        on_error {
            error = $1;
        }
        if (exists target_path) {
            OutputStreamWrapper os = (exists prepared_path && prepared_path == target_path && opener)
                ? opener()
                : openChangedPath(target_path);
            ProviderOutputStream::writeAll(os, data, completed);
        } else if (stream) {
            writeStreamIntern(stream, data, close_stream);
            if (completed) {
                completed();
            }
        }
    }

    #! Writes complete binary data to a caller-supplied output stream
    /** @param target the output stream to write to
        @param data the complete binary document to write
        @param close_stream if @ref True, closes \a target after writing; if \a target is an
        @ref FileLocationHandler::OutputStreamWrapper "OutputStreamWrapper", cancels it if closing fails and calls
        @ref FileLocationHandler::OutputStreamWrapper::waitForIo() "waitForIo()"
    */
    writeStream(Qore::OutputStream target, binary data, bool close_stream = False) {
        updateExceptionCount();
        if (!repeatable && error) {
            checkWritten();
        }
        pending = 0;
        remove error;
        on_error {
            error = $1;
        }
        writeStreamIntern(target, data, close_stream);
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
        int lost = exists lost_count ? lost_count : pending;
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
    */
    updateExceptionCount() {
        if (exception_count && gettid() == exception_tid) {
            exception_count = min(exception_count, active_exception_count());
        }
    }

    #! Writes binary data to \a target and optionally closes it
    private:internal writeStreamIntern(Qore::OutputStream target, binary data, bool close_stream) {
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
    }

    #! Opens a location without a prepared opener, applying the creator's URL parse mode as a floor
    private:internal OutputStreamWrapper openChangedPath(string loc) {
        return call_with_url_parse_mode_floor(creator_url_mode, OutputStreamWrapper sub () {
            return FileLocationHandler::getOutputStreamForLocation(loc);
        });
    }
}
}
