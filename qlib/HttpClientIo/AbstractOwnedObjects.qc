# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractOwnedObjects.qc base class of classes that keep what they make for the first request

/* AbstractOwnedObjects.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the HttpClientIo module
public namespace HttpClientIo {
#! A value that an owner gets for a request of an object that it lent
/** See @ref HttpClientIo::AbstractOwnedObjects::getForOwner() "AbstractOwnedObjects::getForOwner()"

    @since HttpClientIo 1.30
*/
public hashdecl OwnedValueInfo {
    #! The value
    auto value;

    #! When the value expires; without it, the value is not kept
    *date expires_at;
}

#! A value that an object keeps for sandboxed callers
hashdecl KeptOwnedValue {
    #! The value
    auto value;

    #! @ref True if the value could not be got
    bool failed = False;

    #! @ref True if the caller ended the attempt to get the value: the next attempt is made after @ref until
    bool ended = False;

    #! Until when it is used, in microseconds of the monotonic clock, which a change of the system time does not move
    int until;
}

#! A kept value is got again when it expires in less than this time, or in half of its lifetime if that is shorter
const OwnedValueWindowMs = 60 * 1000;

#! The shortest time between two attempts to get a value for sandboxed callers
const OwnedValueRetryMs = 1000;

#! The errors that end the calling code or that its own limits cause: they are given to the caller and not kept
const OwnedValueCallerErrors = HttpClientHandOutStopErrors + {
    "STACK-LIMIT-EXCEEDED": True,
};

#! Base class of classes that make an object for the first request and keep it, such as an HTTP client
/** An object belongs to the code that makes it: if that code is sandboxed and is stopped by force, the object is
    unusable from then on, for everybody.  An object that its owner lends to sandboxed code must therefore not make
    what it keeps for the caller that needs it first (qore#9899).

    A class that inherits this class makes what it keeps in @ref makeOwned() and calls @ref makeForOwner() where it is
    needed: @ref makeOwned() then runs as code of the owner, the code that created the object, whoever makes the
    request.
    - The caller gets no rights of its own by it, but it uses what this object holds: a client has the configuration
      of its owner, and @ref makeOwned() may read the secrets of the host for it, such as the credentials of the
      environment (see @ref Qore::SandboxManager::callerMayReceiveHostSecrets()
      "SandboxManager::callerMayReceiveHostSecrets()").  The network and filesystem policy of the caller applies in
      @ref makeOwned(), and each connection of the client is made only if the code that sends the request may connect
      to the server.  If @ref makeOwned() fails, the next request calls it again
    - The code that creates the object decides, not the code that makes the first request: a host that makes an object
      for a sandboxed %Program, and not to lend its own, creates it in a
      @ref Qore::SandboxManager::callGoverned() "SandboxManager::callGoverned()" call for that %Program.
      @ref makeOwned() then gets no secrets of the host, whoever makes the first request
    - An object that is made in a trusted build
      (@ref Qore::SandboxManager::createTrustedBuildCall() "SandboxManager::createTrustedBuildCall()"), as a shared
      object is, belongs to trusted code as well
    - If the owner is sandboxed itself (also in a trusted sandbox), or acts for sandboxed code when it creates the
      object, @ref makeOwned() runs as code of the caller
    - A copy that sandboxed code makes of the object is the object of that code
    - An object that is deserialized has no owner: @ref makeOwned() runs as code of the caller
    - A value that must be got again from time to time and that the caller has no right to get itself, such as the
      access token for the server of the client, is got in @ref getOwned() with @ref getForOwner()
    - Only a sandbox (@ref Qore::SandboxManager "SandboxManager") is a security boundary here: parse options alone, such
      as \c PO_NO_FILESYSTEM, do not limit what is read in @ref makeOwned()

    @par Example:
    @code{.py}
%requires RestClientIo
class MyService inherits HttpClientIo::AbstractOwnedObjects {
    private {
        *RestClientIo::RestClientIo rest;
        Mutex rest_mutex();
        hash<auto> opts;
    }

    constructor(hash<auto> opts) {
        self.opts = opts;
    }

    auto get(string path) {
        {
            AutoLock al(rest_mutex);
            if (!rest) {
                makeForOwner("rest");
            }
        }
        return rest.restGet(path).body;
    }

    private nothing makeOwned(string what) {
        rest = new RestClientIo::RestClientIo(opts);
    }
}
    @endcode

    @since HttpClientIo 1.20 (RestClientIo 1.16 had it as \c RestClientIo::AbstractOwnedObjects)
*/
public class AbstractOwnedObjects {
    private:internal {
        #! Runs makeOwned() of an object as library code, with the network and filesystem policy of the caller
        /** Created when the module is initialized: a call that is created in such a call keeps the policy of its
            caller.  Nothing if the module was initialized by code that cannot create it
        */
        static *code owner_call = AbstractOwnedObjects::initOwnerCall();

        #! Runs getOwned() of an object as library code, without the network and filesystem policy of the caller
        /** As @ref owner_call; an operation that waits, so the interrupt of the caller still ends it (qore#10148)
        */
        static *code owner_get = AbstractOwnedObjects::initOwnerGet();

        #! The code that created this object, or nothing if what this object makes belongs to its caller
        /** Set only by this class; an object that is deserialized has none
        */
        transient *HttpClientOwnerIdentity owner = AbstractOwnedObjects::getOwner();

        #! Protects owned_values; held while a value is got, so that the callers of this object make one request
        transient Mutex owned_values_lock();

        #! The values that this object keeps for sandboxed callers, and the names of those that could not be got
        transient hash<string, hash<KeptOwnedValue>> owned_values = {};

        #! For the callers that wait until the next attempt may be made
        transient Condition owned_values_cond();
    }

