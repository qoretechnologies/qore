# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpConnectionPollOperationBase.qc common base for HTTP server connection poll operations

/*  HttpConnectionPollOperationBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Common base class for HTTP server connection poll operations
/** Provides onComplete() handling that calls handleConnectionResult() on the
    HttpAsyncSocketIoController. All HTTP server connection poll operations
    (Http2PollOperation, HttpIdlePollOperation, HttpKeepAlivePollOperation,
    HttpSseStreamPollOperation, HttpWebSocketPollOperation) inherit from this.

    @since Qore 3.0
*/
public class HttpConnectionPollOperationBase inherits AbstractPollOperation<auto> {
    private {
        #! Controller for completion dispatch
        /** Assigned with the opaque reference operator \c "@=": the reference is owned as
            normally, but the collector does not follow it.  The controller registers this
            operation for the life of the connection and removes it on close, so nothing
            reachable only through this edge can ever be collectable - while the controller is
            reachable, so is everything it registers.  Following it made every dereference of an
            operation scan the controller's entire graph.
        */
        *HttpAsyncSocketIoController completion_controller;

        #! Connection unique hash for result correlation
        *string completion_uh;

        #! Connection state when the operation was submitted
        *string completion_state;

        #! Async target for the connection — used by subclasses that hop user-code
        #! dispatch onto handler_pool via @ref HttpAsyncSocketIoController::submitToHandlerPool()
        /** Captured at @ref setCompletionContext() time so subclasses do not have
            to re-look-up the connection in the controller's connections map and
            do not race with connection removal at close time.
        */
        *HttpAsyncTarget completion_target;
    }

    private:internal {
        #! The object for the log value of the request that the operation serves, if any
        *object log_context;
    }

    #! Sets the completion context for onComplete() dispatch
    /** Called by HttpAsyncSocketIoController before submitting the operation.
        @param controller the controller to call handleConnectionResult() on
        @param uh the connection unique hash
        @param state the connection state when submitted
        @param target the async target whose dispatch hooks should wrap any
            handler-pool dispatch the subclass performs (e.g. WebSocket frame
            processing); may be @ref nothing for poll operations that never
            dispatch user code

        @throw PERMISSION-DENIED the controller or the target is an object of a class of code that may not control
        threads, as their methods are called on other threads (see @ref sandbox_thread_callables)

        @note after an exception the completion context is undefined, and the operation must not be submitted: set
        the context again or drop the operation
    */
    setCompletionContext(HttpAsyncSocketIoController controller, string uh, string state,
            *HttpAsyncTarget target) {
        # the methods of both are called on the controller's threads
        check_thread_callable(controller, "HttpConnectionPollOperationBase::setCompletionContext()");
        if (target) {
            check_thread_callable(target, "HttpConnectionPollOperationBase::setCompletionContext()");
        }
        # the objects that are replaced are released when all new values are set: the destructor of one of them can
        # raise an exception, which would otherwise end this call with a part of the context set
        *HttpAsyncSocketIoController old_controller;
        if (completion_controller !== controller) {
            old_controller = completion_controller;
        }
        *HttpAsyncTarget old_target;
        if (completion_target !== target) {
            old_target = completion_target;
        }
        # The controller owns this operation for as long as the connection is registered, and
        # removes it on close, so this back-reference can never hold a collectable cycle: while
        # the controller is reachable, everything it registers is reachable with it.  A scan
        # rooted at an operation would otherwise walk the controller's entire graph - every
        # listener, every other connection, the handler pool and the logger - on every
        # dereference, which is what made concurrent accepts serialize on cycle scans.
        completion_controller @= controller;
        completion_uh = uh;
        completion_state = state;
        completion_target = target;
    }

    #! Sets the object for the log value of the request that the operation serves (qore#10377)
    /** Called by HttpAsyncSocketIoController before submitting the operation, if it has a log callback

        @nodoc
    */
    setLogContext(object log_context) {
        self.log_context = log_context;
    }

    #! Returns the object for the log value of the request that the operation serves, if any
    /** @nodoc
    */
    *object getLogContext() {
        return log_context;
    }

    #! Called when the operation completes; dispatches result to the controller
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (completion_controller) {
            completion_controller.handleConnectionResult(result, completion_uh, completion_state);
        }
    }
}

} # namespace HttpServerAsyncIo
