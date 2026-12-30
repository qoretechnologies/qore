# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractRequestStreamObservable definition

/** AbstractRequestStreamObservable.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Base class for data providers that raise the events of the stream that answers a request
/** A subclass keeps the request with @ref setStreamRequest(), opens the stream in @ref streamEvents(), and gives it to
    @ref setStream(), so that it can be closed when the events are stopped.  This class starts the thread that raises
    the events when there are a request and observers, reports an error of it as an event, and stops it.

    An object raises the events of one request.  A copy of it has no request and no stream.

    @since DataProvider 3.75
*/
public class AbstractRequestStreamObservable inherits DelayedObservable {
    private {
        #! Stream request
        *hash<auto> stream_req;

        #! Stream connection
        *object stream;

        #! Stop flag
        bool stop_flag = False;

        #! Start flag
        bool started = False;

        #! Observers ready flag
        bool ready = False;

        #! Counts the thread that raises the events
        WaitGroup cnt();

        #! Protects the state
        Mutex m();
    }

    #! Makes the copy an object of its own: stopping or destroying it does not touch the stream of the original
    copy() {
        remove stream_req;
        remove stream;
        stop_flag = started = ready = False;
        cnt = new WaitGroup();
        m = new Mutex();
    }

    #! Stops the events
    destructor() {
        stopStream();
    }

    #! Called when all observers have been added to the object
    observersReady() {
        startStream(True);
    }

    #! Called to stop generating events
    /** Returns when the thread that raises the events has ended and does not hold the object any more; no event is
        raised then, also not for the error that closing the stream causes.  An observer can call this method in that
        thread: it then returns at once, and no other event is raised.
    */
    stopEvents() {
        stopStream();
    }

    #! Raises the events of the stream; called in a thread of its own
    /** An exception is reported to the observers as an event with the keys \c type (\c "error") and \c error
    */
    private abstract streamEvents();

    #! Returns the event ID for errors
    private abstract string getStreamEventId();

    #! Keeps the request and starts the thread if the observers are ready
    private setStreamRequest(hash<auto> req) {
        startStream(NOTHING, req);
    }

    #! Keeps the stream, so that it is closed when the events are stopped
    /** @return @ref False if the events have been stopped meanwhile: the stream is closed then and must not be read
    */
    private bool setStream(object stream) {
        bool stopped;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            AutoLock al(m);
            self.stream = stream;
            stopped = stop_flag;
        });
        if (stopped) {
            stream.close();
        }
        return !stopped;
    }

    #! Starts the thread once, when there are a request and observers
    private:internal startStream(*bool observers_ready, *hash<auto> req) {
        AutoLock al(m);
        if (observers_ready) {
            ready = True;
        }
        if (req) {
            stream_req = req;
        }
        if (started || !ready || !stream_req) {
            return;
        }
        started = True;
        cnt.add();
        on_error {
            started = False;
            cnt.done();
        }
        Queue job();
        # the variable keeps the object: a closure alone does not
        AbstractRequestStreamObservable obs = self;
        job.push(sub () { obs.runStream(); });
        background BackgroundCall::run(job, cnt);
    }

    #! Closes the stream and waits for the thread
    private:internal stopStream() {
        *object s;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            AutoLock al(m);
            if (started) {
                stop_flag = True;
                s = stream;
            }
        });
        on_exit BackgroundCall::wait(cnt);
        if (s) {
            s.close();
        }
    }

    #! Raises the events and reports an error
    private:internal runStream() {
        try {
            streamEvents();
        } catch (hash<ExceptionInfo> ex) {
            # a stream that was closed as the events were stopped has no error to report
            if (!stop_flag) {
                reportStreamError(ex);
            }
        }
    }

    #! Reports an error of the stream, also in a cancelled thread
    /** A cancelled thread ends at the first wait, so the observers are then called with the cancellation deferred, or
        they could lose the event.  In any other thread they are called as usual: a cancellation made while an observer
        waits ends the wait.
    */
    private:internal reportStreamError(hash<ExceptionInfo> ex) {
        code<nothing()> report = sub () {
            notifyObservers(getStreamEventId(), {
                "type": "error",
                "error": ex,
            });
        };
        try {
            if (thread_cancelled()) {
                defer_thread_cancel(report);
            } else {
                report();
            }
        } catch () {
            # an observer that cannot handle the error of the stream: nothing is left to be reported
        }
    }
}
}
