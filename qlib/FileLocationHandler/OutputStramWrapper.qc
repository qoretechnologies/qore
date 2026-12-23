# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file OutputStreamWrapper.qc module for returning file data from a URL-like location string

/*  FileLocationHandler Copyright 2021 - 2024 Qore Technologies, s.r.o.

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
#! The abstract file location handler class
public class OutputStreamWrapper inherits Qore::OutputStream {
    public {
    }

    private:internal {
        #! The output stream object
        Qore::OutputStream stream;

        #! The synchronization WaitGroup
        Qore::Thread::WaitGroup cnt;

        #! Exception captured from the background I/O operation, if any
        *hash<ExceptionInfo> io_error;
    }

    #! Creates the output stream wrapper object
    constructor(Qore::OutputStream stream, Qore::Thread::WaitGroup cnt) {
        self.stream = stream;
        self.cnt = cnt;
    }

    #! Records an exception raised by the background I/O operation.
    /** Called from the background thread in place of silently swallowing
        the exception.  Stored on the wrapper so waitForIo() can rethrow
        it; otherwise the caller sees only a stale read-back from the
        storage layer.

        @param ex the exception hash
    */
    setIoError(hash<ExceptionInfo> ex) {
        io_error = ex;
    }

    #! Returns the output stream
    Qore::OutputStream getStream() {
        return stream;
    }

    #! Wait for any background I/O to complete; rethrow any captured error
    /** If the background I/O operation raised an exception, waitForIo()
        rethrows it here so the caller sees the real failure instead of
        a stale read-back from the storage layer.
    */
    waitForIo() {
        cnt.wait();
        if (io_error) {
            throw io_error.err, io_error.desc, io_error.arg;
        }
    }

    #! Flushes any buffered (unwritten) bytes, closes the output stream and releases all resources.
    /** Any methods called on a closed output stream will throw an exception.
    */
    close() {
        stream.close();
    }

    #! Writes bytes to the output stream
    /**
        @param data the data to write

        @par Example:
        @code{.py}
        os.write(<0405>);
        @endcode
    */
    write(binary data) {
        stream.write(data);
    }

    #! Redirects any method calls to the stream
    methodGate(string m) {
        call_object_method_args(stream, m, argv);
    }
}

#! An output destination for a write provider that opens it with the first record or explicit finish
/** The writer can emit a header during construction. Until open() the header stays in memory. Dropping
    the provider without starting or finishing output does not create, truncate or upload anything.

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

        #! The error of the header or of the completion of the output: the output is not complete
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
        lck.lock();
        on_exit lck.unlock();
        openIntern();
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
            # the output is not used without its header; it is not closed either, as it would look complete then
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
    write(binary data) {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        if (closed) {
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
            on_exit stream.unassignThread();
            output.write(data);
        } else {
            output.write(data);
        }
    }

    #! Closes an open destination and waits for background output
    /** If this fails, each further call raises the error again
    */
    close() {
        lck.lock();
        on_exit lck.unlock();
        closeIntern();
    }

    #! Closes the destination with the lock held
    private:internal closeIntern() {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        if (closed) {
            return;
        }
        closed = True;
        if (!opened) {
            return;
        }
        # the error is kept, so that a failed output does not look complete when the call is repeated
        bool ok = False;
        on_exit if (!ok && !error) {
            error = ProviderOutputStream::getInterruptedError();
        }
        try {
            if (stream) {
                stream.reassignThread();
            }
            output.close();
            if (output instanceof OutputStreamWrapper) {
                output.waitForIo();
            }
        } catch (hash<ExceptionInfo> ex) {
            error = ex;
            rethrow;
        }
        ok = True;
    }

    #! Completes even an empty output
    /** @param more if @ref True, a local file stays open until the object is destroyed, so that more records can be
        written; the data written before are in the file
    */
    finish(bool more = False) {
        lck.lock();
        on_exit lck.unlock();
        if (closed && !error) {
            return;
        }
        openIntern();
        if (!more || !local) {
            closeIntern();
        }
    }

    #! Writes all data to an output stream, closes it and waits until background output is complete
    /** The stream is only closed if all data were written, as closing it means that the data are complete. If the write
        fails, the reader of a @ref Qore::StreamPipe "StreamPipe" gets an error instead of the end of the data.

        @param os the output stream; it must not be used after this call
        @param data the data
        @param completed called when the stream is closed, before the end of background output is waited for: the receiver
        has the complete data then, also if this method raises an error of the background output, such as the answer of a
        server
    */
    static writeAll(OutputStreamWrapper os, binary data, *code completed) {
        ProviderOutputStream::writeTo(os, data);
        os.close();
        if (completed) {
            completed();
        }
        os.waitForIo();
    }

    #! Writes data; if this fails, the reader of a pipe gets an error
    private:internal static writeTo(object o, binary data) {
        bool ok = False;
        *PipeOutputStream pipe;
        if (o instanceof OutputStreamWrapper) {
            Qore::OutputStream stream = cast<OutputStreamWrapper>(o).getStream();
            if (stream instanceof PipeOutputStream) {
                pipe = cast<PipeOutputStream>(stream);
            }
        }
        on_exit if (!ok && pipe) {
            pipe.reportError(ProviderOutputStream::getInterruptedError());
        }
        try {
            o.write(data);
        } catch (hash<ExceptionInfo> ex) {
            ok = True;
            if (pipe) {
                pipe.reportError(ex);
                # raises the error of the background output, if the write has failed for it
                cast<OutputStreamWrapper>(o).waitForIo();
            }
            rethrow;
        }
        ok = True;
    }

    #! The error of an output if the thread ended in it
    private:internal static hash<ExceptionInfo> getInterruptedError() {
        return <ExceptionInfo>{
            "err": "STREAM-INTERRUPTED-ERROR",
            "desc": "the output was interrupted and is not complete",
        };
    }
}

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
