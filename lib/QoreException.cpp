/*
    QoreException.cpp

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

#include <qore/Qore.h>
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreWeakContainer.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/typed_hash_decl_private.h"


#include <qore/safe_dslist>

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace {
//! the shared strings of qore_exception_strings; each is nullptr outside of init() .. del()
struct ExceptionStrings {
    // CallStackInfo "type" values
    QoreStringNode* user = nullptr;
    QoreStringNode* builtin = nullptr;
    QoreStringNode* new_thread = nullptr;
    QoreStringNode* rethrow = nullptr;
    // the "lang" value of Qore code
    QoreStringNode* qore_lang = nullptr;
    // ExceptionInfo "type" values
    QoreStringNode* user_exception = nullptr;
    QoreStringNode* system_exception = nullptr;
};
ExceptionStrings exception_strings;

//! Returns a reference to the shared string, or a new string with the value outside of init() .. del()
QoreStringNode* shared_exception_string(QoreStringNode* shared, const char* value) {
    return shared ? shared->stringRefSelf() : new QoreStringNode(value);
}

#ifdef DEBUG
//! Checks that the members that a builtin hashdecl initializes are the members given, in order, with the values given
/** the hashes that qore_new_call_stack_info_hash() and QoreException::makeExceptionObject() make are built without
    evaluating the initializers, but with the members and in the order that the initialization would give them
*/
void check_builtin_hashdecl_initializers(const TypedHashDecl* hd,
        std::initializer_list<std::pair<const char*, int64>> expected) {
    assert(hd);
    assert(!hd->getParentHashDecl());
    auto e = expected.begin();
    TypedHashDeclMemberIterator i(*hd);
    while (i.next()) {
        const QoreMemberInfoBase* mi = reinterpret_cast<const QoreMemberInfoBase*>(&i.getMember());
        if (!mi->exp) {
            continue;
        }
        assert(e != expected.end());
        assert(!strcmp(i.getName(), e->first));
        assert(mi->exp.getType() == NT_INT && mi->exp.getAsBigInt() == e->second);
        ++e;
    }
    assert(e == expected.end());
}
#endif
}

void qore_exception_strings::init() {
    assert(!exception_strings.user);
#ifdef DEBUG
    // the members of a builtin hashdecl are in alphabetical order (see qpp)
    check_builtin_hashdecl_initializers(hashdeclCallStackInfo, {{"end_column", -1}, {"start_column", -1}});
    check_builtin_hashdecl_initializers(hashdeclExceptionInfo, {});
#endif
    exception_strings.user = new QoreStringNode("user");
    exception_strings.builtin = new QoreStringNode("builtin");
    exception_strings.new_thread = new QoreStringNode("new-thread");
    exception_strings.rethrow = new QoreStringNode("rethrow");
    exception_strings.qore_lang = new QoreStringNode("Qore");
    exception_strings.user_exception = new QoreStringNode("User");
    exception_strings.system_exception = new QoreStringNode("System");
}

void qore_exception_strings::del() {
    // called by qore_cleanup(), when no other thread runs Qore code that could take a reference to a string
    for (QoreStringNode** str : {&exception_strings.user, &exception_strings.builtin, &exception_strings.new_thread,
            &exception_strings.rethrow, &exception_strings.qore_lang, &exception_strings.user_exception,
            &exception_strings.system_exception}) {
        if (*str) {
            (*str)->deref();
            *str = nullptr;
        }
    }
}

QoreStringNode* qore_exception_strings::getCallType(qore_call_t type) {
    switch (type) {
        case CT_USER:
            return shared_exception_string(exception_strings.user, "user");
        case CT_BUILTIN:
            return shared_exception_string(exception_strings.builtin, "builtin");
        case CT_NEWTHREAD:
            return shared_exception_string(exception_strings.new_thread, "new-thread");
        case CT_RETHROW:
            return shared_exception_string(exception_strings.rethrow, "rethrow");
        default:
            return nullptr;
    }
}

QoreStringNode* qore_exception_strings::getLanguage(const char* lang) {
    return !strcmp(lang, "Qore") ? shared_exception_string(exception_strings.qore_lang, "Qore")
        : new QoreStringNode(lang);
}

QoreStringNode* qore_exception_strings::getExceptionType(bool user) {
    return user ? shared_exception_string(exception_strings.user_exception, "User")
        : shared_exception_string(exception_strings.system_exception, "System");
}

QoreHashNode* qore_new_call_stack_info_hash(int64 start_column, int64 end_column) {
    // the members that QoreHashNode(hashdeclCallStackInfo, ...) creates with the values of their initializers, in
    // the order of the hashdecl's members; the initializers need no evaluation here (see qore_exception_strings::init())
    QoreHashNode* h = qore_hash_private::newHashDecl(hashdeclCallStackInfo);
    qore_hash_private* ph = qore_hash_private::get(*h);
    try {
        ph->setKeyValueKnownAbsentIntern("end_column", end_column);
        ph->setKeyValueKnownAbsentIntern("start_column", start_column);
    } catch (...) {
        h->deref(nullptr);
        throw;
    }
    return h;
}

//! add an element to the end of the stack trace
void QoreCallStack::add(qore_call_t type, const char* label, int start, int end, const char* code,
        const char* lang) {
    // issue #4030 insert at the beginning of the call stack, since later the order will be reversed
    insert(begin(), QoreCallStackElement(type, label, start, end, code, lang));
}

void QoreCallStack::add(qore_call_t type, const char* label, int start, int end, const char* source,
        unsigned offset, const char* code, const char* lang) {
    // issue #4030 insert at the beginning of the call stack, since later the order will be reversed
    insert(begin(), QoreCallStackElement(type, label, start, end, source, offset, code, lang));
}

void qore_exception_release_value(QoreValue& v) noexcept {
    // the value is taken first, so that a release that fails cannot release it again
    QoreValue val = v;
    v = QoreValue();
    if (!val.hasNode()) {
        // an enum value is reference-counted without a node; its release needs no exception sink
        if (val.isEnum()) {
            val.discard(nullptr);
        }
        return;
    }
    switch (val.getType()) {
        // a value that holds no other value runs no destructor and is released without an exception sink, whose
        // creation allocates memory
        case NT_STRING:
        case NT_BINARY:
        case NT_DATE:
        case NT_NUMBER:
        case NT_FLOAT:
        case NT_INT:
        case NT_BOOLEAN:
            val.discard(nullptr);
            return;
        default:
            break;
    }
    try {
        ExceptionSink xsink;
        val.discard(&xsink);
        // an exception raised by a destructor that the release ran is dropped: the failure of the construction of
        // the exception that took the value is the one that the caller sees
        xsink.clear();
    } catch (...) {
        // the memory for the exception sink of the release could not be allocated: the value, which can hold
        // objects whose destructors need a sink, is not released; the failure of the construction is the one that
        // the caller sees, and the values that the exception holds besides this one are still released (qore#8452)
    }
}

QoreExceptionBase::QoreExceptionBase(QoreValue n_err, QoreValue n_desc, QoreValue n_arg, qore_call_t n_type)
        : type(n_type), err(n_err), desc(n_desc), arg(n_arg) {
    init(nullptr);
}

QoreExceptionBase::QoreExceptionBase(const char* n_err, QoreValue n_desc, QoreValue n_arg, qore_call_t n_type)
        : type(n_type), desc(n_desc), arg(n_arg) {
    assert(n_err);
    init(n_err);
}

QoreExceptionBase::QoreExceptionBase(const QoreExceptionBase& old) : type(old.type), err(old.err.refSelf()),
        desc(old.desc.refSelf()), arg(old.arg.refSelf()), debug_id(old.debug_id),
        diagnostic_pgm_id(old.diagnostic_pgm_id), diagnostic_index(old.diagnostic_index),
        diagnostic_gen(old.diagnostic_gen), sandboxed_pgm_id(old.sandboxed_pgm_id), sandboxed(old.sandboxed),
        host_origin(old.host_origin), parser_origin(old.parser_origin), from_info(old.from_info),
        sandbox_budget_id(old.sandbox_budget_id), loc_pids(old.loc_pids) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
#endif
    // the call stack is copied after the references to the values are taken, which no destructor releases if the
    // copy fails (qore#8452); and so are the Programs of its entries (qore#9255)
    try {
        callStack = old.callStack->copy();
        frame_pids = old.frame_pids;
    } catch (...) {
        releaseValues();
        throw;
    }
}

void QoreExceptionBase::init(const char* n_err) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
#endif
    try {
        if (n_err) {
            err = new QoreStringNode(n_err);
        }
#ifdef DEBUG
        if (qore_dbg_exception_construction_fails()) {
            throw std::bad_alloc();
        }
#endif
        callStack = new QoreListNode(autoTypeInfo);
        // populate call stack, with the Programs that decide which code sees the location of each entry (qore#9255)
        const QoreStackLocation* w = get_runtime_stack_location();
        const QoreStackLocation* last = qore_exit_block_call_stack_end();
        QoreFrameOwnerWalk owners;
        while (w) {
            frame_pids.push_back(qore_get_call_stack_frame_pids(w, owners));
            callStack->push(QoreThreadList::getCallStackHash(*w), nullptr);
            if (w == last) {
                break;
            }
            w = w->getNext();
        }
        // the location of the exception is in the code running now
        loc_pids = qore_get_runtime_location_pids();
    } catch (...) {
        // releases the call stack made so far and the values given, as no destructor releases them when the
        // constructor fails (a failed allocation, qore#7466, qore#8452)
        releaseValues();
        throw;
    }
    // an exception that code that is sandboxed or acts for sandboxed code raises is reported marked, wherever and in
    // whichever thread it is reported, so that the text of its choosing cannot pass for the host's own (qore#7139)
    sandboxed = qore_code_origin_sandboxed(&sandboxed_pgm_id);
    // the text of trusted code can name paths of the host, which restricted code that receives it gets by their file
    // names only (qore#9181)
    host_origin = qore_running_code_is_trusted();
}

void QoreExceptionBase::releaseValues() {
    if (callStack) {
        callStack->deref(nullptr);
        callStack = nullptr;
    }
    qore_exception_release_value(err);
    qore_exception_release_value(desc);
    qore_exception_release_value(arg);
}

QoreException::QoreException(const QoreListNode* n) : QoreExceptionBase(QoreValue(), QoreValue(), QoreValue(),
        CT_USER) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
#endif
    try {
        if (n) {
            err = n->getReferencedEntry(0);
            desc = n->getReferencedEntry(1);
            arg = n->size() > 3 ? n->copyListFrom(2) : n->getReferencedEntry(2);
        }
    } catch (...) {
        releaseValues();
        throw;
    }
    setLocation(get_runtime_location_safe());
}

void QoreException::setLocation(const QoreProgramLocation& loc) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
#endif
    try {
#ifdef DEBUG
        if (qore_dbg_exception_construction_fails()) {
            throw std::bad_alloc();
        }
#endif
        QoreExceptionLocation tmp(loc);
        take(tmp);
    } catch (...) {
        releaseValues();
        throw;
    }
}

