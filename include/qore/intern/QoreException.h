/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreException.h

    Qore programming language exception handling support

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_QOREEXCEPTION_H

#define _QORE_QOREEXCEPTION_H

#include <climits>
#include <cstdarg>
#include <memory>
#include <string>
#include <vector>

// QoreCallStackFramePids (the Programs that decide whether restricted code sees the call-site location of a call
// stack frame; qore#9219, qore#9255) is public: include/qore/qore_thread.h

class QoreCallStackLocationView;

//! The Programs that decide which code sees a runtime location
/** @see qore_get_runtime_location_pids()
*/
struct QoreRuntimeLocationPids : public QoreCallStackFramePids {
    //! the Program that builtin code entered, in whose code the location is; 0 if it is not known
    qore_program_id_t entered_pid = 0;
    //! true if builtin code entered another Program than that of its call site
    bool entered = false;

    DLLLOCAL QoreRuntimeLocationPids() = default;

    //! The Programs of a call stack entry
    DLLLOCAL QoreRuntimeLocationPids(const QoreCallStackFramePids& f) : QoreCallStackFramePids(f) {
    }
};
struct QoreReceiverLocationView;

// Forward declaration for loc_builtin fallback
DLLLOCAL extern const class QoreProgramLocation loc_builtin;

// Helper to safely get runtime location with fallback to loc_builtin
static inline const QoreProgramLocation& get_runtime_location_safe() {
    const QoreProgramLocation* loc = get_runtime_location();
    return loc ? *loc : loc_builtin;
}

//! The string values that the hashes describing exceptions and call stacks share
/** An ExceptionInfo or CallStackInfo hash holds a reference to one of these strings instead of a copy of its own: a
    string value is never changed in place while it has another reference (each operator that changes a string makes
    it unique first), so a shared value cannot be told apart from a copy.

    The strings exist from init() (called by qore_init() once the default character encoding is set and the builtin
    hashdecls exist) until del() (called by qore_cleanup()); outside of that time each function returns a new string
    with the value.
*/
class qore_exception_strings {
public:
    //! Creates the shared strings; in debug builds, also checks the member initializers of the builtin hashdecls that
    //! the hashes are built for (see qore_new_call_stack_info_hash())
    DLLLOCAL static void init();

    //! Releases the shared strings
    DLLLOCAL static void del();

    //! Returns a reference to the \c "type" value of a CallStackInfo hash for the given call type, or nullptr for
    //! CT_UNUSED
    DLLLOCAL static QoreStringNode* getCallType(qore_call_t type);

    //! Returns a reference to a \c "lang" value: the shared string for \c "Qore", a new string otherwise
    DLLLOCAL static QoreStringNode* getLanguage(const char* lang);

    //! Returns a reference to the \c "type" value of an ExceptionInfo hash: \c "User" or \c "System"
    DLLLOCAL static QoreStringNode* getExceptionType(bool user);
};

//! Returns a new CallStackInfo hash with the members that the hashdecl initializes, in the order and with the values
//! that its initialization gives them, without evaluating the initializers
/** CallStackInfo initializes \c end_column and \c start_column (to -1), so a hash made with
    QoreHashNode(hashdeclCallStackInfo, ...) has these two members first, in this order (the order of the hashdecl's
    members); the hash returned has them with the values given, and the caller adds each other member without looking
    it up first (debug builds check the hashdecl's initializers in qore_exception_strings::init())
*/
DLLLOCAL QoreHashNode* qore_new_call_stack_info_hash(int64 start_column, int64 end_column);

//! Releases a value that the construction of an exception took and cannot keep (qore#8452)
/** Never throws: an exception raised by a destructor that the release runs is dropped (the failure of the
    construction is what the caller sees), and a value that holds other values is not released if the memory for the
    exception sink of its release cannot be allocated; \a v is NOTHING afterwards
*/
DLLLOCAL void qore_exception_release_value(QoreValue& v) noexcept;

//! Owns a value given to the construction of an exception until the exception takes it (qore#8452)
/** For a value given to an exception that a new-expression creates: in C++17 and later, the allocation of the
    exception is made before the arguments of its constructor are evaluated, so the holder releases the value if the
    allocation fails, and the constructor, which releases every value given to it if it fails, takes it otherwise
*/
class QoreExceptionValueHolder {
public:
    DLLLOCAL explicit QoreExceptionValueHolder(QoreValue v) : v(v) {
    }

    DLLLOCAL ~QoreExceptionValueHolder() {
        // every value, as an enum value is reference-counted without a node
        qore_exception_release_value(v);
    }

    //! Returns the value and gives up its ownership
    DLLLOCAL QoreValue release() {
        QoreValue rv = v;
        v = QoreValue();
        return rv;
    }

    QoreExceptionValueHolder(const QoreExceptionValueHolder&) = delete;
    QoreExceptionValueHolder& operator=(const QoreExceptionValueHolder&) = delete;

private:
    QoreValue v;
};

//! Adds two numbers of exceptions of the stack limit without passing the greatest number
DLLLOCAL inline unsigned qore_add_stack_failures(unsigned a, unsigned b) {
    return b > UINT_MAX - a ? UINT_MAX : a + b;
}

