/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreReferenceBind.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QOREREFERENCEBIND_H
#define _QORE_INTERN_QOREREFERENCEBIND_H

// included after <qore/Qore.h>, which declares QoreValue
#include "qore/intern/LexicalSemanticPolicy.h"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "qore/intern/QoreTypeDeclPin.h"

/*  Binding reference elements outside the lvalue locks of a store (qore#7391)

    A value checked against a type that contains reference<T> binds each reference element whose variable has a wider
    declared type: the referenced lvalue is resolved and locked, its value is checked or converted to T and can be
    written back.  A store checks its value with the lock of its target held, so binding there could lock a second
    lvalue under the first one (two threads that do it in the opposite order deadlock) or the same one again.

    A store whose target's type can bind a reference (QoreTypeInfo::mayBindReference(), a cached byte) and whose
    helper holds an lvalue lock checks its value with a QoreReferenceBindProbe installed: the check records each
    reference that it would bind with the reference type instead of binding it.  If anything was recorded, nothing is
    stored: the helper rolls back the entries created for the store and hands the value and the references to the
    QoreBindRetry of the store, and returns -1 with no exception.  The store site then leaves its helper, which
    releases every lock, and QoreBindRetry::again() binds the references with no lock held and has the store made
    again.  The second check accepts the references bound already without binding them.

    The normal path of a store costs the cached byte of the type: a store site whose helper can be made again enables
    the retry of the helper (LValueHelper::enableBindRetry()), whose QoreBindRetry is allocated only when a store
    records references, and tests LValueHelper::isBindPending() only when its store failed.  A pending store is made
    again out of line: LValueHelper::releaseForBindRetry() takes the retry and releases the helper with its locks, as
    its destructor does, and the retries are made with helpers of their own (qore_store_bind_retry_rounds()).

    The keys and indices of the path of an AST store are evaluated once per store.  The normal path of an AST store
    site is that of a store with no retry: its helper resolves the path as any helper does, and the steps release their
    keys before the store checks its value.  A retry resolves the path again: for a path whose keys are all constants
    or reads of local variables that only the code of their own frame can change, evaluating them again gives the same
    keys with no side effect (qore_lvalue_store_keys_first()).  A store site whose path has any other key expression
    evaluates the keys first into a QoreStorePathKeys that it owns, and resolves the path of the first round and of
    each retry with them (LValueHelper::resolveWithKeys()); which one a store site does is decided when it first runs
    (QoreStorePathMode, one byte of its node).  The helper keeps no key.  The keys of the path of an IR or JIT/AOT
    instruction are evaluated before the store, which resolves the path with them for each round.

    A reference at the root of the path (a variable that holds a reference, or a reference given as the target) is
    resolved again by a retry, as by any other use of the reference.  The keys of the path of a reference are evaluated
    when the reference is made, so its resolution evaluates no key expression; what runs again is the code that the
    resolution of its path runs, such as the write gate of a member, and only when the store is made again: a store
    that records no reference resolves its target once.

    An AST assignment (its helper is made with for_assignment true, which gives the helper a retry with no cost: see
    LValueHelper::assignment_only), whose normal path is that of a store with no retry and the test of a byte after a
    failed store:
        LValueHelper h(exp, xsink, false, true);
        if (!h) {
            return ...;
        }
        if (h.assign(<value>, ...)) {
            if (h.isBindPending()) [[unlikely]] {
                return <cold out-of-line function: qore_store_bind_retry_continue(h, resolve, assign), which resolves
                    the path again with qore_store_resolve_lvalue()>;
            }
            return ...;
        }
        return ...;

    A store site that is not an assignment enables the retry of its helper (LValueHelper::enableBindRetry()), on its
    normal path or, for a container operation, only before its probe (qore_container_store_probe()).

    A store whose target is resolved with no key expression to evaluate (a variable, a member, a reference, or the path
    of an IR or JIT/AOT instruction, whose keys are evaluated already) uses qore_store_with_bind_retry(),
    qore_store_with_bind_retry_lazy() or qore_reference_store_with_bind_retry() (Variable.h), which make the first round
    inline and the retries out of line.

    A merge into an object binds the references of its values before it takes the object's lock
    (qore_object_private::mergeBindReferences()).

    The conversion of a value can run Qore code: a hash that is an element of a container, or a value added to one, is
    converted to a hashdecl, with the default values of the members that it does not give, and an iterator is read for
    a list type (QoreTypeInfo::convertMayRunCode()).  No such code runs while the thread holds the lock of the changes
    through weak references, for which the readers of every container that a weak reference designates wait (qore#9670):
    the code would run with all of them waiting, and could itself wait for one of them.  A store that holds this lock
    makes its check with a QoreConversionProbe, on a reference of its own to the operand, so that the operand stays as
    it is.  Where the code would run, the check ends with nothing run (qore_refuse_conversion_code()), and the store is
    made again: QoreBindRetry keeps the operand, as a copy if a weak reference designates a container in it
    (qore_weak_read_value()), so that nothing changes it any more, and QoreBindRetry::again() converts the whole operand
    as any other conversion does, with no lock held.  The next round stores the converted value.  If the target has
    another type then, the operand is converted again for that type, from the value kept: member initializers run once
    for each hash that is made.  An iterator is read once: after that, the converted value takes the place of the
    operand, also if the iterator was an element of it, and a value that the new type does not take ends the store with
    the ordinary type error.  A list or a hash of the operand that the conversion leaves as it is, is stored itself, not
    its copy, unless the operand was changed after it was copied (qore_weak_restore_containers()): weak references that
    designate it stay valid, as in any other store.  One that the conversion changes is always a new list or hash, also
    where a conversion that runs no code changes it in place.

    The elements are converted in their order, and the first error ends the store: an exception of a member initializer,
    of an iterator or of the bind of a reference, or a type error, whichever comes first.  Nothing is stored then, also
    by an operation that adds several values.  An exception is += of a hash, or of the members of an object, to a hash:
    a member that the type refuses before any code is needed is left to the operation, which stores the others and
    raises the error, as with a store that needs no conversion.  A member that is refused after its code has run ends
    the store.

    A conversion that would run code with that lock held and with no store to make again fails closed with
    CONVERSION-ERROR.

    With an lvalue lock alone (that of a variable or of an object), a value that holds an iterator that the type
    converts to a list (QoreTypeInfo::storeReadsIterator()) is converted in the same way, as the methods of the iterator
    can read the target of the store, or wait for a thread that waits for it (qore#9672).  The initializers of a value
    without such an iterator run as before.  The test costs a store the cached byte of the type that is tested for
    references, and a test of its value only if the type has a list<T> type.

    += of an object to a hash that is changed with a lock held (that of the object that holds the hash, qore#9672, or
    that of the changes through weak references, qore#9641) uses the same retry: no lock of another object is taken
    with it held, so the store is made again with a copy of the object's members, made with no lock held
    (QoreBindRetry::setOperandCopy()).

    A store that is put off while the lock of the changes through weak references is held evaluates nothing of its path
    again when it is made again (qore#9641): the values that its path read with accessors and read gates are kept for
    the next rounds (LValueHelper::keepGateValues()), and the value of a static variable with accessors is written back
    only by the round that makes the store.  The helper keeps one value of a static variable: the accessors of a path
    that reads two such values (through a reference in the first one) are called again.

    A store made with a helper that has no QoreBindRetry and that records a reference fails closed: it raises
    REFERENCE-BIND-ERROR and leaves its target unchanged.
*/