void QoreException::copyLocation(const QoreExceptionLocation& old) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
#endif
    try {
#ifdef DEBUG
        if (qore_dbg_exception_construction_fails()) {
            throw std::bad_alloc();
        }
#endif
        QoreExceptionLocation tmp(old);
        take(tmp);
    } catch (...) {
        releaseValues();
        throw;
    }
}

void QoreException::del(ExceptionSink* xsink) {
    // the chained exceptions are deleted in a loop, as a chain can be long, for example after many parse errors
    QoreException* e = this;
    while (e) {
        QoreException* n = e->next;
        if (e->callStack) {
            //printd(5, "QoreException::del() this: %p callStack: %p (r: %d)\n", e, e->callStack, e->callStack->reference_count());
            e->callStack->deref(xsink);
#ifdef DEBUG
            e->callStack = nullptr;
#endif
        }
        e->err.discard(xsink);
        e->desc.discard(xsink);
        e->arg.discard(xsink);
        delete e;
        e = n;
    }
    // the memory held back for the exception of an allocation that failed is taken again once the code that failed
    // has released its memory (qore#7466)
    qore_check_allocation_failure_reserve();
}

CaughtExceptionHolder::~CaughtExceptionHolder() {
    if (e) {
        e->del(xsink);
    }
}

class QoreExceptionHolder {
public:
    DLLLOCAL QoreExceptionHolder(QoreException* e) : e(e) {
    }

    DLLLOCAL ~QoreExceptionHolder() {
        if (e) {
            e->del(nullptr);
        }
    }

    DLLLOCAL QoreException* release() {
        QoreException* rv = e;
        e = nullptr;
        return rv;
    }

    DLLLOCAL QoreException* operator->() {
        return e;
    }

private:
    QoreException * e;
};

QoreException* QoreException::replaceTop(const QoreListNode& new_ex, ExceptionSink& xsink) {
    // a rethrow with new values by code that is sandboxed or acts for sandboxed code gives the exception text of its
    // choosing: it is reported marked from then on (qore#7139)
    if (new_ex.size() > 0) {
        qore_program_id_t pgm_id = 0;
        if (qore_code_origin_sandboxed(&pgm_id)) {
            sandboxed = true;
            sandboxed_pgm_id = pgm_id;
        }
        // the new values are the rethrowing code's: trusted code's text if it is trusted; the text of the values that
        // it does not replace stays that of the code that raised the exception (qore#9181)
        bool trusted = qore_running_code_is_trusted();
        if (new_ex.size() >= 3) {
            host_origin = trusted;
        } else if (trusted) {
            host_origin = true;
        }
    }
    if (new_ex.size() > 0) {
        // replacing the exception with user-supplied values clears the runtime deleted-object tag (qore#9112)
        // and any sandbox budget tag so a host rethrow with new values is never dropped as a duplicate (qore#9788)
        deleted_obj = nullptr;
        parser_origin = false;
        sandbox_budget_id = 0;
        // the text is the code's own from now on: the exception is only counted as one of the stack limit
        stack_failures = countStackLimit();
        stack_limit = false;
        dropped = 0;
        err.discard(&xsink);
        err = new_ex.getReferencedEntry(0);
        if (new_ex.size() > 1) {
            desc.discard(&xsink);
            desc = new_ex.getReferencedEntry(1);
            if (new_ex.size() > 2) {
                arg.discard(&xsink);
                arg = new_ex.getReferencedEntry(2);
            }
        }
    }
    return this;
}

int64 QoreException::getDebugId() {
    static std::atomic<int64> qore_exception_debug_id_seq{0};
    if (!debug_id) {
        debug_id = ++qore_exception_debug_id_seq;
    }
    return debug_id;
}

QoreException* QoreException::rethrow() {
    QoreExceptionHolder e(new QoreException(*this));
    // Preserve runtime deleted-object identity only across rethrow (not arbitrary stored copies; qore#9112)
    e->deleted_obj = deleted_obj;
    // the whole chain is rethrown: each of its exceptions of the stack limit counts as before for the exit blocks that
    // run next, and can be dropped as before (see qore_exit_block_merge())
    QoreException* copy = e.operator->();
    for (const QoreException* c = this; c; c = c->next, copy = copy->next) {
        assert(copy);
        copy->stack_limit = c->stack_limit;
        copy->dropped = c->dropped;
        copy->stack_failures = c->stack_failures;
    }

    // insert current position as a rethrow entry in the new callstack
    QoreListNode* l = e->callStack;
    const char *fn = nullptr;
    QoreHashNode* n = l->retrieveEntry(0).get<QoreHashNode>();
    // get function name
    std::string fn_storage;
    if (n) {
        QoreStringValueHelper fn_str(n->getKeyValue("function"));
        fn_storage = fn_str->c_str();
        fn = fn_storage.c_str();
    } else {
        fn = "<unknown>";
    }

    // the rethrow entry is in the code running now; it has no programid, so a redacted one has none either
    // (qore#9255); the Programs are inserted first, so that the entries stay aligned if the insertion of the hash
    // fails (the exception is then deleted)
    e->frame_pids.insert(e->frame_pids.begin(), qore_get_runtime_location_pids());
    const QoreProgramLocation* loc = get_runtime_location();
    if (loc) {
        l->insert(QoreThreadList::getCallStackHash(CT_RETHROW, fn, *loc), nullptr);
    } else {
        // never destroyed: code run at exit can still rethrow (qore#8450)
        static const QoreNeverDestroyedLocal<QoreProgramLocation> default_loc;
        l->insert(QoreThreadList::getCallStackHash(CT_RETHROW, fn, default_loc.get()), nullptr);
    }
    return e.release();
}

int QORE_MAX_EXCEPTIONS = 20;

// the error of an invalid value of an ExceptionInfo hash given to Qore::set_exception_chain() (qore#8755)
static void q_exception_info_error(ExceptionSink* xsink, const char* path, const char* key, const char* expected,
        QoreValue v) {
    xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): %s.%s is %s; expecting %s", path, key,
        v.isNothing() ? "missing" : v.getTypeName(), expected);
}

// gets a string value of an ExceptionInfo hash, if it is given; returns -1 if an exception was raised
static int q_exception_info_string(const QoreHashNode& info, const char* path, const char* key, std::string& str,
        ExceptionSink* xsink) {
    QoreValue v = info.getKeyValue(key);
    if (v.isNothing()) {
        return 0;
    }
    if (v.getType() != NT_STRING) {
        q_exception_info_error(xsink, path, key, "a string", v);
        return -1;
    }
    // the value can be an inline short string, which has no QoreStringNode
    QoreStringValueHelper sv(v);
    TempEncodingHelper tmp(*sv, QCS_DEFAULT, xsink);
    if (!tmp) {
        return -1;
    }
    str = tmp->c_str();
    return 0;
}

// gets an integer value of an ExceptionInfo hash, if it is given; returns -1 if an exception was raised
static int q_exception_info_int(const QoreHashNode& info, const char* path, const char* key, int& i,
        ExceptionSink* xsink) {
    QoreValue v = info.getKeyValue(key);
    if (v.isNothing()) {
        return 0;
    }
    if (v.getType() != NT_INT) {
        q_exception_info_error(xsink, path, key, "an integer", v);
        return -1;
    }
    int64 n = v.getAsBigInt();
    if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) {
        xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): %s.%s is " QLLD "; expecting an "
            "integer from %d to %d", path, key, n, std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
        return -1;
    }
    i = static_cast<int>(n);
    return 0;
}

