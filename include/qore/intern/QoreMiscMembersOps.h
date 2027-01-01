/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMiscMembersOps.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QOREMISCMEMBERSOPS_H
#define _QORE_INTERN_QOREMISCMEMBERSOPS_H

#include <qore/AbstractQoreNode.h>
#include <qore/AutoVLock.h>
#include <qore/BinaryNode.h>
#include <qore/CallReferenceNode.h>
#include <qore/DBI.h>
#include <qore/Datasource.h>
#include <qore/DateTime.h>
#include <qore/HttpClientConnection.h>
#include <qore/ParseOptionMap.h>
#include <qore/QoreClass.h>
#include <qore/QoreEncoding.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/QoreSSLCertificate.h>
#include <qore/QoreURL.h>
#include <qore/SocketPollOperation.h>
#include <qore/UnicodeCharacterIterator.h>
#include <qore/qore_thread.h>


#include <utility>

struct DataWatchPendingNote;

/** The non-virtual DLLLOCAL member functions of several classes were declared in the public headers although no module can call them (they are
    not exported); they are members of the classes below, in the implementation of the library.  Each class is a friend
    of the class it serves; call an operation through a temporary object:

    @code
    qore_url_ops(url).reset();
    @endcode

    A function that stays out of line is a static fooImpl(Cls* b, ...) with an inline wrapper, so that the temporary is
    optimized away and the call costs what the member function cost (a temporary whose address a call takes makes GCC
    add a stack-protector canary to the caller).
*/

//! The library-internal operations of AbstractQoreNode (qore#4380)
class qore_abstract_node_ops {
public:
    //! the object
    AbstractQoreNode* b;

    DLLLOCAL explicit qore_abstract_node_ops(AbstractQoreNode* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_abstract_node_ops(H& holder) : qore_abstract_node_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_abstract_node_ops(const AbstractQoreNode* n_b) : b(const_cast<AbstractQoreNode*>(n_b)) {
    }

    DLLLOCAL explicit qore_abstract_node_ops(AbstractQoreNode& r) : b(&r) {
    }

    DLLLOCAL explicit qore_abstract_node_ops(const AbstractQoreNode& r) : b(const_cast<AbstractQoreNode*>(&r)) {
    }

    //! optionally evaluates the argument with RuntimeConfig
    /** return value requires a dereference if needs_deref is true
        @param rc the runtime configuration
        @param needs_deref this is an output parameter, if needs_deref is true then the value returned must be dereferenced
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @see ValueEvalRefHolder
    */
    DLLLOCAL static QoreValue evalImpl(AbstractQoreNode* b, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink);
    DLLLOCAL QoreValue eval(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) {
        return evalImpl(b, rc, needs_deref, xsink);
    }

    //! Returns the value that a weak reference that an evaluation returned refers to, as eval() returns it
    /** @param rv the value that the evaluation returned
        @param needs_deref whether \a rv is owned; set to whether the value returned is
        @param xsink for an exception that the release of \a rv raises

        A value that is not a weak reference is returned as it is (qore#8056)
    */
    DLLLOCAL static QoreValue resolveEvalResult(QoreValue rv, bool& needs_deref, ExceptionSink* xsink);

};

//! The library-internal operations of AutoVLock (qore#4380)
class qore_auto_vlock_ops {
public:
    //! the object
    AutoVLock* b;

