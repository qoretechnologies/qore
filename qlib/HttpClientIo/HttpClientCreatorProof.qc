# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientCreatorProof.qc the proof that the creator of a client passed the caller check of a manager

/* HttpClientCreatorProof.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The ID of the Program that owns the clients that the thread makes now; see @ref HttpClientIo::HttpClientOwnerScope
thread_local *int http_client_owner_program_id;

#! The ID of the Program whose code started the request that the thread continues, for a thread without a caller
/** Set only while the connection manager is called; see @ref HttpClientIo::HttpClientRequestScope (qore#9992)
*/
thread_local *int http_client_request_program_id;

#! The connection manager that decides with @ref http_client_request_program_id; no other one does
thread_local *HttpClientIo::HttpClientConnectionManager http_client_request_manager;

#! The code that started the request that the thread continues, with the origin decided for the request, if any
/** Set only while the connection manager is called; see @ref HttpClientIo::HttpClientRequestScope */
thread_local *HttpClientIo::HttpClientOwnerIdentity http_client_request_starter;

#! The limit of the outermost @ref HttpClientIo::HttpClientOwnerIdentity::callLimited() call that limits the thread
/** It only takes rights away: with one, a manager that belongs to a client sends requests only to the origin of that
    client, whoever the caller is.

    A weak reference, which is @ref False when that call has ended: nothing has to run for it at the end of the call,
    where a destructor or an exit block can fail for lack of stack (qore#9992)
*/
thread_local *HttpClientIo::HttpClientRequestLimit http_client_request_limit;

#! Main namespace
public namespace HttpClientIo {

#! The code that created an object, for a client that library code makes for that object later (qore#9899)
/** Library code that makes a client for the first request makes it in a trusted build
    (@ref Qore::SandboxManager::createTrustedBuildCall() "SandboxManager::createTrustedBuildCall()"), so that it does
    not end with the sandboxed code that makes that request.  There the library has no caller: the client and its
    connection manager would have no owner, and code that they are lent to could not use them.  An object of this class
    is created with the object that will need the client, and keeps the ID of the %Program whose code creates it; see
    @ref HttpClientIo::HttpClientOwnerScope "HttpClientOwnerScope".

    @since HttpClientIo 1.16
*/
public final class HttpClientOwnerIdentity {
    public {
        #! The ID that stands for trusted code that is not known, in place of a %Program ID
        /** No %Program has this ID, so no calling code is this owner; the client and its connection manager know
            each other by it
        */
        const TrustedOwnerId = -1;
    }

    private:internal {
        #! The ID of the Program of the calling code, or of the owner of the object that library code makes this one for
        *int program_id = HttpClientOwnerIdentity::getCurrentProgramId();

        #! @ref True if the calling code was the code of a sandbox that does not trust it (qore#9992)
        /** Trusted code that restricted code called decides itself what it makes; see calledByTrustedCode()
        */
        bool restricted = SandboxManager::isRestricted() && !HttpClientOwnerIdentity::calledByTrustedCode();

        #! @ref True if the ID is that of the code that called this code; see hasCallersId() (qore#9992)
        bool callers_id = HttpClientOwnerIdentity::hasCallersId();

        #! @ref False if a thread without a caller does not act for this code (qore#9992)
        bool acts = True;

        #! The origin of the request that the calling code may make itself; see @ref decideOrigin()
        *string decided_origin;

        #! The connection manager that @ref decided_origin was decided for
        *HttpClientConnectionManager decided_manager;
    }

    #! A copy would name another owner
    /** @throw PERMISSION-DENIED always
    */
    copy() {
        throw "PERMISSION-DENIED", "an HTTP client owner identity cannot be copied";
    }

    #! Returns the code that called the running code, directly or through library modules, if it is known (qore#9992)
    /** The walk passes the frames of each library module that it reaches, until it reaches other or restricted code
    */
    private:internal static *hash<ImmediateCallerInfo> getCallerPastLibrary() {
        list<string> modules = ();
        while (True) {
            *hash<ImmediateCallerInfo> caller = modules
                ? SandboxManager::getImmediateCallerPast(modules)
                : SandboxManager::getImmediateCaller();
            if (!caller || caller.restricted || !caller.library) {
                return caller;
            }
            # a module whose frames were passed already cannot be the caller
            if (!exists caller."module" || inlist(caller."module", modules)) {
                return NOTHING;
            }
            modules += caller."module";
        }
    }

    #! Returns @ref True if trusted code called the running code, directly or through library modules (qore#9992)
    /** The code of a module that restricted code loaded by its path is restricted code, also if trusted code calls it.
        A module that is no library module runs for the %Program that called it.  Code that is not known is not trusted
    */
    private:internal static bool calledByTrustedCode() {
        *hash<ImmediateCallerInfo> caller = HttpClientOwnerIdentity::getCallerPastLibrary();
        return caller && !caller.restricted && !caller.library && !SandboxManager::isCallingCodeSandboxed();
    }

    #! Returns @ref True if the ID of the calling code is that of the code that called it (qore#9992)
    /** The code of a module has no ID of its own: if trusted code calls a module that restricted code loaded by its
        path, or a closure that library code created for restricted code, the ID is that of the trusted code.  This
        does not depend on whom the calling code serves, unlike whether it is restricted: a sandbox that trusts its
        code, or a parse option, makes code restricted only while restricted code calls it.  Always @ref False if
        the %Program with this ID is sandboxed
    */
    private:internal static bool hasCallersId() {
        if (!SandboxManager::isRestricted() || SandboxManager::isCallingCodeSandboxed()) {
            return False;
        }
        *hash<ImmediateCallerInfo> caller = HttpClientOwnerIdentity::getCallerPastLibrary();
        return !caller || caller.library || (caller.restricted && exists caller."module");
    }

    #! Returns @ref True if the calling code is that of a module that restricted code loaded by its path (qore#9992)
    /** Such code has the ID of the code that called it, also if that is trusted code; see hasCallersId().  It is not
        the code of a library module that serves restricted code, for which hasCallersId() can be @ref True as well.
        A module that code restricted only by parse options loaded cannot be told apart from it while the code of a
        sandbox calls, so it is treated in the same way then
    */
    private:internal static bool isRestrictedModule() {
        *hash<ImmediateCallerInfo> caller = HttpClientOwnerIdentity::getCallerPastLibrary();
        return caller && caller.restricted && !caller.library && exists caller."module";
    }