//! Holds a list or a hash of an exception chain being set, as one that nothing changes while it is read
/** The value is held with a reference of its own; one that a weak reference designates, or did before, is copied with
    the lock of the changes through such references.  The copy is flat: the values in it are held in turn when they
    are read.

    @param v a list or a hash in a value that the caller holds until this function returns
    @param held set to the value to read
    @param xsink for the error of the copy

    @return 0 for OK, -1 if an exception was raised
*/
template <typename T>
static int q_exception_info_hold(const T* v, ReferenceHolder<T>& held, ExceptionSink* xsink) {
    ReferenceHolder<T> ref(static_cast<T*>(v->refSelf()), xsink);
    if (qore_stable_view_needs_copy(**ref)) {
        ValueHolder copy(qore_weak_designated_snapshot(*ref, false, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        ref = copy.release().get<T>();
    }
    held = ref.release();
    return 0;
}

QoreException* QoreException::makeFromInfo(const QoreHashNode& info, const char* path, bool no_external_info,
        ExceptionSink* xsink) {
#ifdef DEBUG
    QoreDbgExceptionConstructionScope dbg_scope;
    if (qore_dbg_exception_construction_fails()) {
        throw std::bad_alloc();
    }
#endif
    // err, desc and arg can have any value, as with throw (an exception thrown without a value has no err), so that
    // every exception hash that a catch block gets is accepted
    QoreValue err = info.getKeyValue("err");

    // a "System" exception is one of the runtime, any other a user exception; any string is accepted, so that a
    // masking function that rewrites every string of the hash cannot make it invalid
    qore_call_t type = CT_USER;
    {
        QoreValue v = info.getKeyValue("type");
        if (!v.isNothing()) {
            if (v.getType() != NT_STRING) {
                q_exception_info_error(xsink, path, "type", "a string", v);
                return nullptr;
            }
            // the value can be an inline short string, which has no QoreStringNode
            QoreStringDataHelper type_str(v);
            if (!strcmp(type_str.c_str(), "System")) {
                type = CT_BUILTIN;
            }
        }
    }
    // an exception of the runtime always has an error code and a description, which are reported for it
    if (type == CT_BUILTIN) {
        for (const char* key : {"err", "desc"}) {
            QoreValue v = info.getKeyValue(key);
            if (v.getType() != NT_STRING || QoreStringDataHelper(v).empty()) {
                xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): %s.%s is %s; expecting a "
                    "string that is not empty, as %s.type is \"System\"", path, key,
                    v.isNothing() ? "missing" : (v.getType() == NT_STRING ? "an empty string" : v.getTypeName()),
                    path);
                return nullptr;
            }
        }
    }

    QoreExceptionLocation loc;
    if (q_exception_info_string(info, path, "file", loc.file, xsink)
            || q_exception_info_string(info, path, "source", loc.source, xsink)
            || q_exception_info_string(info, path, "lang", loc.lang, xsink)
            || q_exception_info_int(info, path, "line", loc.start_line, xsink)
            || q_exception_info_int(info, path, "endline", loc.end_line, xsink)
            || q_exception_info_int(info, path, "offset", loc.offset, xsink)) {
        return nullptr;
    }
    // the language of the code of an exception is always given
    if (loc.lang.empty()) {
        loc.lang = "Qore";
    }
    // code restricted from external information gives paths with the file names of the sources only, as it is given
    // them (qore#7507)
    if (no_external_info) {
        if (!loc.file.empty()) {
            loc.file = qore_path_file_name(loc.file.c_str());
        }
        if (!loc.source.empty()) {
            loc.source = qore_path_file_name(loc.source.c_str());
        }
    }

    // the call stack is a list of the exception's own, as it is not given to the code that gave the hash; its
    // entries are CallStackInfo hashes, as in an exception of the runtime: a CallStackInfo hash is shared, or copied if
    // a weak reference can change it, and any other hash, such as the untyped hash that a function that rewrites the
    // values of any hash returns, is checked and made a CallStackInfo hash, so that typed code can read the chain
    ReferenceHolder<QoreListNode> call_stack(new QoreListNode(hashdeclCallStackInfo->getTypeInfo()), xsink);
    // the locations of the hash are those that the code that gives it has: they are seen by the code that sees the
    // locations of that code (qore#9255)
    QoreRuntimeLocationPids giver_pids = qore_get_runtime_location_pids();
    std::vector<QoreRuntimeLocationPids> frame_pids;
    {
        QoreValue v = info.getKeyValue("callstack");
        if (!v.isNothing()) {
            if (v.getType() != NT_LIST) {
                q_exception_info_error(xsink, path, "callstack", "a list of CallStackInfo hashes", v);
                return nullptr;
            }
            ReferenceHolder<QoreListNode> entries(xsink);
            if (q_exception_info_hold(v.get<const QoreListNode>(), entries, xsink)) {
                return nullptr;
            }
            ConstListIterator i(*entries);
            while (i.next()) {
                QoreValue e = i.getValue();
                if (e.getType() != NT_HASH) {
                    xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): %s.callstack[%zu] is "
                        "%s; expecting a CallStackInfo hash", path, i.index(), e.getTypeName());
                    return nullptr;
                }
                // the entry is read, and kept, only as one that nothing changes
                ReferenceHolder<QoreHashNode> entry(xsink);
                if (q_exception_info_hold(e.get<const QoreHashNode>(), entry, xsink)) {
                    return nullptr;
                }
                const QoreHashNode* eh = *entry;
                ReferenceHolder<QoreHashNode> h(xsink);
                if (eh->getHashDecl() == hashdeclCallStackInfo) {
                    h = no_external_info ? eh->copy() : eh->hashRefSelf();
                } else {
                    ExceptionSink conv;
                    h = typed_hash_decl_private::get(*hashdeclCallStackInfo)->newHash(eh, true, &conv);
                    if (conv) {
                        QoreStringValueHelper err(conv.getExceptionErr());
                        QoreStringValueHelper desc(conv.getExceptionDesc());
                        xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): %s.callstack[%zu] "
                            "is not a CallStackInfo hash: %s: %s", path, i.index(), err->c_str(), desc->c_str());
                        conv.clear();
                        return nullptr;
                    }
                    assert(h);
                }
                if (no_external_info) {
                    qore_restrict_location_paths(**h);
                }
                frame_pids.push_back(giver_pids);
                // the list owns the hash whatever the outcome of the push (also when memory cannot be allocated)
                call_stack->push(h.release(), xsink);
            }
        }
    }

    // the allocation is made before the arguments are evaluated (C++17), and the constructor cannot fail: the values
    // are referenced only once the exception exists to own them
    QoreException* e = new QoreException(FromInfo, type, err.refSelf(), info.getKeyValue("desc").refSelf(),
        info.getKeyValue("arg").refSelf(), call_stack.release(), std::move(frame_pids), giver_pids, loc);
    // the text of the hash is the giving code's, as with an exception that it raises: trusted code's names the paths of
    // the host by their file names to restricted code (qore#9181)
    e->host_origin = qore_running_code_is_trusted();
    e->from_info = true;
    return e;
}

namespace {
//! Owns the exceptions of a chain being made until they replace a chain (qore#8755)
class QoreExceptionChainHolder {
public:
    explicit QoreExceptionChainHolder(ExceptionSink* xsink) : xsink(xsink) {
    }

    ~QoreExceptionChainHolder() {
        if (head) {
            head->del(xsink);
        }
    }

    void append(QoreException* e) noexcept {
        if (tail) {
            tail->next = e;
        } else {
            head = e;
        }
        tail = e;
    }

    QoreException* release() noexcept {
        QoreException* rv = head;
        head = tail = nullptr;
        return rv;
    }

    QoreExceptionChainHolder(const QoreExceptionChainHolder&) = delete;
    QoreExceptionChainHolder& operator=(const QoreExceptionChainHolder&) = delete;

private:
    QoreException* head = nullptr;
    QoreException* tail = nullptr;
    ExceptionSink* xsink;
};
}

void qore_set_exception_chain(const QoreHashNode* next, ExceptionSink* xsink) {
    ExceptionSink* owner;
    QoreException* ex = catch_get_current_exception(owner);
    if (!ex) {
        xsink->raiseException("NO-EXCEPTION-BEING-HANDLED", "set_exception_chain() was called with no exception being "
            "handled on the current thread; it can only be called while a catch block or an on_error handler runs");
        return;
    }
    // only the code of the Program that handles the exception can change its chain: code of another Program that the
    // handler calls, such as a child Program or a callback, cannot drop or rewrite the exceptions of the handler's
    if (ex->handler_pgm && ex->handler_pgm != getProgram()) {
        xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain() was called by the code of a Program "
            "other than the one whose catch block or on_error handler handles the exception; only the code of that "
            "Program can change the exception's chain");
        return;
    }

    // the text of the chain made by code that is sandboxed or acts for sandboxed code is reported marked, as the text
    // that it gives with rethrow is (see replaceTop(), qore#7139); a chain that replaces a chain with an exception of
    // such code is marked too, as its text can be that of the exception rewritten (ex: masked)
    qore_program_id_t sandboxed_pgm_id = 0;
    bool sandboxed = qore_code_origin_sandboxed(&sandboxed_pgm_id);
    if (!sandboxed) {
        for (const QoreException* e = ex->next; e; e = e->next) {
            if (e->sandboxed) {
                sandboxed = true;
                sandboxed_pgm_id = e->sandboxed_pgm_id;
                break;
            }
        }
    }
    bool no_external_info = runtime_no_external_info();

    // the new chain is made whole before it replaces the old one, which an error leaves unchanged
    QoreExceptionChainHolder chain(xsink);
    std::string path = "next";
    int level = 1;
    // each level is held once, and read for its exception and for the next level as the same hash
    ReferenceHolder<QoreHashNode> info(xsink);
    if (next && q_exception_info_hold(next, info, xsink)) {
        return;
    }
    while (info) {
        QoreException* e = QoreException::makeFromInfo(**info, path.c_str(), no_external_info, xsink);
        if (!e) {
            assert(*xsink);
            return;
        }
        chain.append(e);
        if (sandboxed) {
            e->sandboxed = true;
            e->sandboxed_pgm_id = sandboxed_pgm_id;
        }
        QoreValue v = info->getKeyValue("next");
        if (v.isNothing()) {
            break;
        }
        if (v.getType() != NT_HASH) {
            q_exception_info_error(xsink, path.c_str(), "next", "an ExceptionInfo hash", v);
            return;
        }
        // the chain of an exception hash has at most QORE_MAX_EXCEPTIONS exceptions (makeExceptionObjectImpl()); a
        // level above the limit is not held
        if (++level > QORE_MAX_EXCEPTIONS) {
            xsink->raiseException("SET-EXCEPTION-CHAIN-ERROR", "set_exception_chain(): the chain has more than %d "
                "exceptions", QORE_MAX_EXCEPTIONS);
            return;
        }
        // the hash of this level holds that of the next one until it is held itself
        if (q_exception_info_hold(v.get<const QoreHashNode>(), info, xsink)) {
            return;
        }
        path += ".next";
    }

    // nothing below can fail
    QoreException* new_next = chain.release();
    QoreException* old;
    if (owner) {
        // the exception of an on_error handler is the first exception of the sink, whose rest is its chain
        old = qore_es_private::get(*owner)->replaceChain(new_next);
    } else {
        old = ex->next;
        ex->next = new_next;
    }
    // the exception is no longer one raised by the runtime alone for a deleted object, as with a rethrow with new
    // values (see replaceTop(), qore#9112)
    ex->deleted_obj = nullptr;
    if (old) {
        old->del(xsink);
    }
}

// Gives a location's path to code restricted from external information: the file name of the source, as the
// directories of the host are external information (qore#7507); out of line, as only such code calls it
static QoreStringNode* q_restricted_location_path(const std::string& path) {
    return new QoreStringNode(qore_path_file_name(path.c_str()));
}

void qore_restrict_location_paths(QoreHashNode& h) {
    assert(h.is_unique());
    qore_hash_private* ph = qore_hash_private::get(h);
    for (const char* key : {"file", "source"}) {
        // the value can be an inline short string
        QoreStringDataHelper str(h.getKeyValue(key));
        if (str) {
            ph->setKeyValueIntern(key, new QoreStringNode(qore_path_file_name(str.c_str()), str.getEncoding()));
        }
    }
}

QoreListNode* qore_restrict_call_stack_paths(const QoreListNode& stack) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stack.getValueTypeInfo()), nullptr);
    ConstListIterator i(&stack);
    while (i.next()) {
        QoreValue v = i.getValue();
        if (v.getType() == NT_HASH) {
            ReferenceHolder<QoreHashNode> h(v.get<const QoreHashNode>()->copy(), nullptr);
            qore_restrict_location_paths(**h);
            rv->push(h.release(), nullptr);
        } else {
            rv->push(v.refSelf(), nullptr);
        }
    }
    return rv.release();
}

void qore_restrict_call_stack_paths_in_place(QoreListNode& stack) {
    assert(stack.is_unique());
    ListIterator i(&stack);
    while (i.next()) {
        QoreValue v = i.getValue();
        if (v.getType() == NT_HASH) {
            assert(v.get<QoreHashNode>()->is_unique());
            qore_restrict_location_paths(*v.get<QoreHashNode>());
        }
    }
}

std::string qore_fold_path_lexically(const char* path, size_t len) {
    assert(len && path[0] == '/');
    std::vector<std::pair<const char*, size_t>> comps;
    const char* end = path + len;
    for (const char* p = path; p < end;) {
        while (p < end && *p == '/') {
            ++p;
        }
        const char* c = p;
        while (p < end && *p != '/') {
            ++p;
        }
        size_t n = p - c;
        if (!n || (n == 1 && c[0] == '.')) {
            continue;
        }
        if (n == 2 && c[0] == '.' && c[1] == '.') {
            // ".." above the root stays at the root
            if (!comps.empty()) {
                comps.pop_back();
            }
            continue;
        }
        comps.emplace_back(c, n);
    }
    if (comps.empty()) {
        return "/";
    }
    std::string rv;
    for (const auto& c : comps) {
        rv += '/';
        rv.append(c.first, c.second);
    }
    return rv;
}

//! the maximum depth of the lists and hashes of an exception's argument whose strings are scrubbed; deeper ones are
//! replaced with no value (fails closed; qore#9181)
static constexpr unsigned QORE_HOST_PATH_SCRUB_MAX_DEPTH = 32;

