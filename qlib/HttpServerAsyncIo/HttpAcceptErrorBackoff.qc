# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpAcceptErrorBackoff.qc Defines the HttpAcceptErrorBackoff class

/** HttpAcceptErrorBackoff.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main namespace
public namespace HttpServerAsyncIo {
#! The delay before an accept operation of a listener is submitted again after the previous one ended with an error
/** An accept operation on a listener socket that is still open can end with an error that recurs at once, as
    \c EMFILE or \c ENFILE do while the process has no descriptor for the connection to accept: the connection stays
    queued on the listener, and every accept operation that is submitted at once fails at once.  Submitting each one
    again as soon as it has ended would keep a worker of the process-wide callback dispatcher busy, and delay the
    callbacks of every server, such as their stop (qore#8029).

    The first error of a series is retried at once, as an error of one connection is not repeated; each further error
    in a row doubles the delay, from @ref FirstDelay up to @ref MaxDelay, and an accept operation that accepts a
    connection ends the series, also if the connection then fails (see recordFailure()).  The delay is a time for a
    timer of the async I/O controller to wait; nothing waits or polls for it.

    An accept operation accepts the TCP connection only: the TLS handshake of an HTTPS connection runs in an
    operation of its own, with a deadline (the controller's \c io_operation_timeout option), so a peer that does not
    complete it holds neither an accept operation nor this series.  A connection that its peer reset while it was
    queued (\c accept() failing with \c ECONNABORTED or \c EPROTO, for example) does not end the accept operation: it
    waits for and accepts the next connection, so such a connection is neither an error nor the end of a series.

    The end of a series resets the count for the errors that follow; it does not shorten the delay of an accept
    operation that is already waiting on its timer, which is submitted again when its timer expires, while the
    listener's other accept operations go on accepting connections.

    @note Used by the async I/O controller of the HTTP server; an application does not need to use this class itself.
    Not thread-safe: the controller calls it with its lock held.

    @since %HttpServerAsyncIo 2.8
*/
public class HttpAcceptErrorBackoff {
    public {
        #! the delay after the second accept error in a row
        const FirstDelay = 100ms;

        #! the longest delay
        const MaxDelay = 5s;
    }

    private:internal {
        #! the number of accept errors in a row of each listener
        hash<string, int> errors;
    }

    #! Accounts for a failed accept operation on a registered listener (qore#9470)
    /** An operation that accepted a connection from the listener's backlog and then failed (the setup of the
        accepted socket, for example) failed for that connection: the listener made progress, which ends a series of
        errors (see success()), whatever the error.  An operation that failed before it accepted a connection failed
        for the listener (a listener that runs out of descriptors, for example): it is an error of the series (see
        error()).

        @param owner the listener's unique hash
        @param connection_accepted whether the operation accepted a connection before it failed (see
        @ref Qore::HttpAcceptPollOperationBase::connectionAccepted() "HttpAcceptPollOperationBase::connectionAccepted()")
        @param ended set to @ref True if the failure of an accepted connection ended a delayed series of errors

        @return the delay in milliseconds before the accept operation is submitted again, zero to submit it at once
    */
    int recordFailure(string owner, bool connection_accepted, reference<bool> ended) {
        if (connection_accepted) {
            ended = success(owner);
            return 0;
        }
        ended = False;
        return error(owner);
    }

    #! Records an accept error of a listener
    /** @param owner the listener's unique hash

        @return the time in milliseconds to wait before the accept operation is submitted again; \c 0 to submit it at
        once (the first error of a series)
    */
    int error(string owner) {
        int n = (errors{owner} ?? 0) + 1;
        errors{owner} = n;
        if (n == 1) {
            return 0;
        }
        # the delay doubles with each error, from FirstDelay up to MaxDelay; the loop ends at MaxDelay, so that
        # many errors cannot overflow it
        int ms = FirstDelay.durationMilliseconds();
        int max_ms = MaxDelay.durationMilliseconds();
        int doublings = n - 2;
        while (doublings > 0 && ms < max_ms) {
            ms *= 2;
            --doublings;
        }
        return ms < max_ms ? ms : max_ms;
    }

    #! Records an accept operation that accepted a connection, whatever happened to the connection then
    /** @param owner the listener's unique hash

        @return @ref True if a series of errors that was delayed ended, @ref False if there was none
    */
    bool success(string owner) {
        *int n = remove errors{owner};
        return n > 1;
    }

    #! Returns the number of accept errors in a row of a listener
    int getErrors(string owner) {
        return errors{owner} ?? 0;
    }

    #! Forgets a listener
    forget(string owner) {
        remove errors{owner};
    }

    #! Forgets every listener
    clear() {
        errors = {};
    }
}
}
