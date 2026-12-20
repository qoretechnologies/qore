# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpHandshakeFailureLog.qc Defines the HttpHandshakeFailureLog class

/** HttpHandshakeFailureLog.qc Copyright 2026 Qore Technologies, s.r.o.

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


public namespace HttpServerAsyncIo {
#! The level at which the controller logs a failed TLS handshake, and the failures that it logged at INFO before it
/** @see HttpHandshakeFailureLog::record()

    @since %HttpServerAsyncIo 1.2
*/
public hashdecl HttpHandshakeFailureLevelInfo {
    #! the @ref Logger::LoggerLevel "LoggerLevel" level of the failure: \c WARN or \c INFO
    int level;
    #! the number of failures of the listener that were logged at \c INFO since its last failure logged at \c WARN
    /** only set for a failure logged at \c WARN; \c 0 for the first failure of the listener
    */
    int info_count = 0;
}

#! The level at which a failed TLS handshake of an HTTPS listener is logged
/** A TLS handshake can fail because of its peer (a client that does not speak TLS, aborts or refuses the handshake,
    or does not complete it before its deadline), which any peer can cause at any rate, or because of the server, for
    example a certificate or a key that no client accepts, which makes every handshake of the listener fail.

    The first failure of a listener in each @ref Interval is logged at \c WARN, so that a failing listener is visible
    in a log at that level, and the other failures of the listener in the interval are logged at \c INFO, so that
    peers cannot fill such a log; a failure logged at \c WARN reports how many failures were logged at \c INFO since
    the previous one.  An interval starts with a failure that is logged at \c WARN; a clock that goes back also
    starts one.

    @note Used by the async I/O controller of the HTTP server; an application does not need to use this class itself.
    Not thread-safe: the controller calls it with its lock held.

    @since %HttpServerAsyncIo 1.2
*/
public class HttpHandshakeFailureLog {
    public {
        #! the interval in which only the first failure of a listener is logged at \c WARN
        const Interval = 60s;
    }

    private:internal {
        #! the time of the last failure of each listener that was logged at WARN
        hash<string, date> warned;
        #! the number of failures of each listener that were logged at INFO since its last one logged at WARN
        hash<string, int> info_counts;
    }

    #! Records a failed TLS handshake of a listener
    /** @param owner the listener's unique hash
        @param now the time of the failure

        @return the level at which the failure is logged and, for \c WARN, the number of failures logged at \c INFO
        since the previous failure logged at \c WARN
    */
    hash<HttpHandshakeFailureLevelInfo> record(string owner, date now = now_us()) {
        *date last = warned{owner};
        if (!exists last || now < last || (now - last) >= Interval) {
            warned{owner} = now;
            return <HttpHandshakeFailureLevelInfo>{
                "level": LoggerLevel::WARN,
                "info_count": remove info_counts{owner} ?? 0,
            };
        }
        info_counts{owner} = (info_counts{owner} ?? 0) + 1;
        return <HttpHandshakeFailureLevelInfo>{"level": LoggerLevel::INFO};
    }

    #! Forgets a listener
    forget(string owner) {
        remove warned{owner};
        remove info_counts{owner};
    }

    #! Forgets every listener
    clear() {
        warned = {};
        info_counts = {};
    }
}
}
