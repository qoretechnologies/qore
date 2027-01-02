/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_list_private.h

    Qore Programming Language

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

#ifndef _QORE_QORELISTPRIVATE_H
#define _QORE_QORELISTPRIVATE_H

#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "qore/intern/QoreSharedCopies.h"
#include "qore/intern/qore_container_free.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreAllocFailure.h"

typedef ReferenceHolder<QoreListNode> safe_qorelist_t;

#ifdef DEBUG
//! the number of lists that exist in the process (debug builds only: dbg_live_list_count(); qore#7466)
DLLLOCAL extern std::atomic<int64> qore_dbg_live_lists;
//! the number of empty lists that threads keep for reuse as implicit or call argument lists (debug builds only;
//! dbg_live_list_count() does not count them: their number changes with the calls that a thread makes, qore#8056)
DLLLOCAL extern std::atomic<int64> qore_dbg_spare_lists;
#endif

#define LIST_PAD   15

//! Takes the value of a holder for a conversion and gives the value back to the holder when it goes out of scope
/** The conversion of a value for a typed list (QoreTypeInfo::acceptAssignment()) takes the value by reference and
    can replace it; it can also fail with std::bad_alloc (the allocation of a converted string, for example).  The
    holder gets the value back also then, so that it releases it, and the value is not lost (qore#8071)
*/
class QoreListConvertedValueHelper {
public:
    DLLLOCAL explicit QoreListConvertedValueHelper(ValueHolder& holder) : holder(holder), v(holder.release()) {
    }

    DLLLOCAL ~QoreListConvertedValueHelper() {
        // the holder is empty: its assignment releases nothing and cannot fail
        holder = v;
    }

    QoreListConvertedValueHelper(const QoreListConvertedValueHelper&) = delete;
    QoreListConvertedValueHelper& operator=(const QoreListConvertedValueHelper&) = delete;

    //! returns the value, which the conversion can replace
    DLLLOCAL QoreValue& operator*() {
        return v;
    }

private:
    ValueHolder& holder;
    QoreValue v;
};

struct qore_list_private {
    QoreValue* entry = nullptr;
    size_t length = 0;
    size_t allocated = 0;
    unsigned obj_count = 0;
    //! set when a weak reference is made to the list (or a copy-on-write copy of such a list): it needs a scan
    //! whatever it holds (needsScan()), so that the counts of its holders do not change with the values stored in it
    //! through a weak reference, as the holders off the path of such a write are not known (qore#7318); never cleared
    std::atomic<bool> weak_pinned{false};
    //! set on a pinned list that a registered object or a variable that a closure of a registered graph captured holds
    //! (or held): a write through a weak reference to it applies the rule of its owner, which the write does not
    //! resolve (see LValueHelper::lockWeakList(), qore#8936); never cleared
    std::atomic<bool> weak_registered{false};
    //! set when a process-wide registration or a publication reaches the list, or a weak reference to it is taken
    //! through one (see qore_container_mark_registered()): code that a sandbox governs cannot change it through a weak
    //! reference, which no check of the registered values sees (qore#6948); never cleared; unlike weak_registered,
    //! also set on a list that no weak reference pinned, and a change through a weak reference is made in place, with
    //! the lock of these changes held; in the padding before weak_commits
    std::atomic<bool> registry_reached{false};
    //! set when a public member of an object with the rule of lent objects reaches the list through a weak reference
    //! (see qore_container_mark_lent()): code that a sandbox governs cannot change it through a weak reference, which
    //! no check of the object sees (qore#9701); never cleared; unlike a list with weak_registered, it is changed in
    //! place with the lock of the changes through weak references held; in the padding before weak_commits
    std::atomic<bool> lent_reached{false};
    //! the number of the commits of changes made to the list through weak references while it is part of a registered
    //! graph (LValueHelper::commitWeakRegistered(), qore#8936), modulo 2^16: a commit that waited with the lvalue's lock
    //! released tells by it that another one was made meanwhile; in the padding before weak_holders
    std::atomic<uint16_t> weak_commits{0};
    //! the number of weak references (:=) that designate the list: raised and released by the weak reference nodes
    //! only (not by the weak references of the collector and of serialization, see weakRefs); a share of a list that
    //! has them gives the new holder a copy (qore#7342); a container that only holds such a list is shared (David)
    //! (raised also by the hold of a weak assignment from a variable, QoreWeakSourceHold, while it makes its weak
    //! reference)
    //! the marks of the designation of the list through a variable (QoreWeakSourceWord) are in the top bits; they are
    //! set only while the count is not zero and cleared with the release of the last one, so that the value is zero
    //! exactly when the count is, but for the mark of a pinned container (QoreWeakSourceWord::Pinned), which the inline
    //! test of JIT and AOT code leaves out (qore#9615, qore#9670)
    std::atomic<unsigned> weak_holders{0};
    //! the type of the container; holds a reference to a mortal derived type (issue #6419)
    QoreTypeRefSlot complexTypeInfo;
    QoreContainerWeakRefs weakRefs;
    //! the number of weak references that exist and designate the list, without the counts that weak assignments hold
    //! before they have decided or made theirs (QoreWeakSourceHold), which weak_holders has too (qore#9670)
    /** Raised after weak_holders and released before it, so that it is never more than that.  The answer lasts only for
        a thread that holds a count in weak_holders (qore_weak_source_hold_counted())
    */
    std::atomic<unsigned> weak_designations{0};
#ifndef NDEBUG
    //! the number of lvalue helpers changing the container through a weak reference that it is designated by, which
    //! its other owners share (qore#7297): the assertions of uniqueness of its changes accept it then
    std::atomic<int> weak_change{0};

    //! also true for a list that a weak reference designates or designated while the thread makes a change of a
    //! registered object in place (LValueHelper::lockMemberChange()): a thread that reads the list through a weak
    //! reference, or that found it not registered yet, takes its reference to it without the lock
    DLLLOCAL bool weakChangeAllowed() const;
#endif
    std::unique_ptr<std::vector<size_t>> eval_pos_map;
    size_t eval_result_size = 0;
    //! the sandbox memory charge of entry (see design/sandbox-resource-limits.md); synced with allocated
    QoreSandboxChargeRecord sb;
    bool finalized : 1;
    bool vlist : 1;
    //! true once the list has been freed (see QoreListNode::derefImpl())
    bool freed : 1;
    //! true for an implicit argument list of a thread (thread_push_single_implicit_arg()), which can be kept for reuse
    //! when it is released (see releaseForReuse(); qore#5694)
    bool implicit_argv : 1;
    //! false if the list cannot be changed: it was freed, or it is a copy of a freed list (see copyFreedState())
    /** Not in the bit field: the inline checks of JIT and AOT code read it (QoreValueLayout, qore#7850), at the offset
        that validOffset() gives.
    */
    bool valid = true;
    //! true if the weak holders of the list hold one reference of their own since its free started (see
    //! QoreContainerWeakRefs); not in the bit field, as lockWeak() reads it while the free writes the bit field
    bool weak_hold = false;
    //! true for the evaluated arguments of a call that has not taken them yet, which it can take over although it gets
    //! a constant list (see QoreCallArgsOffer; qore#9709); not in the bit field, as only the calling thread uses it
    bool args_offered = false;

    DLLLOCAL qore_list_private() : finalized(false), vlist(false), freed(false), implicit_argv(false) {
#ifdef DEBUG
        qore_dbg_live_lists.fetch_add(1, std::memory_order_relaxed);
#endif
    }

    DLLLOCAL ~qore_list_private() {
        assert(!length);
#ifdef DEBUG
        qore_dbg_live_lists.fetch_sub(1, std::memory_order_relaxed);
#endif

        sb.release();
        if (entry) {
            free(entry);
        }
    }

    //! Charges the storage to the given charge if it is not charged; for the only holder of the list
    DLLLOCAL void adoptCharge(QoreSandboxCharge* charge) {
        sb.adopt(charge, sizeof(QoreValue) * allocated);
    }

    DLLLOCAL static QoreListNode* newList(bool needs_eval) {
        // Use autoTypeInfo to prevent type stripping when entries are evaluated.
        // Without it, push() → stripVal() → copy_strip_complex_types() strips
        // hashdecl types from evaluated hash entries (e.g., hash<PipelineOptionInfo>
        // becomes plain hash).
        QoreListNode* l = new QoreListNode(autoTypeInfo);
        if (needs_eval) {
            l->value = false;
            l->needs_eval_flag = true;
        }
        return l;
    }

    //! returns a new empty list of type \a typeInfo with storage for \a num entries, which pushIntern() then fills
    //! without allocating
    /** Memory that cannot be allocated for the storage fails the operation with std::bad_alloc, and the list is
        destroyed (qore#7466): a list that the caller had not yet taken was lost then
    */
    DLLLOCAL static QoreListNode* newReserved(const QoreTypeInfo* typeInfo, size_t num) {
        QoreListNode* l = new QoreListNode(typeInfo);
        try {
            get(*l)->reserve(num);
        } catch (...) {
            // the list has no entries: nothing that it holds can raise an exception when it is destroyed
            l->deref(nullptr);
            throw;
        }
        return l;
    }

    DLLLOCAL const QoreTypeInfo* getValueTypeInfo() const {
        return complexTypeInfo ? QoreTypeInfo::getComplexListValueType(complexTypeInfo) : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return complexTypeInfo ? complexTypeInfo.get() : listTypeInfo;
    }

    DLLLOCAL void getTypeName(QoreString& str) const {
        if (complexTypeInfo)
            str.concat(QoreTypeInfo::getName(complexTypeInfo));
        else
            str.concat("list");
    }

    DLLLOCAL int checkValid(ExceptionSink* xsink) {
        if (!valid) {
            if (xsink) {
                xsink->raiseException("LIST-ERROR", "Cannot modify a list that has already gone out of scope");
            }
            return -1;
        }
        return 0;
    }

    DLLLOCAL QoreListNode* getCopy() const {
        QoreListNode* l = new QoreListNode;
        if (complexTypeInfo) {
            l->priv->complexTypeInfo = complexTypeInfo;
        }
        return l;
    }

    DLLLOCAL QoreListNode* getEmptyCopy(bool is_value) const {
        QoreListNode* l = newList(!is_value);
        if (complexTypeInfo) {
            l->priv->complexTypeInfo = complexTypeInfo;
        }
        return l;
    }

    DLLLOCAL QoreListNode* copyCheckNewElementType(const QoreTypeInfo* newElementType) const {
        QoreListNode* rv = copyValue();
        rv->priv->setListTypeFromNewElementType(newElementType);
        return rv;
    }

    DLLLOCAL void setListTypeFromNewElementType(const QoreTypeInfo* newElementType) {
        complexTypeInfo = getListTypeForNewElementType(complexTypeInfo, length, newElementType);
    }

    //! returns the type of a list of type \a list_type with \a length elements after a value of type
    //! \a newElementType is added to it (at either end)
    DLLLOCAL static const QoreTypeInfo* getListTypeForNewElementType(const QoreTypeInfo* list_type, size_t length,
            const QoreTypeInfo* newElementType) {
        const QoreTypeInfo* orig_ctype, * ctype;
        orig_ctype = ctype = QoreTypeInfo::getUniqueReturnComplexList(list_type);
        // Treat 'auto' as unset only for true first-element initialization.
        // An already-populated list<auto> may contain heterogeneous values;
        // appending or concatenating a typed value must not retroactively
        // narrow the whole list to the new element's type.
        if (ctype == autoTypeInfo && !length) {
            ctype = newElementType;
            if (ctype && ctype != autoTypeInfo && ctype != anyTypeInfo) {
                return qore_get_complex_list_type(ctype);
            }
            return list_type;
        }
        if ((!ctype || ctype == anyTypeInfo) && (!newElementType || newElementType == anyTypeInfo)) {
            return nullptr;
        }
        if (QoreTypeInfo::matchCommonType(ctype, newElementType)) {
            if (ctype != orig_ctype) {
                return qore_get_complex_list_type(ctype);
            }
            return list_type;
        }
        return autoListTypeInfo;
    }