    #! Creates the object; the calling code is its owner
    constructor() {
    }

    #! The code that makes the copy is its owner
    copy(AbstractOwnedObjects other) {
        owner = AbstractOwnedObjects::getOwner();
        owned_values_lock = new Mutex();
        owned_values = {};
        owned_values_cond = new Condition();
    }

    #! Makes an object that this object keeps, as code of the owner of this object
    /** The caller must hold the lock that protects the member

        @param what the name of the object to make, for @ref makeOwned()

        @throw any the exception of @ref makeOwned().  Its text and its argument can name what belongs to the owner,
        such as a file or a server: sandboxed code that does not own this object
        (@ref Qore::SandboxManager::isObjectOwnedByCaller() "SandboxManager::isObjectOwnedByCaller()") gets only the
        error code, with a text that does not give the reason
    */
    private nothing makeForOwner(string what) {
        try {
            if (owner && owner_call) {
                AbstractOwnedObjects::owner_call(self, what);
            } else {
                makeOwned(what);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (SandboxManager::isObjectOwnedByCaller(self)) {
                rethrow;
            }
            # a new exception: the text and the argument can name a file or a server of the owner (qore#10152)
            if (OwnedValueCallerErrors{ex.err}) {
                throw ex.err, "the call was ended while the object made what the request needs";
            }
            throw ex.err, "the object could not make what the request needs; the owner of the object gets the reason "
                "with a request of its own";
        }
    }

    #! Returns @ref True if @ref makeForOwner() makes objects as code of the owner of this object
    /** @ref False if they belong to the code that calls it: they are bound to the limits of that call then

        @since HttpClientIo 1.47
    */
    private final bool isMadeForOwner() {
        return owner && owner_call ? True : False;
    }

    #! Returns a value that this object needs for a request and that only the owner of this object may get
    /** For a value such as the access token for the server of the client: the owner chose the credential and the
        server that gives the token, and a sandboxed caller that the object is lent to may reach neither (qore#10148).

        If the caller is sandboxed or acts for sandboxed code, @ref getOwned() runs with the rights of the owner: the
        network and filesystem policy of the caller does not apply in it, while the caller's interrupt and its limits
        do.  Otherwise, or if this object has no owner or is of a class that sandboxed code declared, @ref getOwned()
        runs with the rights of the caller.

        A value that was got with the rights of the owner is kept in this object until shortly before it expires, and
        after an error it is not got again for a second, so that a caller cannot make the owner's requests with each
        call; the callers of the object wait for one request.  If a caller is ended while its request runs, the next
        caller waits until a second has passed; that can be the same caller again, so a caller that keeps ending its
        calls can delay the others for longer.  The owner drops the kept values with @ref dropOwnedValues(), for
        example after it revoked a credential.

        The class that calls this method must:
        - give the value only to the owner's server: never to the caller, in no result, exception or log message
        - let nothing that the caller gives take part in @ref getOwned()

        @param what the name of the value, for @ref getOwned()

        @return the value that @ref getOwned() returns

        @throw OWNED-VALUE-ERROR @ref getOwned() failed with the rights of the owner; the reason is not given to the
        caller.  Without them, the exceptions of @ref getOwned() are given to the caller

        @since HttpClientIo 1.30
    */
    private auto getForOwner(string what) {
        if (!owner || !owner_get || SandboxManager::isProcessWideRegistrationAllowed()
                || SandboxManager::isFromRestrictedProgram(self)) {
            return getOwned(what, False).value;
        }
        # one request for all callers; the end of the caller also ends the wait for the lock
        AutoLock al(owned_values_lock);
        while (*hash<KeptOwnedValue> kept = owned_values{what}) {
            int us = kept.until - clock_get_monotonic_us();
            if (us <= 0) {
                break;
            }
            if (kept.failed) {
                throwOwnedValueError();
            }
            if (!kept.ended) {
                return kept.value;
            }
            # the lock is free meanwhile; the end of the caller also ends this wait
            owned_values_cond.wait(owned_values_lock, us / 1000 + 1);
        }
        try {
            hash<OwnedValueInfo> info = AbstractOwnedObjects::owner_get(self, what);
            if (info.expires_at) {
                owned_values{what} = <KeptOwnedValue>{
                    "value": info.value,
                    "until": getKeepUntil(info.expires_at),
                };
            } else {
                remove owned_values{what};
            }
            return info.value;
        } catch (hash<ExceptionInfo> ex) {
            # the end of the caller is no error of the operation; the text can be one of the owner's operation
            if (OwnedValueCallerErrors{ex.err}) {
                # or a caller that ends its calls would make a request with each of them
                owned_values{what} = <KeptOwnedValue>{
                    "ended": True,
                    "until": clock_get_monotonic_us() + OwnedValueRetryMs * 1000,
                };
                throw ex.err, "the call was ended while the owner of the object got what the request needs";
            }
        }
        owned_values{what} = <KeptOwnedValue>{
            "failed": True,
            "until": clock_get_monotonic_us() + OwnedValueRetryMs * 1000,
        };
        throwOwnedValueError();
    }

    #! Drops the values that this object keeps for sandboxed callers; the next caller gets them again
    /** For the owner of the object, for example after it revoked the credential of an access token.  A cache of the
        module that gives the value is another one: with the \c AzureAuth or \c GcpAuth module, invalidate the
        token there first.  If a value is just being got, this method waits until that has ended.

        @throw OWNED-VALUE-ERROR the caller is sandboxed or acts for sandboxed code

        @since HttpClientIo 1.30
    */
    nothing dropOwnedValues() {
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            throw "OWNED-VALUE-ERROR", "sandboxed code cannot drop the values that an object keeps for its owner";
        }
        AutoLock al(owned_values_lock);
        owned_values = {};
        owned_values_cond.broadcast();
    }