class QoreHashNode;
class QoreMemberInfo;
class QoreVarInfo;
class QoreObject;
class ReferenceNode;
class QoreTypeInfo;
class ExceptionSink;
class LValueHelper;
class QoreBindRetry;
enum class AssignmentMode : unsigned char;
enum q_lvalue_vts_e : unsigned char;

//! A reference element and the type that a bind applies to its lvalue (qore#7391)
struct QoreReferenceBindPair {
    //! the reference; the owner of the pair holds a reference to it
    ReferenceNode* ref;
    //! the type of the reference type that the check accepted the reference as (T of reference<T>)
    const QoreTypeInfo* type;
    //! the lexical semantic policy of the check that found the reference
    LexicalSemanticPolicy policy;
    //! true if the check used the lexical policy, false for the default policy
    bool lexical;
};

//! A list of reference elements, each held with a reference of the list (qore#7391)
class QoreReferenceBindPairList {
public:
    DLLLOCAL QoreReferenceBindPairList() = default;

    //! releases the references left; release() releases them with an exception sink on the normal paths
    DLLLOCAL ~QoreReferenceBindPairList();

    QoreReferenceBindPairList(const QoreReferenceBindPairList&) = delete;
    QoreReferenceBindPairList& operator=(const QoreReferenceBindPairList&) = delete;

    //! adds the reference and the type, taking a reference to \a r
    DLLLOCAL void add(ReferenceNode* r, const QoreTypeInfo* ti, LexicalSemanticPolicy policy, bool lexical);

    //! returns true if the list has the reference with the type
    DLLLOCAL bool contains(const ReferenceNode* r, const QoreTypeInfo* ti) const;

    //! moves the pairs of this list to the end of \a other
    DLLLOCAL void moveTo(QoreReferenceBindPairList& other);

    //! releases the references of the list and empties it; called with no lvalue lock held
    DLLLOCAL void release(ExceptionSink* xsink);