    DLLLOCAL explicit qore_auto_vlock_ops(AutoVLock* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_auto_vlock_ops(H& holder) : qore_auto_vlock_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_auto_vlock_ops(const AutoVLock* n_b) : b(const_cast<AutoVLock*>(n_b)) {
    }

    DLLLOCAL explicit qore_auto_vlock_ops(AutoVLock& r) : b(&r) {
    }

    DLLLOCAL explicit qore_auto_vlock_ops(const AutoVLock& r) : b(const_cast<AutoVLock*>(&r)) {
    }

    //! gets the current object
    DLLLOCAL static QoreObject* getObjectImpl(AutoVLock* b);
    DLLLOCAL QoreObject* getObject() {
        return getObjectImpl(b);
    }

    //! gets the current read-write lock
    /** inline: the += operator reads it for each merge into an object (qore#7107)
    */
    DLLLOCAL QoreVarRWLock* getRWL() {
        return b->lock.getRWL();
    }

    //! adds an object member notification entry, internal-only
    /** @param o the object to add
         @param member the member that was changed (must be in QCS_DEFAULT encoding)
    */
    DLLLOCAL static void addMemberNotificationImpl(AutoVLock* b, QoreObject* o, const char* member);
    DLLLOCAL void addMemberNotification(QoreObject* o, const char* member) {
        addMemberNotificationImpl(b, o, member);
    }

    //! makes the record of the write of a member of an object that a data breakpoint watches for the other Programs
    //! when the lock is released, after the value is stored (qore_data_watch_publish_object_write(), qore#5565)
    DLLLOCAL static void addDataWatchNoteImpl(AutoVLock* b, const DataWatchPendingNote& note);
    DLLLOCAL void addDataWatchNote(const DataWatchPendingNote& note) {
        addDataWatchNoteImpl(b, note);
    }

    //! drops the member notifications added, for a store that is made again, which adds them again (qore#7391)
    /** Those noted before a lock handoff are kept, as the store that is made again does not add them again.  The
        weak references to the receivers are released when the lock has been released
    */
    DLLLOCAL static void dropMemberNotificationsImpl(AutoVLock* b);
    DLLLOCAL void dropMemberNotifications() {
        dropMemberNotificationsImpl(b);
    }

    //! leaves the lock locked and the object referenced and clears the object and lock pointers
    DLLLOCAL static void clearImpl(AutoVLock* b);
    DLLLOCAL void clear() {
        clearImpl(b);
    }

    //! sets the current object (for dereference) and lock
    DLLLOCAL static void setImpl(AutoVLock* b, QoreObject* n_o, QoreVarRWLock* n_rwl);
    DLLLOCAL void set(QoreObject* n_o, QoreVarRWLock* n_rwl) {
        setImpl(b, n_o, n_rwl);
    }

    //! sets the current lock
    DLLLOCAL static void setImpl(AutoVLock* b, QoreVarRWLock* n_rwl);
    DLLLOCAL void set(QoreVarRWLock* n_rwl) {
        setImpl(b, n_rwl);
    }

};

//! The library-internal operations of BinaryNode (qore#4380)
class qore_binary_node_ops {
public:
    //! the object
    BinaryNode* b;

    DLLLOCAL explicit qore_binary_node_ops(BinaryNode* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_binary_node_ops(H& holder) : qore_binary_node_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_binary_node_ops(const BinaryNode* n_b) : b(const_cast<BinaryNode*>(n_b)) {
    }

    DLLLOCAL explicit qore_binary_node_ops(BinaryNode& r) : b(&r) {
    }

    DLLLOCAL explicit qore_binary_node_ops(const BinaryNode& r) : b(const_cast<BinaryNode*>(&r)) {
    }

    DLLLOCAL static void checkOffsetImpl(BinaryNode* b, qore_offset_t& offset);
    DLLLOCAL void checkOffset(qore_offset_t& offset) {
        checkOffsetImpl(b, offset);
    }

    DLLLOCAL static void checkOffsetImpl(BinaryNode* b, qore_offset_t& offset, qore_offset_t& num);
    DLLLOCAL void checkOffset(qore_offset_t& offset, qore_offset_t& num) {
        checkOffsetImpl(b, offset, num);
    }

};

//! The library-internal operations of ResolvedCallReferenceNode (qore#4380)
class qore_resolved_call_reference_node_ops {
public:
    //! the object
    ResolvedCallReferenceNode* b;

    DLLLOCAL explicit qore_resolved_call_reference_node_ops(ResolvedCallReferenceNode* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_resolved_call_reference_node_ops(H& holder) : qore_resolved_call_reference_node_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_resolved_call_reference_node_ops(const ResolvedCallReferenceNode* n_b) : b(const_cast<ResolvedCallReferenceNode*>(n_b)) {
    }

    DLLLOCAL explicit qore_resolved_call_reference_node_ops(ResolvedCallReferenceNode& r) : b(&r) {
    }

    DLLLOCAL explicit qore_resolved_call_reference_node_ops(const ResolvedCallReferenceNode& r) : b(const_cast<ResolvedCallReferenceNode*>(&r)) {
    }

    //! Internal invocation by a parsed operation with an immutable compatibility policy.
    DLLLOCAL static QoreValue invokeLexicalImpl(ResolvedCallReferenceNode* b, const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy);
    DLLLOCAL QoreValue invokeLexical(const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) {
        return invokeLexicalImpl(b, args, xsink, policy);
    }

};

//! The library-internal operations of DBIDriverList (qore#4380)
class qore_dbi_driver_list_ops {
public:
    //! the object
    DBIDriverList* b;

    DLLLOCAL explicit qore_dbi_driver_list_ops(DBIDriverList* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_dbi_driver_list_ops(H& holder) : qore_dbi_driver_list_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_dbi_driver_list_ops(const DBIDriverList* n_b) : b(const_cast<DBIDriverList*>(n_b)) {
    }

    DLLLOCAL explicit qore_dbi_driver_list_ops(DBIDriverList& r) : b(&r) {
    }

    DLLLOCAL explicit qore_dbi_driver_list_ops(const DBIDriverList& r) : b(const_cast<DBIDriverList*>(&r)) {
    }

    DLLLOCAL static DBIDriver* find_internImpl(DBIDriverList* b, const char* name);
    DLLLOCAL DBIDriver* find_intern(const char* name) {
        return find_internImpl(b, name);
    }

    DLLLOCAL static QoreListNode* getDriverListImpl(DBIDriverList* b);
    DLLLOCAL QoreListNode* getDriverList() {
        return getDriverListImpl(b);
    }

};

//! The library-internal operations of Datasource (qore#4380)
class qore_datasource_ops {
public:
    //! the object
    Datasource* b;