    #! Returns @ref True if the other object is the identity of the same code (qore#9992)
    /** @since HttpClientIo 1.26
    */
    bool isSameCode(HttpClientOwnerIdentity other) {
        return program_id === other.program_id && callers_id == other.callers_id;
    }

    #! Returns the ID of the %Program of the code that created the object; see getCurrentProgramId()
    *int getProgramId() {
        return program_id;
    }

    #! Returns whom the calling code starts a request for (qore#9992)
    /** Library code calls this when an operation is made or started.  The code that starts a request need not be the
        code that chose it: a poll operation, a client or a class can be of code that a sandbox restricts, and can use
        a connection manager that this code was lent.

        @param makers who made the operation, and what it was made with
        @param objects the objects whose classes take part in the request, as the operation and its client
        @param owner @ref False if the calling code is not the owner of the client
        @param acts @ref False if a thread without a caller must not act for the calling code

        @return
        - the calling code, if it is the only code that takes part (also as one of \a makers); if it is the code of a
          sandbox, or of a module that such code loaded, a thread without a caller does not act for it (see
          @ref getActingProgramId())
        - an identity without a %Program that takes rights away with @ref callLimited(), if restricted code takes part
          as well
        - @ref nothing if the request was made by other code and all of it is trusted, or if no restricted code takes
          part and the calling code does not own the client of the request or no thread must act for it; restricted
          code that only starts such a request takes no rights from code that continues it, as it did not choose the
          request

        @since HttpClientIo 1.26
    */
    static *HttpClientOwnerIdentity getStarter(softlist<HttpClientOwnerIdentity> makers, softlist<object> objects,
            bool owner = True, bool acts = True) {
        # the usual case needs no other object: no restricted code takes part (qore#10239)
        if (!http_client_request_limit && !SandboxManager::isRestricted()) {
            *int id = HttpClientOwnerIdentity::getCurrentProgramId();
            bool same = exists id && owner;
            bool limited = False;
            *HttpClientOwnerIdentity own;
            foreach HttpClientOwnerIdentity maker in (makers) {
                if (maker.restricted) {
                    limited = True;
                    break;
                }
                # the ID of code that is not restricted is always its own; see hasCallersId()
                if (maker.program_id !== id || maker.callers_id) {
                    same = False;
                } else if (maker.acts) {
                    own = maker;
                }
            }
            if (!limited) {
                foreach object obj in (objects) {
                    # decided below whether the class is one of the calling code
                    if (SandboxManager::isFromRestrictedProgram(obj)) {
                        limited = True;
                        break;
                    }
                }
            }
            if (!limited) {
                # an identity that is not restricted and that no thread acts for changes nothing in a request
                if (!same || !acts) {
                    return NOTHING;
                }
                if (own) {
                    return own;
                }
            }
        }
        HttpClientOwnerIdentity rv();
        *int id = rv.program_id;
        # a request that is started in a limited step is limited until it ends
        bool in_limit = http_client_request_limit ? True : False;
        bool same = exists id && owner && !in_limit;
        bool limited = in_limit;
        foreach HttpClientOwnerIdentity maker in (makers) {
            if (!rv.isSameCode(maker)) {
                same = False;
            }
            if (maker.restricted) {
                limited = True;
            }
        }
        foreach object obj in (objects) {
            if (SandboxManager::isFromRestrictedProgram(obj) && !HttpClientOwnerIdentity::isOwnClass(obj, id)) {
                same = False;
                limited = True;
            }
        }
        if (same) {
            # sandboxed code also owns the clients that a connection of other code makes for it, with the target and the
            # login of that connection: a thread without a caller does not act for it, nor for the code of a module that
            # sandboxed code loaded, which has the ID of the trusted code that called it
            rv.acts = acts && !(SandboxManager::isRestricted() && (SandboxManager::isCallingCodeSandboxed()
                || HttpClientOwnerIdentity::isRestrictedModule()));
            return rv;
        }
        if (!limited) {
            return NOTHING;
        }
        rv.program_id = NOTHING;
        rv.restricted = True;
        return rv;
    }

    #! Returns @ref True if the class of the object is one of the calling code
    /** Sandboxed code can use a class that its own sandbox governs but that another %Program declares, such as that of
        a module that it loaded: it made the object itself then.  This does not hold for trusted code that serves the
        sandboxed code, which is not the code that chose the class
    */
    private:internal static bool isOwnClass(object obj, *int id) {
        return SandboxManager::getSandboxedProgramId(obj) === id
            || (SandboxManager::isCallingCodeSandboxed() && SandboxManager::isObjectOwnedByCaller(obj));
    }

    #! Returns the restricted code that declares the class of an object, if it is not the calling code (qore#9992)
    /** Library code calls this when it makes a client from the options and the connection manager of another one: the
        methods that gave them can be those of the restricted code

        @since HttpClientIo 1.26
    */
    static *HttpClientOwnerIdentity getClassOwner(object obj) {
        HttpClientOwnerIdentity rv();
        if (!SandboxManager::isFromRestrictedProgram(obj) || HttpClientOwnerIdentity::isOwnClass(obj, rv.program_id)) {
            return NOTHING;
        }
        rv.program_id = SandboxManager::getSandboxedProgramId(obj);
        rv.callers_id = False;
        rv.restricted = True;
        return rv;
    }

    #! Returns @ref True if this is the code of a sandbox that does not trust it
    /** @since HttpClientIo 1.26
    */
    bool isRestricted() {
        return restricted;
    }

    #! Returns the ID of the %Program that a thread without a caller acts for in a request, if any (qore#9992)
    /** No thread acts for the code of a sandbox, unless the sandbox trusts it and no other sandbox governs the
        start of the request

        @since HttpClientIo 1.26
    */
    *int getActingProgramId() {
        return acts ? program_id : NOTHING;
    }