    //! hands the references of the list to \a lvh, which releases them after its locks, and empties the list
    DLLLOCAL void releaseWith(LValueHelper& lvh);

    DLLLOCAL bool empty() const {
        return pairs.empty();
    }

    DLLLOCAL size_t size() const {
        return pairs.size();
    }

    DLLLOCAL const QoreReferenceBindPair& operator[](size_t i) const {
        return pairs[i];
    }

private:
    std::vector<QoreReferenceBindPair> pairs;
};

// defined in QoreTypeInfo.h
enum q_lvalue_vts_e : unsigned char;

//! The conversion of the operand of a store that is made with no lock held (qore#9670)
struct QoreStoreConversion {
    //! what is converted
    enum class Kind : unsigned char {
        //! the value of an assignment, for the type of the lvalue
        Assign,
        //! a value added to a list, for its element type
        Element,
        //! the elements of a list added to a list, or another value added in place of them, for the element type
        ListMerge,
        //! the values of a hash added to a hash, for its value type
        HashMerge,
        //! the values of a hash added to a hash of a hashdecl, for the types of its members
        HashDeclMerge,
    };

    Kind kind = Kind::Assign;
    //! the type (of the hashdecl for Kind::HashDeclMerge)
    const QoreTypeInfo* type = nullptr;
    //! keeps the declarations that \a type names
    QoreTypeDeclPin type_pin;
    //! the hashdecl whose member is assigned, for the text of an exception, or nullptr
    const TypedHashDecl* context = nullptr;
    //! keeps \a context
    QoreTypeDeclPin context_pin;
    //! the description of the assignment, or the name of the hash key
    std::string desc;
    //! where the type of an assignment comes from, for the text of an exception
    q_lvalue_vts_e type_source {};
    //! the lexical semantic policy, if \a lexical is set
    LexicalSemanticPolicy policy;
    bool lexical = false;
    //! true for an assignment by native code (LValueHelper::assignNative())
    bool native = false;
};

//! A value that the path of a store read with an accessor or a read gate (QoreBindRetry::addGateValue(), qore#9641)
/** The references that it holds are released by QoreBindRetry::release(), with no lock held
*/
struct QoreBindRetryGate {
    //! the object that has the member, held with a reference, or nullptr for a static variable
    QoreObject* object;
    //! the static variable with accessors, or nullptr
    const QoreVarInfo* var;
    //! the declaration of the member; nullptr for a member read with the read gate of the class
    const QoreMemberInfo* info;
    //! the name of the member
    std::string member;
    //! the value read, held with a reference
    QoreValue value;
};

//! The state of a store whose check recorded reference elements to bind (qore#7391)
/** Allocated by the first round that records references (QoreBindRetry::setPending())
*/
struct QoreBindRetryState {
    //! the exception sink of the store
    ExceptionSink* xsink;
    //! the references that the last round recorded, which are bound before the store is made again
    QoreReferenceBindPairList pending;
    //! the references bound by the earlier rounds, which the check accepts without binding them again
    QoreReferenceBindPairList bound;
    //! the exception that the check raised after it recorded references, reported after they have been bound
    ExceptionSink error;
    //! the value of the last round, if has_value is set
    QoreValue value;
    //! the type of the target for which the last round left the store unmade, or nullptr if none is known
    //! (getTargetType(), qore#9672)
    const QoreTypeInfo* target_type = nullptr;
    //! the number of rounds that bound references
    unsigned rounds = 0;
    //! true if value holds the value of the last round
    bool has_value = false;
    //! true if the last round recorded references
    bool is_pending = false;
    //! the object operand of += on a hash whose members are copied before the store is made again, or nullptr; held
    //! with a reference until the store has ended (see QoreBindRetry::setOperandCopy(), qore#9641)
    QoreObject* copy_object = nullptr;
    //! the copy of the members of \a copy_object, made by the round after the one that recorded it, or nullptr
    QoreHashNode* copy_members = nullptr;
    //! the values that the path of a store through a weak reference read with accessors and read gates, in the order
    //! of the path: the next round takes them, so that the code that reads them runs once (qore#9641)
    std::vector<QoreBindRetryGate> gates;
    //! the number of values of \a gates that the current round has taken
    size_t next_gate = 0;
    //! values of \a gates that a later round did not take, as its path went elsewhere: released with the state
    std::vector<QoreBindRetryGate> old_gates;
    //! the conversion of the operand, valid if conversion_pending or has_conversion is set (qore#9670)
    QoreStoreConversion conversion;
    //! the operand before its conversion, held with a reference, which nothing changes
    QoreValue operand;
    //! the value that operand is a copy of, if it was copied, held with a reference
    QoreValue original;
    //! the copies of designated lists and hashes in operand, which holds them (QoreWeakCopyHolders)
    std::vector<AbstractQoreNode*> designated_copies;
    //! the operand converted, if has_conversion is set, held with a reference
    QoreValue converted;
    //! true if the operand has to be converted before the store is made again
    bool conversion_pending = false;
    //! true if the operand has been converted
    bool has_conversion = false;
    //! true if the conversion read an iterator: the operand is not converted again
    bool iterator_read = false;
    //! true if the conversion was made from copy_members, false if it was made from the operand of the store
    bool converts_members = false;

