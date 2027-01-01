# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpRequestLogContext.qc Defines the HttpRequestLogContext class

/* HttpRequestLogContext.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Holds the application's value for the log messages that the async I/O controller writes about one request
/** The controller makes one object for each request that arrives while a log callback is set (see
    @ref HttpAsyncSocketIoController::setLogCallback()), and gives it to the request's handler in the
    \c "log-context" key of the request context.  The application sets the value once, for example after it has
    authenticated the request; the callback then gets it with each message about this request, also with those that the
    controller writes after the handler has returned: about a response that is still being sent, and about the end of an
    SSE stream or a WebSocket connection.

    Another request never gets the value, also not one of the same connection or in the same thread.

    The object and its value stay in memory after the request with a connection that is kept open, until the
    connection's next request, its timeout or its end.

    The code of a handler of restricted code does not get the object.

    @since HttpServerAsyncIo 1.28
*/
public final class HttpRequestLogContext {
    private:internal {
        #! Makes setting the value once atomic
        /** Reading the value takes no lock, as a message can be written in a canceled thread
        */
        Mutex m();

        #! The object of the controller that made this object, with which it reads the value
        *object owner_key;

        #! The value; @ref nothing until it has been set
        auto value;
    }

    #! Creates the object; called by the server for each request
    /** @param owner_key an object that only the caller has, with which it reads the value
    */
    constructor(*object owner_key) {
        self.owner_key = owner_key;
    }

    #! Refuses copies: the value belongs to one request
    copy() {
        throw "HTTP-LOG-CONTEXT-ERROR", "objects of this class cannot be copied";
    }

    #! Sets the value for the log messages about the request
    /** The value can be set at any time, also after the handler has returned (the user of a stream can be known only
        later); messages written before have no value.  It can be set only once.

        @param value the value: plain data without an object, a closure or a call reference at any depth, so that no
        code of the application runs when the server releases the last reference to it; \c 0 and @ref False "False"
        are values, too

        @throw HTTP-LOG-CONTEXT-ERROR a value has been set already, no value was given, or it holds an object or code
        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed or acts for sandboxed code, and its sandbox did not
        create the object (see @ref Qore::SandboxManager::checkObjectOwnedByCaller()
        "SandboxManager::checkObjectOwnedByCaller()")
    */
    setValue(auto value) {
        SandboxManager::checkObjectOwnedByCaller(self, "set the log value of a request with");
        if (!exists value) {
            throw "HTTP-LOG-CONTEXT-ERROR", "a value is required";
        }
        if (HttpServer::AbstractHttpRequestHandler::holdsObjectOrCode(value)) {
            throw "HTTP-LOG-CONTEXT-ERROR", sprintf("the value (type %y) must be plain data without objects, closures "
                "or call references", value.fullType());
        }
        AutoLock al(m);
        if (exists self.value) {
            throw "HTTP-LOG-CONTEXT-ERROR", "the value of this request has been set already";
        }
        self.value = value;
    }

    #! Returns @ref True "True" if a value has been set
    bool hasValue() {
        return exists value;
    }

    #! @cond nodoc
    #! Returns the value to the controller that made the object, and @ref nothing to any other caller
    /** The controller also writes messages in the threads of sandboxed code, so the caller is not checked; other code,
        which does not have the controller's key, gets no value
    */
    auto getValueForOwner(object key) {
        return owner_key && key == owner_key ? value : NOTHING;
    }
    #! @endcond
}
}