    #! Decides for the request that the calling code starts if a thread without a caller completes it for its origin
    /** A thread without a caller does not act for the code of a sandbox (see @ref getActingProgramId()).  The calling
        code decides here, before the request is sent, with the check that a synchronous request makes: the decision
        holds for this request, for the given connection manager and for exactly the origin of the URL.  With it, the
        manager keeps the cookies of an answer of that origin; it allows no connection and sends nothing.

        No decision is made if the calling code is bound to another target (see @ref sandbox_lent_connections), is not
        known, or is not the only code that takes part in the request, nor for code that is not restricted (see
        @ref isRestricted()), which needs none.

        @param mgr the connection manager of the request
        @param url the URL of the request; only the origin is used

        @since %HttpClientIo 1.53
    */
    decideOrigin(HttpClientConnectionManager mgr, string url) {
        # nothing is changed then: the identity can be that of several requests, which other threads continue
        if (!restricted) {
            return;
        }
        remove decided_origin;
        remove decided_manager;
        if (!exists program_id || http_client_request_limit || !exists SandboxManager::getCallerProgramId()) {
            return;
        }
        if (*string origin = mgr.getUnboundOrigin(url)) {
            decided_origin = origin;
            decided_manager = mgr;
        }
    }

    #! Returns @ref True if the origin was decided for the request with the given connection manager
    /** The decision ends with the first other origin, as when a redirect to another origin was followed

        @param mgr the connection manager that asks
        @param origin the origin; see @ref HttpClientCreatorProof::getOriginKey()

        @since %HttpClientIo 1.53
    */
    bool isDecidedOrigin(HttpClientConnectionManager mgr, string origin) {
        if (!exists decided_origin || decided_manager !== mgr) {
            return False;
        }
        if (decided_origin != origin) {
            remove decided_origin;
            remove decided_manager;
            return False;
        }
        return True;
    }

    #! Returns @ref True if a request of this code gets no rights from the given caller that continues it (qore#9992)
    /** @param caller the ID of the %Program of the calling code, if it is known

        @since HttpClientIo 1.26
    */
    bool isLimitedFor(*int caller) {
        if (!restricted) {
            return False;
        }
        if (!exists program_id) {
            return True;
        }
        # restricted code can have the ID of the trusted code that called it, and which continues the request now
        return exists caller
            && (caller !== program_id || callers_id != HttpClientOwnerIdentity::hasCallersId());
    }

    #! Continues a request, without the rights of the other participants if restricted code had a part in it (qore#9992)
    /** A request is one of all code that had a part in it: the code that made the operation or its client, or that
        declares the class of one of them, and the code that starts or continues it.  If they are not all the same code
        and one of them is restricted, the request must not have the rights of the others: during the call, every
        connection manager that belongs to a client sends requests only to the origin of that client, whoever the caller
        is.  Otherwise, code that a manager was lent to could have its request sent for the code that
        it gives the request to.

        An operation makes this call for all that it does in a step, and not only for its calls of the manager:
        the methods of a subclass, or of an object given by the restricted code, run between them, and can
        change the connection manager, the target and the starter that the library uses next.  The limit is that
        of the current thread and ends with the call that made it, not earlier and not later, whatever these
        methods do.  Other code that is called meanwhile, such as a callback, is limited as well, and so is a
        request that such code starts, until it ends

        @param starter whom the request is made for; see @ref getStarter()
        @param step the code to call

        @return the return value of \a step

        @par Example:
        @code{.py}
*hash<SocketPollInfo> continuePoll() {
    return HttpClientOwnerIdentity::callLimited(starter, *hash<SocketPollInfo> sub () { return continuePollIntern(); });
}
        @endcode

        @since HttpClientIo 1.26
    */
    static auto callLimited(*HttpClientOwnerIdentity starter, code step) {
        if (!starter || !starter.isLimitedFor(SandboxManager::getCallerProgramId())) {
            return step();
        }
        # the limit of an enclosing call lasts longer than this call
        if (http_client_request_limit) {
            return step();
        }
        HttpClientRequestLimit limit();
        http_client_request_limit := limit;
        return step();
    }

    #! Returns the ID of the %Program that owns a client that is made now
    /** @return
        - the ID of the %Program of the calling code
        - in a trusted build without a caller, that of the current
          @ref HttpClientIo::HttpClientOwnerScope "HttpClientOwnerScope"
        - without a scope, @ref TrustedOwnerId, as for a shared object that is made in a trusted build for whichever
          caller needs it first
        - @ref nothing if the caller is not known and a sandbox governs the code
    */
    static *int getCurrentProgramId() {
        # nothing if a sandbox governs code without a caller: fails closed, no way to this state is known
        return SandboxManager::getCallerProgramId() ?? http_client_owner_program_id
            ?? (SandboxManager::isProcessWideRegistrationAllowed() ? TrustedOwnerId : NOTHING);
    }
}

#! A limit of the requests of the current thread; see callLimited() (qore#9992)
/** Not exported.  The limit is in force while the object exists, which is a local variable of that method
*/
final class HttpClientRequestLimit {
}

#! The clients that library code makes in a trusted build while the object exists belong to the given owner (qore#9899)
/** The scope applies only where the library has no caller: a client that any known code makes in the scope belongs to
    that code.  It applies to every client that library code makes in the scope, also in another trusted build, such as
    a client that a module makes there for whichever caller needs it first: that client belongs to the owner as well.
    The scope is that of the current thread: it does not reach a thread that is started in it

    @par Example:
    @code{.py}
# the callback of a trusted build call of library code
static makeClientIntern(MyObject obj) {
    HttpClientOwnerScope scope(obj.owner);
    obj.makeClient();
}
    @endcode

    @since HttpClientIo 1.16
*/
public final class HttpClientOwnerScope {
    private:internal {
        #! The owner of the enclosing scope
        *int previous;
    }

    #! Begins the scope in the current thread
    /** @param owner the owner

        @throw PERMISSION-DENIED the calling code is not library code in a trusted build, or serves sandboxed code: only
        the library may say for whom it makes a client
    */
    constructor(HttpClientOwnerIdentity owner) {
        if (SandboxManager::isSandboxed() || exists SandboxManager::getCallerProgramId()) {
            throw "PERMISSION-DENIED", "only library code in a trusted build can set the owner of the clients that it "
                "makes";
        }
        previous = http_client_owner_program_id;
        http_client_owner_program_id = owner.getProgramId();
    }

    #! Ends the scope
    destructor() {
        http_client_owner_program_id = previous;
    }