    //! returns a copy of the list converted to another type: a new list, which can be changed also when this list was
    //! freed under a weak reference, as the copy of a hash converted to another type (qore#7199; see copyFreedState())
    DLLLOCAL QoreListNode* copy(const QoreTypeInfo* newComplexTypeInfo) const {
        QoreWeakReadGuard guard(weak_holders);
        QoreListNode* l = new QoreListNode;
        l->priv->complexTypeInfo = newComplexTypeInfo;
        return fillCopy(l);
    }

    //! copies the entries to \a l, a new list, and returns it
    /** If the copy fails (std::bad_alloc: the storage of the copy, or the copy of a container that a weak reference
        designates, after other entries were copied), the new list and the values it took are released before the
        exception goes on (releaseFailedCopy(); qore#7950, qore#8117)
    */
    DLLLOCAL QoreListNode* fillCopy(QoreListNode* l) const {
        try {
            copyIntern(*l->priv);
        } catch (...) {
            releaseFailedCopy(l);
            throw;
        }
        return l;
    }

    //! releases \a l, a new list whose copy failed
    /** Its entries are this list's values or copies of them, which no other value holds, so releasing them runs no
        destructor of this list's values; a destructor of a copied value, if one could run, would raise its exception
        in the local sink, which is cleared, as the copy's own exception goes on (qore#7950, qore#8117)
    */
    DLLLOCAL static void releaseFailedCopy(QoreListNode* l) {
        ExceptionSink xsink;
        l->deref(&xsink);
        xsink.clear();
    }

    //! A copy of a freed list cannot be changed either (qore#7163)
    /** A list freed under weak references is held by its weak holders (see QoreContainerWeakRefs), so a new
        reference to it is never its only one, and changing the list through that reference copies it; the copy reads
        as empty, as the list does, and changing it raises \c LIST-ERROR, as changing the list itself does.  A value
        computed from it (sorted, or with an element added: see copyValue()) is a new list, and so is its conversion to
        another list type (a cast or the list given to a variable or parameter of another type: getPlainList(),
        newComplexListFromValue()), which can be changed (qore#7199).

        The copy is not freed: it is freed as any other list when its last reference is released.
    */
    DLLLOCAL void copyFreedState(qore_list_private& l) const {
        if (!valid) {
            l.valid = false;
        }
    }

    // strip = copy without type information
    DLLLOCAL QoreListNode* copy(bool strip = false) const {
        QoreWeakReadGuard guard(weak_holders);
        // issue #2791 perform type stripping at the source
        if (!strip || !complexTypeInfo) {
            QoreListNode* l = fillCopy(getCopy());
            copyFreedState(*l->priv);
            return l;
        }
        QoreListNode* l = new QoreListNode;
        // the new list, and the values it took, are released if the copy fails (std::bad_alloc), also when the copy of
        // a typed entry fails after other entries were copied (releaseFailedCopy(); qore#7950, qore#8117)
        try {
            l->priv->reserve(length);
            // one for all elements: they can share their values
            QoreSharedCopies shared;
            for (size_t i = 0; i < length; ++i) {
                l->priv->pushIntern(copy_strip_complex_types(entry[i], shared));
            }
        } catch (...) {
            releaseFailedCopy(l);
            throw;
        }
        copyFreedState(*l->priv);
        return l;
    }

    //! gives the element at \a index with a reference of its own; returns false if the list has no such element
    /** The size of the list and the element are read at one time: another thread can add and remove elements through a
        weak reference between two reads (qore#9670).

        @param index the index; replaced with the index from the start of the list, which can be out of range
        @param from_end true if a negative index counts from the end of the list
        @param size the size of the list
        @param value the element as the list holds it, which can be a weak reference; not set if false is returned
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool getReferencedEntryAt(int64& index, bool from_end, int64& size,
            QoreValue& value) const {
        QoreWeakReadGuard guard(weak_holders);
        size = static_cast<int64>(length);
        // no overflow: the size is never negative
        if (from_end && index < 0) {
            index += size;
        }
        if (index < 0 || index >= size) {
            return false;
        }
        value = entry[index].refSelf();
        return true;
    }

    //! returns true if a weak reference designates the list, so that it can change whatever holds it (qore#9670)
    /** A function that recurses with the nesting of a value tests this and makes its copy (QoreWeakReadSnapshot) in a
        function of its own that is not inlined: the frames of the ordinary case then do not grow, so that a value can
        be nested as deeply as without weak references.  A container that is not designated here cannot be designated
        while its holders keep it (see QoreWeakReadGuard); the containers in it are tested when they are read.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool isDesignated() const {
        return weak_holders.load(std::memory_order_seq_cst);
    }

    //! returns a copy of the list if a weak reference designates it, otherwise nullptr: for an operation that reads the
    //! list while it can run other code, so that it cannot hold the lock of the changes through weak references
    //! (QoreWeakReadGuard, qore#9670)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreListNode* copyIfDesignated() const {
        if (isDesignated()) [[unlikely]] {
            return copy();
        }
        return nullptr;
    }

    //! gives \a l, which weak references designate and which its only holder converts to another type, the contents and
    //! the type of \a converted, the converted copy of it, which gets the ones of \a l
    /** A container is converted in place when it has one holder, and the weak references to it designate the converted
        value (qore#5756).  Other threads can read and change a designated container meanwhile, so that a copy is
        converted, which nobody else knows, and the contents are exchanged at once, with the lock of the changes through
        weak references (qore#9670).  A change that another thread makes between the copy and the exchange is lost, as
        with an assignment of a value computed from the old one.

        A list or a hash in the container that has no other holder is converted the same way: the converted container
        holds it, and not its copy.

        Releases nothing: the caller releases \a converted, with the old contents, without the lock.
    */
    DLLLOCAL static void takeConverted(QoreListNode& l, QoreListNode& converted) noexcept;

    //! Returns a copy of the list to compute a new value from (ex: to sort), which can be changed also when the list
    //! was freed (see copyFreedState())
    DLLLOCAL QoreListNode* copyValue() const {
        QoreWeakReadGuard guard(weak_holders);
        return fillCopy(getCopy());
    }

    DLLLOCAL void copyIntern(qore_list_private& l) const {
        l.reserve(length);
        // a copy is not a new holder of the entries: a weakly designated container in the list is shared with the
        // copy (qore#7342)
        for (size_t i = 0; i < length; ++i) {
            l.initEntryShared(l.length, entry[i].refSelf());
        }
    }

    DLLLOCAL QoreListNode* concatenate(const QoreListNode* l, ExceptionSink* xsink) const {
        // issue #3429: maintain types unless we have a plain list; convert to list<auto> if the types are not compatible
        ReferenceHolder<QoreListNode> rv(copyCheckNewElementType(QoreTypeInfo::getUniqueReturnComplexList(l->priv->complexTypeInfo)), xsink);
        return mergeWithoutTypeConversion(rv, *l->priv);
    }

    //! returns a copy of the list with the value added; takes over the reference of the value
    DLLLOCAL QoreListNode* concatenateElement(QoreValue e, ExceptionSink* xsink) const {
        // the holder releases the value if the copy cannot be made (std::bad_alloc; qore#8468)
        ValueHolder holder(e, xsink);
        // issue #3429: maintain types unless we have a plain list; convert to list<auto> if the types are not compatible
        ReferenceHolder<QoreListNode> rv(copyCheckNewElementType(e.getTypeInfo()), xsink);
        if (rv->priv->pushWithoutTypeConversion(holder.release(), xsink)) {
            return nullptr;
        }
        return rv.release();
    }

    //! returns a copy of the list with the value added before its elements; takes over the reference of the value
    DLLLOCAL QoreListNode* prependElement(QoreValue e, ExceptionSink* xsink) const {
        // the holder releases the value if the new list cannot be made (std::bad_alloc; qore#8468)
        ValueHolder holder(e, xsink);
        // issue #3429: maintain types unless we have a plain list; convert to list<auto> if the types are not compatible
        // the type of the new list is that of this list with the new element added, as for concatenateElement()
        // (qore#5936: the list type was given as the element type of the new list, which then had no type in common
        // with the element, so element + list<int> gave list<auto>)
        ReferenceHolder<QoreListNode> rv(new QoreListNode, xsink);
        rv->priv->complexTypeInfo = getListTypeForNewElementType(complexTypeInfo, length, e.getTypeInfo());
        if (rv->priv->pushWithoutTypeConversion(holder.release(), xsink)) {
            return nullptr;
        }
        // add the rest of the list elements
        return mergeWithoutTypeConversion(rv, *this);
    }

    //! returns true if the check of \a operand for the list can bind a reference (qore#7391) or read an iterator
    //! (qore#9672); see QoreTypeInfo::storeNeedsProbe()
    /** @param merge true if the elements of \a operand are stored, if it is a list, false if it is stored itself
    */
    DLLLOCAL bool elementStoreNeedsProbe(const QoreValue& operand, bool merge) const {
        return complexTypeInfo && QoreTypeInfo::storeNeedsProbe(
            QoreTypeInfo::getUniqueReturnComplexList(complexTypeInfo), complexTypeInfo, operand, merge);
    }

    DLLLOCAL int checkVal(ValueHolder& holder, ExceptionSink* xsink) const {
        return checkVal(holder, nullptr, xsink);
    }

    //! checks and converts a value for the list as checkVal() above; \a vtype is the type of the value, if known
    DLLLOCAL int checkVal(ValueHolder& holder, const QoreTypeInfo* vtype, ExceptionSink* xsink) const {
        return checkValNativeImpl<false>(holder, vtype, xsink);
    }

    DLLLOCAL int checkValNative(ValueHolder& holder, ExceptionSink* xsink) const {
        return checkValNativeImpl<true>(holder, nullptr, xsink);
    }

    template <bool Native>
    DLLLOCAL int checkValNativeImpl(ValueHolder& holder, const QoreTypeInfo* vtype, ExceptionSink* xsink) const {
        // the slot is read once
        if (const QoreTypeInfo* cti = complexTypeInfo.get()) {
            const QoreTypeInfo* vti = QoreTypeInfo::getUniqueReturnComplexList(cti);
            if (QoreTypeInfo::hasType(vti) && !QoreTypeInfo::storesListElementUnchecked(vti,
                    vtype ? vtype : holder->getTypeInfo(), *holder)) {
                return convertVal<Native ? ConvertNative : ConvertDefault>(holder, vti, xsink);
            }
            return 0;
        } else {
            return stripVal(holder, xsink);
        }
        return 0;
    }

