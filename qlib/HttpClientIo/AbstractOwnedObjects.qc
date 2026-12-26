# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractOwnedObjects.qc base class of classes that keep what they make for the first request

/** AbstractOwnedObjects.qc Copyright 2026 Qore Technologies, s.r.o.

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
    - Only a sandbox (@ref Qore::SandboxManager "SandboxManager") is a security boundary here: parse options alone, such
      as \c PO_NO_FILESYSTEM, do not limit what is read in @ref makeOwned()

    @par Example:
    @code{.py}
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

        #! The code that created this object, or nothing if what this object makes belongs to its caller
        /** Set only by this class; an object that is deserialized has none
        */
        transient *HttpClientOwnerIdentity owner = AbstractOwnedObjects::getOwner();
    }

    #! Creates the object; the calling code is its owner
    constructor() {
    }

    #! The code that makes the copy is its owner
    copy(AbstractOwnedObjects other) {
        owner = AbstractOwnedObjects::getOwner();
    }

    #! Makes an object that this object keeps, as code of the owner of this object
    /** The caller must hold the lock that protects the member

        @param what the name of the object to make, for @ref makeOwned()

        Exceptions of @ref makeOwned() are given to the caller
    */
    private nothing makeForOwner(string what) {
        if (owner && owner_call) {
            AbstractOwnedObjects::owner_call(self, what);
        } else {
            makeOwned(what);
        }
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

    #! Runs as library code, for the owner of the object
    private:internal static nothing makeOwnedIntern(AbstractOwnedObjects obj, string what) {
        HttpClientOwnerScope scope(obj.owner);
        obj.makeOwned(what);
    }
}
}