    #! Copying is not supported
    /** @throw COPY-ERROR always
    */
    copy() {
        throw "COPY-ERROR", "HttpClientOwnerScope objects cannot be copied";
    }
}

#! A connection manager call that an I/O thread makes for a request belongs to the code that started it (qore#9992)
/** An I/O thread continues the requests of all code, so library code has no caller there.  A poll operation keeps an
    @ref HttpClientIo::HttpClientOwnerIdentity "HttpClientOwnerIdentity" that it makes when its request is started, and
    has a scope for each call of the connection manager that needs it.  In such a call, the manager decides whether the
    code that started the request is its owner, and so whether the request may go to another origin (for example to
    follow a redirect), as in a call that this code makes itself.  Nothing else depends on the scope, and no other
    manager decides with it.

    This class is meant for library code.  The starter comes from
    @ref HttpClientIo::HttpClientOwnerIdentity::getStarter() "HttpClientOwnerIdentity::getStarter()": it is the code
    that started the request only if this code also made it.  The scope gives no rights to the code of a sandbox, unless
    the sandbox trusts it and no other sandbox governs the start of the request, as such code also owns the clients
    that a connection of other code makes for it.  The scope gives rights and never takes any away; see
    @ref HttpClientIo::HttpClientOwnerIdentity::callLimited() "HttpClientOwnerIdentity::callLimited()" for a request
    in which restricted code had a part.

    The scope must last only for the call of the manager: other code that runs in it and calls the same manager would
    have the rights of the code that started the request.  Made by code that is known, it changes nothing, as that code
    decides what it may do; so only library code on a thread without a caller sets the starter.  The code of a module
    that is not a library module has no caller there either: it could use an identity that it kept from a call by
    trusted code.  The scope is that of the current thread, and must be deleted in it

    @par Example:
    @code{.py}
{
    HttpClientRequestScope scope(mgr, starter);
    stream = mgr.acquireRedirectStream(rf);
}
    @endcode

    @since HttpClientIo 1.26
*/
public final class HttpClientRequestScope {
    private:internal {
        #! The value of the enclosing scope
        *int previous;
        *HttpClientConnectionManager previous_mgr;
        *HttpClientOwnerIdentity previous_starter;

        #! The thread of the scope; not set if neither its begin nor its end changes anything
        *int tid;
    }

    #! Begins a scope without a starter in the current thread: the calls made in it are those of unknown code
    constructor() {
        begin();
    }

    #! Begins the scope in the current thread
    /** @param mgr the connection manager that is called
        @param starter the code that started the request; without it, the request is one of unknown code
    */
    constructor(HttpClientConnectionManager mgr, *HttpClientOwnerIdentity starter) {
        begin(mgr, starter);
    }

    #! Ends the scope
    destructor() {
        # another thread has a scope of its own, or none
        if (exists tid && tid == gettid()) {
            # the scope can have the last reference to its starter or manager, whose release can raise an exception:
            # they are kept until all values of the enclosing scope are set again
            *HttpClientOwnerIdentity starter_pin = http_client_request_starter;
            *HttpClientConnectionManager mgr_pin = http_client_request_manager;
            http_client_request_starter = previous_starter;
            http_client_request_program_id = previous;
            http_client_request_manager = previous_mgr;
        }
    }

    private:internal begin(*HttpClientConnectionManager mgr, *HttpClientOwnerIdentity starter) {
        if (exists SandboxManager::getCallerProgramId()) {
            return;
        }
        previous = http_client_request_program_id;
        previous_mgr = http_client_request_manager;
        previous_starter = http_client_request_starter;
        tid = gettid();
        *int id = starter ? starter.getActingProgramId() : NOTHING;
        # the manager is set last: until then, no manager decides with the ID
        http_client_request_manager = NOTHING;
        http_client_request_program_id = id;
        http_client_request_manager = exists id ? mgr : NOTHING;
        # it decides nothing but the origin decided when the request was started, and only for that manager
        http_client_request_starter = mgr ? starter : NOTHING;
    }

    #! Copying is not supported
    /** @throw COPY-ERROR always
    */
    copy() {
        throw "COPY-ERROR", "HttpClientRequestScope objects cannot be copied";
    }
}

#! The register of the creator proofs that were issued and of their grants (qore#7262, qore#7236)
/** Not public: only HttpClientCreatorProof uses it.  It is referenced by the class's static member and by every proof,
    so it lives as long as any proof that is recorded in it.

    The register serves the clients of all code of the process, so it is a shared object, and it is changed only by
    its own methods, each in an update scope (see @ref Qore::SandboxManager::updateSharedObject()
    "SandboxManager::updateSharedObject()"), with values that come from the proofs and grants given: code that a sandbox
    governs, also one with an isolation domain, can therefore create and release clients when a process-wide
    registration, such as the async I/O logger of the process, reaches the register through a client, while no code can
    change it in other ways (qore#9849)
*/
class HttpClientCreatorProofRegistry {
    public {
        #! the lock of \c issued and \c grants
        Mutex lock();

        #! the proofs issued and not yet destroyed: the serial number of each proof, by the proof's unique hash
        /** A proof is genuine only if the serial number recorded for its hash is its own (see
            HttpClientCreatorProof::genuine()), so an entry that was not removed cannot make another object with the
            same hash genuine; the register holds no object that the code that took a proof created (qore#9849)
        */
        hash<string, int> issued = {};

        #! the serial number of the last proof issued
        int serial = 0;

        #! the grants of proofs to the next client of their target created in a thread (see
        #! HttpClientCreatorProofGrant), by thread, innermost last; each has the \c id of its grant and its \c proof
        hash<string, list<hash<auto>>> grants = {};
    }

    constructor() {
        SandboxManager::shareObject(self);
    }

    #! Records the given proof as issued and returns its serial number; the caller holds \c lock
    int issue(HttpClientCreatorProof proof) {
        string key = get_object_unique_hash(proof);
        return SandboxManager::updateSharedObject(self, int sub () { issued{key} = ++serial; return serial; });
    }

    #! Removes the record of the given proof if it has the proof's serial number; the caller holds \c lock
    withdraw(HttpClientCreatorProof proof, int token) {
        string key = get_object_unique_hash(proof);
        SandboxManager::updateSharedObject(self, sub () {
            if (issued{key} === token) {
                remove issued{key};
            }
        });
    }

    #! Returns True if the given serial number is the one recorded for the given hash; the caller holds \c lock
    bool hasToken(string key, int token) {
        return issued{key} === token;
    }

    #! Adds a grant of the given proof for the current thread; the caller holds \c lock
    addGrant(HttpClientCreatorProofGrant grant, HttpClientCreatorProof proof, int frame) {
        hash<auto> entry = {"id": get_object_unique_hash(grant), "proof": proof, "frame": frame};
        string tid = string(gettid());
        SandboxManager::updateSharedObject(self, sub () { grants{tid} += (entry,); });
    }