    DLLLOCAL int checkVal(ValueHolder& holder, const QoreTypeInfo* vtype, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const {
        // the slot is read once
        if (const QoreTypeInfo* cti = complexTypeInfo.get()) {
            const QoreTypeInfo* vti = QoreTypeInfo::getUniqueReturnComplexList(cti);
            if (QoreTypeInfo::hasType(vti) && !QoreTypeInfo::storesListElementUnchecked(vti,
                    vtype ? vtype : holder->getTypeInfo(), *holder)) {
                return convertVal<ConvertPolicy>(holder, vti, xsink, policy);
            }
            return 0;
        } else {
            return stripVal(holder, xsink);
        }
        return 0;
    }

    //! the semantic policy of a conversion of a value for the element type (convertVal())
    enum ConvertMode {
        //! the policy of the conversion's default
        ConvertDefault,
        //! the policy of native (C++) code (qore_get_native_semantic_policy())
        ConvertNative,
        //! the policy given
        ConvertPolicy,
    };

    //! converts the value of \a holder for \a vti, the element type of the list: the rare path of the checks above
    /** Out of line, so that the common path of the checks, a value that needs no conversion, does not carry the
        cleanup of the holder's value that the conversion needs, which cost the check an instruction for every element
        assigned (qore#7950)
    */
    template <ConvertMode Mode>
    DLLLOCAL QORE_INTERN_NOINLINE int convertVal(ValueHolder& holder, const QoreTypeInfo* vti, ExceptionSink* xsink,
            LexicalSemanticPolicy policy = LexicalSemanticPolicy()) const {
        // the holder gets the value back, also when the conversion fails with std::bad_alloc (qore#8071)
        QoreListConvertedValueHelper v(holder);
        // the outcome must reflect only this conversion; see ScopedTypeCheckSink.  Without this, a caller with a
        // long-lived sink silently drops elements after an unrelated error
        ScopedTypeCheckSink ts(xsink);
        try {
            if constexpr (Mode == ConvertNative) {
                QoreTypeInfo::acceptAssignment(vti, "<list element assignment>", *v, *ts,
                    qore_get_native_semantic_policy(), QLVTS_List);
            } else if constexpr (Mode == ConvertPolicy) {
                QoreTypeInfo::acceptAssignment(vti, "<list element assignment>", *v, *ts, policy, QLVTS_List);
            } else {
                QoreTypeInfo::acceptAssignment(vti, "<list element assignment>", *v, *ts, QLVTS_List);
            }
        } catch (const std::bad_alloc&) {
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(*ts, "the conversion of a value for a list");
            return -1;
        }
        if (ts.raised()) {
            (*ts)->appendLastDescription(" (while converting types for list<%s> subtype)",
                QoreTypeInfo::getName(vti));
            return -1;
        }
        return 0;
    }

    DLLLOCAL int stripVal(ValueHolder& holder, ExceptionSink* xsink) const {
        switch (holder->getType()) {
            case NT_LIST:
            case NT_HASH: {
                // the outcome must reflect only this strip (the deref of the old value); see checkVal() above
                ScopedTypeCheckSink ts(xsink);
                try {
                    ValueHolder v(holder.release(), *ts);
                    holder = copy_strip_complex_types(*v);
                } catch (const std::bad_alloc&) {
                    if (!xsink) {
                        throw;
                    }
                    qore_raise_allocation_failure(*ts, "the conversion of a value for a list");
                    return -1;
                }
                return ts.raised() ? -1 : 0;
            }
            default:
                break;
        }
        return 0;
    }

    //! Returns true for the values that can have a complex type
    DLLLOCAL static bool isContainer(const QoreValue& v) {
        const qore_type_t t = v.getType();
        return t == NT_LIST || t == NT_HASH;
    }

    //! stripVal() for an entry of another list, whose entries can share their values: one \a shared for all of them
    /** @param entry the entry; the other list keeps its reference
        @param holder set to the value without complex types
        @param shared the copies that were made for the other entries
        @param xsink for an exception

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int stripSharedVal(const QoreValue& entry, ValueHolder& holder, QoreSharedCopies& shared,
            ExceptionSink* xsink) {
        try {
            holder = copy_strip_complex_types(entry, shared);
        } catch (const std::bad_alloc&) {
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(xsink, "the conversion of a value for a list");
            return -1;
        }
        return 0;
    }

    // assumes types are compatible; performs type stripping if necessary; takes over the reference of the value
    DLLLOCAL int pushWithoutTypeConversion(QoreValue val, ExceptionSink* xsink) {
        if (!complexTypeInfo) {
            return pushStrip(val, xsink);
        }
        // the storage is grown while the holder owns the value: a std::bad_alloc releases it (qore#8468)
        ValueHolder holder(val, xsink);
        return pushHeld(holder, nullptr);
    }

    DLLLOCAL int pushStrip(QoreValue val, ExceptionSink* xsink) {
        ValueHolder holder(val, xsink);
        if (stripVal(holder, xsink)) {
            return -1;
        }
        // the storage is grown while the holder owns the value: a std::bad_alloc releases it (qore#8468)
        return pushHeld(holder, nullptr);
    }

    DLLLOCAL int push(QoreValue val, ExceptionSink* xsink) {
        return push(val, nullptr, xsink);
    }

    //! Pushes a value using the source operation's conversion policy.
    DLLLOCAL int push(QoreValue val, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        ValueHolder holder(val, xsink);
        if (checkVal(holder, nullptr, xsink, policy)) {
            return -1;
        }
        // the storage is grown while the holder owns the value: a std::bad_alloc releases it (qore#8468)
        return pushHeld(holder, nullptr);
    }

    //! Pushes a value using the source operation's conversion policy, raising MEMORY-ALLOCATION-ERROR in \a xsink if
    //! the list cannot grow or a weak-shared copy cannot be allocated (qore#9557)
    DLLLOCAL int pushRaising(QoreValue val, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        ValueHolder holder(val, xsink);
        if (checkVal(holder, nullptr, xsink, policy)) {
            return -1;
        }
        return pushHeld(holder, xsink);
    }

    //! Public-list mutation checks with a source-bound conversion entry.
    DLLLOCAL static int push(QoreListNode& list, QoreValue val, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! Public-list push with a source-bound conversion entry, raising MEMORY-ALLOCATION-ERROR in \a xsink on
    //! allocation failure (qore#9557)
    DLLLOCAL static int pushRaising(QoreListNode& list, QoreValue val, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    DLLLOCAL static int insert(QoreListNode& list, QoreValue val, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    //! Native public APIs consult the bridge only when the existing type check requires a conversion.
    DLLLOCAL int pushNative(QoreValue val, ExceptionSink* xsink) {
        ValueHolder holder(val, xsink);
        if (checkValNative(holder, xsink)) return -1;
        // the storage is grown before the value is taken from the holder: memory that cannot be allocated fails with
        // std::bad_alloc as before, and the value is then released with the holder and the list left unchanged
        // (qore#7466, qore#7950)
        if (__builtin_expect(length + 1 >= allocated, 0)) {
            growOrRaise(length + 1, nullptr);
        }
        // the value is prepared before the entry is committed: a list or hash that a weak reference designates is
        // replaced by a copy of its own (qore#7342), whose allocation can fail with std::bad_alloc; the value is
        // released then (qore_weak_share_copy()), and the list is left unchanged (qore#7950)
        QoreValue v = holder.release();
        bool scan = qore_store_needs_scan(v);
        entry[length++] = v;
        if (scan) {
            incScanCount(1);
        }
        return 0;
    }

    DLLLOCAL int mergeNative(const QoreListNode* list, ExceptionSink* xsink) {
        return mergeImpl<MergeMode::Native>(list, xsink, {});
    }

    DLLLOCAL static int pushCanonical(QoreListNode& list, QoreValue val, ExceptionSink* xsink);

    //! Releases the values of a list that its last reference would free, keeping it empty for reuse (qore#5694)
    /** Only an implicit argument list of a thread (\c implicit_argv) that its caller holds alone, with no weak
        reference to it (no weak holder, never pinned by one) and whose values the caller would free itself (see
        qore_container_free_helper), is kept: its values are released as QoreListNode::derefImpl() releases them, in
        their order, and the storage of its entries stays allocated, without a sandbox memory charge until it is
        reused (see prepareReuse()); its type is reset to that of a new list (\c autoTypeInfo), which the values pushed
        to it change as they change a new list's.

        @param max_allocated the largest storage, in entries, of a list that is kept: that of a new list's
        (LIST_PAD + 1) by default; a list that code grew beyond it is freed (qore#8056)

        @return true if the list was emptied for reuse; false if it cannot be reused, and the caller releases it: it
        is left unchanged, or it was emptied and code that a destructor ran while its values were released took a
        reference to it
    */
    /*  Always inlined: it is on the path of each call that a thread's spare argument lists serve, and GCC stopped
        inlining it into thread_release_call_args() when it got a third caller (qore#7917; tools/hot-inlining.txt)
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE bool releaseForReuse(QoreListNode& list, ExceptionSink* xsink,
            size_t max_allocated = LIST_PAD + 1) {
        qore_list_private* p = list.priv;
        // the reference count is read inline, as QoreReferenceCounter::reference_count() reads it, without the call
        // of that exported function (qore#7917)
        if (!p->implicit_argv || list.references.load() != 1 || p->freed || !p->valid
                || p->weak_pinned.load(std::memory_order_relaxed) || p->weak_holders.load(std::memory_order_relaxed)
                || p->weakRefs.hasHolders() || p->eval_pos_map
                // only storage of the size of a new list's is kept (a list that code kept and grew is freed), or of
                // the size given (the larger spare list of a thread for calls of many arguments, see
                // thread_take_call_args())
                || p->allocated > max_allocated) {
            return false;
        }
        // values that own nothing (ints, floats, bools, NOTHING...) need no release: a list of only such values (the
        // element of a map over a list of ints, for example) is emptied without the depth of the container frees,
        // which only nested containers use, and without the release of each value (qore#7917); an enum value owns a
        // reference to its declaration without a node, and needsRef() is true for it as for a node
        size_t first_node = 0;
        while (first_node < p->length && !p->entry[first_node].needsRef()) {
            ++first_node;
        }
        if (first_node < p->length) {
            // a list whose values the last release would leave to the loop of free_nested_containers() is released
            // by it, so that its values are released when they would be (see qore_container_free_helper)
            unsigned& depth = qore_container_free_depth;
            if (depth >= QORE_CONTAINER_FREE_RECURSION_DEPTH) {
                return false;
            }
            // the values are released as QoreListNode::derefImpl() releases them with a qore_container_free_helper
            // that frees them itself
            ++depth;
            for (size_t i = first_node; i < p->length; ++i) {
                p->entry[i].discard(xsink);
            }
            assert(depth);
            --depth;
        }
        p->length = 0;
        p->obj_count = 0;
        // as a new list (see thread_push_single_implicit_arg())
        p->complexTypeInfo = autoListTypeInfo;
        // the storage is charged again when the list is reused (see prepareReuse())
        p->sb.release();
        // code that a destructor ran while the values were released and that took a reference to the list (the
        // thread's current implicit arguments) keeps it: it is not reused, and the caller releases its own reference
        return list.references.load() == 1;
    }

    //! Prepares a list that releaseForReuse() emptied to be pushed to again: its storage is charged as the storage of
    //! a new list would be
    DLLLOCAL static void prepareReuse(QoreListNode& list) {
        qore_list_private* p = list.priv;
        assert(!p->length);
        assert(list.reference_count() == 1);
        p->sb.sync(sizeof(QoreValue) * p->allocated);
    }

    //! pushCanonical() with pushRaising() (qore#7466)
    DLLLOCAL static int pushCanonicalRaising(QoreListNode& list, QoreValue val, ExceptionSink* xsink);
    DLLLOCAL static int insertCanonical(QoreListNode& list, QoreValue val, ExceptionSink* xsink);
    DLLLOCAL static int mergeCanonical(QoreListNode& list, const QoreListNode* other, ExceptionSink* xsink) {
        return list.priv->merge(other, xsink);
    }

    //! pushes a value as push() above; \a vtype is the type of the value, if known
    DLLLOCAL int push(QoreValue val, const QoreTypeInfo* vtype, ExceptionSink* xsink) {
        ValueHolder holder(val, xsink);
        if (checkVal(holder, vtype, xsink)) {
            return -1;
        }
        // the storage is grown while the holder owns the value: a std::bad_alloc releases it (qore#8468)
        return pushHeld(holder, nullptr);
    }

    //! Stores \a val at \a index and gives the value that the caller must release: the value replaced, or \a val
    /** The list is complete when this returns: the new value is in place and counted.  No value whose release can run a
        destructor is released here, so that this can be called with a lock held: the caller releases \a old last, when
        it does not use the list any more and holds no lock, as the release can run a destructor that changes the list
        through a weak reference to it.  Only the original of a value that the list takes as a copy of its own (one that
        a weak reference designates, qore_store_needs_scan()) is released here, also when the copy cannot be made.  That
        releases what the original holds if \a val is the last strong reference to it: a caller that holds a lock keeps
        a reference of its own, as the compiled stores do.

        @param val the value to store; the function takes its reference, except as described for std::bad_alloc
        @param old an empty value, set to the value replaced, or to \a val if it was not stored, with its reference; it
        stays empty if that copy of \a val could not be made, as \a val is released then

        @return 0 if the value was stored, -1 if not (an exception was raised if \a xsink is not null)

        @throw std::bad_alloc \a xsink is null, and the list could not grow (the caller still owns \a val) or that copy
        could not be made (\a val is released); \a old is empty and the entries of the list are not changed
    */
    DLLLOCAL int setEntryTakeOld(size_t index, QoreValue val, QoreValue& old, ExceptionSink* xsink);
    //! setEntryTakeOld(), inlined explicitly into the stores of QoreListNode.cpp
    DLLLOCAL int setEntryTakeOldImpl(size_t index, QoreValue val, QoreValue& old, ExceptionSink* xsink);

    //! QoreListNode::setEntry() that also gives a reference to the value stored, taken before the old one is released
    /** @param res set to a reference to the value stored, if it was stored, also if the release of the value replaced
        raises an exception
    */
    DLLLOCAL static int setEntry(QoreListNode& list, size_t index, QoreValue val, ExceptionSink* xsink,
            QoreValue& res);

    //! pushes a value as push() above, raising MEMORY-ALLOCATION-ERROR in \a xsink if the list cannot grow, which
    //! leaves it unchanged and releases the value (qore#7466); for the runtime helpers of native code and the IR
    //! interpreter, whose callers check the sink: the other callers of push() keep its code
    DLLLOCAL int pushRaising(QoreValue val, const QoreTypeInfo* vtype, ExceptionSink* xsink) {
        ValueHolder holder(val, xsink);
        if (checkVal(holder, vtype, xsink)) {
            return -1;
        }
        return pushHeld(holder, xsink);
    }

    enum class MergeMode {
        Canonical,
        Lexical,
        Native,
    };

    //! Rolls back entries appended by mergeImpl() on allocation failure, restoring the list to its prior length and
    //! scan count (qore#9557)
    DLLLOCAL void rollbackMerge(size_t orig_len, size_t orig_obj_count, ExceptionSink* xsink) {
        for (size_t j = orig_len; j < length; ++j) {
            entry[j].discard(xsink);
            entry[j].clear();
        }
        length = orig_len;
        obj_count = orig_obj_count;
    }

    //! Returns true if \a xsink holds a MEMORY-ALLOCATION-ERROR exception (qore#9557)
    DLLLOCAL static bool isAllocationError(ExceptionSink* xsink) {
        if (!xsink || !*xsink) {
            return false;
        }
        // the error code can be an inline short string, which has no node
        return QoreStringDataHelper(xsink->getExceptionErr()) == "MEMORY-ALLOCATION-ERROR";
    }

    //! Exception-safe list merge shared by merge(), merge(..., policy), and mergeNative() (qore#9557):
    //! validates, checks overflow, reserves storage upfront with \a xsink, keeps the already-converted prefix on
    //! ordinary element conversion rejection (qore#6009) or cancellation, and rolls back appended entries on any
    //! allocation failure (during conversion, type stripping, storage growth, or weak-shared copy)
    template <MergeMode Mode>
    DLLLOCAL int mergeImpl(const QoreListNode* list, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        // a list freed under a weak reference cannot be changed (qore#7199)
        if (checkValid(xsink)) {
            return -1;
        }
        // the values are converted meanwhile, which can run code
        ReferenceHolder<QoreListNode> list_copy(list->priv->copyIfDesignated(), xsink);
        if (list_copy) [[unlikely]] {
            list = *list_copy;
        }
        const size_t n = list->size();
        if (!n) {
            return 0;
        }
        if (n > MaxListEntries - length) {
            return raiseGrowFailure(xsink);
        }
        if (reserve(length + n, xsink)) {
            return -1;
        }
        const size_t orig_len = length;
        const size_t orig_obj_count = obj_count;
        int merge_rc = 0;
        bool alloc_err = false;
        try {
            // Isolate element conversions ONCE before mutating the list so that:
            // - if xsink already carries a pending exception, isAllocationError(*ts) classifies THIS conversion's
            //   failure before assimilation (qore#9567),
            // - no per-element ScopedTypeCheckSink allocation occurs after elements have been appended, and
            // - any allocation failure in constructing ts or converting elements is caught and rolled back.
            ScopedTypeCheckSink ts(xsink);
            // one for all elements: they can share their values
            QoreSharedCopies shared;
            for (size_t idx = 0; idx < n; ++idx) {
                if constexpr (Mode != MergeMode::Native) {
                    if ((idx + 1) % 100 == 0 && qore_check_cancel(*ts, "list merge")) {
                        merge_rc = -1;
                        break;
                    }
                }
                const QoreValue& src = list->priv->entry[idx];
                const bool strip = !complexTypeInfo && isContainer(src);
                ValueHolder holder(strip ? QoreValue() : src.refSelf(), *ts);
                int rc = 0;
                if (strip) {
                    rc = stripSharedVal(src, holder, shared, *ts);
                } else if (complexTypeInfo) {
                    if constexpr (Mode == MergeMode::Lexical) {
                        rc = checkVal(holder, nullptr, *ts, policy);
                    } else if constexpr (Mode == MergeMode::Native) {
                        rc = checkValNative(holder, *ts);
                    } else {
                        rc = checkVal(holder, *ts);
                    }
                }
                if (rc) {
                    alloc_err = isAllocationError(*ts);
                    merge_rc = -1;
                    break;
                }
                if (pushHeld(holder, *ts)) {
                    alloc_err = true;
                    merge_rc = -1;
                    break;
                }
            }
        } catch (const std::bad_alloc&) {
            rollbackMerge(orig_len, orig_obj_count, xsink);
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(xsink, "the growth of a list");
            return -1;
        }
        if (merge_rc) {
            if (alloc_err) {
                rollbackMerge(orig_len, orig_obj_count, xsink);
            }
            return -1;
        }
        return 0;
    }

    DLLLOCAL int merge(const QoreListNode* list, ExceptionSink* xsink) {
        return mergeImpl<MergeMode::Canonical>(list, xsink, {});
    }

    DLLLOCAL int merge(const QoreListNode* list, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        return mergeImpl<MergeMode::Lexical>(list, xsink, policy);
    }

    // fast merge without type conversion; performs type stripping if necessary
    DLLLOCAL static QoreListNode* mergeWithoutTypeConversion(ReferenceHolder<QoreListNode>& rv, const qore_list_private& list) {
        QoreWeakReadGuard guard(list.weak_holders);
        // the storage is grown before the values are referenced: a std::bad_alloc leaves no value owned by nobody
        // (qore#8468)
        if (list.length) {
            rv->priv->reserve(rv->priv->length + list.length);
        }
        // one for all elements: they can share their values
        QoreSharedCopies shared;
        for (size_t i = 0; i < list.length; ++i) {
            QoreValue v = list.entry[i];
            if (!rv->priv->complexTypeInfo) {
                v = copy_strip_complex_types(v, shared);
            } else {
                v.refSelf();
            }
            rv->priv->pushIntern(v);
        }

        return rv.release();
    }

    //! When all or none of the occupied slots need scanning, the count already classifies this slot.
    DLLLOCAL bool entryNeedsScan(const QoreValue& slot) const {
        return obj_count && (obj_count == length || needs_scan(slot));
    }

    //! Move one reference between argument lists without classifying the same value twice.
    DLLLOCAL void moveEntryTo(size_t index, qore_list_private& dest, size_t dest_index) {
        assert(this != &dest && index < length);
        QoreValue& target = dest.getEntryReference(dest_index);
        assert(target.isNothing());
        if (entryNeedsScan(entry[index])) {
            incScanCount(-1);
            dest.incScanCount(1);
        }
        target = entry[index];
        entry[index].clear();
    }

    //! Initializes a new slot with a value that the list shares with the container it is copied from, without the
    //! share check of initEntry() (qore#7342)
    /** The list is a new owner of a list or hash that it takes so, which is recorded (qore_weak_source_share(),
        qore#9615); the caller took the reference before
    */
    DLLLOCAL void initEntryShared(size_t index, QoreValue val) {
        QoreValue& slot = getEntryReference(index);
        assert(slot.isNothing());
        slot = val;
        if (needs_scan(val)) {
            incScanCount(1);
        }
        qore_weak_source_share(val);
    }

    //! Initialize a new slot, possibly out of order when binding named arguments.
    DLLLOCAL void initEntry(size_t index, QoreValue val) {
        initEntryInline(index, val);
    }

    //! the body of initEntry(), inlined explicitly into it and into the hot callers that call it through
    //! pushInternInline(); \a val is the caller's copy of the value, which this can replace (qore_store_needs_scan())
    /** GCC decides whether to inline initEntry() into each of its many callers by the size of the whole unit, and
        stopped inlining it into the arguments of a direct function call of the JIT when the unit grew elsewhere
        (qore#8717: +20 instructions per iteration of the cfa jit row; tools/hot-inlining.txt).  \a val is taken by
        reference, so that inlining this into initEntry() adds no local copy of it: with a copy (\a val taken by
        value), GCC compiled initEntry() with a stack protector check (0x1b0 to 0x1de bytes, measured with GCC 15.2),
        which its other callers would run; with the reference, initEntry() is compiled as it was with the body of its
        own
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void initEntryInline(size_t index, QoreValue& val) {
        QoreValue& slot = getEntryReference(index);
        assert(slot.isNothing());
        bool scan = qore_store_needs_scan(val);
        slot = val;
        if (scan) {
            incScanCount(1);
        }
    }

    //! stores a value that the caller owns at the end of the list; growing the storage can fail with std::bad_alloc
    /** The caller must then still own the value: it calls reserve() or reserveForPush() before it takes the reference
        that it pushes, or pushes a value without a reference count (qore#8468)
    */
    DLLLOCAL void pushIntern(QoreValue val) {
        initEntry(length, val);
    }

    //! pushIntern() with the store inlined explicitly, for the argument list of a direct function call of the JIT
    //! (qore#8717); the same contract as pushIntern()
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void pushInternInline(QoreValue val) {
        initEntryInline(length, val);
    }

    //! stores a value moved from another list at the end of the list without the share test of pushIntern(), which
    //! cannot fail then: the storage holds the entry, and the caller replaced the values that a new holder takes as
    //! copies of their own with the copies (copyWeakSharedEntries(), qore#8468)
    DLLLOCAL void pushInternShared(QoreValue val) {
        initEntryShared(length, val);
    }

    //! replaces each list or hash among the entries [\a start, \a end) that a new holder takes as a copy of its own
    //! (qore_weak_shared(), qore#7342) with the copy, before the entries are moved to another list
    /** All copies are staged in owned temporary storage before any entry of this list is replaced: if any copy fails
        with std::bad_alloc, every staged copy is discarded and this list (including every weak reference to its
        entries) is left completely unchanged (qore#8468, #9538).  Once all copies succeed, committing them and moving
        the entries with pushInternShared() cannot fail.
    */
    DLLLOCAL void copyWeakSharedEntries(size_t start, size_t end) {
        if (!qore_weak_container_holders.load(std::memory_order_relaxed)) {
            return;
        }
        struct StagedCopy {
            size_t index;
            QoreValue copy;
        };
        struct StagedList {
            std::vector<StagedCopy> items;
            ~StagedList() {
                if (!items.empty()) {
                    ExceptionSink xsink;
                    for (auto& item : items) {
                        item.copy.discard(&xsink);
                    }
                    assert(!xsink);
                }
            }
        } staged;

        for (size_t i = start; i < end; ++i) {
            // only a value that needs a scan can be a container that a weak reference designates, as in
            // qore_store_needs_scan()
            if (!entry[i].isPlainPointer() || !needs_scan(entry[i].getPtr()) || !qore_weak_shared(entry[i])) {
                continue;
            }
            QoreValue orig = entry[i];
            // insert a placeholder slot before copying so std::vector grows geometrically and cannot throw after the
            // copy is created (qore#9557)
            staged.items.push_back({i, QoreValue()});
            // the copy is made with a reference of its own to the original, which qore_weak_share_copy() releases
            staged.items.back().copy = qore_weak_share_copy(orig.refSelf(), nullptr);
        }

        // all copies succeeded: commit atomically (noexcept from here on)
        ExceptionSink xsink;
        for (auto& item : staged.items) {
            QoreValue orig = entry[item.index];
            bool orig_scan = needs_scan(orig);
            bool copy_scan = needs_scan(item.copy);
            entry[item.index] = item.copy;
            if (orig_scan != copy_scan) {
                incScanCount(copy_scan ? 1 : -1);
            }
            // the copy holds the values of the original, so releasing the original runs no destructor
            orig.discard(&xsink);
            assert(!xsink);
        }
        staged.items.clear();
    }

    //! grows the storage for one more entry, if needed, so that pushIntern() does not grow it; memory that cannot be
    //! allocated fails with std::bad_alloc and leaves the list unchanged (qore#8468)
    DLLLOCAL void reserveForPush() {
        if (__builtin_expect(length + 1 >= allocated, 0)) {
            growOrRaise(length + 1, nullptr);
        }
    }

    //! pushes the value of the holder; memory that cannot be allocated raises MEMORY-ALLOCATION-ERROR in \a xsink (if
    //! there is one), leaves the list unchanged and releases the value with the holder (qore#7466)
    /** The storage is grown before the value is taken from the holder, by the test that pushIntern() makes
    */
    DLLLOCAL int pushHeld(ValueHolder& holder, ExceptionSink* xsink) {
        if (__builtin_expect(length + 1 >= allocated, 0) && growOrRaise(length + 1, xsink)) {
            return -1;
        }
        // the storage holds the entry: it is stored as initEntry() stores it, without growing the list; a list or hash
        // that a weak reference designates is replaced by a copy of its own (qore#7342), whose allocation can fail
        // with std::bad_alloc: the value is released then (qore_weak_share_copy()), the list is left unchanged, and
        // the failure is raised in the sink, as that of the growth (qore#7950)
        QoreValue val = holder.release();
        bool scan;
        try {
            scan = qore_store_needs_scan(val);
        } catch (std::bad_alloc&) {
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(xsink, "the copy of a container for a list");
            return -1;
        }
        entry[length++] = val;
        if (scan) {
            incScanCount(1);
        }
        return 0;
    }

    //! inserts the value of \a holder at index 0; memory that cannot be allocated (storage growth or weak-shared copy)
    //! raises MEMORY-ALLOCATION-ERROR in \a xsink (if there is one), leaves the list unchanged, and releases the value
    //! (qore#9538, qore#9557)
    DLLLOCAL int insertHeld(ValueHolder& holder, ExceptionSink* xsink) {
        if (length >= MaxListEntries) {
            return raiseGrowFailure(xsink);
        }
        if (reserve(length + 1, xsink)) {
            return -1;
        }
        QoreValue v = holder.release();
        bool scan;
        try {
            scan = qore_store_needs_scan(v);
        } catch (const std::bad_alloc&) {
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(xsink, "the copy of a container for a list");
            return -1;
        }
        resize(length + 1);
        if (length - 1) {
            memmove(static_cast<void*>(entry + 1), entry, sizeof(QoreValue) * (length - 1));
        }
        entry[0] = v;
        if (scan) {
            incScanCount(1);
        }
        return 0;
    }

    //! grows the storage for \a num entries, as reserve() does; memory that cannot be allocated raises
    //! MEMORY-ALLOCATION-ERROR in \a xsink and returns -1, or, with no sink, fails with std::bad_alloc (qore#7466)
    DLLLOCAL int reserve(size_t num, ExceptionSink* xsink) {
        if (num < length || num < allocated) {
            return 0;
        }
        return growOrRaise(num, xsink);
    }

    //! the number of new entries from which the growth of a list is checked against the sandbox memory limit first
    static constexpr size_t LIST_CHECK_GROWTH = 1024;

    //! Maximum number of entries a list can hold without overflowing byte-size or pointer-difference arithmetic
    //! (qore#9538)
    static constexpr size_t MaxListEntries = std::numeric_limits<ptrdiff_t>::max() / sizeof(QoreValue);

    //! Computes the padded capacity for \a num entries, returning false if \a num exceeds @ref MaxListEntries
    DLLLOCAL static bool computeAllocated(size_t num, size_t& new_alloc) {
        if (num > MaxListEntries) {
            return false;
        }
        size_t d = num >> 2;
        size_t pad = d < LIST_PAD ? LIST_PAD : d;
        new_alloc = (pad > MaxListEntries - num) ? MaxListEntries : (num + pad);
        return true;
    }

    //! grows the storage for \a num entries as grow() does; memory that cannot be allocated leaves the list unchanged
    //! and raises MEMORY-ALLOCATION-ERROR in \a xsink (or, with no sink, fails with std::bad_alloc) (qore#7466, #9538)
    DLLLOCAL int growOrRaise(size_t num, ExceptionSink* xsink) {
        size_t new_alloc;
        if (__builtin_expect(!computeAllocated(num, new_alloc), 0)) {
            return raiseGrowFailure(xsink);
        }
        // a list that grows by more than its usual step, as for an assignment far past its end, is checked against the
        // sandbox memory limit first
        if (xsink && new_alloc - allocated > LIST_CHECK_GROWTH && qore_sb_check_alloc(
                sizeof(QoreValue) * (new_alloc - allocated), xsink, "list growth")) {
            return -1;
        }
        QoreValue* p = static_cast<QoreValue*>(qore_realloc_or_null(static_cast<void*>(entry),
            sizeof(QoreValue) * new_alloc));
        if (__builtin_expect(!p, 0)) {
            return raiseGrowFailure(xsink);
        }
        entry = p;
        allocated = new_alloc;
        sb.sync(sizeof(QoreValue) * allocated);
        return 0;
    }

    //! raises MEMORY-ALLOCATION-ERROR for a list that could not grow, or, with no sink, throws std::bad_alloc; returns
    //! -1 (qore#7466)
    DLLLOCAL static int raiseGrowFailure(ExceptionSink* xsink) __attribute__((noinline, cold));

    DLLLOCAL size_t checkOffset(ptrdiff_t offset) {
        if (offset < 0) {
            offset = length + offset;
            return offset < 0 ? 0 : offset;
        } else if ((size_t)offset > length)
            return length;

        return offset;
    }

    DLLLOCAL void checkOffset(ptrdiff_t offset, ptrdiff_t len, size_t &n_offset, size_t &n_len) {
        n_offset = checkOffset(offset);
        if (len < 0) {
            len = length + len - n_offset;
            n_len = len < 0 ? 0 : len;
            return;
        }
        n_len = len;
    }

    QoreValue spliceSingle(size_t offset) {
        assert(offset < length);

        QoreValue rv = entry[offset];
        if (needs_scan(rv)) {
            incScanCount(-1);
        }

        size_t end = offset + 1;

        if (end != length) {
            memmove(static_cast<void*>(entry + offset), entry + end, sizeof(QoreValue) * (length - end));
            // zero out trailing entries
            zeroEntries(length - 1, length);
        } else // set last entry to 0
            entry[end - 1] = QoreValue();

        if (length > 0) {
            /* it is always greater than one but we need get rid with realloc's warning
             * "....exceeds maximum object size 9223372036854775807" when optimizer somehow
             * testing probably length bounds. Casting to size_t i.e. long unsigned int does not help
             */
            resize(length - 1);
        }

        return rv;
    }

    DLLLOCAL QoreListNode* spliceIntern(size_t offset, size_t len, bool extract) {
        //printd(5, "spliceIntern(offset: %d, len: %d, length: %d)\n", offset, len, length);
        size_t end;
        if (len > (length - offset)) {
            end = length;
            len = length - offset;
        } else
            end = offset + len;

        // the list of the removed entries is made with its storage before the entries are moved to it: a
        // std::bad_alloc then leaves this list unchanged and releases the new one (qore#8468)
        ReferenceHolder<QoreListNode> rvh(makeRemovedEntryList(len, extract), nullptr);
        copyWeakSharedEntries(offset, end);
        QoreListNode* rv = rvh.release();

        // dereference all entries that will be removed or add to return value list; the moves cannot fail
        for (size_t i = offset; i < end; i++) {
            removeEntry(entry[i], rv);
        }

        // move down entries if necessary
        if (end != length) {
            memmove(static_cast<void*>(entry + offset), entry + end, sizeof(QoreValue) * (length - end));
            // zero out trailing entries
            zeroEntries(length - len, length);
        } else // set last entry to 0
            entry[end - 1] = QoreValue();

        resize(length - len);

        return rv;
    }

    //! Replacement entry for source-bound AST operations; compiled callers use the canonical overload.
    DLLLOCAL static QoreListNode* replace(QoreListNode& list, ptrdiff_t offset, ptrdiff_t length, QoreValue value,
            bool extract, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
        assert(list.reference_count() == 1 || list.priv->weakChangeAllowed());
        size_t n_offset, n_length;
        list.priv->checkOffset(offset, length, n_offset, n_length);
        return list.priv->spliceIntern<true>(n_offset, n_length, value, extract, xsink, policy);
    }

    DLLLOCAL static QoreListNode* replace(QoreListNode& list, ptrdiff_t offset, ptrdiff_t length, QoreValue value,
            bool extract, ExceptionSink* xsink) {
        assert(list.reference_count() == 1 || list.priv->weakChangeAllowed());
        size_t n_offset, n_length;
        list.priv->checkOffset(offset, length, n_offset, n_length);
        return list.priv->spliceIntern(n_offset, n_length, value, extract, xsink);
    }

    template <bool Lexical = false, bool Native = false>
    DLLLOCAL QoreListNode* spliceIntern(size_t offset, size_t len, const QoreValue l, bool extract,
            ExceptionSink* xsink, LexicalSemanticPolicy policy = {}) {
        auto check = [&](ValueHolder& value) {
            if constexpr (Native) {
                return checkValNative(value, xsink);
            } else if constexpr (Lexical) {
                return checkVal(value, nullptr, xsink, policy);
            } else {
                return checkVal(value, xsink);
            }
        };
        // check type compatibility before modifying the list
        ValueHolder holder(xsink);
        if (l.getType() == NT_LIST) {
            // create a new temporary list and check types first
            const qore_list_private* sl = l.get<QoreListNode>()->priv;
            // the checks can run code
            ReferenceHolder<QoreListNode> sl_copy(sl->copyIfDesignated(), xsink);
            if (sl_copy) [[unlikely]] {
                sl = sl_copy->priv;
            }
            QoreListNode* tmp;
            holder = tmp = sl->getCopy();
            tmp->priv->reserve(sl->length);
            // one for all elements: they can share their values
            QoreSharedCopies shared;
            for (size_t i = 0; i < sl->length; ++i) {
                if constexpr (!Native) {
                    if ((i + 1) % 100 == 0 && qore_check_cancel(xsink, "list splice")) {
                        return nullptr;
                    }
                }
                const QoreValue& src = sl->entry[i];
                const bool strip = !complexTypeInfo && isContainer(src);
                ValueHolder eh(strip ? QoreValue() : src.refSelf(), xsink);
                if (strip ? stripSharedVal(src, eh, shared, xsink) : complexTypeInfo && check(eh)) {
                    return nullptr;
                }
                tmp->priv->pushIntern(eh.release());
            }
        } else {
            holder = l.refSelf();
            if (check(holder)) {
                return nullptr;
            }
        }

        //printd(5, "spliceIntern(offset: %d, len: %d, length: %d)\n", offset, len, length);
        size_t end;
        if (len > (length - offset)) {
            end = length;
            len = length - offset;
        } else
            end = offset + len;

        // get number of entries to insert
        // from the temporary list: another thread can have changed the length of the source meanwhile (qore#9670)
        size_t n = l.getType() == NT_LIST ? holder->get<const QoreListNode>()->size() : 1;

        // the storage of this list for the new entries and the list of the removed entries are allocated before the
        // entries are moved: a std::bad_alloc then leaves this list unchanged and releases the new values and the new
        // list (qore#8468)
        if (n > len) {
            size_t add = n - len;
            if (add > MaxListEntries - length) {
                qore_throw_bad_alloc();
            }
            reserve(length + add);
        }
        ReferenceHolder<QoreListNode> rvh(makeRemovedEntryList(len, extract), nullptr);
        copyWeakSharedEntries(offset, end);
        // a single value that a weak reference designates is stored as a copy of its own (qore#7342), which is made
        // before the entries are moved as well: its failure releases the value, which the holder no longer owns
        bool value_scan = false;
        if (l.getType() != NT_LIST) {
            QoreValue v = holder.release();
            value_scan = qore_store_needs_scan(v);
            holder = v;
        }
        QoreListNode* rv = rvh.release();

        // dereference all entries that will be removed or add to return value list; the moves cannot fail
        for (size_t i = offset; i < end; i++) {
            removeEntry(entry[i], rv);
        }

        // difference
        if (n > len) { // make bigger
            size_t ol = length;
            resize(length - len + n);
            // move trailing entries forward if necessary
            if (end != ol) {
                memmove(static_cast<void*>(entry + (end - len + n)), entry + end, sizeof(QoreValue) * (ol - end));
            }
        } else if (len > n) { // make list smaller
            // move the trailing entries down: only the length - end entries after the removed range exist
            memmove(static_cast<void*>(entry + offset + n), entry + end, sizeof(QoreValue) * (length - end));
            // zero out trailing entries
            zeroEntries(length - (len - n), length);
            // resize list
            resize(length - (len - n));
        }

        // add in new entries
        if (l.getType() != NT_LIST) {
            entry[offset] = holder.release();
            if (value_scan) {
                incScanCount(1);
            }
        }
        else {
            qore_list_private* lst = holder->get<const QoreListNode>()->priv;
            // Transfer the references and their scan count together.
            for (size_t i = 0; i < n; ++i) {
                entry[offset + i] = lst->entry[i];
                lst->entry[i].clear();
            }
            obj_count += lst->obj_count;
            lst->obj_count = 0;
            lst->length = 0;
        }

        return rv;
    }

    //! inlined explicitly: the IR interpreter's stores to list elements call it, and GCC's decision to inline it
    //! there depended on the size of the libqore unit (qore#8024)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue& getEntryReference(size_t num) {
        if (num >= length) {
            if (__builtin_expect(num >= MaxListEntries, 0)) {
                qore_throw_bad_alloc();
            }
            resize(num + 1);
        }
        return entry[num];
    }