//! The elements that QoreException::makeExceptionObjectForOrigin() read of lists and hashes that weak references can
//! change
/** Another thread can remove one from the original meanwhile, so that its last reference is here.  Its release can
    run the destructor of an object of restricted code: when the callback has returned, and an exception raised there is
    dropped, as it is not one of the code that called the capability
*/
struct QoreOriginHeldValues {
    //! a reference to each
    std::vector<QoreValue> values;

    DLLLOCAL QoreOriginHeldValues() = default;
    QoreOriginHeldValues(const QoreOriginHeldValues&) = delete;
    QoreOriginHeldValues& operator=(const QoreOriginHeldValues&) = delete;

    DLLLOCAL ~QoreOriginHeldValues() {
        ExceptionSink xs;
        for (QoreValue& v : values) {
            v.discard(&xs);
        }
        xs.clear();
    }
};

struct QoreExceptionBase {
    qore_call_t type;
    //! the call stack; made by the constructor, so that a failure to make it releases the values given (qore#8452)
    QoreListNode* callStack = nullptr;
    QoreValue err, desc, arg;
    //! the ID of the exception for a debugger, given when a debugger's exception event first reports it, or 0; a
    //! rethrow keeps it (see QoreException::getDebugId())
    int64 debug_id = 0;
    //! the ID of the Program whose parse recorded the exception as a diagnostic (when it was raised, or by
    //! qore_program_private::addExceptionDiagnostics()), or 0; copies keep it, and an exception that another Program
    //! recorded (ex: one that a Program parsed by code run in the parse of this Program raised) is not a diagnostic of
    //! this Program (issue #6516)
    qore_program_id_t diagnostic_pgm_id = 0;
    //! the index of the diagnostic of the exception in the diagnostics of that Program, or -1; the record is kept
    //! while the Program accumulates its diagnostics (issue #6555)
    int32_t diagnostic_index = -1;
    //! the generation of the diagnostics of that Program that the index refers to (issue #6555)
    uint32_t diagnostic_gen = 0;
    //! the ID of the sandboxed Program whose code raised the exception or for which it was raised (see
    //! qore_caller_is_sandboxed()), or 0 if it is not known (see \a sandboxed)
    qore_program_id_t sandboxed_pgm_id = 0;
    //! the Program whose catch block or on_error handler handles the exception while it runs (never dereferenced;
    //! compared only with the Program of the code that calls Qore::set_exception_chain(), qore#8755)
    const QoreProgram* handler_pgm = nullptr;
    //! true if code that is sandboxed or acts for sandboxed code raised the exception; copies (rethrows) keep it, and
    //! every report of the exception is then marked and has the text of the code's choosing escaped (qore#7139)
    bool sandboxed = false;
    //! true if trusted code raised the exception (see qore_running_code_is_trusted()): code restricted from
    //! external information that receives it gets the paths of the host in its text by their file names only;
    //! copies (rethrows) keep it (qore#9181)
    bool host_origin = false;

    //! Set only by ParseException, including warnings promoted to errors (qore#9943)
    bool parser_origin = false;

    //! true if the exception was made from the values of an ExceptionInfo hash (Qore::set_exception_chain()): its
    //! location and call stack are what the code that gave the hash says, not what the runtime recorded; copies keep it
    bool from_info = false;
    //! true if the runtime raised the exception because the stack limit was exceeded; kept by a rethrow without new
    //! values only, as the text of others can be the code's own: only an exception with it is dropped (see
    //! qore_exit_block_merge())
    bool stack_limit = false;
    //! the number of exceptions of the stack limit that the exception stood for before a rethrow gave it new values
    //! (see qore_es_private::countStackLimit())
    unsigned stack_failures = 0;
    //! the number of exceptions that were dropped in the place of this one (see qore_exit_block_merge()), or 0
    unsigned dropped = 0;
    //! for OBJECT-ALREADY-DELETED raised by the runtime, the address of the deleted QoreObject (never dereferenced;
    //! compared only for identity while the caller holds a strong reference to the target object); preserved only on
    //! QoreException::rethrow() and cleared on other copies (such as stored static-init or chain copies) and on
    //! replaceTop() so a stale copy cannot carry a freed object's address (qore#9112)
    const void* deleted_obj = nullptr;
    //! for SANDBOX-TIMEOUT raised by QoreSandboxBudgetStack::raise(), the unique ID of the QoreSandboxCallBudget
    //! that raised it, or 0 for all other exceptions (used for exact-budget deduplication; qore#9788)
    uint64_t sandbox_budget_id = 0;
    //! the Programs of each entry of \a callStack, in the same order, which decide whether code with a restricted
    //! view of the process sees its location (qore#9255); if the sizes differ, every entry is unknown (fails closed)
    std::vector<QoreRuntimeLocationPids> frame_pids;
    //! the Programs of the location of the exception, which is in the code that raised it, as if it were the
    //! call-site location of a frame made there (see qore_get_runtime_location_pids(); qore#9255)
    QoreRuntimeLocationPids loc_pids;

    //! Takes the values given; if the construction fails, it releases them and the call stack made so far
    DLLLOCAL QoreExceptionBase(QoreValue n_err, QoreValue n_desc, QoreValue n_arg = QoreValue(),
        qore_call_t n_type = CT_BUILTIN);

    //! Takes the values given, and makes the error string of the exception from \a n_err; if the construction fails,
    //! it releases the values and the call stack made so far (qore#8452)
    DLLLOCAL QoreExceptionBase(const char* n_err, QoreValue n_desc, QoreValue n_arg = QoreValue(),
        qore_call_t n_type = CT_BUILTIN);