    #! Removes the grant at the given position of the list of the current thread; the caller holds \c lock
    removeGrant(int i) {
        string tid = string(gettid());
        SandboxManager::updateSharedObject(self, sub () {
            *list<hash<auto>> l = grants{tid};
            if (i < 0 || i >= l.size()) {
                return;
            }
            splice l, i, 1;
            if (l) {
                grants{tid} = l;
            } else {
                remove grants{tid};
            }
        });
    }
}

#! An opaque proof that the code that created a client passed the caller check of a connection manager (qore#7262)
/** A client that creates its @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager" lazily,
    when it connects or reconnects, or again when it is closed, takes a proof with forClient() when it is created and
    gives it to the manager's constructor each time: a client that trusted code created and lent to restricted code
    therefore keeps working for it, while restricted code that creates a client of its own gets no proof and is refused
    when the client creates its manager, as before.

    A proof is bound to what the code that took it gave: the origin (host and port) of the URL of the client when it was
    created, or of the connection object that creates the client (see
    @ref HttpClientIo::HttpClientCreatorProofGrant "HttpClientCreatorProofGrant"), its proxy, and its CA certificate
    locations.  A manager that is created with a proof for code that could not create one itself checks every
    connection that it creates against them: it connects only to that origin, only through that proxy (or with no
    proxy if the client had none; HTTP/3, which cannot use a proxy, is refused if it had one), and with no other CA
    certificate locations, so restricted code that changes the target, the proxy or the CA locations of a lent client,
    of a lent connection or of its manager, or that obtains the proof, reaches nothing that the client could not; a
    redirect of such a client to the same origin is followed, while one to another origin is refused.  The same holds
    for a manager that trusted code creates with the proof of its client, as a
    @ref RestClientIo::RestClientIo "RestClientIo" client does when it is created: code that the client is lent to is
    bound to the proof's origin, proxy and CA locations, also through a copy of the client with another URL, its
    manager and the redirects of its requests (qore#7295).  A client that is given a shared connection manager takes no
    proof: that manager is bound only if it was created with a proof itself (qore#10332).

    An origin is whether the connection uses TLS, the host and the port: the same host and port with plain HTTP instead
    of TLS, or the other way round, is another origin.  The scheme decides TLS: \c https, \c wss and the secure schemes
    of connection objects that their clients map to \c https (such as \c jsonrpcs, \c yamlrpcs, \c mcps and
    \c a2as) use it; \c http, \c ws and the plain schemes (\c jsonrpc, \c yamlrpc, \c mcp, \c a2a, ...) do not;
    a URL without a scheme uses TLS, as the manager does, and a URL of another scheme allows no origin.  A URL without
    a port has the default port of its TLS mode (443 or 80).  Host names are compared case-insensitively, without a
    trailing dot and IPv6 addresses without their brackets; other spellings of a host (an internationalized name and
    its punycode form, a name and its address) are other hosts.  The host is resolved by the manager as for any client,
    as the code that created the client chose it.

    Only this class issues proofs: its constructor is private, and a proof is genuine only if it is recorded in the
    class's own register (genuine()), so neither an object of another class with the same name and signature nor a
    copy of a proof is accepted.  A proof covers what the code that took it may do: a proof of code restricted from
    the \c FILESYSTEM functional domain does not allow a manager with CA certificate locations.

    @since HttpClientIo 1.0
*/
public final class HttpClientCreatorProof {
    private:internal {
        #! True if the code that took the proof may give a manager CA certificate locations
        bool ca_locations;

        #! the origins that the proof allows, as \c "scheme|host:port" keys (scheme \c http or \c https)
        hash<string, bool> origins;

        #! the proxy that the proof allows, as a \c "scheme|host:port" key, or nothing for none
        *string proxy;

        #! the CA certificate file and directory that the proof allows, if any
        *string ca_file;
        *string ca_path;

        #! the ID of the Program of the code that took the proof, if known (qore#7544)
        *int owner_pgm_id = HttpClientOwnerIdentity::getCurrentProgramId();

        #! the register of the proofs that were issued and of their grants (see HttpClientCreatorProofRegistry)
        static HttpClientCreatorProofRegistry registry();

        #! the register that this proof is recorded in
        /** Each proof keeps a reference to the register, so that the register outlives every proof that is recorded
            in it: a proof can be destroyed after the static members of the class were cleared, when the program ends
            and an object that holds a proof (a client or a connection manager) is released after them (qore#7236)
        */
        HttpClientCreatorProofRegistry reg;

        #! the serial number of this proof, which the register records for it (see
        #! HttpClientCreatorProofRegistry::issued)
        int token;

        #! True for the schemes that use TLS, False for the plain ones, of the schemes that are mapped to HTTP
        const SchemeTls = {
            "http": False, "ws": False, "jsonrpc": False, "jsonrpcio": False, "yamlrpc": False, "yamlrpcio": False,
            "mcp": False, "a2a": False, "sewiows": False, "rest": False,
            "https": True, "wss": True, "jsonrpcs": True, "jsonrpcios": True, "yamlrpcs": True, "yamlrpcios": True,
            "mcps": True, "a2as": True, "sewiowss": True, "rests": True,
        };
    }

    #! Issues a proof
    private:internal constructor(bool ca_locations, hash<string, bool> origins, *hash<auto> opts) {
        self.ca_locations = ca_locations;
        self.origins = origins;
        if (exists opts.proxy) {
            if (opts.proxy.typeCode() != NT_STRING) {
                throw "HTTPCLIENT-OPTION-ERROR", sprintf("option 'proxy' must be a string; got type %y",
                    opts.proxy.type());
            }
            if (opts.proxy.val()) {
                proxy = HttpClientCreatorProof::getProxyKey(opts.proxy);
            }
        }
        ca_file = opts.ssl_ca_file;
        ca_path = opts.ssl_ca_path;
        reg = registry;
        AutoLock al(reg.lock);
        token = reg.issue(self);
    }