    DLLLOCAL QoreValue getAndClear(size_t i) {
        if (i >= length) {
            return QoreValue();
        }
        QoreValue rv = entry[i];
        entry[i] = QoreValue();

        if (needs_scan(rv)) {
            incScanCount(-1);
        }

        return rv;
    }

    DLLLOCAL static QoreListNode* getPlainList(QoreListNode* l) {
        if (!l->priv->complexTypeInfo)
            return l;
        // no exception is possible
        ReferenceHolder<QoreListNode> holder(l, nullptr);
        // the list converted to a plain list is a new list, which can be changed also when the list was freed under
        // a weak reference (qore#7199; see copyFreedState())
        QoreListNode* rv = l->priv->copy(true);
        rv->priv->valid = true;
        return rv;
    }

    DLLLOCAL QoreValue swap(qore_offset_t offset, QoreValue val) {
        QoreValue& p = getEntryReference((size_t)offset);

        bool before = needs_scan(p);
        bool after = needs_scan(val);
        if (before) {
            if (!after)
                --obj_count;
        }
        else if (after) {
            ++obj_count;
        }

        QoreValue rv = p;
        p = val;
        // the list is a new owner of a list or hash that it is given, as this store does not test the share
        // (qore#7342), which is recorded (qore#9615)
        qore_weak_source_share(val);

        return rv;
    }