//! true if \a c is an ASCII letter (not decided by the locale; qore#9181)
static constexpr bool host_path_ascii_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

//! true if \a c is an ASCII letter or digit (not decided by the locale; qore#9181)
static constexpr bool host_path_ascii_alnum(unsigned char c) {
    return host_path_ascii_alpha(c) || (c >= '0' && c <= '9');
}

//! true if a path can begin at offset \a i of the text (\a i > 0)
/** It fails closed: a path begins after every character but those that continue a word (an ASCII letter or digit,
    \c "_", \c ".", \c "~"), so that a path after punctuation or spaces of any kind is found; every byte that is not
    ASCII is a boundary, in any encoding (ex: the quotation marks, dashes, spaces and fullwidth punctuation of Unicode)
*/
static bool host_path_boundary(const char* p, size_t i) {
    unsigned char c = static_cast<unsigned char>(p[i - 1]);
    return !(host_path_ascii_alnum(c) || c == '_' || c == '.' || c == '~');
}

//! returns the offset of the \c "/" after \c "~" and a user name (none for \c "~/") at offset \a i, or 0
static size_t host_path_home_sep(const char* p, size_t n, size_t i) {
    size_t j = i + 1;
    while (j < n && (host_path_ascii_alnum(static_cast<unsigned char>(p[j])) || p[j] == '_' || p[j] == '.'
            || p[j] == '-')) {
        ++j;
    }
    return (j < n && p[j] == '/') ? j : 0;
}

//! true if a word that begins at offset \a i begins a path (see QoreHostPathScrub::scrubIntern())
static bool host_path_word_is_path(const char* p, size_t n, size_t i) {
    char c = p[i];
    if (c == '/' || (c == '\\' && i + 1 < n && p[i + 1] == '\\') || (c == '~' && host_path_home_sep(p, n, i))) {
        return true;
    }
    return host_path_ascii_alpha(static_cast<unsigned char>(c)) && i + 2 < n && p[i + 1] == ':'
        && (p[i + 2] == '\\' || p[i + 2] == '/');
}

//! true if the character ends a path
static bool host_path_terminator(char c) {
    switch (c) {
        case '\0': case ' ': case '\t': case '\n': case '\r': case '\f': case '\v':
        case '\'': case '"': case ')': case ']': case '}': case '>': case ',': case ';':
            return true;
        default:
            return false;
    }
}

//! true if the character can be part of the scheme of a URL
static bool host_path_scheme_char(char c) {
    return host_path_ascii_alnum(static_cast<unsigned char>(c)) || c == '+' || c == '.' || c == '-';
}

//! the end of the token that begins at \a i: the first terminator
/** A \c ")" or \c "]" that a separator follows is in the token: a directory name with brackets
    (\c "C:\\Program Files (x86)\\x", \c "/opt/app (v2)/x")
*/
static size_t host_path_token_end(const char* p, size_t n, size_t i) {
    while (i < n) {
        char c = p[i];
        if (host_path_terminator(c)) {
            if ((c != ')' && c != ']') || i + 1 >= n || (p[i + 1] != '/' && p[i + 1] != '\\')) {
                break;
            }
        }
        ++i;
    }
    return i;
}

//! returns the value of a hex digit, or -1
static int host_path_hex(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

//! returns the text with its percent-encoded bytes decoded (\c "%2F" gives \c "/"), as in the path of a URL
static std::string host_path_percent_decode(const char* p, size_t n) {
    std::string rv;
    rv.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        int h, l;
        if (p[i] == '%' && i + 2 < n && (h = host_path_hex(p[i + 1])) >= 0 && (l = host_path_hex(p[i + 2])) >= 0) {
            rv += static_cast<char>((h << 4) | l);
            i += 2;
        } else {
            rv += p[i];
        }
    }
    return rv;
}

//! true if \a path is equal to or below \a prefix (whole components); both folded
static bool host_path_starts_with(const std::string& path, const std::string& prefix) {
    if (path.compare(0, prefix.size(), prefix)) {
        return false;
    }
    return path.size() == prefix.size() || prefix == "/" || path[prefix.size()] == '/';
}

#ifdef DEBUG
namespace {
//! the state of the hold of dbg_host_path_scrub_hold()
struct DbgHostPathScrubHold {
    std::mutex mtx;
    std::condition_variable cv;
    bool armed = false;
    bool held = false;
    bool released = false;
};
} // namespace

static DbgHostPathScrubHold& dbg_host_path_scrub_hold_state() {
    static QoreNeverDestroyedLocal<DbgHostPathScrubHold> state;
    return state.get();
}

void qore_dbg_host_path_scrub_hold_arm() {
    DbgHostPathScrubHold& st = dbg_host_path_scrub_hold_state();
    std::lock_guard<std::mutex> lck(st.mtx);
    st.armed = true;
    st.held = false;
    st.released = false;
}

bool qore_dbg_host_path_scrub_wait_held(int64 timeout_ms) {
    DbgHostPathScrubHold& st = dbg_host_path_scrub_hold_state();
    std::unique_lock<std::mutex> lck(st.mtx);
    if (!st.cv.wait_for(lck, std::chrono::milliseconds(timeout_ms), [&st] { return st.held || st.released; })) {
        // disarmed, so that no later scrub waits with no thread left to release it
        st.armed = false;
        return false;
    }
    return st.held;
}

void qore_dbg_host_path_scrub_release() {
    DbgHostPathScrubHold& st = dbg_host_path_scrub_hold_state();
    {
        std::lock_guard<std::mutex> lck(st.mtx);
        st.armed = false;
        st.released = true;
    }
    st.cv.notify_all();
}

static void qore_dbg_host_path_scrub_hold_point() {
    DbgHostPathScrubHold& st = dbg_host_path_scrub_hold_state();
    std::unique_lock<std::mutex> lck(st.mtx);
    if (!st.armed) {
        return;
    }
    st.armed = false;
    st.held = true;
    st.cv.notify_all();
    st.cv.wait(lck, [&st] { return st.released; });
    st.held = false;
}
#endif

//! Scrubs the paths of the host from the text of an exception that restricted code receives (qore#9181)
/** A path is an absolute path token (see the cases in scrub()); one that the receiving code's file-system policy
    declares as its own (QoreSandboxComposition::ownsPathLexically()), or that is in its temporary directory, is kept;
    another one is replaced with its last component (qore_path_file_name()), the form that restricted code gets for
    the locations in its own files and in module loader messages (qore#7507; it gets no locations in code that it does
    not see, qore#9255).  The policy and the temporary directory of the code running on the thread are looked up
    once, for the first path found; for a receiver that registered earlier, they are those of its view
    (QoreReceiverLocationView), captured when it registered

    A list, hash or text that is referenced more than once can be reached in several ways: it is scrubbed once for each
    depth (a text once), and its result is used again, so the time and the memory do not grow with the number of ways
    through the value.  Texts that are parts of one larger text (views) are texts of their own here.  The results are
    kept by addresses, so each value with a result is referenced as long as this object.  With a bound for the bytes
    that are read, each way is scrubbed and counted instead.

    A list or hash that a weak reference designates is changed in place for all its holders, also while it is read
    here, and one that a weak reference designated before can be designated again: a copy of it is scrubbed, and the
    receiving code gets a copy in any case, made with the lock of these changes, so that no later change through a
    weak reference reaches it.  A weak reference to a list or hash itself gives no value: it can lead back to a value
    that it is in.

    The code of a sandbox receives the exception before it can be stopped, so a long scrub looks at the limits of its
    call and at the interrupt of its Program itself (qore_check_element_limits()) and ends if one is due.  The receiving
    code then gets the error of the limit in place of the exception (see finish()): a memory limit that only the
    copies made here exceed is not due any more when they are released, so no later check would raise it.  In a chain,
    the exceptions before the one whose scrub ended are given, and none after it.  A time or CPU limit found here
    counts as reported, as at any other check: destructors that are skipped later in the same call raise no second error
    for it.  The limits are those of the code running on the thread, so they are not looked at for a receiver that
    registered (\a rv), nor with a bound for the bytes, which limits the work itself
*/
class QoreHostPathScrub {
public:
    DLLLOCAL QoreHostPathScrub() = default;

    //! scrubs the text for the receiver \a rv: the paths that are its own are those of its view, not those of the
    //! code running on the converting thread (qore#9181)
    DLLLOCAL explicit QoreHostPathScrub(const QoreReceiverLocationView& rv) : check_limits(false), resolved(true),
            tmp(rv.own_tmp) {
        if (QoreSandboxManager* p = rv.policy.get()) {
            p->ref();
            sm = p;
        }
    }

    //! scrubs the text for the code running on the thread, with a bound for the texts and keys that are read
    /** @param bytes the bytes that can still be read; they are taken before a text or key is read, once for each way
        that leads to it, so no result is used again.  If they do not suffice, nothing more of the value is read
        (clearExhausted())

        The caller bounds the number of the elements too, so the limits of the code are not looked at: the work is
        short, and a value that is not given would not say why
    */
    DLLLOCAL explicit QoreHostPathScrub(size_t* bytes) : check_limits(false), bytes(bytes) {
    }

    //! returns true if the bytes did not suffice for the last value, whose result must not be used; another value can
    //! be scrubbed then with the bytes that are left
    DLLLOCAL bool clearExhausted() {
        return std::exchange(exhausted, false);
    }

    QoreHostPathScrub(const QoreHostPathScrub&) = delete;
    QoreHostPathScrub& operator=(const QoreHostPathScrub&) = delete;

    DLLLOCAL ~QoreHostPathScrub() {
        if (limit_error) {
            limit_error->del(&release_xsink);
        }
        for (auto& i : shared) {
            i.second.release(&release_xsink);
        }
    }

    //! ends the scrub; the new values must still be referenced, as they count for a memory limit
    /** @return the error of the limit that ended it (owned by this object), or nullptr: the values are whole
    */
    DLLLOCAL const QoreException* finish() {
        // the work after the last check
        checkLimits();
        return limit_error;
    }

    //! returns a new string with the paths of the host scrubbed, or nullptr if the text has none
    DLLLOCAL QoreStringNode* scrub(const QoreString& in) {
        work += in.size() / TextUnit;
        const QoreEncoding* enc = in.getEncoding();
        if (!enc->isAsciiCompat()) {
            // the separators and delimiters are found in an ASCII-compatible form of the text
            ExceptionSink xs;
            TempEncodingHelper str(in, QCS_UTF8, &xs);
            if (!str) {
                xs.clear();
                // text that cannot be converted is not given (fails closed)
                return new QoreStringNode;
            }
            return scrubIntern(str->c_str(), str->size(), QCS_UTF8);
        }
        return scrubIntern(in.c_str(), in.size(), enc);
    }