    //! Takes references to the values of \a old and copies its call stack; if the copy fails, it releases them
    //! (qore#8452)
    DLLLOCAL QoreExceptionBase(const QoreExceptionBase& old);

    //! Takes the values and the call stack given, made from an ExceptionInfo hash, with the Programs of its entries
    //! and of the location; cannot fail (qore#8755, qore#9255)
    DLLLOCAL QoreExceptionBase(qore_call_t n_type, QoreValue n_err, QoreValue n_desc, QoreValue n_arg,
            QoreListNode* n_callStack, std::vector<QoreRuntimeLocationPids>&& n_frame_pids,
            const QoreRuntimeLocationPids& n_loc_pids) noexcept : type(n_type), callStack(n_callStack), err(n_err),
            desc(n_desc), arg(n_arg), frame_pids(std::move(n_frame_pids)), loc_pids(n_loc_pids) {
    }

    //! returns the number of exceptions of the stack limit that the exception stands for, also after a rethrow that
    //! gave it new values
    DLLLOCAL unsigned countStackLimit() const {
        return stack_limit ? qore_add_stack_failures(stack_failures, dropped ? dropped : 1) : stack_failures;
    }

    //! returns true if code that is sandboxed or acts for sandboxed code raised the exception (qore#7139)
    DLLLOCAL bool isSandboxed() const {
        return sandboxed;
    }

    DLLLOCAL ~QoreExceptionBase() {
        assert(!callStack);
    }

protected:
    //! Releases the call stack and the values of an exception whose construction fails, as no destructor releases
    //! them then (qore#7466, qore#8452)
    DLLLOCAL void releaseValues();

private:
    //! Makes the error string from \a n_err if it is given, and the call stack; if this fails, it releases the
    //! values and the call stack made so far
    DLLLOCAL void init(const char* n_err);
};

struct QoreExceptionLocation : QoreProgramLineLocation {
    std::string file;
    std::string source;
    std::string lang;
    int offset = 0;

    DLLLOCAL QoreExceptionLocation() {
    }

    DLLLOCAL QoreExceptionLocation(const QoreProgramLocation& loc) : QoreProgramLineLocation(loc),
        file(loc.getFileValue()), source(loc.getSourceValue()), lang(loc.getLanguageValue()), offset(loc.offset) {
    }

    DLLLOCAL QoreExceptionLocation(const QoreExceptionLocation& old) : QoreProgramLineLocation(old),
        file(old.file), source(old.source), lang(old.lang), offset(old.offset) {
    }

    DLLLOCAL QoreExceptionLocation(QoreExceptionLocation&& old) = default;

    //! Takes the location of \a loc, whose strings it takes without allocating (qore#8452)
    DLLLOCAL void take(QoreExceptionLocation& loc) noexcept {
        start_line = loc.start_line;
        end_line = loc.end_line;
        start_column = loc.start_column;
        end_column = loc.end_column;
        file.swap(loc.file);
        source.swap(loc.source);
        lang.swap(loc.lang);
        offset = loc.offset;
    }

    DLLLOCAL QoreExceptionLocation& operator=(const QoreExceptionLocation& other) {
        start_line = other.start_line;
        end_line = other.end_line;
        file = other.file;
        source = other.source;
        lang = other.lang;
        offset = other.offset;
        return *this;
    }

    DLLLOCAL void set(const QoreProgramLocation& loc) {
        start_line = loc.start_line;
        end_line = loc.end_line;
        file = loc.getFileValue();
        source = loc.getSourceValue();
        lang = loc.getLanguageValue();
        offset = loc.offset;
    }

    DLLLOCAL bool isBuiltin() const {
        return file == "<builtin>" && (start_line == end_line) && (start_line == -1);
    }
};

class QoreException : public QoreExceptionBase, public QoreExceptionLocation {
    friend class ExceptionSink;
    friend struct qore_es_private;

    //! Selects the constructor that copies an exception without the exceptions chained to it
    enum CopyOneTag { CopyOne };

    //! Selects the constructor that makes an exception from the values of an ExceptionInfo hash (qore#8755)
    enum FromInfoTag { FromInfo };

    //! Makes an exception from the values of an ExceptionInfo hash, taking the values, the call stack and the strings
    //! of the location given; cannot fail (qore#8755)
    DLLLOCAL QoreException(FromInfoTag, qore_call_t n_type, QoreValue n_err, QoreValue n_desc, QoreValue n_arg,
            QoreListNode* n_callStack, std::vector<QoreRuntimeLocationPids>&& n_frame_pids,
            const QoreRuntimeLocationPids& n_loc_pids, QoreExceptionLocation& loc) noexcept
            : QoreExceptionBase(n_type, n_err, n_desc, n_arg, n_callStack, std::move(n_frame_pids), n_loc_pids) {
        take(loc);
    }

    DLLLOCAL QoreException(const QoreException& old, CopyOneTag) : QoreExceptionBase(old) {
        copyLocation(old);
    }

    //! Sets the location of the exception being constructed; if this fails, it releases the exception's values
    //! (qore#8452)
    DLLLOCAL void setLocation(const QoreProgramLocation& loc);

    //! Sets the location of the exception being constructed to that of \a old; if this fails, it releases the
    //! exception's values (qore#8452)
    DLLLOCAL void copyLocation(const QoreExceptionLocation& old);

public:
    QoreException* next = nullptr;