    DLLLOCAL explicit QoreBindRetryState(ExceptionSink* xsink) : xsink(xsink) {
    }
};

//! The retry of a store whose check recorded references to bind (qore#7391)
/** A null pointer until a round of the store records references: constructing it and testing it costs nothing more
    on the normal path.  Created by a store site that makes each round in a loop before the LValueHelper of the store,
    which it is given to, or allocated by a helper whose store site has a retry when its store records references
    (LValueHelper::enableBindRetry(), or the helper of an assignment); again() is called after the helper has been
    destroyed or released, with no lvalue lock held.
*/
class QoreBindRetry {
public:
    //! the number of rounds after which a store whose check keeps recording references fails
    static constexpr unsigned MaxRounds = 16;

    DLLLOCAL QoreBindRetry() = default;

    DLLLOCAL ~QoreBindRetry() {
        if (state) [[unlikely]] {
            release();
        }
    }

    QoreBindRetry(const QoreBindRetry&) = delete;
    QoreBindRetry& operator=(const QoreBindRetry&) = delete;

    //! returns true if the store has to be made again; binds the references recorded with no lvalue lock held
    /** Called after the helper of the store has been destroyed.  Returns false if the store did not record a
        reference (it succeeded or failed, and the caller reports that), or if a bind raised an exception, or if the
        check raised an exception after it recorded a reference: the exception is in the exception sink of the store
        then.
    */
    DLLLOCAL bool again() {
        return state ? againIntern() : false;
    }

    //! returns true if the last round recorded references and has to be made again (see again())
    /** For a store site whose operation can fail with no exception for this reason only, such as += through a
        default value
    */
    DLLLOCAL bool isPending() const {
        return state && state->is_pending;
    }

    //! returns true if the value of the last round is kept for the store (see takeValue())
    DLLLOCAL bool hasValue() const {
        return state && state->has_value;
    }

    //! returns the value of the last round, which the caller owns
    DLLLOCAL QoreValue takeValue();

    //! returns true if a reference recorded by an earlier round of this store was bound to \a ti
    DLLLOCAL bool isBound(const ReferenceNode* r, const QoreTypeInfo* ti) const {
        return state && state->bound.contains(r, ti);
    }

    //! records that the store has to be made again (LValueHelper)
    /** @param value the value of the store, which the retry takes; a value of an earlier round that the store site did
        not take is handed to \a lvh, which releases it after its locks
        @param pairs the references to bind, which the retry takes
        @param error the exception that the check raised after it recorded the references, which the retry takes
        @param ti the type of the target of an assignment, or nullptr for an operation on a container
        @param lvh the helper of the store, which holds an lvalue lock
    */
    DLLLOCAL void setPending(QoreValue& value, QoreReferenceBindPairList& pairs, ExceptionSink& error,
            const QoreTypeInfo* ti, LValueHelper& lvh);

    //! returns the type of the target for which the last round left the store unmade, or nullptr if none is known
    /** The first value of a new container of a union selects the alternative of the union.  The value that the retry
        keeps can be converted already, so it could select another one: the next round takes the one with elements of
        this type again, if the union has one.  It is the type of the last step of the path only, not of the
        containers on the way to it (see LValueHelper::selectUnionContainer(); qore#9672)

        Known limit: if the iterator that is read replaces the target's container with one of another alternative of
        the union, the value has been converted for the old one, and the store can be refused with RUNTIME-TYPE-ERROR;
        nothing is stored then, and no lock is held.
    */
    DLLLOCAL const QoreTypeInfo* getTargetType() const {
        return state ? state->target_type : nullptr;
    }

    //! records that the store has to be made again with a copy of the members of its operand \a o (qore#9641)
    /** For += of an object to a hash that is changed with a lock held (see LValueHelper::holdsAnyLock()): no lock of
        another object is taken with it held, so the members are copied by again(), with no lock held, and the next
        rounds add the copy (getOperandCopy()), with the values converted if they are (see setConversion())

        @param o the operand, which the retry references
        @param xsink the exception sink of the store
    */
    DLLLOCAL void setOperandCopy(QoreObject* o, ExceptionSink* xsink);