    //! returns the value with the paths of the host in its strings scrubbed, at any depth of its lists and hashes
    /** @param v the value
        @param depth the depth of the value in the argument
        @param changed set to true if the value returned replaces \a v, otherwise it is not changed

        @return the new value (referenced) if \a changed is set, otherwise no value
    */
    DLLLOCAL QoreValue scrubValue(const QoreValue v, unsigned depth, bool& changed) {
        // no further part is scrubbed after a limit was found, and none is given
        if (checkLimits()) {
            changed = true;
            return QoreValue();
        }
        // only a value with a node that is referenced more than once can be reached again; the values of an enum member
        // have the node of the member, whose reference count does not tell how many there are; with a bound for the
        // bytes, each way to a value takes its bytes
        const AbstractQoreNode* n = v.getInternalNode();
        // a weak reference to a list or hash is not given: what is put in its target later would not be scrubbed
        if (n && (n->getType() == NT_WEAKREF_HASH || n->getType() == NT_WEAKREF_LIST)) {
            changed = true;
            return QoreValue();
        }
        if (!n || bytes || (n->is_unique() && !v.isEnum())) {
            return scrubValueIntern(v, depth, changed);
        }
        const qore_type_t t = v.getType();
        if (t != NT_STRING && t != NT_LIST && t != NT_HASH) {
            return QoreValue();
        }
        // the depth decides which lists and hashes are too deep; it has no meaning for a text
        const std::pair<const AbstractQoreNode*, unsigned> key(n, t == NT_STRING ? 0 : depth);
        auto i = shared.find(key);
        if (i == shared.end()) {
            SharedResult res(n);
            res.value = scrubValueIntern(v, depth, res.changed);
            i = shared.emplace(key, std::move(res)).first;
        }
        if (!i->second.changed) {
            return QoreValue();
        }
        changed = true;
        return i->second.value.refSelf();
    }

private:
    //! the work after which the limits of the receiving code are checked again: a value counts 1, and a text 1 more for
    //! each TextUnit bytes
    static constexpr size_t CheckInterval = 256;
    static constexpr size_t TextUnit = 64;

    //! for the release of values that are not given
    /** A copy of a list or hash that a weak reference designates can hold the last reference to an object, as the
        code that owns the list or hash can replace the object meanwhile: an exception of its destructor is reported
    */
    ExceptionSink release_xsink;
    //! the work since the last check of the limits
    size_t work = 0;
    //! false if the limits of the running code are not those of the receiver
    const bool check_limits = true;
    //! the error of the limit that ended the scrub, if any: every value being scrubbed then becomes no value
    QoreException* limit_error = nullptr;

    //! counts a value and returns true if the scrub is stopped
    DLLLOCAL bool checkLimits() {
        if (++work >= CheckInterval && !limit_error && check_limits) {
            work = 0;
            ExceptionSink xs;
            if (qore_check_element_limits(&xs, "exception argument")) {
                assert(xs);
                if (!xs) {
                    // the scrub must end with an error, or values that were not checked would be given
                    xs.raiseException("PROGRAM-INTERRUPTED", "a limit ended the check of an exception argument");
                }
                limit_error = qore_exception_sink_ops(xs).catchException();
            }
        }
        return limit_error;
    }

    //! the result for a value that is referenced more than once
    struct SharedResult {
        //! the value scrubbed (referenced): its address is not used for another value while the result is kept
        AbstractQoreNode* node;
        //! the new value (referenced, owned), if \a changed
        QoreValue value;
        bool changed = false;

        DLLLOCAL explicit SharedResult(const AbstractQoreNode* n) : node(n->refSelf()) {
        }
        DLLLOCAL SharedResult(SharedResult&& old) noexcept : node(old.node), value(old.value), changed(old.changed) {
            old.node = nullptr;
            old.value = QoreValue();
        }
        SharedResult(const SharedResult&) = delete;
        SharedResult& operator=(const SharedResult&) = delete;
        SharedResult& operator=(SharedResult&&) = delete;

        DLLLOCAL ~SharedResult() {
            if (node) {
                ExceptionSink xs;
                release(&xs);
            }
        }

        DLLLOCAL void release(ExceptionSink* xsink) {
            value.discard(xsink);
            value = QoreValue();
            if (node) {
                node->deref(xsink);
                node = nullptr;
            }
        }
    };

    //! the results of the values that are referenced more than once, by their nodes and depths
    std::map<std::pair<const AbstractQoreNode*, unsigned>, SharedResult> shared;

    //! returns a scrubbed copy of a list or hash that a weak reference designates or designated before
    /** \a changed is always set
    */
    DLLLOCAL QoreValue scrubDesignated(const AbstractQoreNode* n, unsigned depth, bool& changed) {
        changed = true;
        ExceptionSink xs;
        // made with the lock of the changes through weak references
        ValueHolder copy(qore_weak_designated_snapshot(n, false, &xs), &xs);
        if (xs) {
            // no value is given for one that could not be copied
            xs.clear();
            return QoreValue();
        }
#ifdef DEBUG
        qore_dbg_host_path_scrub_hold_point();
#endif
        bool copy_changed = false;
        QoreValue rv = scrubContents(*copy, depth, copy_changed);
        return copy_changed ? rv : copy.release();
    }

    //! scrubs a value (see scrubValue()) without looking for an earlier result
    DLLLOCAL QoreValue scrubValueIntern(const QoreValue v, unsigned depth, bool& changed) {
        const qore_type_t t = v.getType();
        if (t == NT_LIST || t == NT_HASH) {
            // also one that is not designated now, but was before: another thread can designate it again while it is
            // read here
            if (qore_stable_view_needs_copy(v)) {
                const AbstractQoreNode* n = t == NT_LIST
                    ? static_cast<const AbstractQoreNode*>(v.get<const QoreListNode>()) : v.get<const QoreHashNode>();
                return scrubDesignated(n, depth, changed);
            }
        }
        return scrubContents(v, depth, changed);
    }

    //! scrubs a text, or the contents of a list or hash that is not changed meanwhile
    DLLLOCAL QoreValue scrubContents(const QoreValue v, unsigned depth, bool& changed) {
        switch (v.getType()) {
            case NT_STRING: {
                // a short string can be held inline in the value, with no QoreStringNode behind it (#7038)
                QoreStringValueHelper in(v);
                if (!take(in->size())) {
                    return QoreValue();
                }
                QoreStringNode* str = scrub(**in);
                if (str) {
                    changed = true;
                }
                return str;
            }
            case NT_LIST: {
                if (depth >= QORE_HOST_PATH_SCRUB_MAX_DEPTH) {
                    changed = true;
                    return QoreValue();
                }
                return scrubList(*v.get<const QoreListNode>(), depth, changed);
            }
            case NT_HASH: {
                if (depth >= QORE_HOST_PATH_SCRUB_MAX_DEPTH) {
                    changed = true;
                    return QoreValue();
                }
                return scrubHash(*v.get<const QoreHashNode>(), depth, changed);
            }
            default:
                break;
        }
        return QoreValue();
    }

    //! true once the policy and the temporary directory were looked up (or given by the receiver's view)
    bool resolved = false;
    //! the file-system policy of the receiving code, if any
    ReferenceHolder<QoreSandboxManager> sm{nullptr};
    //! the receiving code's temporary directory, folded, or empty
    std::string tmp;
    //! the bytes that can still be read, or nullptr if there is no bound
    size_t* bytes = nullptr;
    //! true if the bytes did not suffice
    bool exhausted = false;

    //! takes the bytes of a text or key, and returns false if they do not suffice
    DLLLOCAL bool take(size_t n) {
        if (!bytes) {
            return true;
        }
        if (exhausted || n > *bytes) {
            exhausted = true;
            return false;
        }
        *bytes -= n;
        return true;
    }

    //! true if the folded path is the receiving code's own
    DLLLOCAL bool isOwn(const std::string& folded) {
        if (!resolved) {
            resolved = true;
            sm = qore_find_thread_sandbox_policy_manager_ref();
            SimpleRefHolder<QoreStringNode> dir(qore_get_caller_temp_dir());
            if (dir && !dir->empty() && dir->c_str()[0] == '/') {
                tmp = qore_fold_path_lexically(dir->c_str(), dir->size());
            }
        }
        if (!tmp.empty() && host_path_starts_with(folded, tmp)) {
            return true;
        }
        return sm && QoreSandboxComposition::ownsPathLexically(**sm, folded);
    }

    //! scrubs the path of a UNIX socket in the authority of a URL (\c "socket=" and the percent-encoded path)
    /** @param p the text
        @param a the offset of the path in the authority, after \c "socket="
        @param token_end the end of the URL
        @param out the output, with the text before \a copied
        @param copied the offset of the text that is not yet in \a out
        @param changed set to true if the path is scrubbed
    */
    DLLLOCAL void scrubSocketAuthority(const char* p, size_t a, size_t token_end, std::string& out, size_t& copied,
            bool& changed) {
        size_t auth_end = a;
        while (auth_end < token_end && p[auth_end] != '/') {
            ++auth_end;
        }
        std::string sock = host_path_percent_decode(p + a, auth_end - a);
        if (sock.size() < 2 || sock[0] != '/' || isOwn(qore_fold_path_lexically(sock.c_str(), sock.size()))) {
            return;
        }
        out.append(p + copied, a - copied);
        out += qore_path_file_name(sock.c_str());
        copied = auth_end;
        changed = true;
    }