    //! Makes an exception from an ExceptionInfo hash \a info, without the exceptions chained to it (qore#8755)
    /** @param info the exception, as an ExceptionInfo hash
        @param path the name of \a info for the messages of the errors (ex: \c "next.next")
        @param no_external_info if true, the paths of the location and of the call stack are reduced to the file names
        of the sources, as code restricted from external information is given them (qore#7507)
        @param xsink an invalid value in \a info is raised here as \c SET-EXCEPTION-CHAIN-ERROR

        @return the new exception, which the caller owns, or nullptr if an exception was raised in \a xsink

        @throw std::bad_alloc if memory cannot be allocated; nothing is left allocated then
    */
    DLLLOCAL static QoreException* makeFromInfo(const QoreHashNode& info, const char* path, bool no_external_info,
            ExceptionSink* xsink);

    // called for generic exceptions
    DLLLOCAL QoreHashNode* makeExceptionObjectAndDelete(ExceptionSink *xsink);
    //! Returns a hash<ExceptionInfo> of this exception for the code running on the thread
    /** The code running on the thread receives the exception (a catch block, for example): code restricted from
        external information (see runtime_no_external_info()) is given the locations with the file names of the
        sources only (qore#7507), and code with a restricted view of the process (see QoreCallStackLocationView) is
        given the locations of the exception and of the frames of its call stack that are in the code of
        Programs it does not see redacted to \c <builtin>:-1, as in get_thread_call_stack() (qore#9255)

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreHashNode* makeExceptionObject(int level = 0) const;
    //! Returns a hash<ExceptionInfo> of this exception with all locations, for code restricted from external
    //! information or not
    /** For code that sees every location (the debugger); no location is redacted for a restricted view

        @param no_external_info if true, the locations (\c file, \c source, the \c callstack, those of the chained
        exceptions) are given with the file names of the sources only (qore#7507)
        @param level the level of the exception in the chain
    */
    DLLLOCAL QoreHashNode* makeExceptionObjectFor(bool no_external_info, int level = 0) const;

    //! Returns the exception hash for the fixed callback of a capability of
    //! SandboxManager::createExceptionOriginCall()
    /** The locations are those that the runtime recorded in code of Programs that are not restricted, whatever code
        runs on the thread; every other location is \c <builtin>:-1.  The values are those that a catch block gets
        here, without the values that could run code of a restricted Program (its objects and code), which are left out.
        No list or hash is given that a weak reference can change: a copy is

        @param held gets the elements that were read of such lists and hashes, to be released after the callback

        @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreHashNode* makeExceptionObjectForOrigin(QoreOriginHeldValues& held) const;

    //! Returns the exception hash for code that registered to receive it (see QoreReceiverLocationView), with the
    //! locations that that code sees, wherever the conversion runs (qore#9255)
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreHashNode* makeExceptionObjectForReceiver(const QoreReceiverLocationView& rv, int level = 0) const;

    //! As makeExceptionObjectForReceiver(), without the chained exceptions (\c next)
    /** @throw std::bad_alloc if memory cannot be allocated
    */
    DLLLOCAL QoreHashNode* makeExceptionObjectWithoutChainForReceiver(const QoreReceiverLocationView& rv) const;
    //! Returns a hash<ExceptionInfo> of this exception, for code restricted from external information or not
    /** @param view the view of the receiving code if it is restricted (qore#9255), or nullptr for every location
        @param rv for code restricted from external information: the view of the receiving code, which decides
        whether it gets the text of trusted code unscrubbed (QoreReceiverLocationView::library) and which paths in it
        are its own (QoreReceiverLocationView::own_tmp and QoreReceiverLocationView::policy), or nullptr if the code
        running on the thread receives the exception (qore#9181)
    */
    template <bool no_external_info>
    DLLLOCAL QoreHashNode* makeExceptionObjectImpl(int level, QoreCallStackLocationView* view,
            const QoreReceiverLocationView* rv = nullptr) const;
    //! Returns a hash<ExceptionInfo> of this exception without the exceptions chained to it
    DLLLOCAL QoreHashNode* makeExceptionObjectWithoutChain() const;

    // called for runtime exceptions; each constructor takes the values given, and releases them if it fails
    DLLLOCAL QoreException(const char *n_err, QoreValue n_desc, QoreValue n_arg = QoreValue())
        : QoreExceptionBase(n_err, n_desc, n_arg) {
        setLocation(get_runtime_location_safe());
    }

    DLLLOCAL QoreException(QoreStringNode *n_err, QoreValue n_desc, QoreValue n_arg = QoreValue())
        : QoreExceptionBase(n_err, n_desc, n_arg) {
        setLocation(get_runtime_location_safe());
    }

    //! Copies an exception and the exceptions chained to it
    /** The chain is copied without recursion, as it can be long, for example after many parse errors.
    */
    DLLLOCAL QoreException(const QoreException& old) : QoreExceptionBase(old) {
        copyLocation(old);
        QoreException* tail = this;
        try {
            for (const QoreException* w = old.next; w; w = w->next) {
                tail->next = new QoreException(*w, CopyOne);
                tail = tail->next;
            }
        } catch (...) {
            // releases the copied chain and this exception's own values, as no destructor releases them
            if (next) {
                next->del(nullptr);
                next = nullptr;
            }
            releaseValues();
            throw;
        }
    }