    DLLLOCAL QoreValue takeExists(size_t offset) {
        if (offset >= length) {
            return QoreValue();
        }

        QoreValue rv = entry[offset];
        // Transfer every owned representation, including inline enum references.
        entry[offset].clear();

        // no value of a list whose scan count is zero needs a scan (see QoreListNode::shift()); incScanCount()
        // asserts the count of a value that does
        assert(obj_count || !needs_scan(rv));
        if (obj_count && needs_scan(rv)) {
            incScanCount(-1);
        }

        return rv;
    }

    DLLLOCAL void reserve(size_t num) {
        if (num < length)
            return;
        // make larger
        if (num >= allocated) {
            grow(num);
        }
    }

    //! grows the list's storage to hold \a num entries; memory that cannot be allocated fails the operation with
    //! std::bad_alloc and leaves the list's entries unchanged (the storage was replaced with a null pointer, and the
    //! next write ended the process; qore#7466, #9538)
    DLLLOCAL void grow(size_t num) {
        size_t new_alloc;
        if (__builtin_expect(!computeAllocated(num, new_alloc), 0)) {
            qore_throw_bad_alloc();
        }
        QoreValue* p = static_cast<QoreValue*>(qore_realloc_or_null(static_cast<void*>(entry),
            sizeof(QoreValue) * new_alloc));
        if (__builtin_expect(!p, 0)) {
            qore_throw_bad_alloc();
        }
        entry = p;
        allocated = new_alloc;
        sb.sync(sizeof(QoreValue) * allocated);
    }