    //! scrubs the text, which is in an ASCII-compatible encoding
    /** The tokens that are paths begin at the start of the text or after a boundary character
        (host_path_boundary()) and end before a terminator (host_path_terminator()), without a \c "." or \c ":" at
        their end (the end of a sentence, \c "path: reason"):
        - \c "/" followed by another character of the token: a POSIX path, the only kind that can be the receiving
          code's own
        - the path of a \c file: URL (\c "file:///x" gives \c "file://x") and of a URL with no authority, also with
          percent-encoded separators, and a \c "socket=" authority; the paths of other URLs are kept
        - \c "~/" or \c "~user/": a path in a home directory
        - a drive letter followed by \c ":\\" or \c ":/", and \c "\\\\" (UNC)

        A path goes on over the words that follow it, each after one space, up to the last of them that has a
        separator, if none begins a path of its own (the spaces of \c "/Library/Application Support/x"); a \c ")" or
        \c "]" followed by a separator is in its word (host_path_token_end())
    */
    DLLLOCAL QoreStringNode* scrubIntern(const char* p, size_t n, const QoreEncoding* enc) {
        std::string out;
        // the input before this offset is in \a out
        size_t copied = 0;
        bool changed = false;
        size_t i = 0;
        while (i < n) {
            if (i && !host_path_boundary(p, i)) {
                ++i;
                continue;
            }
            size_t path = i;
            bool posix = false;
            // a path of a URL, which is percent-decoded
            bool url = false;
            char c = p[i];
            if (c == '/') {
                if (i && p[i - 1] == ':' && i + 1 < n && p[i + 1] == '/') {
                    // a URL: the scheme is the word before the colon
                    size_t k = i - 1;
                    while (k && host_path_scheme_char(p[k - 1])) {
                        --k;
                    }
                    // the path of a file: URL, and of a URL with no authority (\c "sqlite:///srv/x.db"), names a
                    // file; the authority of a UNIX socket URL (\c "http://socket=%2Fsrv%2Fh.sock/x") is its path
                    if (((i - 1 - k) != 4 || strncasecmp(p + k, "file", 4)) && (i + 2 >= n || p[i + 2] != '/')) {
                        size_t token_end = host_path_token_end(p, n, i);
                        if (i + 9 <= token_end && !strncasecmp(p + i + 2, "socket=", 7)) {
                            scrubSocketAuthority(p, i + 9, token_end, out, copied, changed);
                        }
                        i = token_end;
                        continue;
                    }
                    url = true;
                    path = i + 2;
                    if (path >= n || host_path_terminator(p[path])) {
                        i = path;
                        continue;
                    }
                    posix = p[path] == '/';
                } else {
                    if (i + 1 >= n || host_path_terminator(p[i + 1])) {
                        ++i;
                        continue;
                    }
                    posix = true;
                }
            } else if (c == '~') {
                // a path in a home directory: \c "~/x" or \c "~user/x"
                size_t sep = host_path_home_sep(p, n, i);
                if (!sep || sep + 1 >= n || host_path_terminator(p[sep + 1])) {
                    ++i;
                    continue;
                }
            } else if (host_path_ascii_alpha(static_cast<unsigned char>(c))) {
                if (i + 3 >= n || p[i + 1] != ':' || (p[i + 2] != '\\' && p[i + 2] != '/')
                        || host_path_terminator(p[i + 3])) {
                    ++i;
                    continue;
                }
            } else if (c == '\\') {
                if (i + 2 >= n || p[i + 1] != '\\' || host_path_terminator(p[i + 2])) {
                    ++i;
                    continue;
                }
            } else {
                ++i;
                continue;
            }
            size_t end = host_path_token_end(p, n, path);
            // a path with spaces (ex: "Application Support", "My Secret Dir"): the path goes on over the words that
            // follow it, each after one space, to the last of them that has a separator, if none begins a path of its
            // own; each word is read once, as no path begins in the words that are passed over
            {
                size_t next = end;
                while (next + 1 < n && p[next] == ' ' && !host_path_terminator(p[next + 1])
                        && !host_path_word_is_path(p, n, next + 1)) {
                    size_t word_end = host_path_token_end(p, n, next + 1);
                    bool sep = false;
                    for (size_t k = next + 1; k < word_end; ++k) {
                        if (p[k] == '/' || p[k] == '\\') {
                            sep = true;
                            break;
                        }
                    }
                    next = word_end;
                    if (sep) {
                        end = word_end;
                    }
                }
            }
            while (end > path && (p[end - 1] == '.' || p[end - 1] == ':')) {
                --end;
            }
            if (end - path < 2) {
                i = end > i ? end : i + 1;
                continue;
            }
            std::string token = url ? host_path_percent_decode(p + path, end - path) : std::string(p + path, end - path);
            if (url && !token.empty() && token[0] == '/') {
                // a percent-encoded separator can begin the path of a URL
                posix = true;
            }
            if (posix && isOwn(qore_fold_path_lexically(token.c_str(), token.size()))) {
                i = end;
                continue;
            }
            out.append(p + copied, path - copied);
            out += qore_path_file_name(token.c_str());
            copied = end;
            changed = true;
            i = end;
        }
        if (!changed) {
            return nullptr;
        }
        out.append(p + copied, n - copied);
        return new QoreStringNode(out, enc);
    }

    //! returns a copy of the list with its strings scrubbed if any changes
    /** The copy is a list of \c auto values, so that any value can replace an element of a typed list (a string for a
        value of another type, no value for a list or hash beyond the depth limit)
    */
    DLLLOCAL QoreValue scrubList(const QoreListNode& list, unsigned depth, bool& changed) {
        // the list is read twice; one that can change is a copy already (scrubDesignated()): none is made here
        QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(&list, &release_xsink);
        const QoreListNode& l = **snapshot;
        ReferenceHolder<QoreListNode> rv(&release_xsink);
        for (size_t i = 0, e = l.size(); i < e; ++i) {
            bool ch = false;
            ValueHolder v(scrubValue(l.retrieveEntry(i), depth + 1, ch), &release_xsink);
            // the value will not be used: to go on would only take time, here and in scrubHash()
            if (exhausted || limit_error) {
                changed = true;
                return QoreValue();
            }
            if (!ch) {
                if (rv) {
                    rv->push(l.retrieveEntry(i).refSelf(), &release_xsink);
                }
                continue;
            }
            if (!rv) {
                rv = new QoreListNode(autoTypeInfo);
                for (size_t j = 0; j < i; ++j) {
                    rv->push(l.retrieveEntry(j).refSelf(), &release_xsink);
                }
            }
            // the value is released with the sink if the list cannot grow (std::bad_alloc)
            rv->push(v.release(), &release_xsink);
        }
        if (!rv) {
            return QoreValue();
        }
        changed = true;
        return rv.release();
    }

    //! a key and value of a hash being scrubbed
    struct HashItem {
        //! the scrubbed key, if \a key_changed
        std::string key;
        //! the scrubbed value (referenced, owned until moved to the new hash), if \a value_changed
        QoreValue value;
        bool key_changed = false;
        bool value_changed = false;
        //! for the release of the value
        ExceptionSink* xsink;

        DLLLOCAL explicit HashItem(ExceptionSink* xsink) : xsink(xsink) {
        }
        DLLLOCAL HashItem(HashItem&& old) noexcept : key(std::move(old.key)), value(old.value),
                key_changed(old.key_changed), value_changed(old.value_changed), xsink(old.xsink) {
            old.value = QoreValue();
        }
        HashItem(const HashItem&) = delete;
        HashItem& operator=(const HashItem&) = delete;
        HashItem& operator=(HashItem&&) = delete;

        DLLLOCAL ~HashItem() {
            value.discard(xsink);
        }
    };

    //! returns a copy of the hash with its keys and strings scrubbed if any changes
    DLLLOCAL QoreValue scrubHash(const QoreHashNode& hash, unsigned depth, bool& changed) {
        // see scrubList()
        QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> snapshot(&hash, &release_xsink);
        const QoreHashNode& h = **snapshot;
        std::vector<HashItem> items;
        items.reserve(h.size());
        bool any = false;
        {
            ConstHashIterator hi(h);
            while (hi.next()) {
                items.emplace_back(&release_xsink);
                HashItem& item = items.back();
                if (!take(strlen(hi.getKey()))) {
                    return QoreValue();
                }
                {
                    QoreString k(hi.getKey());
                    SimpleRefHolder<QoreStringNode> sk(scrub(k));
                    if (sk) {
                        item.key = sk->c_str();
                        item.key_changed = any = true;
                    }
                }
                item.value = scrubValue(hi.get(), depth + 1, item.value_changed);
                if (exhausted || limit_error) {
                    changed = true;
                    return QoreValue();
                }
                if (item.value_changed) {
                    any = true;
                }
            }
        }
        if (!any) {
            return QoreValue();
        }
        // the copy is a hash of \c auto values in the order of the hash, so that any value can replace a value of a
        // typed hash or a hashdecl, and a key can be replaced; keys that are the same once scrubbed give the last value
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), &release_xsink);
        ConstHashIterator hi(h);
        for (HashItem& item : items) {
            hi.next();
            QoreValue v = item.value_changed ? item.value : hi.get().refSelf();
            item.value = QoreValue();
            rv->setKeyValue(item.key_changed ? item.key.c_str() : hi.getKey(), v, &release_xsink);
        }
        changed = true;
        return rv.release();
    }
};

QoreHashNode* QoreException::makeExceptionObject(int level) const {
    // the code running on the thread is the code that receives the exception (a catch block, for example): code with
    // a restricted view of the process sees the locations of the code that it sees only (qore#9255)
    QoreCallStackLocationView view;
    QoreCallStackLocationView* vp = view.isRestricted() ? &view : nullptr;
    return runtime_no_external_info() ? makeExceptionObjectImpl<true>(level, vp)
        : makeExceptionObjectImpl<false>(level, vp);
}

QoreHashNode* QoreException::makeExceptionObjectFor(bool no_external_info, int level) const {
    return no_external_info ? makeExceptionObjectImpl<true>(level, nullptr)
        : makeExceptionObjectImpl<false>(level, nullptr);
}

//! The greatest depth of the values of an exception that the callback of an origin capability is given
static constexpr unsigned QORE_ORIGIN_MAX_DEPTH = 64;

//! The greatest number of elements of lists and hashes in the values of an exception, with those chained to it, that
//! the callback of an origin capability is given
static constexpr size_t QORE_ORIGIN_MAX_ELEMENTS = 10000;

//! The greatest number of bytes that are copied or scrubbed for the callback of an origin capability, in the values of
//! an exception with those chained to it: the keys of a hash that is copied, and the texts and keys that are scrubbed
static constexpr size_t QORE_ORIGIN_MAX_BYTES = 1000000;

//! What can still be done for the values of an exception, with those chained to it
struct QoreOriginBudget {
    //! the elements of lists and hashes that can still be visited
    size_t elements = QORE_ORIGIN_MAX_ELEMENTS;
    //! the bytes of keys and texts that can still be copied or scrubbed
    size_t bytes = QORE_ORIGIN_MAX_BYTES;

    //! takes \a n from \a left, and returns false without taking anything if it does not suffice
    DLLLOCAL static bool take(size_t& left, size_t n) {
        if (n > left) {
            return false;
        }
        left -= n;
        return true;
    }

    //! takes the bytes of the keys of \a h, which a copy of it has too; returns false if they do not suffice
    DLLLOCAL bool takeKeys(const QoreHashNode& h) {
        ConstHashIterator i(h);
        while (i.next()) {
            if (!take(bytes, strlen(i.getKey()))) {
                return false;
            }
        }
        return true;
    }
};

//! Makes the elements of the list or hash \a c readable for the callback of an origin capability
/** If no weak reference can change \a c, it is read as it is, and \a stable is set to true: a weak assignment made
    later designates another list or hash, as the exception, or what holds \a c here, has a reference to it
    (qore_stable_view_needs_copy()).

    Otherwise \a held gets a reference to each element, taken with the lock of the changes through weak references held,
    and \a keys the keys.  The elements are not copied: a copy of \a c would have copies of those in it that a weak
    reference designates, and so on, before they are counted (qore_store_needs_scan()).

    The elements are taken from the budget, and the keys if they are copied, before anything else is done.

    @return false if the budget does not suffice
*/
template <typename T>
static bool qore_origin_read(const T& c, QoreOriginBudget& budget, QoreOriginHeldValues& held,
        std::vector<std::string>& keys, bool& stable) {
    stable = !qore_stable_view_needs_copy(c);
    QoreWeakReadGuard guard(!stable);
    if (!QoreOriginBudget::take(budget.elements, c.size())) {
        return false;
    }
    if (stable) {
        return true;
    }
    // the memory first, so that each reference taken has its place; at least twice as much when more is needed, so that
    // the references held are not moved again for each of many small lists and hashes
    const size_t needed = held.values.size() + c.size();
    if (needed > held.values.capacity()) {
        const size_t twice = held.values.capacity() * 2;
        held.values.reserve(needed > twice ? needed : twice);
    }
    if constexpr (std::is_same_v<T, QoreHashNode>) {
        if (!budget.takeKeys(c)) {
            return false;
        }
        keys.reserve(c.size());
        ConstHashIterator i(c);
        while (i.next()) {
            keys.push_back(i.getKey());
            held.values.push_back(i.get().refSelf());
        }
    } else {
        ConstListIterator i(c);
        while (i.next()) {
            held.values.push_back(i.getValue().refSelf());
        }
    }
    return true;
}