    //! Copies at most \a max_count exceptions from \a old, appending a single summary note if more were omitted;
    //! the summary note inherits the sandboxed-origin mark of any omitted exception (qore#9179).
    /** Releasing copied nodes with a \c nullptr sink on error is safe because \a old still holds references to all
        copied values, so no user value can drop to refcount 0 here.
    */
    DLLLOCAL static QoreException* copyBounded(const QoreException& old, size_t max_count) {
        assert(max_count > 0);
        QoreException* head = new QoreException(old, CopyOne);
        QoreException* tail = head;
        try {
            size_t count = 1;
            const QoreException* w = old.next;
            while (w && count < max_count) {
                tail->next = new QoreException(*w, CopyOne);
                tail = tail->next;
                w = w->next;
                ++count;
            }
            if (w) {
                const QoreException* first_omitted = w;
                size_t omitted = 0;
                bool dropped_sandboxed = false;
                qore_program_id_t dropped_pgm_id = 0;
                for (; w; w = w->next) {
                    ++omitted;
                    if (w->sandboxed && !dropped_sandboxed) {
                        dropped_sandboxed = true;
                        dropped_pgm_id = w->sandboxed_pgm_id;
                    }
                }
                QoreStringValueHelper head_err(old.err);
                const char* err_code = (head_err && !head_err->empty())
                    ? head_err->c_str() : "LOAD-MODULE-ERROR";
                SimpleRefHolder<QoreStringNode> note_desc(
                    new QoreStringNodeMaker("... %zu further exception%s suppressed",
                        omitted, omitted == 1 ? "" : "s"));
                struct NoteDeleter {
                    void operator()(QoreException* e) const noexcept {
                        if (e) {
                            e->del(nullptr);
                        }
                    }
                };
                // Allocate note with empty desc first so operator new failure cannot leak note_desc,
                // then transfer note_desc and copyLocation under RAII NoteDeleter until linked (qore#9179)
                std::unique_ptr<QoreException, NoteDeleter> note(new QoreException(err_code, QoreValue()));
                note->desc = note_desc.release();
                // Copy the first omitted exception's location so the summary note points where suppression begins (qore#9179).
                note->copyLocation(*first_omitted);
                // and so its location is seen by the code that sees that exception's (qore#9255)
                note->loc_pids = first_omitted->loc_pids;
                // and its text (the error code) is that of the code that raised that exception (qore#9181)
                note->host_origin = first_omitted->host_origin;
                // The suppression note borrows its error code from the head (qore#9943).
                note->parser_origin = head->parser_origin;
                // and that its location is what a hash says is known as well
                note->from_info = first_omitted->from_info;
                if (dropped_sandboxed) {
                    note->sandboxed = true;
                    note->sandboxed_pgm_id = dropped_pgm_id;
                }
                tail->next = note.release();
            }
        } catch (...) {
            head->del(nullptr);
            throw;
        }
        return head;
    }

    //! Copies only the head exception of \a old (keeping err, desc, arg, location, call stack, and sandbox mark)
    //! and appends \a suffix to its description if not already present (qore#9179).
    /** Releasing copied values with a \c nullptr sink is safe because \a old still holds references to them,
        so no user value can drop to refcount 0 here.
    */
    DLLLOCAL static QoreException* copyOneWithDescSuffix(const QoreException& old, const char* suffix) {
        struct ExcDeleter {
            void operator()(QoreException* e) const noexcept {
                if (e) {
                    e->del(nullptr);
                }
            }
        };
        std::unique_ptr<QoreException, ExcDeleter> copy(new QoreException(old, CopyOne));
        if (suffix && *suffix) {
            QoreStringValueHelper cur(copy->desc);
            if (!cur || !strstr(cur->c_str(), suffix)) {
                QoreStringNode* next_desc = cur
                    ? new QoreStringNodeMaker("%s%s", cur->c_str(), suffix)
                    : new QoreStringNode(suffix);
                copy->desc.discard(nullptr);
                copy->desc = next_desc;
            }
        }
        return copy.release();
    }

    // called for user exceptions
    DLLLOCAL QoreException(const QoreListNode* n);

    DLLLOCAL QoreException(const QoreProgramLocation& n_loc, const char *n_err, QoreValue n_desc,
            QoreValue n_arg = QoreValue(), qore_call_t n_type = CT_BUILTIN) :
            QoreExceptionBase(n_err, n_desc, n_arg, n_type) {
        setLocation(n_loc);
    }

    // replaces the top exception
    /** @param new_ex must be of type "hash<ExceptionInfo>"
        @param xsink qore exceptions dereferencing current exception args are put here

        @since %Qore 1.1
    */
    DLLLOCAL QoreException* replaceTop(const QoreListNode& new_ex, ExceptionSink& xsink);