    //! returns the copy of the members of the operand (see setOperandCopy()), or nullptr if there is none
    /** The retry keeps it, and the operand, until the store has ended
    */
    DLLLOCAL QoreHashNode* getOperandCopy() const {
        return state ? state->copy_members : nullptr;
    }

    //! returns the operand whose members were copied; called only if getOperandCopy() returns a copy
    DLLLOCAL QoreObject* getCopiedOperand() const {
        assert(state && state->copy_members);
        return state->copy_object;
    }

    //! records that the store has to be made again with its operand converted with no lock held (qore#9670)
    /** @param operand the operand, which the retry takes; for a round after a conversion, the value of
        getConversionSource()
        @param kind what is converted
        @param type the type; see QoreStoreConversion
        @param context the hashdecl whose member is assigned, or nullptr
        @param desc the description of the assignment, or an empty string; a copy, as the name of a key can be released
        before this call
        @param policy the lexical semantic policy, or nullptr
        @param native true for an assignment by native code
        @param lvh the helper of the store, which holds a lock

        @return 0, or -1 if the operand could not be copied (an exception was raised)
    */
    DLLLOCAL int setConversion(QoreValue& operand, QoreStoreConversion::Kind kind, const QoreTypeInfo* type,
            const TypedHashDecl* context, std::string&& desc, q_lvalue_vts_e type_source,
            const LexicalSemanticPolicy* policy, bool native,
            LValueHelper& lvh);

    //! drops the conversion if it was made from another value than the round takes now
    /** += of an object adds its members to a hash, and the object, or what it gives as an iterator, to a list: what was
        converted for one of them is not used for the other if the target was changed meanwhile.  An iterator is read
        again only if the target is changed back.

        @param operand the operand of the round: the object, or the copy of its members (getOperandCopy())
        @param is_hash true if the target is a hash
        @param lvh the helper of the store, which releases the values
    */
    DLLLOCAL void checkConversionSource(const QoreValue& operand, bool is_hash, LValueHelper& lvh);

    //! returns true if the last round has to be made again with its operand converted (see setConversion())
    DLLLOCAL bool isConversionPending() const {
        return state && state->is_pending && state->conversion_pending;
    }

    //! forgets the rounds of the store, which starts again with another value; called with no lvalue lock held
    DLLLOCAL void restart() {
        if (state) {
            release();
        }
    }

    //! returns true if the operand has been converted with no lock held
    DLLLOCAL bool hasConversion() const {
        return state && state->has_conversion;
    }

    //! returns true if the operand has been converted for \a type as \a kind
    DLLLOCAL bool isConvertedFor(QoreStoreConversion::Kind kind, const QoreTypeInfo* type) const {
        return hasConversion() && state->conversion.kind == kind && state->conversion.type == type;
    }

    //! returns the converted operand, which the retry holds; called only if hasConversion() returns true
    DLLLOCAL QoreValue getConverted() const {
        assert(hasConversion());
        return state->converted;
    }

    //! returns the value that was converted: the operand, or the copy of it that was made before the conversion
    DLLLOCAL QoreValue getOperand() const {
        assert(hasConversion());
        return state->operand;
    }

    //! returns the value to check for another type than that of the conversion, which the retry holds
    /** The operand, or the converted value if the conversion read an iterator
    */
    DLLLOCAL QoreValue getConversionSource() const {
        assert(hasConversion());
        return state->iterator_read ? state->converted : state->operand;
    }

    //! starts to record the values that the path of the current round read, before the store is made again
    /** @return the number of values that the round took from the last ones, which are kept: addGateValue() is called
        for the values after them.  Values that the round did not take are not used again.
    */
    DLLLOCAL size_t startGateValues(ExceptionSink* xsink);

    //! adds a value that the path read with an accessor or a read gate, for the next rounds (see startGateValues())
    /** @param o the object that has the member, or nullptr for a static variable
        @param var the static variable, or nullptr
        @param member the name of the member, or nullptr for a static variable
        @param info the declaration of the member, nullptr for a read gate
        @param value the value read; the retry takes references of its own
    */
    DLLLOCAL void addGateValue(QoreObject* o, const QoreVarInfo* var, const char* member, const QoreMemberInfo* info,
            const QoreValue& value);

    //! returns true and gives the value that the last round read at this place of its path, if it read one
    /** The values are taken in the order of the path, so that a member that the path reads twice is read twice

        @param o the object that has the member, or nullptr for a static variable
        @param var the static variable, or nullptr
        @param member the name of the member, or nullptr for a static variable
        @param info the declaration of the member, nullptr for a read gate
        @param value set to the value, which the caller owns
    */
    DLLLOCAL bool takeGateValue(const QoreObject* o, const QoreVarInfo* var, const char* member,
            const QoreMemberInfo* info, QoreValue& value);