    #! Returns a value for a request; called by @ref getForOwner()
    /** A class that calls @ref getForOwner() implements this method.  Its code runs nothing that a caller could have
        given to this object, such as a callback or a logger, and uses only what the owner set before it lent the
        object: what the caller can change, such as an environment variable, is read when the object is created.
        An HTTP client without a proxy setting reads the proxy variables of the environment when it is made, so for
        them the environment at the time of the call counts.
        It must not call @ref getForOwner().

        An HTTP client that this method makes belongs to the caller, so the method keeps none: an object that is kept is
        made in @ref makeOwned().

        @param what the name given to @ref getForOwner(); a class that inherits this class through another class that
        implements this method gives the names that it does not know to the method of that class
        @param lent @ref True if the method runs with the rights of the owner for a caller that does not have them

        @return the value and its expiry; without an expiry, it is got again for each call

        @since HttpClientIo 1.30
    */
    private hash<OwnedValueInfo> getOwned(string what, bool lent) {
        throw "OWNED-VALUE-ERROR", sprintf("class %y has no value %y", self.className(), what);
    }

    #! Returns until when a value is kept: until shortly before it expires, but always for a moment
    private:internal static int getKeepUntil(date expires_at) {
        int ms = (expires_at - now_us()).durationMilliseconds();
        return clock_get_monotonic_us() + max(ms - min(OwnedValueWindowMs, ms / 2), OwnedValueRetryMs) * 1000;
    }

    #! Throws the exception for a value that could not be got
    /** A new exception: neither the reason nor its argument can name a file, a server or its answer
    */
    private:internal static nothing throwOwnedValueError() {
        throw "OWNED-VALUE-ERROR", "the owner of the object could not get what the request needs; the owner gets the "
            "reason with a request of its own";
    }

    #! Makes an object that this object keeps, and stores it in this object
    /** Called by @ref makeForOwner()

        @param what the name given to @ref makeForOwner(); a class that inherits this class through another class that
        implements this method gives the names that it does not know to the method of that class
    */
    private abstract nothing makeOwned(string what);

    #! Returns the identity of the calling code, or nothing if it is sandboxed, serves sandboxed code or is not known
    private:internal static *HttpClientOwnerIdentity getOwner() {
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            return;
        }
        HttpClientOwnerIdentity rv();
        return exists rv.getProgramId() ? rv : NOTHING;
    }

    #! Creates the call; the method is called by name, so that the module can be loaded by any Program
    private:internal static *code initOwnerCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \AbstractOwnedObjects::makeOwnedIntern(), True);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Creates the call for getForOwner(); see initOwnerCall()
    private:internal static *code initOwnerGet() {
        try {
            return call_static_method("SandboxManager", "createSystemPolicyCall",
                \AbstractOwnedObjects::getOwnedIntern());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Runs as library code with the rights of the owner of the object (qore#10148)
    private:internal static auto getOwnedIntern(AbstractOwnedObjects obj, string what) {
        return obj.getOwned(what, True);
    }

    #! Runs as library code, for the owner of the object
    private:internal static nothing makeOwnedIntern(AbstractOwnedObjects obj, string what) {
        HttpClientOwnerScope scope(obj.owner);
        obj.makeOwned(what);
    }
}
}