    DLLLOCAL void getLocation(QoreExceptionLocation& loc) const {
        if (isBuiltin() && callStack) {
            ConstListIterator i(callStack);
            while (i.next()) {
                QoreValue v = i.getValue();
                assert(v.getType() == NT_HASH);
                const QoreHashNode* h = v.get<const QoreHashNode>();
                if (h->getKeyValue("typecode").getAsBigInt() == CT_RETHROW) {
                    continue;
                }
                QoreValue kv = h->getKeyValue("file");
                if (kv.getType() == NT_STRING) {
                    QoreStringValueHelper str(kv);
                    if (strcmp(str->c_str(), "<builtin>")) {
                        loc.file = str->c_str();
                        kv = h->getKeyValue("source");
                        if (kv.getType() == NT_STRING) {
                            QoreStringValueHelper source(kv);
                            loc.source = source->c_str();
                        }
                        kv = h->getKeyValue("lang");
                        if (kv.getType() == NT_STRING) {
                            QoreStringValueHelper lang(kv);
                            loc.lang = lang->c_str();
                        }
                        kv = h->getKeyValue("line");
                        loc.start_line = kv.getAsBigInt();
                        kv = h->getKeyValue("endline");
                        loc.end_line = kv.getAsBigInt();
                        kv = h->getKeyValue("offset");
                        loc.offset = kv.getAsBigInt();
                        return;
                    }
                }
            }
        }
        loc = *this;
    }

    DLLLOCAL void del(ExceptionSink *xsink);

    DLLLOCAL QoreException* rethrow();

    //! Returns the ID of the exception for a debugger, which is given when it is first called (#5906)
    /** The ID is unique in the process; a rethrow of the exception keeps it, as the rethrown exception is a copy.  It
        is given only when a debugger's exception event reports the exception, so raising an exception costs nothing.
    */
    DLLLOCAL int64 getDebugId();

protected:
    DLLLOCAL ~QoreException() {
        assert(!callStack);
        assert(!err.hasNode());
        assert(!desc.hasNode());
        assert(!arg.hasNode());
    }

    DLLLOCAL void addStackInfo(QoreHashNode* n);

    DLLLOCAL static const char* getType(qore_call_t type);

    DLLLOCAL static QoreHashNode* getStackHash(const QoreCallStackElement& cse);

private:
    DLLLOCAL QoreException& operator=(const QoreException&) = delete;
};

class ParseException : public QoreException {
public:
    // called for parse exceptions
    DLLLOCAL ParseException(const QoreProgramLocation& loc, const char* err, QoreStringNode* desc) : QoreException(loc, err, desc) {
        parser_origin = true;
    }
};

//! the number of releases in a row of exceptions that the release of exceptions raised before the destructors of Qore
//! code that is not part of a library module are left out (see qore_es_private::releaseExceptions())
#define QORE_EXCEPTION_RELEASE_MAX 100

//! the hard cap on qore_es_private::releaseExceptions(): the release ends after this many exceptions
//! raised one after the other even if destructors keep raising (a builtin destructor that runs Qore code is not
//! left out by QoreDestructorSkipHelper), releasing what remains without reporting it further
#define QORE_EXCEPTION_RELEASE_HARD_MAX (QORE_EXCEPTION_RELEASE_MAX * 2)

struct qore_es_private {
    QoreException* head = nullptr, * tail = nullptr;
    // exception count
    unsigned count = 0;
    bool thread_exit = false;
    bool rethrown = false;
    bool externally_managed = false;
    //! True while an event is pending in the sink: an exception (head) or a thread exit (qore#6370)
    /** Kept up to date by every change of head and thread_exit (see syncPending()), so that a check of the sink, in
        libqore and in the code that the JIT and qcc generate (QoreIRToLLVM::emitPendingExceptionTest()), is one load
        and one compare.  It takes the byte after externally_managed that was padding, so the offsets of the other
        members and the size, which code compiled before it was added reads, are unchanged (see the static_asserts
        after the struct)
    */
    bool pending = false;

    DLLLOCAL qore_es_private() {
    }

    DLLLOCAL ~qore_es_private() {
    }

    //! sets pending from head and thread_exit; called after any change of them
    DLLLOCAL void syncPending() {
        pending = head || thread_exit;
    }

    //! returns true if an exception or a thread exit is pending
    DLLLOCAL bool isPending() const {
        assert(pending == (head || thread_exit));
        return pending;
    }

    //! Releases a chain of exceptions, and reports and releases the exceptions that the release raises
    /** The release of the values of an exception can run destructors that raise further exceptions, whose release can
        do so again: they are released in a loop, not by recursion.  After QORE_EXCEPTION_RELEASE_MAX exceptions
        raised so, one after the other, the destructors of Qore classes that are not part of a library module are left
        out, so that the release ends; the members and the private data of their objects are released, the destructors
        of trusted and builtin classes still run, and one exception reported at the end names the classes left out (see
        QoreDestructorSkipHelper).  After QORE_EXCEPTION_RELEASE_HARD_MAX exceptions the release ends even then.  The
        caller passes the working sink \a xs, allocated before it detached the chain, so clear() does not begin the
        teardown without the memory it needs; it is empty after each turn and reused (see ExceptionSink::clear())
    */
    DLLLOCAL static void releaseExceptions(QoreException* e, ExceptionSink& xs);
    DLLLOCAL void insert(QoreException *e);

    DLLLOCAL void appendListIntern(QoreString& str) const {
        QoreException* w = head;
        while (w) {
            QoreStringNodeValueHelper err(w->err);
            QoreStringNodeValueHelper desc(w->desc);

            str.concat(" * ");
            if (!w->file.empty())
                str.sprintf("%s:", w->file.c_str());
            if (w->start_line) {
                str.sprintf("%d", w->start_line);
                if (w->end_line && w->end_line != w->start_line)
                    str.sprintf("-%d", w->end_line);
                str.concat(": ");
            }
            str.sprintf("%s: %s", err->getBuffer(), desc->getBuffer());
            if (w != tail)
                str.concat('\n');

            w = w->next;
        }
    }