    //! takes the state of \a other, which has none afterwards; this retry must have none
    DLLLOCAL void takeFrom(QoreBindRetry& other) {
        assert(!state);
        state = other.state;
        other.state = nullptr;
    }

private:
    //! the state of a store that recorded references, allocated when needed
    QoreBindRetryState* state = nullptr;

    //! binds the references recorded and returns true if the store has to be made again
    DLLLOCAL bool againIntern();

    //! converts the operand (see setConversion()); returns -1 with an exception raised if it cannot be converted
    DLLLOCAL int convertOperand();

    //! takes the value of the store for the next round (setPending())
    DLLLOCAL void keepValue(QoreValue& value, LValueHelper& lvh);

    //! releases the value and the references held
    DLLLOCAL void release();
};

//! The probe of the type check of a store that holds an lvalue lock (qore#7391)
/** While installed, QTS_COMPLEXREF in QoreTypeSpec::acceptInputImpl() records the references that it would bind
    instead of binding them.  The probe is installed for the current thread and restores the probe that it replaced
    when it is destroyed.
*/
class QoreReferenceBindProbe {
public:
    //! installs the probe; \a retry gives the references that were bound already, if any
    /** @param verify true for the probe of a container operation whose values were checked before it (see
        qore_container_store_probe()): a reference that needs a bind and was not bound already is refused, and the
        check of the operation raises REFERENCE-BIND-ERROR before the operation stores the value
    */
    DLLLOCAL explicit QoreReferenceBindProbe(const QoreBindRetry* retry, bool verify = false);

    //! installs the probe; \a bound gives the references that were bound already, if any (qore#7391)
    /** For a store that binds the references of its values before it takes its lock, such as a merge into an object

        @param locked true if the thread holds an lvalue lock while the probe is installed
    */
    DLLLOCAL QoreReferenceBindProbe(const QoreBindRetry* retry, const QoreReferenceBindPairList* bound, bool locked);

    //! for a conversion made with no lock held: a reference is bound where it is found, and recorded as well
    struct BindNow {};

    //! installs the probe for the conversion of an operand (QoreBindRetry::convertOperand(), qore#9670)
    /** @param bound the references that were bound already
    */
    DLLLOCAL QoreReferenceBindProbe(const QoreReferenceBindPairList& bound, BindNow);

    //! uninstalls the probe if it is still installed; the pairs left are released with no exception sink
    DLLLOCAL ~QoreReferenceBindProbe();

    QoreReferenceBindProbe(const QoreReferenceBindProbe&) = delete;
    QoreReferenceBindProbe& operator=(const QoreReferenceBindProbe&) = delete;

    //! uninstalls the probe; the pairs that it recorded are kept
    DLLLOCAL void uninstall();

    //! records that the check accepted \a r for the reference type of \a ti; accepted with no record if bound already
    /** @return false if the reference needs a bind and the probe verifies (no record is made), true if not
    */
    DLLLOCAL bool record(ReferenceNode* r, const QoreTypeInfo* ti, LexicalSemanticPolicy policy, bool lexical);

    //! returns true if a reference was recorded
    DLLLOCAL bool recorded() const {
        return !pairs.empty();
    }

    //! returns true if the thread holds an lvalue lock while the probe is installed
    DLLLOCAL bool isLocked() const {
        return locked;
    }

    //! returns true if a reference that is recorded is bound at once
    DLLLOCAL bool bindsNow() const {
        return bind_now;
    }

    //! the references recorded, which have to be bound before the store can be made
    QoreReferenceBindPairList pairs;

private:
    //! the retry of the store, which holds the references bound already, or nullptr
    const QoreBindRetry* retry;
    //! the references bound already by a store that binds them before it takes its lock, or nullptr
    const QoreReferenceBindPairList* bound = nullptr;
    //! the probe that this one replaced
    QoreReferenceBindProbe* prev;
    //! true while the probe is installed
    bool installed = true;
    //! true if a reference that needs a bind is refused instead of recorded
    bool verify = false;
    //! true if the thread holds an lvalue lock while the probe is installed
    bool locked = true;
    //! true if a reference that is recorded is bound at once
    bool bind_now = false;
};

//! the probe installed for the current thread, or nullptr
DLLLOCAL extern thread_local constinit QoreReferenceBindProbe* qore_reference_bind_probe;

//! Uninstalls the probe of the current thread for a check that binds inline, and installs it again (qore#7391)
/** For a check made with no lvalue lock held in code that runs while a probe is installed, such as the write-back of
    a bind
*/
class QoreReferenceBindProbeSuspend {
public:
    DLLLOCAL QoreReferenceBindProbeSuspend() : prev(qore_reference_bind_probe) {
        qore_reference_bind_probe = nullptr;
    }