    #! Returns the ID of the Program of the code that took the proof, if known (qore#7544)
    /** The connection manager created with the proof is that code's: the code of that Program takes the sockets of its
        connections (see @ref HttpClientIo::HttpClientConnection::getSocket() "HttpClientConnection::getSocket()")

        For trusted code of which the Program is not known, as in a trusted build, this is
        @ref HttpClientIo::HttpClientOwnerIdentity::TrustedOwnerId "HttpClientOwnerIdentity::TrustedOwnerId", which is
        the ID of no Program.

        @since HttpClientIo 1.0
    */
    *int getOwnerProgramId() {
        return owner_pgm_id;
    }

    #! Withdraws the proof
    /** Uses the register that the proof was recorded in, which the proof keeps, so that it works whenever the proof is
        destroyed, also after the static members of the class were cleared at the end of the program (qore#7236)
    */
    destructor() {
        # a destructor raises no exception: a record that cannot be removed matches no other object, as its serial
        # number is this proof's (qore#9849).  If the calling code has used up the time that its cleanups have after a
        # limit of its sandbox, the lock would raise the limit again and leave the record for good, so it is deferred
        try {
            defer_thread_cancel(\withdrawIntern());
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Removes the record of the proof; called with interrupts deferred
    private:internal withdrawIntern() {
        AutoLock al(reg.lock);
        reg.withdraw(self, token);
    }

    #! A copy of a proof is not a proof
    /** @throw PERMISSION-DENIED always
    */
    copy() {
        throw "PERMISSION-DENIED", "an HTTP client creator proof cannot be copied";
    }

    #! Returns a proof for the calling code, bound to the given target
    /** @param url the URL of the target
        @param opts the options that the proof is bound to: \c proxy (the URL of the proxy, if any), \c ssl_ca_file
        and \c ssl_ca_path (the CA certificate locations, if any)

        @return a proof that the calling code passed the caller check of a connection manager

        @note A proof must not be given to code that is not trusted: the managers of the same owner accept it as the
        owner's, and one that was taken in a trusted build is accepted by the managers of all trusted builds

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain
    */
    static HttpClientCreatorProof get(string url, *hash<auto> opts) {
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            throw "PERMISSION-DENIED", "the calling code may not create an HTTP client connection manager, as it is "
                "restricted from the NETWORK functional domain";
        }
        return new HttpClientCreatorProof(!SandboxManager::isLentToRestricted(DOM_FILESYSTEM),
            HttpClientCreatorProof::getOrigins(url), opts);
    }

    #! Returns a proof for the calling code bound to the given target, or nothing if it cannot have one
    /** @param url the URL of the target; with no URL, no proof is returned
        @param opts the options that the proof is bound to (see get())

        @return a proof if the calling code may create a connection manager, otherwise nothing: a client created by
        such code is refused when it creates its manager
    */
    static *HttpClientCreatorProof tryGet(*string url, *hash<auto> opts) {
        if (!url.val() || SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            return;
        }
        return new HttpClientCreatorProof(!SandboxManager::isLentToRestricted(DOM_FILESYSTEM),
            HttpClientCreatorProof::getOrigins(url), opts);
    }

    #! Returns the proof of a client that is being created
    /** In order: the innermost proof that a connection object grants in this thread to the next client of its target
        (see HttpClientCreatorProofGrant) whose origins include the origin of the client's URL, which is taken, so that a
        client of another target that is created in the meantime (to fetch a token, for example) does not take it; else
        a proof for the calling code, bound to the client's URL (tryGet())

        A grant is taken only by trusted code that the code that granted it called itself: the immediate caller of this
        method (the code that creates the client, see @ref Qore::SandboxManager::getImmediateCaller()
        "SandboxManager::getImmediateCaller()") and every frame below it down to the frame of the code that granted the
        proof must be trusted code (library module code, or code of a %Program without a restriction or a sandbox), and
        no closure or call reference that restricted code created may have been called on the way.  Restricted code
        that runs while the granting code runs (a callback, a logger appender or an event listener that restricted code
        supplied), and any client that such code creates, also through library code, therefore does not take the grant,
        which stays for the client of the granting code (qore#7302)

        @param url the URL of the client
        @param opts the options that a proof for the calling code is bound to (see get())

        @return the proof of the client, or nothing

        @note a granted proof is bound to what the connection that grants it fixed when it was created, so code that
        takes it reaches only what that connection's clients can reach
    */
    static *HttpClientCreatorProof forClient(*string url, *hash<auto> opts) {
        if (url.val()) {
            # the origin of the client's URL (a URL has one origin at most)
            *string want = HttpClientCreatorProof::getOrigins(url).firstKey();
            # the outermost frame of the unbroken run of trusted code that creates the client: a grant is taken only if
            # the run reaches the frame of the code that granted it (qore#7302)
            *int trusted_frame = want ? SandboxManager::getImmediateCaller().trusted_frame : NOTHING;
            if (exists trusted_frame) {
                HttpClientCreatorProofRegistry r = registry;
                AutoLock al(r.lock);
                string tid = string(gettid());
                if (*list<hash<auto>> l = r.grants{tid}) {
                    for (int i = l.size() - 1; i >= 0; --i) {
                        HttpClientCreatorProof granted = l[i].proof;
                        if (granted.origins{want} && l[i].frame >= trusted_frame) {
                            r.removeGrant(i);
                            return granted;
                        }
                    }
                }
            }
        }
        return HttpClientCreatorProof::tryGet(url, opts);
    }

    #! Returns True if the given object is a proof that this class issued
    static bool genuine(object proof) {
        if (!(proof instanceof HttpClientCreatorProof)) {
            return False;
        }
        HttpClientCreatorProof p = proof;
        HttpClientCreatorProofRegistry r = registry;
        AutoLock al(r.lock);
        return r.hasToken(get_object_unique_hash(p), p.token);
    }


    #! Returns True if the proof allows connections to the given origin
    /** @param tls True if the connection uses TLS
        @param host the host of the target
        @param port the port of the target
    */
    bool allowsOrigin(bool tls, string host, int port) {
        return origins{HttpClientCreatorProof::getKey(tls, host, port)} ?? False;
    }

    #! Returns the canonical form of an origin, for comparisons; see the class description
    /** @param tls @ref Qore::True "True" if the connection uses TLS
        @param host the host, or the path of a UNIX domain socket
        @param port the port, or 0 for a UNIX domain socket

        @since %HttpClientIo 1.53
    */
    static string getOriginKey(bool tls, string host, int port) {
        return HttpClientCreatorProof::getKey(tls, host, port);
    }

    #! Returns True if the proof allows connections through the given proxy, or with no proxy
    /** @param proxy_info the \c host, \c port and \c ssl of the proxy, or nothing for a connection without a proxy

        @return True if the proxy is the one that the proof is bound to, or if there is none and the proof has none
    */
    bool allowsProxy(*hash<auto> proxy_info) {
        if (!proxy_info) {
            return !exists proxy;
        }
        return exists proxy
            && proxy == HttpClientCreatorProof::getKey(proxy_info.ssl ?? False, proxy_info.host ?? "",
                proxy_info.port ?? 0);
    }

    #! Returns True if the proof allows a connection to the given URL through the given proxy
    /** The origin of the URL and the proxy are derived as for the proof itself (see the class description): this is
        the check for a client that is not created with the proof, such as a synchronous client that a connection
        object creates (see @ref ConnectionProvider::AbstractConnection::checkLentNetworkTarget()
        "AbstractConnection::checkLentNetworkTarget()")

        @param url the URL that the client connects to
        @param proxy_url the URL of the client's proxy, if any

        @return True if the origin of \a url is one that the proof allows and \a proxy_url is its proxy (or both have
        none)

        The URLs checked here (\a url and \a proxy_url alike) allow nothing if they have user information (a
        connection class gives the target URL without it, ex: \c HTTPClient::getURL(UC_TARGET), as the code that
        was lent the connection can set the credentials so that the rendered URL reads as another target), if their
        authority is not of the \c "scheme://authority" form, or, for \a url, if a socket path and a socket
        authority do not match exactly (see socketAuthorityMatches()); an IPv6 host without brackets allows nothing
        (ambiguousHost()), and any error in checking a URL allows nothing.  These checks apply only to the checked
        URLs: the URL that a proof is issued for (a creator's configured URL, also with credentials) and the URL of a
        client that takes a granted proof are derived as before.

        @since HttpClientIo 1.0 (qore#7262); qore#7236 refuses ambiguous URLs
    */
    bool allowsUrl(string url, *string proxy_url) {
        try {
            if (!HttpClientCreatorProof::checkedUrlOk(url)
                    || (proxy_url.val() && !HttpClientCreatorProof::checkedUrlOk(proxy_url))) {
                return False;
            }
            *string key = HttpClientCreatorProof::getOrigins(url, True).firstKey();
            if (!key || !origins{key}) {
                return False;
            }
            if (proxy_url.val()) {
                # an ambiguous or invalid proxy URL has no key and matches nothing, also not a proof's own such proxy
                *string proxy_key = HttpClientCreatorProof::getProxyKey(proxy_url);
                return exists proxy && proxy_key.val() && proxy == proxy_key;
            }
            return !exists proxy;
        } catch (hash<ExceptionInfo> ex) {
            # a URL that cannot be checked (one that is not valid in its encoding, for example) allows nothing
            return False;
        }
    }

    #! Returns True if the proof allows the given CA certificate locations
    /** @param file the CA certificate file, if any
        @param path the CA certificate directory, if any
    */
    bool allowsCaLocations(*string file, *string path) {
        if (!file.val() && !path.val()) {
            return True;
        }
        return ca_locations && HttpClientCreatorProof::isLocation(file, ca_file)
            && HttpClientCreatorProof::isLocation(path, ca_path);
    }

    #! Returns True if a CA certificate location is the one that the proof is bound to
    /** The proof is bound to the location as it was written; a client of code that gets environment variables has it
        with the values of its references
    */
    private:internal static bool isLocation(*string location, *string bound) {
        return (location ?? "") == (bound ?? "")
            || (location_has_reference(bound) && env_vars_allowed() && location == substitute_env_vars(bound));
    }

    #! Grants this proof to the next client created in this thread, while the returned object exists
    /** The grant is taken only by a client that trusted code that the calling code called itself creates (see
        forClient()); it is recorded with the frame of the calling code (see
        @ref Qore::SandboxManager::getImmediateCaller() "SandboxManager::getImmediateCaller()").  Restricted calling
        code, and calling code whose caller is unknown, grants nothing: its grant is never taken (qore#7302)

        @return an object that removes the grant when it goes out of scope, if it was not taken
    */
    HttpClientCreatorProofGrant grantNext() {
        HttpClientCreatorProofGrant grant(self);
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller || caller.restricted) {
            return grant;
        }
        AutoLock al(reg.lock);
        reg.addGrant(grant, self, caller.frame);
        return grant;
    }