//! Returns \a v without the values that could run code of a restricted Program
/** Every object, every code value, and a value of a type that is not known here (or one that is nested too deeply)
    become NOTHING.  Reading a member of an object of a restricted Program, calling a method of it (also one with the
    name of a pseudo-method) or releasing it would run that Program's code, and an object or a closure of trusted code
    can hold such an object: who judges an error needs its text and its places, not its objects.

    The elements are counted before they are visited or copied, and one that can be reached in several ways is counted
    each time, as whoever reads the value visits it each time: a list that has the same list twice at each level has
    few elements in memory and 2^depth to read, and restricted code can throw one.  So the work here is bounded, and so
    is that of a callback that reads the value it is given, and the answer does not depend on how the value is shared.
    Texts and binary values are not copied, whatever their size.  A hash has its own copy of each of its keys, so the
    bytes of the keys are counted before a hash is copied, in the same way: also once for each way to it.

    Restricted code can change a list or hash in place through a weak reference, also after it was read here.  So a new
    one is given for one that this can be done to, with the elements that were read (qore_origin_read()).

    @param v the value
    @param depth the depth of the value
    @param budget what can still be visited and copied; nothing more is if it does not suffice
    @param held gets the elements that were read of lists and hashes that weak references can change
    @param withheld set to true if it did not: the value returned is incomplete, and the whole value is to be
    withheld
    @param changed set to true if the value returned is a new one; otherwise NOTHING is returned and \a v is kept
*/
static QoreValue qore_without_restricted_code(const QoreValue& v, unsigned depth, QoreOriginBudget& budget,
        QoreOriginHeldValues& held, bool& withheld, bool& changed) {
    auto withhold = [&changed] () {
        changed = true;
        return QoreValue();
    };
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
        case NT_BOOLEAN:
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_STRING:
        case NT_DATE:
        case NT_BINARY:
            return QoreValue();
        case NT_LIST: {
            if (depth >= QORE_ORIGIN_MAX_DEPTH) {
                return withhold();
            }
            const QoreListNode* l = v.get<const QoreListNode>();
            const size_t start = held.values.size();
            std::vector<std::string> keys;
            bool stable;
            if (!qore_origin_read(*l, budget, held, keys, stable)) {
                withheld = true;
                return QoreValue();
            }
            const size_t size = stable ? l->size() : held.values.size() - start;
            auto element = [&held, l, start, stable] (size_t i) {
                return stable ? l->retrieveEntry(i) : held.values[start + i];
            };
            // a list of auto values, which takes NOTHING whatever the type of the list
            ReferenceHolder<QoreListNode> rv(stable ? nullptr : new QoreListNode(autoTypeInfo), nullptr);
            for (size_t i = 0; i < size; ++i) {
                bool elem_changed = false;
                ValueHolder n(qore_without_restricted_code(element(i), depth + 1, budget, held, withheld,
                    elem_changed), nullptr);
                if (withheld) {
                    return QoreValue();
                }
                if (elem_changed && !rv) {
                    // only the elements that were checked: a store copies what a weak reference designates
                    rv = new QoreListNode(autoTypeInfo);
                    for (size_t j = 0; j < i; ++j) {
                        rv->push(element(j).refSelf(), nullptr);
                    }
                }
                if (rv) {
                    rv->push(elem_changed ? n.release() : element(i).refSelf(), nullptr);
                }
            }
            if (!rv) {
                return QoreValue();
            }
            changed = true;
            return rv.release();
        }
        case NT_HASH: {
            if (depth >= QORE_ORIGIN_MAX_DEPTH) {
                return withhold();
            }
            const QoreHashNode* h = v.get<const QoreHashNode>();
            const size_t start = held.values.size();
            std::vector<std::string> keys;
            bool stable;
            if (!qore_origin_read(*h, budget, held, keys, stable)) {
                withheld = true;
                return QoreValue();
            }
            const size_t size = stable ? h->size() : keys.size();
            std::optional<ConstHashIterator> hi;
            if (stable) {
                hi.emplace(h);
            }
            // a hash of auto values, which takes NOTHING whatever the type of the hash
            ReferenceHolder<QoreHashNode> rv(stable ? nullptr : new QoreHashNode(autoTypeInfo), nullptr);
            for (size_t i = 0; i < size; ++i) {
                if (stable) {
                    hi->next();
                }
                const char* key = stable ? hi->getKey() : keys[i].c_str();
                const QoreValue e = stable ? hi->get() : held.values[start + i];
                bool elem_changed = false;
                ValueHolder n(qore_without_restricted_code(e, depth + 1, budget, held, withheld, elem_changed),
                    nullptr);
                if (withheld) {
                    return QoreValue();
                }
                if (elem_changed && !rv) {
                    // the copy has keys of its own
                    if (!budget.takeKeys(*h)) {
                        withheld = true;
                        return QoreValue();
                    }
                    rv = new QoreHashNode(autoTypeInfo);
                    // only the members that were checked, as for a list
                    ConstHashIterator c(h);
                    for (size_t j = 0; j < i; ++j) {
                        c.next();
                        rv->setKeyValue(c.getKey(), c.get().refSelf(), nullptr);
                    }
                }
                if (rv) {
                    rv->setKeyValue(key, elem_changed ? n.release() : e.refSelf(), nullptr);
                }
            }
            if (!rv) {
                return QoreValue();
            }
            changed = true;
            return rv.release();
        }
        // also objects and code of trusted code, which can hold those of a restricted Program
        case NT_OBJECT:
        case NT_FUNCREF:
        case NT_RUNTIME_CLOSURE:
        default:
            return withhold();
    }
}

QoreHashNode* QoreException::makeExceptionObjectForOrigin(QoreOriginHeldValues& held) const {
    // the locations do not depend on the code running on the thread: only the code that they are in counts
    QoreCallStackLocationView view(QoreCallStackLocationView::TrustedCode);
    ReferenceHolder<QoreHashNode> rv(makeExceptionObjectImpl<false>(0, &view), nullptr);
    // the paths of the host are scrubbed where a catch block gets them scrubbed (see makeExceptionObjectImpl()): a host
    // Program that restricted code calls can use its capability, and its errors can have values of its caller
    const bool scrubs = runtime_no_external_info() && !qore_running_code_is_library();
    // for all values of the exception and of those chained to it together
    QoreOriginBudget budget;
    QoreHostPathScrub scrub(&budget.bytes);
    QoreHashNode* to = *rv;
    const QoreException* from = this;
    while (to) {
        assert(from);
        qore_hash_private* ph = qore_hash_private::get(*to);
        const bool scrub_text = scrubs && from->host_origin;
        auto give = [&budget, &held, &scrub, ph, scrub_text] (const char* key, const QoreValue& v) {
            bool changed = false;
            bool withheld = false;
            // the elements are counted first, so that no value is scrubbed that is not given
            ValueHolder n(qore_without_restricted_code(v, 0, budget, held, withheld, changed), nullptr);
            // nothing is returned for a value that is withheld
            assert(!withheld || !n);
            if (!withheld && !changed) {
                n = v.refSelf();
            }
            if (scrub_text) {
                bool scrubbed = false;
                ValueHolder s(scrub.scrubValue(*n, 0, scrubbed), nullptr);
                if (scrub.clearExhausted()) {
                    n = QoreValue();
                } else if (scrubbed) {
                    n = s.release();
                }
            }
            // releases the value given if memory cannot be allocated
            ph->setKeyValueIntern(key, n.release());
        };
        give("err", from->err);
        give("desc", from->desc);
        give("arg", from->arg);
        QoreValue next = to->getKeyValue("next");
        to = next.getType() == NT_HASH ? next.get<QoreHashNode>() : nullptr;
        from = from->next;
    }
    return rv.release();
}

QoreHashNode* QoreException::makeExceptionObjectForReceiver(const QoreReceiverLocationView& rv, int level) const {
    // the view of the code that receives the exception, not of the code running on the thread (qore#9255)
    QoreCallStackLocationView view(rv);
    QoreCallStackLocationView* vp = view.isRestricted() ? &view : nullptr;
    // and whether it is library code, which gets the text of trusted code unscrubbed, as captured for the receiver
    // (qore#9181)
    return rv.no_external_info ? makeExceptionObjectImpl<true>(level, vp, &rv)
        : makeExceptionObjectImpl<false>(level, vp);
}

//! Gives the location of the exception \a e (as QoreException::getLocation() does) for code with the restricted
//! view \a view, or \c <builtin>:-1 if the view does not see it (qore#9255)
/** The location of an exception raised without one (at \c <builtin>:-1) is that of the first non-\c CT_RETHROW entry
    of its call stack that has one, which the view must see as it sees the location of that entry; any other location
    is in the code that raised the exception (QoreExceptionBase::loc_pids)

    The view of trusted code decides if a text is that of trusted code, so it goes by the Programs alone.  The name of a
    source is the choice of who parses it, so an entry that is passed over because its file is \c <builtin> must be seen
    as well, and so must the code that raised the exception.  \c CT_RETHROW entries are passed over without checking
    whether the view sees them, because a \c rethrow does not raise the error and its own entry stays in the call stack,
    where the view hides its place.
*/
static void qore_exception_location_for_view(const QoreException& e, QoreExceptionLocation& loc,
        QoreCallStackLocationView& view) {
    assert(view.isRestricted());
    bool visible = false;
    if (view.isTrustedCode() && !view.keepLocation(e.loc_pids)) {
        assert(!visible);
    } else if (e.isBuiltin() && e.callStack) {
        bool known = e.frame_pids.size() == e.callStack->size();
        ConstListIterator i(e.callStack);
        while (i.next()) {
            QoreValue v = i.getValue();
            if (v.getType() != NT_HASH) {
                continue;
            }
            const QoreHashNode* h = v.get<const QoreHashNode>();
            if (h->getKeyValue("typecode").getAsBigInt() == CT_RETHROW) {
                continue;
            }
            QoreValue kv = h->getKeyValue("file");
            if (kv.getType() != NT_STRING) {
                continue;
            }
            QoreStringValueHelper str(kv);
            const bool seen = known && view.keepLocation(e.frame_pids[i.index()]);
            if (strcmp(str->c_str(), "<builtin>")) {
                // the entry whose location QoreException::getLocation() takes
                visible = seen;
                break;
            }
            if (!seen && view.isTrustedCode()) {
                break;
            }
        }
    } else {
        visible = view.keepLocation(e.loc_pids);
    }
    if (visible) {
        e.getLocation(loc);
        return;
    }
    QoreExceptionLocation redacted(loc_builtin);
    loc.take(redacted);
}