    DLLLOCAL ~QoreReferenceBindProbeSuspend() {
        qore_reference_bind_probe = prev;
    }

    QoreReferenceBindProbeSuspend(const QoreReferenceBindProbeSuspend&) = delete;
    QoreReferenceBindProbeSuspend& operator=(const QoreReferenceBindProbeSuspend&) = delete;

private:
    QoreReferenceBindProbe* prev;
};

//! The probe of a conversion for the code that it runs (qore#9670)
/** Installed for the current thread by a store: while the store checks its value with a lock held, the probe is told
    that the conversion needs code, which does not run then; while the operand is converted with no lock held, it is
    told that an iterator was read.
*/
class QoreConversionProbe {
public:
    //! installs the probe
    /** @param refuses true if a conversion that needs code ends with nothing run: the check of a store
    */
    DLLLOCAL explicit QoreConversionProbe(bool refuses);

    DLLLOCAL ~QoreConversionProbe();

    QoreConversionProbe(const QoreConversionProbe&) = delete;
    QoreConversionProbe& operator=(const QoreConversionProbe&) = delete;

    DLLLOCAL void noteNeedsCode() {
        needs_code = true;
    }

    DLLLOCAL void noteIteratorRead() {
        iterator_read = true;
    }

    //! returns true if the conversion ended where it would have run code; its result is not used then
    DLLLOCAL bool needsCode() const {
        return needs_code;
    }

    //! returns true if the conversion read an iterator
    DLLLOCAL bool iteratorRead() const {
        return iterator_read;
    }

    //! returns true if a conversion that needs code ends with nothing run
    DLLLOCAL bool refusesCode() const {
        return refuses;
    }

private:
    QoreConversionProbe* prev;
    const bool refuses;
    bool needs_code = false;
    bool iterator_read = false;
};

//! the conversion probe installed for the current thread, or nullptr
DLLLOCAL extern thread_local constinit QoreConversionProbe* qore_conversion_probe;

//! returns true if a conversion of the current thread must run no Qore code (see qore_refuse_conversion_code())
/** The thread holds the lock of the changes through weak references, or a store checks its value with a probe
*/
DLLLOCAL inline bool qore_conversion_code_refused() {
    return qore_weak_lock_depth || (qore_conversion_probe && qore_conversion_probe->refusesCode());
}

//! Uninstalls the probes of a conversion while it runs code, whose conversions are its own (qore#9670)
/** The probe for references is left if the thread holds an lvalue lock: the code binds none with it held
*/
class QoreConversionCodeScope {
public:
    //! with \a active false, the scope changes nothing
    /** A flag, not a std::optional around the scope: an optimizing compiler can test a member of an optional that holds
        nothing before the flag of the optional, which has no effect, but which valgrind reports at each call
    */
    DLLLOCAL explicit QoreConversionCodeScope(bool active = true) : prev(active ? qore_conversion_probe : nullptr) {
        if (prev) [[unlikely]] {
            suspend();
        }
    }

    DLLLOCAL ~QoreConversionCodeScope() {
        if (prev) [[unlikely]] {
            restore();
        }
    }

    QoreConversionCodeScope(const QoreConversionCodeScope&) = delete;
    QoreConversionCodeScope& operator=(const QoreConversionCodeScope&) = delete;

private:
    QoreConversionProbe* prev;
    QoreReferenceBindProbe* prev_bind = nullptr;

    DLLLOCAL void suspend();
    DLLLOCAL void restore();
};

//! Ends a conversion that would run Qore code where it must not (see qore_conversion_code_refused())
/** Tells the probe of the store, if there is one, which makes the conversion again with no lock held; the exception
    raised is dropped then.  Without one, the exception stays (qore#9670).

    @param xsink the exception sink of the conversion, or nullptr

    @return -1
*/
DLLLOCAL QORE_INTERN_COLD int qore_refuse_conversion_code(ExceptionSink* xsink);

//! A bind of a reference in progress in the current thread (qore#7391)
/** A reference that an outer bind of the same thread is binding to the same type is accepted without binding it again,
    so that a cycle of references (a variable that holds a reference to another one that holds a reference to the
    first one) ends.
*/
class QoreReferenceBindFrame {
public:
    DLLLOCAL QoreReferenceBindFrame(const ReferenceNode* r, const QoreTypeInfo* ti);

    DLLLOCAL ~QoreReferenceBindFrame();

    QoreReferenceBindFrame(const QoreReferenceBindFrame&) = delete;
    QoreReferenceBindFrame& operator=(const QoreReferenceBindFrame&) = delete;

    //! returns true if a bind of the current thread is binding \a r to \a ti
    DLLLOCAL static bool active(const ReferenceNode* r, const QoreTypeInfo* ti);

private:
    const ReferenceNode* r;
    const QoreTypeInfo* ti;
    QoreReferenceBindFrame* prev;
};