    // creates a stack trace node and adds it to all exceptions in this sink
    DLLLOCAL void addStackInfo(qore_call_t type, const char *class_name, const char *code,
        const QoreProgramLocation& loc);

    DLLLOCAL void addStackInfo(const QoreCallStackElement& cse) {
        assert(head);
        QoreHashNode* n = QoreException::getStackHash(cse);

        assert(head);
        QoreException* w = head;
        while (w) {
            w->addStackInfo(n);
            w = w->next;
            if (w)
                n->ref();
        }
    }

    DLLLOCAL void addStackInfo(const QoreCallStack& stack) {
        for (auto& i : stack)
            addStackInfo(i);
    }

    DLLLOCAL void assimilate(qore_es_private& es);

    //! Returns the number of exceptions that the runtime raised for the stack limit, with those that were dropped
    DLLLOCAL unsigned countStackLimit() const;

    //! Removes exceptions that the runtime raised for the stack limit and returns the number of those they stand for
    /** Those that stand for others that were dropped before are always removed (see qore_exit_block_merge())

        @param keep the number of exceptions at the start of the chain that are not removed otherwise
        @param note set to the first removed one that stands for others, if it is not set yet; the caller owns it; the
        others are deleted
    */
    DLLLOCAL unsigned dropStackLimit(unsigned keep, QoreException*& note);

    DLLLOCAL void rethrow(QoreException* old) {
        insert(old->rethrow());
        rethrown = true;
    }

    //! Replaces the exceptions chained to the first exception of the sink with \a new_next, which can be nullptr;
    //! returns the exceptions replaced, which the caller deletes (qore#8755)
    /** The exception that an @ref on_error handler handles is the first exception of the sink of the block, whose
        chain is the rest of the exceptions of the sink: its last exception and its count change with the chain
    */
    DLLLOCAL QoreException* replaceChain(QoreException* new_next) noexcept;

    DLLLOCAL static qore_es_private* get(ExceptionSink& xsink) {
        return xsink.priv;
    }

    DLLLOCAL static const qore_es_private* get(const ExceptionSink& xsink) {
        return xsink.priv;
    }

    //! clears the exceptions of a sink whose exception an on_error handler rethrew, which replaces it (#5904)
    /** A thread exit that is pending in the sink, which another handler of the block raised, stays pending, as
        ExceptionSink::clear() would also clear it.
    */
    DLLLOCAL static void clearForRethrow(ExceptionSink& xsink) {
        bool thread_exit = xsink.priv->thread_exit;
        xsink.clear();
        xsink.priv->thread_exit = thread_exit;
        xsink.priv->syncPending();
    }

    DLLLOCAL static void addStackInfo(ExceptionSink& xsink, qore_call_t type, const char* class_name,
        const char* code, const QoreProgramLocation& loc) {
        xsink.priv->addStackInfo(type, class_name, code, loc);
    }

    DLLLOCAL static void appendList(ExceptionSink& xsink, QoreString& str) {
        xsink.priv->appendListIntern(str);
    }

    //! Returns the current tail exception in \a xsink, or nullptr (qore#9112)
    DLLLOCAL static const QoreException* getTail(const ExceptionSink* xsink) {
        return xsink ? xsink->priv->tail : nullptr;
    }

    //! Tags a newly appended OBJECT-ALREADY-DELETED exception in \a xsink with the deleted object's address
    /** Only tags the tail when it differs from \a prev_tail, so a failed raise cannot accidentally tag an older
        exception already in \a xsink (qore#9112).
    */
    DLLLOCAL static void markDeletedObjectException(ExceptionSink* xsink, const QoreObject* obj,
        const QoreException* prev_tail);

    //! Returns true if \a xsink has at least one exception, no thread_exit, and every exception in it is
    //! OBJECT-ALREADY-DELETED raised by the runtime for \a obj itself (qore#9112)
    DLLLOCAL static bool isDeletedObjectExceptionOnly(const ExceptionSink* xsink, const QoreObject* obj);

    //! Tags a newly appended SANDBOX-TIMEOUT exception in \a xsink with the unique ID of the budget that raised it
    /** Only tags the tail when it differs from \a prev_tail (qore#9788).
    */
    DLLLOCAL static void markSandboxTimeoutException(ExceptionSink* xsink, uint64_t budget_id,
        const QoreException* prev_tail);

    //! Returns true if \a xsink already contains an exception tagged with \a budget_id (qore#9788)
    DLLLOCAL static bool hasSandboxBudgetId(const ExceptionSink* xsink, uint64_t budget_id);

    //! Unlinks and deletes only those exceptions in \a de whose sandbox_budget_id is non-zero and already present in
    //! \a xsink or earlier in \a de; all other exceptions and thread_exit are preserved (qore#9788)
    DLLLOCAL static void removeDuplicateSandboxTimeouts(ExceptionSink* de, const ExceptionSink* xsink);
};

// the members that code compiled before pending was added reads (qcc-compiled code tests head and thread_exit) keep
// their offsets, and the struct its size (see qore_es_private::pending)
static_assert(offsetof(qore_es_private, head) == 0, "qore_es_private::head moved");
static_assert(offsetof(qore_es_private, thread_exit) == sizeof(void*) * 2 + sizeof(unsigned),
    "qore_es_private::thread_exit moved");