//! Returns the call stack of an exception for code with the restricted view \a view (qore#9255)
/** Every entry is kept, as in get_thread_call_stack(); the location of an entry is redacted unless the view sees it
    (QoreCallStackLocationView::keepLocation()); an entry whose Programs are not known (\a frame_pids does not match
    the call stack) is redacted (fails closed)
*/
template <bool no_external_info>
static QoreListNode* qore_call_stack_for_view(const QoreListNode& stack,
        const std::vector<QoreRuntimeLocationPids>& frame_pids, QoreCallStackLocationView& view) {
    assert(view.isRestricted());
    bool known = frame_pids.size() == stack.size();
    // the Programs of a frame whose Programs were not recorded: unknown, so its location is redacted (fails closed)
    const QoreRuntimeLocationPids unknown;
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stack.getValueTypeInfo()), nullptr);
    ConstListIterator i(&stack);
    while (i.next()) {
        QoreValue v = i.getValue();
        if (v.getType() != NT_HASH) {
            rv->push(v.refSelf(), nullptr);
            continue;
        }
        const QoreHashNode* h = v.get<const QoreHashNode>();
        const QoreRuntimeLocationPids& pids = known ? frame_pids[i.index()] : unknown;
        if (!view.keepLocation(pids)) {
            // the list owns the hash whatever the outcome of the push
            rv->push(QoreCallStackLocationView::getRedactedHash(*h, view.redactedProgramId(pids)), nullptr);
            continue;
        }
        if constexpr (no_external_info) {
            ReferenceHolder<QoreHashNode> c(h->copy(), nullptr);
            qore_restrict_location_paths(**c);
            rv->push(c.release(), nullptr);
        } else {
            rv->push(h->refSelf(), nullptr);
        }
    }
    return rv.release();
}

// instantiated separately for code restricted from external information, so that the unrestricted case is the code it
// was before (qore#7507)
template <bool no_external_info>
QoreHashNode* QoreException::makeExceptionObjectImpl(int level, QoreCallStackLocationView* view,
        const QoreReceiverLocationView* rv) const {
    QORE_TRACE("makeExceptionObject()");

    // the values scrubbed can hold the last references to objects (see QoreHostPathScrub::release_xsink)
    std::optional<ExceptionSink> release_xsink;
    if constexpr (no_external_info) {
        if (host_origin) {
            release_xsink.emplace();
        }
    }
    // ExceptionInfo initializes no member (debug builds check it in qore_exception_strings::init()), so the hash is
    // made without its initialization, and each member is added without looking it up first, in the order it always
    // had
    ReferenceHolder<QoreHashNode> h(qore_hash_private::newHashDecl(hashdeclExceptionInfo),
        release_xsink ? &*release_xsink : nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);
    auto add = [ph](const char* key, QoreValue value) {
        assert(!ph->findMember(key));
        ph->setKeyValueKnownAbsentIntern(key, value);
    };

    QoreExceptionLocation loc;
    // the location of the exception in code whose locations a restricted view does not see is redacted, as the
    // location of a call stack frame is (qore#9255)
    // the locations of an exception made from a hash are only what the hash says: the view of trusted code, which tells
    // where the runtime recorded an exception, sees none of them
    const bool given = view && view->isTrustedCode() && from_info;
    if (given) {
        loc.set(loc_builtin);
    } else if (view) {
        qore_exception_location_for_view(*this, loc, *view);
    } else {
        getLocation(loc);
    }

    // the type and language strings are shared (see qore_exception_strings)
    add("type", qore_exception_strings::getExceptionType(type == CT_USER));
    if constexpr (no_external_info) {
        add("file", q_restricted_location_path(loc.file));
    } else {
        add("file", new QoreStringNode(loc.file));
    }
    add("line", loc.start_line);
    add("endline", loc.end_line);
    if constexpr (no_external_info) {
        add("source", q_restricted_location_path(loc.source));
    } else {
        add("source", new QoreStringNode(loc.source));
    }
    add("offset", loc.offset);
    add("lang", qore_exception_strings::getLanguage(loc.lang.c_str()));
    // the call stack is shared with the exception, except for code restricted from external information, which is
    // given a copy with the file names of the sources only, and for code with a restricted view, which is given a
    // copy with the locations that it does not see redacted (qore#9255)
    if (view) {
        add("callstack", qore_call_stack_for_view<no_external_info>(*callStack,
            given ? std::vector<QoreRuntimeLocationPids>() : frame_pids, *view));
    } else if constexpr (no_external_info) {
        add("callstack", qore_restrict_call_stack_paths(*callStack));
    } else {
        add("callstack", callStack->refSelf());
    }
    if (view && view->isTrustedCode()) {
        // makeExceptionObjectForOrigin() counts the values before it gives them: a list or hash that a weak reference
        // designates would be copied here, whatever its size.  The members keep their order
        for (const char* key : {"err", "desc", "arg"}) {
            add(key, QoreValue());
        }
    } else if constexpr (no_external_info) {
        // the text of trusted code names the paths of the host by their file names only (qore#9181), unless library
        // code that runs for the restricted code receives it in its own catch blocks, or registered to receive it
        // (rv: the receiver's view, not the converting thread's, also for the paths that are the receiver's own)
        if (host_origin && !(rv ? rv->library : qore_running_code_is_library())) {
            QoreHostPathScrub scrub = rv ? QoreHostPathScrub(*rv) : QoreHostPathScrub();
            auto text = [&scrub](const QoreValue& v) -> QoreValue {
                bool changed = false;
                QoreValue rv = scrub.scrubValue(v, 0, changed);
                return changed ? rv : v.refSelf();
            };
            if (err) {
                add("err", text(err));
            }
            if (desc) {
                add("desc", text(desc));
            }
            if (arg) {
                add("arg", text(arg));
            }
            if (const QoreException* e = scrub.finish()) {
                // the error of a limit is short, and has no chain
                return e->makeExceptionObjectImpl<no_external_info>(level, view);
            }
        } else {
            if (err) {
                add("err", err.refSelf());
            }
            if (desc) {
                add("desc", desc.refSelf());
            }
            if (arg) {
                add("arg", arg.refSelf());
            }
        }
    } else {
        if (err) {
            add("err", err.refSelf());
        }
        if (desc) {
            add("desc", desc.refSelf());
        }
        if (arg) {
            add("arg", arg.refSelf());
        }
    }

    // add chained exceptions with this "chain reaction" call
    if (next) {
         if (level < QORE_MAX_EXCEPTIONS) {
             add("next", next->makeExceptionObjectImpl<no_external_info>(level + 1, view, rv));
         }
    }

    return h.release();
}

QoreHashNode* QoreException::makeExceptionObjectWithoutChain() const {
    // the chain is added only below the maximum level
    return makeExceptionObject(QORE_MAX_EXCEPTIONS);
}

QoreHashNode* QoreException::makeExceptionObjectWithoutChainForReceiver(const QoreReceiverLocationView& rv) const {
    // the chain is added only below the maximum level
    return makeExceptionObjectForReceiver(rv, QORE_MAX_EXCEPTIONS);
}

QoreHashNode *QoreException::makeExceptionObjectAndDelete(ExceptionSink *xsink) {
    QORE_TRACE("makeExceptionObjectAndDelete()");
    QoreHashNode* rv = makeExceptionObject();
    del(xsink);

    return rv;
}

void QoreException::addStackInfo(QoreHashNode* n) {
    //printd(5, "QoreException::addStackInfo() this: %p callStack: %p (r: %d) n: %p (nr: %d)\n", this, callStack, callStack->reference_count(), n, n->reference_count());
    // an entry that a module adds (the frame of code of another language) is in code of no known Program: code with a
    // restricted view does not see its location (fails closed; qore#9255); if the Programs cannot be inserted, the
    // sizes differ, and then no entry's location is seen by such code
    try {
        frame_pids.insert(frame_pids.begin(), QoreCallStackFramePids());
    } catch (std::bad_alloc&) {
    }
    callStack->insert(n, nullptr);
}

const char* QoreException::getType(qore_call_t type) {
    switch (type) {
        case CT_USER:
            return "user";
        case CT_BUILTIN:
            return "builtin";
        case CT_RETHROW:
            return "rethrow";
        case CT_NEWTHREAD:
            return "new-thread";
        default:
            break;
    }
    assert(false);
    return 0;
}

// static function
QoreHashNode* QoreException::getStackHash(const QoreCallStackElement& cse) {
    // the columns are unknown: the values of the hashdecl's initializers
    ReferenceHolder<QoreHashNode> h(qore_new_call_stack_info_hash(-1, -1), nullptr);

    // each other member is added without looking it up first, in the order it always had
    qore_hash_private* ph = qore_hash_private::get(**h);
    auto add = [ph](const char* key, QoreValue value) {
        assert(!ph->findMember(key));
        ph->setKeyValueKnownAbsentIntern(key, value);
    };

    assert(!cse.code.empty());
    add("function", new QoreStringNode(cse.code));
    add("line",     cse.start_line);
    add("endline",  cse.end_line);
    add("file",     new QoreStringNode(cse.label));
    // do not set "source" to NOTHING, as it must have a value according to the CallStackInfo hashdecl
    if (!cse.source.empty()) {
        add("source", new QoreStringNode(cse.source));
    }
    add("offset",   cse.offset);
    // the language and call type strings are shared (see qore_exception_strings)
    add("lang",     qore_exception_strings::getLanguage(cse.lang.c_str()));
    add("typecode", cse.type);
    {
        // any other call type (CT_UNUSED) has no shared string: getType() gives its value, as before
        QoreStringNode* type_str = qore_exception_strings::getCallType(cse.type);
        add("type", type_str ? type_str : new QoreStringNode(getType(cse.type)));
    }

    return h.release();
}

DLLLOCAL ParseExceptionSink::~ParseExceptionSink() {
    if (xsink) {
        qore_program_private::addParseException(getProgram(), xsink);
    }
}

// creates a stack trace node and adds it to all exceptions in this sink
void qore_es_private::addStackInfo(qore_call_t type, const char *class_name, const char *code,
    const QoreProgramLocation& loc) {
    assert(head);
    QoreString str;
    if (class_name) {
        str.sprintf("%s::", class_name);
    }
    str.concat(code);
    QoreHashNode* n = QoreThreadList::getCallStackHash(type, str.c_str(), loc);

    assert(head);
    QoreException* w = head;
    while (w) {
        w->addStackInfo(n);
        w = w->next;
        if (w)
            n->ref();
    }
}