    #! Removes the given grant of this proof in this thread if it was not taken (see HttpClientCreatorProofGrant)
    /** The grant is removed also if the calling code has used up the time that its cleanups have after a limit of its
        sandbox: the next client that is created in the thread could take it otherwise

        @param id the ID of the grant: the unique hash of its HttpClientCreatorProofGrant object
    */
    revokeGrant(string id) {
        defer_thread_cancel(\revokeGrantIntern(), id);
    }

    #! Removes a grant of this proof; called with interrupts deferred
    private:internal revokeGrantIntern(string id) {
        AutoLock al(reg.lock);
        string tid = string(gettid());
        *list<hash<auto>> l = reg.grants{tid};
        for (int i = l.size() - 1; i >= 0; --i) {
            if (l[i].id == id && l[i].proof === self) {
                reg.removeGrant(i);
                return;
            }
        }
    }

    #! Returns the key of an origin or a proxy: \c "scheme|host:port"
    private:internal static string getKey(bool tls, string host, int port) {
        return sprintf("%s|%s:%d", tls ? "https" : "http", HttpClientCreatorProof::canonicalHost(host), port);
    }

    #! Returns the canonical form of a host name: lower case, without a trailing dot and IPv6 brackets
    /** A UNIX domain socket path is returned as it is
    */
    private:internal static string canonicalHost(string host) {
        if (host =~ /^\//) {
            return host;
        }
        host = host.lwr();
        if (host =~ /^\[.*\]$/) {
            host = host.substr(1, -1);
        }
        return regex_subst(host, "\\.+$", "");
    }