    DLLLOCAL void resize(size_t num) {
        if (num < length) { // make smaller
            //entry = (QoreValue*)realloc(entry, sizeof(QoreValue*) * num);
            length = num;
            return;
        }
        // make larger
        if (num >= length) {
            if (num >= allocated) {
                grow(num);
            }
            zeroEntries(length, num);
        }
        length = num;
    }

    DLLLOCAL void zeroEntries(size_t start, size_t end) {
        for (size_t i = start; i < end; ++i) {
            entry[i] = QoreValue();
        }
    }

    //! returns the list for the \a len entries that a splice removes, with its storage, or nullptr if it needs none
    /** A copy of this list's type if the entries are extracted, otherwise a new list if there are entries to remove
    */
    DLLLOCAL QoreListNode* makeRemovedEntryList(size_t len, bool extract) const {
        if (!extract && !len) {
            return nullptr;
        }
        ReferenceHolder<QoreListNode> rv(extract ? getCopy() : new QoreListNode(autoTypeInfo), nullptr);
        if (len) {
            rv->priv->reserve(len);
        }
        return rv.release();
    }

    //! moves an entry to the list of the removed entries; the caller made its storage (makeRemovedEntryList()) and
    //! the copies of the entries that a new holder copies (copyWeakSharedEntries())
    DLLLOCAL void removeEntry(QoreValue& v, QoreListNode* rv) {
        if (needs_scan(v)) {
            incScanCount(-1);
        }
        // makeRemovedEntryList() made the list
        assert(rv);
        rv->priv->pushInternShared(v);
    }

    DLLLOCAL int getLValue(size_t ind, LValueHelper& lvh, bool for_remove, ExceptionSink* xsink);

    //! raises RUNTIME-TYPE-ERROR for an assignment to element \a ind past the end of the list that would leave a gap
    /** the elements between the end of the list and \a ind would have no value (NOTHING), which a declared element
        type that does not take NOTHING refuses (ex: list<int>); an assignment at the end of the list leaves no gap,
        and a list whose element type takes NOTHING (list<*int>, list<auto>, an untyped list) pads the gap
        (qore#6435)

        @return -1 if an exception was raised, 0 if not
    */
    DLLLOCAL int checkAssignmentGap(size_t ind, ExceptionSink* xsink) const {
        return ind <= length || !elementTypeRejectsNothing() ? 0 : raiseAssignmentGapError(ind, xsink);
    }

    //! raises RUNTIME-TYPE-ERROR for delete or remove of element \a ind of a list whose element type does not take
    //! NOTHING held by an lvalue whose declared type \a holder_type requires the element type (qore#6435)
    DLLLOCAL void raiseElementRemovalError(size_t ind, bool for_del, const QoreTypeInfo* holder_type,
            ExceptionSink* xsink) const;

    //! Raises LIST-ERROR for delete or remove that removes nothing from a list freed under a weak reference or from a
    //! copy of one (qore#7163), which is empty; the removers call it only when they remove nothing (qore#7306)
    /** @return -1 if the list cannot be changed and LIST-ERROR was raised, 0 if not
    */
    DLLLOCAL int checkRemovalValid(ExceptionSink* xsink) {
        // a list whose last reference was released is empty, and so is a copy of it
        assert(valid || !length);
        return checkValid(xsink);
    }

    //! QoreListNode::extract(ptrdiff_t, ptrdiff_t) for a list that can be shared: the list of a weak reference,
    //! which a remove changes in place (qore#7306)
    DLLLOCAL QoreListNode* extract(ptrdiff_t offset, ptrdiff_t len);