    DLLLOCAL explicit qore_datasource_ops(Datasource* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_datasource_ops(H& holder) : qore_datasource_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_datasource_ops(const Datasource* n_b) : b(const_cast<Datasource*>(n_b)) {
    }

    DLLLOCAL explicit qore_datasource_ops(Datasource& r) : b(&r) {
    }

    DLLLOCAL explicit qore_datasource_ops(const Datasource& r) : b(const_cast<Datasource*>(&r)) {
    }

    //! this helper method shares code for exec() and execRaw() methods
    DLLLOCAL static QoreValue exec_internalImpl(Datasource* b, bool doBind, const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreValue exec_internal(bool doBind, const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink) {
        return exec_internalImpl(b, doBind, query_str, args, xsink);
    }

    //! returns the mutation observer context for this datasource or nullptr; internal only
    DLLLOCAL static SqlMutationContext* getMutationContextImpl(Datasource* b);
    DLLLOCAL SqlMutationContext* getMutationContext() {
        return getMutationContextImpl(b);
    }

    //! returns the mutation observer context, creating it if necessary; internal only
    DLLLOCAL static SqlMutationContext* getOrCreateMutationContextImpl(Datasource* b);
    DLLLOCAL SqlMutationContext* getOrCreateMutationContext() {
        return getOrCreateMutationContextImpl(b);
    }

    //! replaces the mutation observer context; takes ownership of the reference; internal only
    DLLLOCAL static void setMutationContextImpl(Datasource* b, SqlMutationContext* ctx, ExceptionSink* xsink);
    DLLLOCAL void setMutationContext(SqlMutationContext* ctx, ExceptionSink* xsink) {
        setMutationContextImpl(b, ctx, xsink);
    }

};

//! The library-internal operations of DateTime (qore#4380)
class qore_date_time_ops {
public:
    //! the object
    DateTime* b;

    DLLLOCAL explicit qore_date_time_ops(DateTime* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_date_time_ops(H& holder) : qore_date_time_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_date_time_ops(const DateTime* n_b) : b(const_cast<DateTime*>(n_b)) {
    }

    DLLLOCAL explicit qore_date_time_ops(DateTime& r) : b(&r) {
    }

    DLLLOCAL explicit qore_date_time_ops(const DateTime& r) : b(const_cast<DateTime*>(&r)) {
    }

    DLLLOCAL static void setDateLiteralImpl(DateTime* b, int64 date);
    DLLLOCAL void setDateLiteral(int64 date) {
        setDateLiteralImpl(b, date);
    }

    DLLLOCAL static void setRelativeDateLiteralImpl(DateTime* b, int64 date);
    DLLLOCAL void setRelativeDateLiteral(int64 date) {
        setRelativeDateLiteralImpl(b, date);
    }

    //! truncates (if \a round is false) or rounds the value in place to the unit given by a Qore::DateUnit value
    //! (qore#2947)
    /** @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int roundTo(const QoreValue unit, bool round, ExceptionSink* xsink);

    //! sets the value in place to the start of its day, as truncation to DateUnit::Day does: <date>::midnight()
    //! and get_midnight() (qore#8165)
    DLLLOCAL void setMidnight();

};

//! Gives up a streamed request whose submission is not completed
/** After the request was submitted, only an allocation can fail (std::bad_alloc).  The caller gets no stream ID then and
    cannot give the request up, whose body would never end (qore#9734).
*/
class HttpStreamedSubmitGuard {
public:
    DLLLOCAL HttpStreamedSubmitGuard(HttpClientConnectionBase* conn, int64_t stream_id)
            : conn(conn), stream_id(stream_id) {
    }

    DLLLOCAL ~HttpStreamedSubmitGuard() {
        if (conn) {
            ExceptionSink xsink;
            conn->cancelRequest(stream_id, &xsink);
            xsink.clear();
        }
    }

    HttpStreamedSubmitGuard(const HttpStreamedSubmitGuard&) = delete;
    HttpStreamedSubmitGuard& operator=(const HttpStreamedSubmitGuard&) = delete;

    //! The caller has the stream ID and ends the request
    DLLLOCAL void dismiss() {
        conn = nullptr;
    }

private:
    HttpClientConnectionBase* conn;
    int64_t stream_id;
};

//! The library-internal operations of HttpClientConnectionBase (qore#4380)
class qore_http_client_connection_base_ops {
public:
    //! the object
    HttpClientConnectionBase* b;

    DLLLOCAL explicit qore_http_client_connection_base_ops(HttpClientConnectionBase* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_http_client_connection_base_ops(H& holder) : qore_http_client_connection_base_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_http_client_connection_base_ops(const HttpClientConnectionBase* n_b) : b(const_cast<HttpClientConnectionBase*>(n_b)) {
    }

    DLLLOCAL explicit qore_http_client_connection_base_ops(HttpClientConnectionBase& r) : b(&r) {
    }

    DLLLOCAL explicit qore_http_client_connection_base_ops(const HttpClientConnectionBase& r) : b(const_cast<HttpClientConnectionBase*>(&r)) {
    }

    //! Checks that the network sandbox of the calling code allows it to use the connection
    /** A connection is checked against the network sandbox of the code that opens it; a connection pool hands it to
        later callers, whose code can run under another sandbox, so the pool calls this before it hands the
        connection to a caller.  The connection's destinations are checked as a new connection to them would be,
        with the sandbox as it is configured now.

        @param sm the network sandbox of the calling code (see SandboxManager::callWithSystemPolicy() for trusted
        code), or nullptr if it has none
        @param xsink raises \c NETWORK-ACCESS-DENIED if the sandbox denies a destination of the connection

        @return 0 if the calling code may use the connection: it has no sandbox, its sandbox allows every
        destination of the connection, or the connection is still being made for code under the same sandbox, which
        the connect checks itself; -1 if the sandbox denies a destination of the connection (an exception is raised);
        1 if the sandbox cannot decide on the connection (no exception is raised): it is still being made for code
        under another sandbox, or it leads to a destination that was not resolved, such as the destination of a
        proxy connection made without a sandbox

        @since %Qore 3.0
    */
    DLLLOCAL static int checkSandboxUseImpl(HttpClientConnectionBase* b, QoreSandboxManager* sm, ExceptionSink* xsink);
    DLLLOCAL int checkSandboxUse(QoreSandboxManager* sm, ExceptionSink* xsink) {
        return checkSandboxUseImpl(b, sm, xsink);
    }

    //! Makes this connection one opened for the code that @a from was opened for
    /** For a connection that takes over the socket of another one, such as the connection a negotiated protocol
        hands over to, which can be created in another thread than the connection it takes over

        @since %Qore 3.0
    */
    DLLLOCAL static void inheritOpenerImpl(HttpClientConnectionBase* b, const HttpClientConnectionBase& from);
    DLLLOCAL void inheritOpener(const HttpClientConnectionBase& from) {
        inheritOpenerImpl(b, from);
    }

    //! Releases a stream slot if one is reserved; for the Qore-level API, which code of any kind can call
    /** Like HttpClientConnectionBase::releaseStreamReservation(), without its assertion: a script can call the Qore
        method \c HttpClientConnectionBase::releaseStreamReservation() on a connection with no reservation, which
        leaves the count at 0 (qore#7309)

        @return true if a reservation was released

        @since %Qore 3.0
    */
    DLLLOCAL static bool tryReleaseStreamReservationImpl(HttpClientConnectionBase* b);
    //! Holds the connection against its idle timeout if it accepts requests (qore#9677)
    /** The state is checked and the hold is set in one step, so that an idle close cannot begin in between; the hold
        is released with HttpClientConnectionBase::setIdleCloseHold()

        @return true if the connection is held, false if it is draining, closed or closing for its idle timeout

        @since %Qore 3.0
    */
    DLLLOCAL static bool tryHoldIdleCloseImpl(HttpClientConnectionBase* b);
    DLLLOCAL bool tryHoldIdleClose() {
        return tryHoldIdleCloseImpl(b);
    }

    //! Returns true if the connection is held against its idle timeout (qore#9677)
    /** @since %Qore 3.0
    */
    DLLLOCAL static bool isIdleCloseHeldImpl(const HttpClientConnectionBase* b);
    DLLLOCAL bool isIdleCloseHeld() const {
        return isIdleCloseHeldImpl(b);
    }

    //! Marks the start and the end of the sending of a request body by the calling thread (see @ref HttpBodySendScope)
    /** @since %Qore 3.0
    */
    DLLLOCAL static void beginBodySendImpl(HttpClientConnectionBase* b);
    DLLLOCAL static void endBodySendImpl(HttpClientConnectionBase* b);

    //! Returns true if no request uses the connection: none has reserved a stream, is active or is sending its body
    /** The reservations are read before the active streams, as a submit counts its active stream before it releases its
        reservation; the body of a request can be sent after its response has ended (qore#9919)

        @since %Qore 3.0
    */
    DLLLOCAL static bool isIdleImpl(const HttpClientConnectionBase* b);
    DLLLOCAL bool isIdle() const {
        return isIdleImpl(b);
    }

    DLLLOCAL bool tryReleaseStreamReservation() {
        return tryReleaseStreamReservationImpl(b);
    }

    //! Releases the pending streaming-send slot of a reservation, and not its stream slot
    /** Called by a HttpClientConnectionBase::submitRequestStreamingSend() that fails before its pending streaming-send
        slot became the active streaming-send state (HttpClientConnectionBase::beginStreamingSend()); the stream slot
        stays reserved for the caller, which releases it after the submit (qore#7309)

        @since %Qore 3.0
    */
    DLLLOCAL static void releasePendingStreamingSendImpl(HttpClientConnectionBase* b);
    DLLLOCAL void releasePendingStreamingSend() {
        releasePendingStreamingSendImpl(b);
    }

};

//! Keeps a connection from being closed as idle while a request body is sent on it (qore#9919)
/** The server can answer the request before the body has ended; no stream is active then, but the connection is in use.
    The caller keeps the connection referenced for the life of the object.
*/
class HttpBodySendScope {
public:
    DLLLOCAL explicit HttpBodySendScope(HttpClientConnectionBase* conn) : conn(conn) {
        qore_http_client_connection_base_ops::beginBodySendImpl(conn);
    }

    DLLLOCAL ~HttpBodySendScope() {
        end();
    }

    HttpBodySendScope(const HttpBodySendScope&) = delete;
    HttpBodySendScope& operator=(const HttpBodySendScope&) = delete;

    //! The sending has ended
    DLLLOCAL void end() {
        if (conn) {
            qore_http_client_connection_base_ops::endBodySendImpl(conn);
            conn = nullptr;
        }
    }

private:
    HttpClientConnectionBase* conn;
};

//! The library-internal operations of ParseOptionMap (qore#4380)
class qore_parse_option_map_ops {
public:
    //! the object
    ParseOptionMap* b;

    DLLLOCAL explicit qore_parse_option_map_ops(ParseOptionMap* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_parse_option_map_ops(H& holder) : qore_parse_option_map_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_parse_option_map_ops(const ParseOptionMap* n_b) : b(const_cast<ParseOptionMap*>(n_b)) {
    }

    DLLLOCAL explicit qore_parse_option_map_ops(ParseOptionMap& r) : b(&r) {
    }

    DLLLOCAL explicit qore_parse_option_map_ops(const ParseOptionMap& r) : b(const_cast<ParseOptionMap*>(&r)) {
    }

    DLLLOCAL static QoreHashNode* getCodeToStringMap();

    DLLLOCAL static QoreHashNode* getStringToCodeMap();

    DLLLOCAL static void static_init();

};

//! The library-internal operations of QoreMethod (qore#4380)
class qore_method_ops {
public:
    //! the object
    QoreMethod* b;

    DLLLOCAL explicit qore_method_ops(QoreMethod* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_method_ops(H& holder) : qore_method_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_method_ops(const QoreMethod* n_b) : b(const_cast<QoreMethod*>(n_b)) {
    }

    DLLLOCAL explicit qore_method_ops(QoreMethod& r) : b(&r) {
    }

    DLLLOCAL explicit qore_method_ops(const QoreMethod& r) : b(const_cast<QoreMethod*>(&r)) {
    }

    DLLLOCAL static QoreMethod* copyImpl(QoreMethod* b, const QoreClass* p_class);
    DLLLOCAL QoreMethod* copy(const QoreClass* p_class) {
        return copyImpl(b, p_class);
    }

    DLLLOCAL static bool inMethodImpl(QoreMethod* b, const QoreObject* self);
    DLLLOCAL bool inMethod(const QoreObject* self) {
        return inMethodImpl(b, self);
    }

    DLLLOCAL static void assign_classImpl(QoreMethod* b, const QoreClass* p_class);
    DLLLOCAL void assign_class(const QoreClass* p_class) {
        assign_classImpl(b, p_class);
    }

};

//! The library-internal operations of QoreEncodingManager (qore#4380)
class qore_encoding_manager_ops {
public:
    //! the object
    QoreEncodingManager* b;

    DLLLOCAL explicit qore_encoding_manager_ops(QoreEncodingManager* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_encoding_manager_ops(H& holder) : qore_encoding_manager_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_encoding_manager_ops(const QoreEncodingManager* n_b) : b(const_cast<QoreEncodingManager*>(n_b)) {
    }

    DLLLOCAL explicit qore_encoding_manager_ops(QoreEncodingManager& r) : b(&r) {
    }

    DLLLOCAL explicit qore_encoding_manager_ops(const QoreEncodingManager& r) : b(const_cast<QoreEncodingManager*>(&r)) {
    }

    //! finds an encoding if it exists (also looks up against alias names); returns nullptr if it does not
    DLLLOCAL static const QoreEncoding* find(const char* name);

    DLLLOCAL static const QoreEncoding* findUnlocked(const char* name);

    DLLLOCAL static void init(const char* def);

};

class QoreSSLTrustStore;

//! The library-internal operations of QoreHttpClientObject (qore#4380)
class qore_http_client_object_ops {
public:
    //! the object
    QoreHttpClientObject* b;

    DLLLOCAL explicit qore_http_client_object_ops(QoreHttpClientObject* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_http_client_object_ops(H& holder) : qore_http_client_object_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_http_client_object_ops(const QoreHttpClientObject* n_b) : b(const_cast<QoreHttpClientObject*>(n_b)) {
    }

    DLLLOCAL explicit qore_http_client_object_ops(QoreHttpClientObject& r) : b(&r) {
    }

    DLLLOCAL explicit qore_http_client_object_ops(const QoreHttpClientObject& r) : b(const_cast<QoreHttpClientObject*>(&r)) {
    }

    //! Returns the configuration, with a trust store object created for the code that calls a method of \a receiver
    DLLLOCAL static QoreHashNode* getConfigImpl(const QoreHttpClientObject* b, const QoreObject* receiver);
    DLLLOCAL QoreHashNode* getConfig(const QoreObject* receiver) const {
        return getConfigImpl(b, receiver);
    }

    //! Returns the CA certificates of the client as a trust store, or nullptr if it has none or an exception was raised
    /** Without a trust store of its own, the client has CA locations: they are read without the policy of the calling
        code, as they are read for the client's own connections; an exception does not tell them.  The caller owns the
        reference returned
    */
    DLLLOCAL QoreSSLTrustStore* getCaTrustStore(ExceptionSink* xsink) const;

    //! Returns the TLS client credentials supplied as objects at construction, if any, and their permitted origins
    /** The caller owns the references written to \a cert, \a key and \a origins when the function returns true;
        nothing is written when it returns false.  The private key is passed as its object reference without reading
        key material out of it
    */
    DLLLOCAL bool getOriginTlsCredentials(QoreSSLCertificate*& cert, QoreSSLPrivateKey*& key,
        QoreListNode*& origins) const;

    //! Returns the standard HTTP reason phrase for a status code.
    /** @since %Qore 3.0
    */
    DLLLOCAL static const char* getHttpStatusMessage(int code);

    DLLLOCAL static void static_init();

    DLLLOCAL static void cleanupImpl(QoreHttpClientObject* b, ExceptionSink* xsink);
    DLLLOCAL void cleanup(ExceptionSink* xsink) {
        cleanupImpl(b, xsink);
    }

    //! Closes the connections as QoreHttpClientObject::disconnect() does, but a persistent client stays persistent
    DLLLOCAL static void closeConnectionsImpl(QoreHttpClientObject* b);
    DLLLOCAL void closeConnections() {
        closeConnectionsImpl(b);
    }

    DLLLOCAL static void addSensitiveHeadersImpl(QoreHttpClientObject* b, const QoreListNode* names,
            ExceptionSink* xsink);
    DLLLOCAL void addSensitiveHeaders(const QoreListNode* names, ExceptionSink* xsink) {
        addSensitiveHeadersImpl(b, names, xsink);
    }

    DLLLOCAL static QoreListNode* getSensitiveHeadersImpl(const QoreHttpClientObject* b);
    DLLLOCAL QoreListNode* getSensitiveHeaders() const {
        return getSensitiveHeadersImpl(b);
    }

#ifdef DEBUG
    //! Test hook of dbg_http_client_stream_hold(): reserves, reads or releases a stream of a connection of the client
    /** @param action 1: reserves a stream of a connection to the client's target, as another request of its
        connection manager does (acquireConnectionAsyncRef(): a pooled connection, or a new one that is not ready
        yet), and holds it with a reference; 0: reads the reservations of the held connection; -1: releases the held
        reservation and reference

        @return the reservations of the held connection after the action (its pending stream count), or -1 if no
        connection is held

        @since %Qore 3.0 (qore#7309)
    */
    DLLLOCAL static int64 dbgStreamHoldImpl(QoreHttpClientObject* b, int64 action, ExceptionSink* xsink);
    DLLLOCAL int64 dbgStreamHold(int64 action, ExceptionSink* xsink) {
        return dbgStreamHoldImpl(b, action, xsink);
    }

    //! Test hook of dbg_http_hold_at(): returns the pinned connection's poll operation object pointer (compared only)
    DLLLOCAL static const void* dbgPinnedPollOpKeyImpl(const QoreHttpClientObject* b);
    DLLLOCAL const void* dbgPinnedPollOpKey() const {
        return dbgPinnedPollOpKeyImpl(b);
    }

    //! Test hook of dbg_http_hold_at(): returns the pinned connection's AbstractHttpPollConnectionPriv* (compared only)
    DLLLOCAL static const void* dbgPinnedConnectionKeyImpl(const QoreHttpClientObject* b);
    DLLLOCAL const void* dbgPinnedConnectionKey() const {
        return dbgPinnedConnectionKeyImpl(b);
    }
#endif
};

//! The library-internal operations of QoreSSLCertificate (qore#4380)
class qore_ssl_certificate_ops {
public:
    //! the object
    QoreSSLCertificate* b;

    DLLLOCAL explicit qore_ssl_certificate_ops(QoreSSLCertificate* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_ssl_certificate_ops(H& holder) : qore_ssl_certificate_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_ssl_certificate_ops(const QoreSSLCertificate* n_b) : b(const_cast<QoreSSLCertificate*>(n_b)) {
    }

    DLLLOCAL explicit qore_ssl_certificate_ops(QoreSSLCertificate& r) : b(&r) {
    }

    DLLLOCAL explicit qore_ssl_certificate_ops(const QoreSSLCertificate& r) : b(const_cast<QoreSSLCertificate*>(&r)) {
    }

    DLLLOCAL static QoreValue doPurposeValueImpl(QoreSSLCertificate* b, int id, int ca);
    DLLLOCAL QoreValue doPurposeValue(int id, int ca) {
        return doPurposeValueImpl(b, id, ca);
    }

};

//! The library-internal operations of SocketPollSocketOperationBase (qore#4380)
class qore_socket_poll_socket_operation_base_ops {
public:
    //! the object
    SocketPollSocketOperationBase* b;

    DLLLOCAL explicit qore_socket_poll_socket_operation_base_ops(SocketPollSocketOperationBase* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_socket_poll_socket_operation_base_ops(H& holder) : qore_socket_poll_socket_operation_base_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_socket_poll_socket_operation_base_ops(const SocketPollSocketOperationBase* n_b) : b(const_cast<SocketPollSocketOperationBase*>(n_b)) {
    }

    DLLLOCAL explicit qore_socket_poll_socket_operation_base_ops(SocketPollSocketOperationBase& r) : b(&r) {
    }

    DLLLOCAL explicit qore_socket_poll_socket_operation_base_ops(const SocketPollSocketOperationBase& r) : b(const_cast<SocketPollSocketOperationBase*>(&r)) {
    }

    //! Releases the operation's claim on the socket without using the socket's descriptor
    /** The async I/O controller calls this before it delivers the result of an operation that it ends without
        aborting it, because the descriptor that the operation waited on was closed or replaced, or the socket was
        deleted; abort() is not called then, as it can close the descriptor that the socket has now.  The code that
        gets the result can then use the socket at once, although the operation object is released only later.
    */
    DLLLOCAL static void releaseSocketClaimImpl(SocketPollSocketOperationBase* b);
    //! releases the claim if the operation has ended (an error, or its goal reached), deciding under the socket's lock;
    //! marks an operation that ended with an error (qore#8298)
    DLLLOCAL static void releaseClaimIfEndedImpl(SocketPollSocketOperationBase* b, bool error);
    DLLLOCAL void releaseClaimIfEnded(bool error) {
        releaseClaimIfEndedImpl(b, error);
    }
    DLLLOCAL void releaseSocketClaim() {
        releaseSocketClaimImpl(b);
    }
    //! begins a step under the socket's lock: raises SOCKET-POLL-OPERATION-ENDED for an operation that ended with an
    //! error, and SOCKET-POLL-OPERATION-ERROR for one whose step runs in another thread; returns 0 if the step can run
    //! (qore#8298)
    DLLLOCAL static int beginStepImpl(SocketPollSocketOperationBase* b, ExceptionSink* xsink);
    DLLLOCAL int beginStep(ExceptionSink* xsink) {
        return beginStepImpl(b, xsink);
    }
    //! checks under the socket's lock whether the operation was marked ended after step admission (qore#8311)
    DLLLOCAL static int checkEndedImpl(SocketPollSocketOperationBase* b, ExceptionSink* xsink);
    DLLLOCAL int checkEnded(ExceptionSink* xsink) {
        return checkEndedImpl(b, xsink);
    }
    //! ends a step under the socket's lock: an operation whose step raised an error or was marked ended releases its
    //! claim, and one that reached its goal releases its claim, unless an abort is pending, which releases it; returns
    //! QORE_POLL_STEP_ENDED if the operation was marked ended while the step succeeded and QORE_POLL_STEP_ABORT if an
    //! abort waits for the step (qore#8298, qore#8311)
    DLLLOCAL static int endStepImpl(SocketPollSocketOperationBase* b, bool error);
    DLLLOCAL int endStep(bool error) {
        return endStepImpl(b, error);
    }
    //! takes an abort for the shared abort entry under the socket's lock: returns a QORE_POLL_ABORT_* outcome (the
    //! caller makes it and then calls finishAbort(), a step that runs makes it when it ends, or an abort that is
    //! pending or runs is the same abort); a pending abort owns the disposal of the claim (qore#8311)
    DLLLOCAL static int requestAbortImpl(SocketPollSocketOperationBase* b);
    DLLLOCAL int requestAbort() {
        return requestAbortImpl(b);
    }
    //! ends an abort that requestAbort() took: the operation has ended and is not continued again (qore#8311)
    DLLLOCAL static void finishAbortImpl(SocketPollSocketOperationBase* b);
    DLLLOCAL void finishAbort() {
        finishAbortImpl(b);
    }
    //! ends the operation with an error without using the socket's descriptor: marks it ended and releases its claim
    //! unless a step is currently active (in which case endStep() releases the claim, qore#8298, qore#8311)
    DLLLOCAL static void endWithErrorImpl(SocketPollSocketOperationBase* b);
    DLLLOCAL void endWithError() {
        endWithErrorImpl(b);
    }

};

//! The library-internal operations of UnicodeCharacterIterator (qore#4380)
class qore_unicode_character_iterator_ops {
public:
    //! the object
    UnicodeCharacterIterator* b;

    DLLLOCAL explicit qore_unicode_character_iterator_ops(UnicodeCharacterIterator* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_unicode_character_iterator_ops(H& holder) : qore_unicode_character_iterator_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_unicode_character_iterator_ops(const UnicodeCharacterIterator* n_b) : b(const_cast<UnicodeCharacterIterator*>(n_b)) {
    }

    DLLLOCAL explicit qore_unicode_character_iterator_ops(UnicodeCharacterIterator& r) : b(&r) {
    }

    DLLLOCAL explicit qore_unicode_character_iterator_ops(const UnicodeCharacterIterator& r) : b(const_cast<UnicodeCharacterIterator*>(&r)) {
    }

    //! returns the next character of a string in a stateful encoding
    DLLLOCAL static bool nextStatefulImpl(UnicodeCharacterIterator* b, ExceptionSink* xsink);
    DLLLOCAL bool nextStateful(ExceptionSink* xsink) {
        return nextStatefulImpl(b, xsink);
    }

};

//! The library-internal operations of ThreadCleanupList (qore#4380)
class qore_thread_cleanup_list_ops {
public:
    //! the object
    ThreadCleanupList* b;

    DLLLOCAL explicit qore_thread_cleanup_list_ops(ThreadCleanupList* n_b) : b(n_b) {
    }

    template <typename H, typename = decltype(std::declval<H&>().operator->())>
    DLLLOCAL explicit qore_thread_cleanup_list_ops(H& holder) : qore_thread_cleanup_list_ops(holder.operator->()) {
    }

    DLLLOCAL explicit qore_thread_cleanup_list_ops(const ThreadCleanupList* n_b) : b(const_cast<ThreadCleanupList*>(n_b)) {
    }

    DLLLOCAL explicit qore_thread_cleanup_list_ops(ThreadCleanupList& r) : b(&r) {
    }

    DLLLOCAL explicit qore_thread_cleanup_list_ops(const ThreadCleanupList& r) : b(const_cast<ThreadCleanupList*>(&r)) {
    }

    DLLLOCAL static void execImpl(ThreadCleanupList* b);
    DLLLOCAL void exec() {
        execImpl(b);
    }

};
//! The library-internal operations of the aligned byte buffer of QoreBufferNode (qore#4380)
class qore_aligned_byte_buffer_ops {
public:
    //! the buffer
    QoreBufferNode::AlignedByteBuffer* b;

    DLLLOCAL explicit qore_aligned_byte_buffer_ops(QoreBufferNode::AlignedByteBuffer* n_b) : b(n_b) {
    }

    DLLLOCAL explicit qore_aligned_byte_buffer_ops(QoreBufferNode::AlignedByteBuffer& r) : b(&r) {
    }

    //! resizes the buffer to the given size, keeping the data unless @a clear is true, in which case it is zeroed
    DLLLOCAL static void resizeImpl(QoreBufferNode::AlignedByteBuffer* b, size_t n_size, bool clear);
    DLLLOCAL void resize(size_t n_size, bool clear = false) {
        resizeImpl(b, n_size, clear);
    }

    //! puts the storage of another buffer in the place of this one's, which the other buffer gets; does not fail
    /** the new storage is charged to the sandbox call that the old one was charged to, if any
    */
    DLLLOCAL static void replaceImpl(QoreBufferNode::AlignedByteBuffer* b, QoreBufferNode::AlignedByteBuffer& other);
    DLLLOCAL void replace(QoreBufferNode::AlignedByteBuffer& other) {
        replaceImpl(b, other);
    }

    //! frees the storage
    DLLLOCAL static void clearImpl(QoreBufferNode::AlignedByteBuffer* b);
    DLLLOCAL void clear() {
        clearImpl(b);
    }
};

#endif // _QORE_INTERN_QOREMISCMEMBERSOPS_H