//! returns true if += of \a operand to the list or the hash \a container can bind a reference element (qore#7391)
//! or read an iterator (qore#9672)
/** For an operation that stores values into the container that its lvalue holds (push, unshift, splice, +=) with the
    lock of the lvalue held: its element type, its value type or the member types of its hashdecl can bind a
    reference, or make a list of an iterator that \a operand is or holds
*/
DLLLOCAL bool qore_container_store_needs_probe(const QoreValue& container, const QoreValue& operand);

//! returns a copy of the members of \a o that += adds to a hash, made with the object's lock alone (qore#9641)
/** Called with no lvalue lock held; returns nullptr if an exception was raised
*/
DLLLOCAL QoreHashNode* qore_copy_operand_members(const QoreObject& o, ExceptionSink* xsink);

//! returns true if push or unshift of \a operand into the lvalue of \a lvh, which has no value, can bind a reference
//! (qore#7391) or read an iterator (qore#9672)
/** The operation assigns the lvalue a new list of the element type of its list type first: true if that type can
    bind a reference.  Out of line, for an lvalue with no value; the caller tests a list's own element type inline
    (qore_list_private::elementStoreNeedsProbe()).
*/
DLLLOCAL bool qore_list_push_nothing_needs_probe(const LValueHelper& lvh, const QoreValue& operand);

//! Checks the values that an operation stores into the container that \a lvh holds before it changes it (qore#7391)
/** For a container for which qore_container_store_needs_probe() returns true, or an lvalue with no value whose type can
    bind a reference, before the operation stores the container that it makes for it.  The values are checked as the
    operation checks them, on references of their own, with a probe installed; the members of an object operand of +=
    on a hash are copied under the object's read lock first.  If the probe records references, nothing is changed and
    the store is made again after they have been bound (LValueHelper::deferBinds()).  Otherwise a probe that verifies
    is left installed in \a probe for the operation itself: its check finds only references that need no bind or that
    were bound already, and a reference that needs a bind anyway (the values changed meanwhile) is refused by the
    check of the operation, as a value of the wrong type is, before the operation stores it.  An exception that the
    check raises here is dropped: the operation raises it again.

    If the check would run Qore code while the lock of the changes through weak references is held, or read an iterator
    while an lvalue lock is held, the operand is converted with no lock held first, and the store is made again with the
    converted operand (qore#9670, qore#9672).

    @param lvh the helper of the operation, which holds the lvalue lock
    @param operand the value that the operation stores; replaced by the converted operand, which the retry or the helper
    holds, if there is one: the operation stores the value that this argument has afterwards
    @param merge true if the operation stores the elements of a list operand (into a list) or the members of a hash
    or an object operand (into a hash), false if it stores \a operand itself
    @param policy the lexical semantic policy of the operation, if any
    @param probe the probe, installed here if the operation is checked with it; the caller resets it after the
    operation

    @return -1 if the operation must not be made: the store is made again; 0 if not
*/
DLLLOCAL int qore_container_store_probe(LValueHelper& lvh, QoreValue& operand, bool merge,
        const LexicalSemanticPolicy* policy, std::optional<QoreReferenceBindProbe>& probe);

//! Binds a reference to the reference type of \a pair.type with no lvalue lock held (lib/QoreTypeInfo.cpp)
/** The bind of QTS_COMPLEXREF in QoreTypeSpec::acceptInputImpl(): the value of the referenced lvalue is checked or
    converted to the type and written back if it was converted (qore#7391)
*/
DLLLOCAL void qore_reference_bind_pair(const QoreReferenceBindPair& pair, ExceptionSink* xsink);

#ifdef DEBUG
//! called by the bind of a reference element before it resolves the referenced lvalue (qore#7391)
/** Called with the number of lvalue write locks that the thread holds (qore_lvalue_write_locks_held), which is 0 for
    a bind made outside the locks of the store; returns true if the bind must fail with DBG-REFERENCE-BIND-HELD.  Set
    by dbg_reference_bind_rendezvous() (lib/ql_debug.cpp).
*/
typedef bool (*qore_dbg_reference_bind_hook_t)(int held);
DLLLOCAL extern std::atomic<qore_dbg_reference_bind_hook_t> qore_dbg_reference_bind_hook;

//! true if a bind made with an lvalue write lock held raises DBG-REFERENCE-BIND-HELD instead of aborting (qore#7391)
/** Set by dbg_reference_bind_strict() (lib/ql_debug.cpp): a test arms it so that a store path that still binds under
    a lock fails the test with an exception; otherwise such a bind fails an assertion
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_reference_bind_strict;
#endif

#endif