static_assert(offsetof(qore_es_private, pending) == offsetof(qore_es_private, externally_managed) + 1,
    "qore_es_private::pending is not in the padding after externally_managed");
static_assert(sizeof(qore_es_private) == (offsetof(qore_es_private, thread_exit) + 4 + alignof(void*) - 1)
    / alignof(void*) * alignof(void*), "the size of qore_es_private changed");

// The checks of a sink, inline in libqore (qore#6369): every "if (*xsink)" in the library would otherwise be a call
// through the PLT.  Modules, which see the declarations without "inline", call the copies that the library exports
// (ExceptionSink.cpp makes the compiler emit them), so the API and the ABI are unchanged.
inline bool ExceptionSink::isEvent() const {
    return priv->isPending();
}

inline ExceptionSink::operator bool() const {
    return priv->isPending();
}

//! Returns the value that code gives, or no value if the code raised an exception
/** Code that raises an exception gives no value to its caller: a return statement whose value the declared return
    type rejects raises the error with the value still held, which is released here, so that a caller that takes no
    value with an exception does not keep it; an immediate value (other than an enum value, which holds a reference
    to its declaration) holds nothing to release

    @param rv the value that the code gave
    @param xsink the sink of the code's exception, if any

    @return @p rv, or no value if @p rv holds a reference and @p xsink holds an exception, after releasing @p rv
*/
DLLLOCAL QoreValue qore_release_value_with_exception_intern(QoreValue rv, ExceptionSink* xsink);

DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue qore_release_value_with_exception(QoreValue rv, ExceptionSink* xsink) {
    // the value and the sink are tested inline (ExceptionSink::operator bool() is not), as every call of a user
    // variant passes its value here; the value is released out of line
    if (rv.needsRef()) {
        const qore_es_private* es = qore_es_private::get(*xsink);
        if (__builtin_expect(es->isPending(), 0)) {
            return qore_release_value_with_exception_intern(rv, xsink);
        }
    }
    return rv;
}

//! Returns the number of unhandled exceptions that the default exception handler has reported in the calling thread
/** A program's entry point takes the count before the program and the library are torn down, and makes its exit
    status non-zero if the teardown reported any (see qore_teardown_exit_status())
*/
DLLEXPORT uint64_t qore_get_thread_unhandled_exception_count();

//! Returns the exit status of a program whose teardown has finished
/** @param rc the exit status of the program
    @param count the number of unhandled exceptions reported in the calling thread before the teardown, as returned by
    qore_get_thread_unhandled_exception_count()

    @return \a rc if it is not 0 or if the teardown reported no unhandled exception in the calling thread, otherwise 3,
    the exit status of a program ending with an unhandled exception
*/
DLLEXPORT int qore_teardown_exit_status(int rc, uint64_t count);

class ParseExceptionSink {
protected:
    ExceptionSink xsink;

public:
    DLLLOCAL ~ParseExceptionSink();

    DLLLOCAL ExceptionSink *operator*() {
        return &xsink;
    }
};

//! Replaces the paths of the location hash \a h (\c file and \c source), which the caller owns alone, with the file
//! names of the sources, for code restricted from external information (qore#7507)
DLLLOCAL void qore_restrict_location_paths(QoreHashNode& h);

//! Raises OBJECT-ALREADY-DELETED for member access on a deleted object and tags the exception with \a obj (qore#9112)
static inline void qore_make_access_deleted_object_exception(ExceptionSink* xsink, const QoreObject* obj,
        const char* mem, const char* cname) {
    const QoreException* prev_tail = qore_es_private::getTail(xsink);
    makeAccessDeletedObjectException(xsink, mem, cname);
    qore_es_private::markDeletedObjectException(xsink, obj, prev_tail);
}

//! Raises OBJECT-ALREADY-DELETED for access to a deleted object and tags the exception with \a obj (qore#9112)
static inline void qore_make_access_deleted_object_exception(ExceptionSink* xsink, const QoreObject* obj,
        const char* cname) {
    const QoreException* prev_tail = qore_es_private::getTail(xsink);
    makeAccessDeletedObjectException(xsink, cname);
    qore_es_private::markDeletedObjectException(xsink, obj, prev_tail);
}

//! Returns a copy of the call stack \a stack with the file names of the sources only, for code restricted from
//! external information (qore#7507)
DLLLOCAL QoreListNode* qore_restrict_call_stack_paths(const QoreListNode& stack);

//! Replaces the paths of the call stack \a stack, whose list and hashes the caller owns alone, with the file names of
//! the sources, for code restricted from external information (qore#7507)
DLLLOCAL void qore_restrict_call_stack_paths_in_place(QoreListNode& stack);

//! Replaces the exceptions chained to the exception being handled on the current thread (by the innermost catch block
//! or on_error handler) with the exceptions of the ExceptionInfo hash \a next, or removes them if \a next is nullptr;
//! implements Qore::set_exception_chain() (qore#8755)
/** The new chain is made whole before it replaces the old one, which an error (also a failure to allocate memory)
    therefore leaves unchanged.

    @throw std::bad_alloc if memory cannot be allocated; the chain is unchanged then
*/
DLLLOCAL void qore_set_exception_chain(const QoreHashNode* next, ExceptionSink* xsink);

#endif