    //! Reverses the entries of this list in place without allocating memory (qore#9538)
    DLLLOCAL void reverseInPlace() noexcept {
        for (size_t i = 0, j = length - 1; i < j; ++i, --j) {
            std::swap(entry[i], entry[j]);
        }
    }

    //! Extracts up to \a count entries starting at \a offset, appends \a pad NOTHING entries (for
    //! %broken-list-range removals past the end of the list), and reverses the result in place when \a reverse
    //! is true.  Reserves the full final result storage before mutating this list so any allocation failure
    //! leaves this list unchanged and leaks nothing (qore#9538).
    DLLLOCAL QoreListNode* extractRange(size_t offset, size_t count, size_t pad, bool reverse) {
        size_t n_offset = offset > length ? length : offset;
        size_t avail = length - n_offset;
        size_t n_len = count > avail ? avail : count;
        if (pad > MaxListEntries || n_len > MaxListEntries - pad) {
            qore_throw_bad_alloc();
        }
        size_t total_len = n_len + pad;

        // Allocate the actual result list, reserve its full final capacity, and compute its or-nothing element
        // type BEFORE mutating this list so any std::bad_alloc leaves this list unchanged and releases rvh.
        ReferenceHolder<QoreListNode> rvh(getCopy(), nullptr);
        if (total_len) {
            rvh->priv->reserve(total_len);
        }
        if (pad) {
            // the elements past the end of the list are NOTHING, so the removed list has the or-nothing element
            // type of the list (list<*int> for a list<int>), as a range past the end of a list does (qore#6434)
            rvh->priv->setOrNothingElementType();
        }
        if (n_len) {
            copyWeakSharedEntries(n_offset, n_offset + n_len);
        }
        QoreListNode* rv = rvh.release();

        // Everything below is noexcept: no allocations occur after this point.
        if (n_len) {
            size_t end = n_offset + n_len;
            for (size_t i = n_offset; i < end; ++i) {
                removeEntry(entry[i], rv);
            }
            if (end != length) {
                memmove(static_cast<void*>(entry + n_offset), entry + end, sizeof(QoreValue) * (length - end));
            }
            zeroEntries(length - n_len, length);
            // Shrinking length never allocates
            resize(length - n_len);
        }

        if (pad) {
            assert(rv->priv->allocated >= total_len);
            rv->priv->zeroEntries(n_len, total_len);
            rv->priv->length = total_len;
        }

        if (reverse && total_len > 1) {
            rv->priv->reverseInPlace();
        }

        return rv;
    }

    //! raises RUNTIME-TYPE-ERROR for delete or remove of element \a ind of a list whose element type does not take
    //! NOTHING reached through a weak reference, which keeps the type that its owners declared (qore#7306)
    DLLLOCAL void raiseWeakElementRemovalError(size_t ind, bool for_del, ExceptionSink* xsink) const;

    //! makes the element type of the list its or-nothing type (list<*int> for a list<int>) if its element type does
    //! not take NOTHING, as for delete or remove of an element of a list held by an lvalue that allows it (qore#6435)
    //! and for the list that remove of a range past the end of a list gives (qore#6434)
    DLLLOCAL void setOrNothingElementType() {
        if (complexTypeInfo) {
            complexTypeInfo = QoreTypeInfo::getOrNothingListType(complexTypeInfo);
        }
    }

    //! returns true if the element type of the list does not take NOTHING
    DLLLOCAL bool elementTypeRejectsNothing() const {
        return complexTypeInfo && !QoreTypeInfo::listElementTakesNothing(complexTypeInfo);
    }

private:
    //! raises the error of checkAssignmentGap() for a list whose element type does not take NOTHING
    DLLLOCAL __attribute__((noinline, cold)) int raiseAssignmentGapError(size_t ind, ExceptionSink* xsink) const;


public:

    //! sorts the list with a stable merge sort that makes O(n log n) comparisons for any input, with a binary insertion
    //! sort for short runs and one scratch buffer (qore#9332); returns -1 if an exception was raised, when the list
    //! holds the same entries in an unspecified order
    DLLLOCAL int mergesort(const ResolvedCallReferenceNode* fr, bool ascending, ExceptionSink* xsink);

    DLLLOCAL void incScanCount(int dt) {
        assert(dt);
        assert(obj_count || (dt > 0));
        //printd(5, "qore_list_private::incScanCount() this: %p dt: %d: %d -> %d\n", this, dt, obj_count, obj_count + dt);
        obj_count += dt;
    }

    DLLLOCAL QoreListNode* eval(ExceptionSink* xsink);

    DLLLOCAL void setCallArgEvalMap(std::vector<size_t>&& pos_map, size_t result_size) {
        eval_pos_map = std::make_unique<std::vector<size_t>>(std::move(pos_map));
        eval_result_size = result_size;
    }

    DLLLOCAL bool hasCallArgEvalMap() const {
        return static_cast<bool>(eval_pos_map);
    }

    //! gives this list (a copy of the argument list of a named call) the parameter positions of the arguments of
    //! \a src, if any
    DLLLOCAL void copyCallArgEvalMap(const qore_list_private& src) {
        if (src.eval_pos_map) {
            eval_pos_map = std::make_unique<std::vector<size_t>>(*src.eval_pos_map);
            eval_result_size = src.eval_result_size;
        }
    }

    DLLLOCAL bool callArgEvalMapHasHoles() const {
        return eval_pos_map && eval_pos_map->size() < eval_result_size;
    }

    DLLLOCAL const std::vector<size_t>* getCallArgEvalMap() const {
        return eval_pos_map.get();
    }

    DLLLOCAL size_t getCallArgEvalResultSize() const {
        return eval_result_size;
    }

    DLLLOCAL bool weakDeref() {
        if (weakRefs.ROdereference()) {
            return true;
        }
        return false;
    }

    //! Frees the next entry of a list whose reference count has reached zero
    /** @param l the list
        @param next the index of the next entry, which is incremented before the entry is freed
        @param xsink for exceptions raised while freeing the entry

        @return false if all entries have been freed
    */
    DLLLOCAL static bool freeNextEntry(QoreListNode& l, size_t& next, ExceptionSink* xsink) {
        qore_list_private* p = l.priv;
        if (next == p->length) {
            return false;
        }
        QoreValue& entry = p->entry[next++];
        qore_container_free_helper::freeEntry(entry, xsink);
        return true;
    }

    //! Finishes freeing a list after its entries have been freed
    DLLLOCAL static void finishFree(QoreListNode& l) {
        qore_list_private* p = l.priv;
        p->length = 0;
        p->obj_count = 0;
        if (!p->weak_hold) {
            // no weak holder can take a reference to the list (see QoreContainerWeakRefs)
            delete &l;
            return;
        }
        // its weak holders keep the node allocated, and must read it as an empty list, not as the entries that no
        // longer exist
        p->valid = false;
        p->freed = true;
        l.weakDeref();
    }

    //! Returns a new reference to a list that a weak reference holds, or a new empty list that cannot be changed if
    //! its last reference was released (qore#7198; see WeakListReferenceNode::lock())
    /** A reference is never taken to a list whose free has started: its count is zero then, or its weak holders hold
        one reference of their own (\c weak_hold, see QoreContainerWeakRefs), which is taken after \c weak_hold is
        set; a reference taken while the list is referenced keeps its free from starting.  So \c weak_hold is read
        after the count was raised from a value that is not zero: either its value is that of the free, or no free can
        set it meanwhile.
    */
    DLLLOCAL static QoreListNode* lockWeak(QoreListNode& l) {
        // the reference is taken as QoreReferenceCounter::optRef() takes it, inline
        int count = l.references.load();
        while (count > 0) {
            if (l.references.compare_exchange_weak(count, count + 1)) {
                return !l.priv->weak_hold ? &l : lockWeakFreeing(l);
            }
        }
        return getFreedStandIn(l);
    }

    //! Releases the reference that lockWeak() took to a list whose free has started, and returns a new empty list
    /** The reference is not the list's last, as the caller holds a weak reference, and therefore its weak holders hold
        theirs.
    */
    DLLLOCAL static __attribute__((noinline)) QoreListNode* lockWeakFreeing(QoreListNode& l) {
#ifdef DEBUG
        bool last =
#endif
        l.ROdereference();
        assert(!last);
        return getFreedStandIn(l);
    }

    //! Returns a new empty list with the type of a list whose last reference was released, which cannot be changed
    //! (qore#7198; see lockWeak())
    DLLLOCAL static __attribute__((noinline)) QoreListNode* getFreedStandIn(const QoreListNode& l) {
        QoreListNode* rv = l.priv->getCopy();
        rv->priv->valid = false;
        return rv;
    }

    DLLLOCAL static void setNeedsEval(QoreListNode& l) {
        l.needs_eval_flag = true;
        l.value = false;
    }

    DLLLOCAL static int parseInitComplexListInitialization(const QoreProgramLocation* loc,
            QoreParseContext& parse_context, QoreParseListNode* args, QoreValue& new_args);

    DLLLOCAL static int parseInitListInitialization(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            QoreParseListNode* args, QoreValue& new_args, int& err);

    DLLLOCAL static int parseCheckComplexListInitialization(const QoreProgramLocation* loc,
            const QoreTypeInfo* typeInfo, const QoreTypeInfo* expTypeInfo, const QoreValue exp,
            const char* context_action, bool strict_check = true);

    DLLLOCAL static int parseCheckTypedAssignment(const QoreProgramLocation* loc, const QoreValue arg,
            const QoreTypeInfo* vti, const char* context_action, bool strict_check = true);

    DLLLOCAL static QoreListNode* newComplexList(const QoreTypeInfo* typeInfo, const QoreValue args,
            ExceptionSink* xsink, LexicalSemanticPolicy policy);

    DLLLOCAL static QoreListNode* newComplexList(const QoreTypeInfo* typeInfo, const QoreValue args,
            ExceptionSink* xsink);

    // caller owns any reference in "init"
    DLLLOCAL static QoreListNode* newComplexListFromValue(const QoreTypeInfo* typeInfo, QoreValue init,
            ExceptionSink* xsink);