    #! Returns the origins of the given URL, as \c "host:port" keys
    private:internal static hash<string, bool> getOrigins(string url, *bool strict) {
        hash<auto> u;
        try {
            u = parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            return {};
        }
        if (!u.host.val() || HttpClientCreatorProof::ambiguousHost(url, u.host)) {
            return {};
        }
        # a URL that is checked against a proof (allowsUrl()) gives a socket path only with a canonical socket
        # authority, and a socket authority only a socket path (qore#7236)
        if (strict && !HttpClientCreatorProof::socketAuthorityMatches(url, u)) {
            return {};
        }
        # a UNIX domain socket target: plain HTTP with port 0, as the manager connects to it
        if (!u.port && u.host =~ /^\//) {
            return (u.protocol ?? "http") == "http" ? {HttpClientCreatorProof::getKey(False, u.host, 0): True} : {};
        }
        *bool tls = SchemeTls{(u.protocol ?? "https").lwr()};
        if (!exists tls) {
            return {};
        }
        return {HttpClientCreatorProof::getKey(tls, u.host, u.port ?? (tls ? 443 : 80)): True};
    }

    #! Returns True if a URL that allowsUrl() checks has an authority and no user information (qore#7236)
    /** The URL must be of the \c "scheme://authority" form, the authority (ending at the first \c "/", \c "?" or
        \c "#") must have no \c "@" and must not be followed by \c "?" or \c "#" (which a client reads as part of the
        host when a path follows), and parse_url() must give no user name or password: a URL that a client renders
        with its credentials, which the code that was lent the connection can set (a password with \c "@host:port/"
        or \c "@host?"), can be read as another target

        @param url the URL

        @return True if the URL has an authority without user information; any error gives False
    */
    private:internal static bool checkedUrlOk(string url) {
        try {
            *list<*string> m = url =~ x/^[A-Za-z][-A-Za-z0-9+.]*:\/\/([^\/?#]*)/;
            if (!m || !(m[0] ?? "").val() || (m[0] ?? "") =~ /@/) {
                return False;
            }
            # an authority followed by "?" or "#" is ambiguous: a client's URL with a path after it can have another
            # host and port than the URL without the path, as a target-only URL is given (qore#7236): QoreURL takes a
            # "?" or "/" followed by an "@" and a ":" as part of a password, and before qore#8827 it ended the
            # authority neither at a "#" nor at a "?" that a "/" followed
            if (url =~ /^[A-Za-z][-A-Za-z0-9+.]*:\/\/[^\/?#]*[?#]/) {
                return False;
            }
            hash<auto> u = parse_url(url);
            return !exists u.username && !exists u.password;
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
    }

    #! Returns True if a URL gives a UNIX domain socket path exactly when its authority is a canonical socket authority
    /** The host and port after the user information must be \c "socket=" followed by the path that parse_url() gives
        with every reserved character encoded (as @ref Qore::encode_url() "encode_url(path, True)" and
        @ref Qore::HTTPClient::getURL() "HTTPClient::getURL()" give it), with no port, so that the path is the only
        one that the URL can be read as: a raw \c "@", \c "%", \c ":", \c "#" or \c "?" in the path, or an encoded
        path that decodes to another path, does not match; and a URL whose authority is not a socket authority must not
        give a socket path (qore#7236)

        @param url the URL
        @param u the parsed URL

        @return True if the socket path and the socket authority match (or the URL has neither); any error gives False
    */
    private:internal static bool socketAuthorityMatches(string url, hash<auto> u) {
        try {
            string hostport = (url =~ x/^[^\/]*\/\/([^\/?#]*)/)[0] ?? "";
            int at = hostport.rfind("@");
            if (at >= 0) {
                hostport = hostport.substr(at + 1);
            }
            bool socket_authority = hostport.lwr().equalPartial("socket=");
            bool socket_path = (u.host ?? "") =~ /^\//;
            if (!socket_authority && !socket_path) {
                return True;
            }
            return socket_authority && socket_path && !u.port && hostport == "socket=" + encode_url(u.host, True);
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
    }

    #! Returns True if the host of a URL is an IPv6 address without brackets
    /** Its end and the start of the port cannot be told apart, so such a URL allows nothing (a client can render an
        IPv6 host without brackets; RFC 3986 requires them)
    */
    private:internal static bool ambiguousHost(string url, string host) {
        # a URL that is not valid in its encoding cannot be checked: it is ambiguous (qore#6553)
        try {
            if (host !~ /:/ || host =~ /^\//) {
                return False;
            }
            # the host and port of the authority follow its last "@": userinfo can hold brackets too
            string hostport = (url =~ x/^[^\/]*\/\/([^\/?#]*)/)[0] ?? "";
            int at = hostport.rfind("@");
            if (at >= 0) {
                hostport = hostport.substr(at + 1);
            }
            return hostport !~ /^\[/;
        } catch (hash<ExceptionInfo> ex) {
            return True;
        }
    }

    #! Returns the \c "host:port" key of a proxy URL
    private:internal static *string getProxyKey(string url) {
        hash<auto> u;
        try {
            u = parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            return "";
        }
        if (!u.host.val() || HttpClientCreatorProof::ambiguousHost(url, u.host)) {
            return "";
        }
        bool tls = (u.protocol == "https");
        return HttpClientCreatorProof::getKey(tls, u.host, u.port ?? (tls ? 443 : 80));
    }
}

#! The grant of a proof to the next client that the code of a connection object creates in this thread (qore#7262)
/** A connection object takes a proof when it is created, bound to its URL, and grants it with
    @ref HttpClientIo::HttpClientCreatorProof::grantNext() "HttpClientCreatorProof::grantNext()" while it creates its
    client in @ref ConnectionProvider::AbstractConnection::get() "get()" or
    @ref ConnectionProvider::AbstractConnection::getAsync() "getAsync()", also for restricted code that was lent the
    connection: the first client of its target created in this thread takes it (see
    @ref HttpClientIo::HttpClientCreatorProof::forClient() "HttpClientCreatorProof::forClient()"), if trusted code that
    the connection's code called itself creates it, never restricted code that runs meanwhile (a callback that
    restricted code supplied) or a client that such code creates (qore#7302).  The proof is never
    handed to the code of the connection's class, so code that derives a class from it cannot read it, and it is bound
    to the connection's URL when it was created, so changing the connection's URL or options does not move it.

    @since HttpClientIo 1.0
*/
public final class HttpClientCreatorProofGrant {
    private:internal {
        HttpClientCreatorProof proof;
    }

    #! Records the grant (see HttpClientCreatorProof::grantNext())
    constructor(HttpClientCreatorProof proof) {
        self.proof = proof;
    }

    #! Removes the grant if it was not taken
    destructor() {
        proof.revokeGrant(get_object_unique_hash(self));
    }
}
}