    DLLLOCAL static QoreListNode* newComplexListFromValue(const QoreTypeInfo* typeInfo, QoreValue init,
            ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! returns a typed list made by its constructor from the list of its arguments, which are its elements
    /** an argument that is not a valid element raises the error of getConstructorArgErrorDesc(), as at parse time
        (issue #6172); the caller owns any reference in "args"
    */
    DLLLOCAL static QoreListNode* newComplexListFromArgs(const QoreTypeInfo* typeInfo, QoreValue args,
            ExceptionSink* xsink);

    DLLLOCAL static QoreListNode* newComplexListFromArgs(const QoreTypeInfo* typeInfo, QoreValue args,
            ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! returns the description of the error of an argument of the constructor of a typed list that is not a valid
    //! element of the list, the same at parse time and at run time (issue #6172)
    /** @param vti the element type of the list
        @param index the position of the argument (from 0)
        @param arg_ti the type of the argument
    */
    DLLLOCAL static QoreStringNode* getConstructorArgErrorDesc(const QoreTypeInfo* vti, size_t index,
            const QoreTypeInfo* arg_ti);

    //! checks the arguments of the constructor of a typed list at parse time: they are the elements of the list
    DLLLOCAL static int parseCheckConstructorArgs(const QoreProgramLocation* loc, const QoreTypeInfo* vti,
            const QoreTypeInfo* args_type_info, const QoreValue args);

    template <bool Lexical>
    DLLLOCAL static QoreListNode* newComplexListFromValueImpl(const QoreTypeInfo* typeInfo, QoreValue init,
            ExceptionSink* xsink, LexicalSemanticPolicy policy, bool ctor_args = false);

    //! checks an argument of the constructor of a typed list at run time and converts it to the element type
    /** @return 0 for OK, -1 if an exception was raised
    */
    template <bool Lexical>
    DLLLOCAL static int acceptConstructorArg(const QoreTypeInfo* vti, size_t index, QoreValue& arg,
            ExceptionSink* xsink, LexicalSemanticPolicy policy);

    DLLLOCAL static const qore_list_private* get(const QoreListNode& l) {
        return l.priv;
    }

    DLLLOCAL static qore_list_private* get(QoreListNode& l) {
        return l.priv;
    }

    DLLLOCAL static const qore_list_private* get(const QoreListNode* l) {
        return l ? l->priv : nullptr;
    }

    DLLLOCAL static qore_list_private* get(QoreListNode* l) {
        return l ? l->priv : nullptr;
    }

    DLLLOCAL bool isFinalized() const {
        return finalized;
    }

    DLLLOCAL void setFinalized() {
        finalized = true;
    }

    DLLLOCAL bool isVariableList() const {
        return vlist;
    }

    DLLLOCAL void setVariableList() {
        vlist = true;
    }

    //! Returns the byte offset of \c valid in the private data (QoreValueLayout, qore#7850)
    DLLLOCAL static size_t validOffset() {
        QoreListNode* c = new QoreListNode;
        size_t off = reinterpret_cast<const char*>(&c->priv->valid) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
        return off;
    }

    //! the byte offset of length in the private data of a list, which the inline size of a list in compiled code reads
    //! (QoreValueLayout::list_length_offset)
    DLLLOCAL static size_t lengthOffset() {
        QoreListNode* c = new QoreListNode;
        size_t off = reinterpret_cast<const char*>(&c->priv->length) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
        return off;
    }

    //! the byte offset of entry (the address of the values) in the private data of a list, which the inline element
    //! read of compiled code reads (QoreValueLayout::list_entry_offset)
    DLLLOCAL static size_t entryOffset() {
        QoreListNode* c = new QoreListNode;
        size_t off = reinterpret_cast<const char*>(&c->priv->entry) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
        return off;
    }

    //! the offsets of the private data in the node and of weak_holders in it, for the inline weak share test of JIT and
    //! AOT code (QoreValueLayout, qore#7342)
    DLLLOCAL static void weakSharedOffsets(size_t& priv_off, size_t& holders_off) {
        QoreListNode* c = new QoreListNode;
        priv_off = reinterpret_cast<const char*>(&c->priv) - reinterpret_cast<const char*>(c);
        holders_off = reinterpret_cast<const char*>(&c->priv->weak_holders) - reinterpret_cast<const char*>(c->priv);
        c->deref(nullptr);
    }

    //! returns true if a share of the list gives the new holder a copy (see weak_holders); sequentially consistent
    //! (see qore_weak_container_holders)
    DLLLOCAL static bool weakShared(const QoreListNode& c) {
        return QoreWeakSourceWord::counted(c.priv->weak_holders);
    }

    //! raises (\a dt = 1) or releases (\a dt = -1) the count of the weak references that designate the list
    /** The release of the last one also clears the marks of QoreWeakSourceWord in the same step, so that a mark is
        never seen without a count (qore#9615)
    */
    DLLLOCAL static void weakHolder(const QoreListNode& c, int dt) {
        if (dt > 0) {
            QoreWeakSourceWord::add(c.priv->weak_holders);
            c.priv->weak_designations.fetch_add(1, std::memory_order_release);
        } else {
            assert(c.priv->weak_designations.load(std::memory_order_relaxed));
            c.priv->weak_designations.fetch_sub(1, std::memory_order_relaxed);
            QoreWeakSourceWord::release(c.priv->weak_holders);
        }
    }

    //! returns true if a weak reference that exists designates the list; the caller holds a count in weak_holders
    DLLLOCAL static bool weakDesignated(const QoreListNode& c) {
        return c.priv->weak_designations.load(std::memory_order_acquire);
    }

    //! returns the weak_holders word of the list, for the designation of a weak assignment (QoreWeakSourceWord,
    //! qore#9615)
    DLLLOCAL static std::atomic<unsigned>& weakHoldersWord(const QoreListNode& c) {
        return c.priv->weak_holders;
    }

    //! returns true if the list needs a scan: it holds a value that needs one, or it is pinned (qore#7318)
    DLLLOCAL static bool needsScan(const QoreListNode& l) {
        return l.priv->obj_count || l.priv->weak_pinned.load(std::memory_order_relaxed);
    }

    //! pins the list (see weak_pinned)
    DLLLOCAL static void pin(const QoreListNode& l) {
        l.priv->weak_pinned.store(true, std::memory_order_relaxed);
        // and in the word that the readers test (qore#9670)
        QoreWeakSourceWord::pin(l.priv->weak_holders);
    }

    //! returns true if the list is pinned (see weak_pinned)
    DLLLOCAL static bool isPinned(const QoreListNode& l) {
        return l.priv->weak_pinned.load(std::memory_order_relaxed);
    }

    //! marks the pinned list as part of a registered graph (see weak_registered); release: a thread that sees the mark
    //! sees the registration that made it
    DLLLOCAL static void markWeakRegistered(const QoreListNode& l) {
        assert(l.priv->weak_pinned.load(std::memory_order_relaxed));
        l.priv->weak_registered.store(true, std::memory_order_release);
    }

    //! returns true if the list is part of a registered graph (see weak_registered)
    DLLLOCAL static bool isWeakRegistered(const QoreListNode& l) {
        return l.priv->weak_registered.load(std::memory_order_acquire);
    }

    //! returns the count of the commits of changes made to the list through weak references (see weak_commits)
    DLLLOCAL static uint16_t weakCommits(const QoreListNode& l) {
        return l.priv->weak_commits.load(std::memory_order_acquire);
    }

    //! counts a commit of a change made to the list through weak references (see weak_commits)
    DLLLOCAL static void noteWeakCommit(const QoreListNode& l) {
        l.priv->weak_commits.fetch_add(1, std::memory_order_acq_rel);
    }

    //! makes room in \a l for the elements of \a c (see applyContents()); may throw std::bad_alloc, with \a l
    //! unchanged
    DLLLOCAL static void reserveContents(QoreListNode& l, const QoreListNode& c) {
        qore_list_private* a = l.priv;
        if (c.priv->length > a->allocated) {
            a->grow(c.priv->length);
        }
    }

    //! gives \a l the elements of \a c, a copy of \a l that a change made through a weak reference changed (the commit
    //! of LValueHelper::WeakRegisteredWrite, qore#8936), in place, as the change would have made them in \a l
    /** An element takes the value of the element of \a c at its index, the elements beyond the length of \a c are
        removed, and those that only \a c has are added.  An element for which \a keep(<element of \a c>, <element
        of \a l>) returns true is left as it is: a list or hash that the change copied from the one that \a l holds
        at the same index, which the caller changes in place in turn, so \a l keeps holding it.  \a l takes
        references of its own to the other values of \a c, which keeps them (the value of the operation).  The values that \a l no longer holds are appended to \a released, which the caller releases with
        no lock held; \a released has room for every value of \a l, and \a l room for the elements of \a c
        (reserveContents()): nothing fails
    */
    template <typename K>
    DLLLOCAL static void applyContents(QoreListNode& l, const QoreListNode& c, K&& keep,
            std::vector<QoreValue>& released) noexcept {
        qore_list_private* a = l.priv;
        const qore_list_private* b = c.priv;
        assert(a->allocated >= b->length);
        assert(released.capacity() - released.size() >= a->length);
        size_t common = a->length < b->length ? a->length : b->length;
        int dt = 0;
        for (size_t i = 0; i < common; ++i) {
            const QoreValue nv = b->entry[i];
            if (nv.rawBits() != a->entry[i].rawBits() && !keep(nv, a->entry[i])) {
                QoreValue old = a->entry[i];
                a->entry[i] = nv.needsRef() ? nv.refSelf() : nv;
                dt += (needs_scan(a->entry[i]) ? 1 : 0) - (needs_scan(old) ? 1 : 0);
                released.push_back(old);
            }
        }
        for (size_t i = common; i < a->length; ++i) {
            if (needs_scan(a->entry[i])) {
                --dt;
            }
            released.push_back(a->entry[i]);
            a->entry[i] = QoreValue();
        }
        for (size_t i = common; i < b->length; ++i) {
            const QoreValue nv = b->entry[i];
            a->entry[i] = nv.needsRef() ? nv.refSelf() : nv;
            if (needs_scan(a->entry[i])) {
                ++dt;
            }
        }
        a->length = b->length;
        if (dt) {
            a->incScanCount(dt);
        }
    }

    //! counts the elements of \a l that need a scan again
    /** For the original of a copy that applyContents() gives it: an element that both hold can have been pinned since
        the copy was made, which the write counted in the copy only (qore#9052)
    */
    DLLLOCAL static void recountScan(const QoreListNode& l) {
        unsigned count = 0;
        for (size_t i = 0; i < l.priv->length; ++i) {
            if (needs_scan(l.priv->entry[i])) {
                ++count;
            }
        }
        l.priv->obj_count = count;
    }

    //! marks the list as reached by a process-wide registration or a publication (see registry_reached)
    DLLLOCAL static void markRegistryReached(const QoreListNode& l) {
        l.priv->registry_reached.store(true, std::memory_order_release);
    }

    //! returns true if the list has the mark of markRegistryReached()
    DLLLOCAL static bool isRegistryReached(const QoreListNode& l) {
        return l.priv->registry_reached.load(std::memory_order_acquire);
    }

    //! marks the list as reached by a member of an object with the rule of lent objects (see lent_reached)
    DLLLOCAL static void markLentReached(const QoreListNode& l) {
        l.priv->lent_reached.store(true, std::memory_order_release);
    }

    //! returns true if the list has the mark of markLentReached()
    DLLLOCAL static bool isLentReached(const QoreListNode& l) {
        return l.priv->lent_reached.load(std::memory_order_acquire);
    }

    DLLLOCAL static unsigned getScanCount(const QoreListNode& l) {
        return l.priv->obj_count;
    }

    DLLLOCAL static void incScanCount(const QoreListNode& l, int dt) {
        l.priv->incScanCount(dt);
    }
};

//! Tracks a conversion that updates an entry through a reference, including its exceptional exits.
class QoreListEntryEdit {
public:
    DLLLOCAL QoreListEntryEdit(qore_list_private& list, size_t index)
            : list(list), value(list.getEntryReference(index)), scanned(list.entryNeedsScan(value)) {
    }

    DLLLOCAL ~QoreListEntryEdit() {
        bool now = needs_scan(value);
        if (now != scanned) {
            list.incScanCount(now ? 1 : -1);
        }
    }

    QoreListEntryEdit(const QoreListEntryEdit&) = delete;
    QoreListEntryEdit& operator=(const QoreListEntryEdit&) = delete;

    DLLLOCAL QoreValue& get() { return value; }

private:
    qore_list_private& list;
    QoreValue& value;
    bool scanned;
};

#endif
