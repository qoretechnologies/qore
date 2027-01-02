/*
    QoreTypeInfo.cpp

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

#include <qore/Qore.h>
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreArithmeticParseType.h"
#include <qore/QoreRWLock.h>
#include <cerrno>
#include <climits>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QorePlainElementCopies.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/Function.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/QorePluginRegistry.h"
#include "qore/intern/QoreTypeSpecMatchRegistry.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/QoreHashIterator.h"
#include "qore/QoreIteratorBase.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreBufferNodePrivate.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreTeardownSafeTls.h"
#include "qore/intern/QorePendingClassIntern.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <typeinfo>
#include <unordered_map>

//! The depth to which the walks of a type read the types nested in it, with the type itself at depth 0
/** A declaration that only a type nested more deeply names is not found: a walk has the declarations found up to this
    depth then, and addCheckedTargets() reports that it stopped
*/
static constexpr int QORE_TYPE_WALK_MAX_DEPTH = 128;

// the builtin types are never destroyed: code run at exit (the Program of a module that a static object deletes
// at exit()) can still match types (qore#8450); the pointers below are still constant-initialized
static const QoreNeverDestroyed<QoreAnyTypeInfo> staticAnyTypeInfo;
static const QoreNeverDestroyed<QoreAutoTypeInfo> staticAutoTypeInfo;
static const QoreNeverDestroyed<QoreAutoNoNarrowTypeInfo> staticAutoNoNarrowTypeInfo;

static const QoreNeverDestroyed<QoreBigIntTypeInfo> staticBigIntTypeInfo;
static const QoreNeverDestroyed<QoreBigIntOrNothingTypeInfo> staticBigIntOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreStringTypeInfo> staticStringTypeInfo;
static const QoreNeverDestroyed<QoreStringOrNothingTypeInfo> staticStringOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreBoolTypeInfo> staticBoolTypeInfo;
static const QoreNeverDestroyed<QoreBoolOrNothingTypeInfo> staticBoolOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreCharTypeInfo> staticCharTypeInfo;
static const QoreNeverDestroyed<QoreCharOrNothingTypeInfo> staticCharOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreBinaryTypeInfo> staticBinaryTypeInfo;
static const QoreNeverDestroyed<QoreBinaryOrNothingTypeInfo> staticBinaryOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftBinaryTypeInfo> staticSoftBinaryTypeInfo;
static const QoreNeverDestroyed<QoreSoftBinaryOrNothingTypeInfo> staticSoftBinaryOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreHexBinaryTypeInfo> staticHexBinaryTypeInfo;
static const QoreNeverDestroyed<QoreHexBinaryOrNothingTypeInfo> staticHexBinaryOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreBase64BinaryTypeInfo> staticBase64BinaryTypeInfo;
static const QoreNeverDestroyed<QoreBase64BinaryOrNothingTypeInfo> staticBase64BinaryOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreBase64UrlBinaryTypeInfo> staticBase64UrlBinaryTypeInfo;
static const QoreNeverDestroyed<QoreBase64UrlBinaryOrNothingTypeInfo> staticBase64UrlBinaryOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreObjectTypeInfo> staticObjectTypeInfo;
static const QoreNeverDestroyed<QoreObjectOrNothingTypeInfo> staticObjectOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreDateTypeInfo> staticDateTypeInfo;
static const QoreNeverDestroyed<QoreDateOrNothingTypeInfo> staticDateOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreAbsoluteDateTypeInfo> staticAbsoluteDateTypeInfo;
static const QoreNeverDestroyed<QoreAbsoluteDateOrNothingTypeInfo> staticAbsoluteDateOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreRelativeDateTypeInfo> staticRelativeDateTypeInfo;
static const QoreNeverDestroyed<QoreRelativeDateOrNothingTypeInfo> staticRelativeDateOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreHashTypeInfo> staticHashTypeInfo;
static const QoreNeverDestroyed<QoreHashOrNothingTypeInfo> staticHashOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreEmptyHashTypeInfo> staticEmptyHashTypeInfo;

static const QoreNeverDestroyed<QoreAutoHashTypeInfo> staticAutoHashTypeInfo;
static const QoreNeverDestroyed<QoreAutoHashOrNothingTypeInfo> staticAutoHashOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreAutoNoNarrowHashTypeInfo> staticAutoNoNarrowHashTypeInfo;
static const QoreNeverDestroyed<QoreAutoNoNarrowHashOrNothingTypeInfo> staticAutoNoNarrowHashOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreListTypeInfo> staticListTypeInfo;
static const QoreNeverDestroyed<QoreListOrNothingTypeInfo> staticListOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreEmptyListTypeInfo> staticEmptyListTypeInfo;

static const QoreNeverDestroyed<QoreBufferTypeInfo> staticBufferTypeInfo;
static const QoreNeverDestroyed<QoreBufferOrNothingTypeInfo> staticBufferOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreAutoListTypeInfo> staticAutoListTypeInfo;
static const QoreNeverDestroyed<QoreAutoListOrNothingTypeInfo> staticAutoListOrNothingTypeInfo;
static const QoreNeverDestroyed<QoreAutoNoNarrowListTypeInfo> staticAutoNoNarrowListTypeInfo;
static const QoreNeverDestroyed<QoreAutoNoNarrowListOrNothingTypeInfo> staticAutoNoNarrowListOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreNothingTypeInfo> staticNothingTypeInfo;

static const QoreNeverDestroyed<QoreNullTypeInfo> staticNullTypeInfo;
static const QoreNeverDestroyed<QoreNullOrNothingTypeInfo> staticNullOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreClosureTypeInfo> staticClosureTypeInfo;
static const QoreNeverDestroyed<QoreClosureOrNothingTypeInfo> staticClosureOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreCallReferenceTypeInfo> staticCallReferenceTypeInfo;
static const QoreNeverDestroyed<QoreCallReferenceOrNothingTypeInfo> staticCallReferenceOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreReferenceTypeInfo> staticReferenceTypeInfo;
static const QoreNeverDestroyed<QoreReferenceOrNothingTypeInfo> staticReferenceOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreHardReferenceTypeInfo> staticHardReferenceTypeInfo;
static const QoreNeverDestroyed<QoreHardReferenceOrNothingTypeInfo> staticHardReferenceOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreNumberTypeInfo> staticNumberTypeInfo;
static const QoreNeverDestroyed<QoreNumberOrNothingTypeInfo> staticNumberOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreFloatTypeInfo> staticFloatTypeInfo;
static const QoreNeverDestroyed<QoreFloatOrNothingTypeInfo> staticFloatOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreCodeTypeInfo> staticCodeTypeInfo;
static const QoreNeverDestroyed<QoreCodeOrNothingTypeInfo> staticCodeOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreDataTypeInfo> staticDataTypeInfo;
static const QoreNeverDestroyed<QoreDataOrNothingTypeInfo> staticDataOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftBigIntTypeInfo> staticSoftBigIntTypeInfo;
static const QoreNeverDestroyed<QoreSoftBigIntOrNothingTypeInfo> staticSoftBigIntOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftFloatTypeInfo> staticSoftFloatTypeInfo;
static const QoreNeverDestroyed<QoreSoftFloatOrNothingTypeInfo> staticSoftFloatOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftNumberTypeInfo> staticSoftNumberTypeInfo;
static const QoreNeverDestroyed<QoreSoftNumberOrNothingTypeInfo> staticSoftNumberOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftBoolTypeInfo> staticSoftBoolTypeInfo;
static const QoreNeverDestroyed<QoreSoftBoolOrNothingTypeInfo> staticSoftBoolOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftCharTypeInfo> staticSoftCharTypeInfo;
static const QoreNeverDestroyed<QoreSoftCharOrNothingTypeInfo> staticSoftCharOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftStringTypeInfo> staticSoftStringTypeInfo;
static const QoreNeverDestroyed<QoreSoftStringOrNothingTypeInfo> staticSoftStringOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftDateTypeInfo> staticSoftDateTypeInfo;
static const QoreNeverDestroyed<QoreSoftDateOrNothingTypeInfo> staticSoftDateOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftListTypeInfo> staticSoftListTypeInfo;
static const QoreNeverDestroyed<QoreSoftListOrNothingTypeInfo> staticSoftListOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreSoftAutoListTypeInfo> staticSoftAutoListTypeInfo;
static const QoreNeverDestroyed<QoreSoftAutoListOrNothingTypeInfo> staticSoftAutoListOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreTimeoutTypeInfo> staticTimeoutTypeInfo;
static const QoreNeverDestroyed<QoreTimeoutOrNothingTypeInfo> staticTimeoutOrNothingTypeInfo;

static const QoreNeverDestroyed<QoreIntOrFloatTypeInfo> staticIntOrFloatTypeInfo;

static const QoreNeverDestroyed<QoreIntFloatOrNumberTypeInfo> staticIntFloatOrNumberTypeInfo;

static const QoreNeverDestroyed<QoreFloatOrNumberTypeInfo> staticFloatOrNumberTypeInfo;

const QoreTypeInfo* anyTypeInfo = &staticAnyTypeInfo.value,
   *autoTypeInfo = &staticAutoTypeInfo.value,
   *autoNoNarrowTypeInfo = &staticAutoNoNarrowTypeInfo.value,
   *bigIntTypeInfo = &staticBigIntTypeInfo.value,
   *floatTypeInfo = &staticFloatTypeInfo.value,
   *boolTypeInfo = &staticBoolTypeInfo.value,
   *charTypeInfo = &staticCharTypeInfo.value,
   *stringTypeInfo = &staticStringTypeInfo.value,
   *binaryTypeInfo = &staticBinaryTypeInfo.value,
   *dateTypeInfo = &staticDateTypeInfo.value,
   *dateAbsoluteTypeInfo = &staticAbsoluteDateTypeInfo.value,
   *dateRelativeTypeInfo = &staticRelativeDateTypeInfo.value,
   *objectTypeInfo = &staticObjectTypeInfo.value,
   *hashTypeInfo = &staticHashTypeInfo.value,
   *emptyHashTypeInfo = &staticEmptyHashTypeInfo.value,
   *autoHashTypeInfo = &staticAutoHashTypeInfo.value,
   *autoNoNarrowHashTypeInfo = &staticAutoNoNarrowHashTypeInfo.value,
   *listTypeInfo = &staticListTypeInfo.value,
   *bufferTypeInfo = &staticBufferTypeInfo.value,
   *autoListTypeInfo = &staticAutoListTypeInfo.value,
   *autoNoNarrowListTypeInfo = &staticAutoNoNarrowListTypeInfo.value,
   *emptyListTypeInfo = &staticEmptyListTypeInfo.value,
   *nothingTypeInfo = &staticNothingTypeInfo.value,
   *nullTypeInfo = &staticNullTypeInfo.value,
   *numberTypeInfo = &staticNumberTypeInfo.value,
   *runTimeClosureTypeInfo = &staticClosureTypeInfo.value,
   *callReferenceTypeInfo = &staticCallReferenceTypeInfo.value,
   *referenceTypeInfo = &staticReferenceTypeInfo.value,
   *codeTypeInfo = &staticCodeTypeInfo.value,
   *hexBinaryTypeInfo = &staticHexBinaryTypeInfo.value,
   *base64BinaryTypeInfo = &staticBase64BinaryTypeInfo.value,
   *base64UrlBinaryTypeInfo = &staticBase64UrlBinaryTypeInfo.value,
   *softBinaryTypeInfo = &staticSoftBinaryTypeInfo.value,
   *softBigIntTypeInfo = &staticSoftBigIntTypeInfo.value,
   *softFloatTypeInfo = &staticSoftFloatTypeInfo.value,
   *softNumberTypeInfo = &staticSoftNumberTypeInfo.value,
   *softBoolTypeInfo = &staticSoftBoolTypeInfo.value,
   *softCharTypeInfo = &staticSoftCharTypeInfo.value,
   *softStringTypeInfo = &staticSoftStringTypeInfo.value,
   *softDateTypeInfo = &staticSoftDateTypeInfo.value,
   *softListTypeInfo = &staticSoftListTypeInfo.value,
   *softAutoListTypeInfo = &staticSoftAutoListTypeInfo.value,
   *dataTypeInfo = &staticDataTypeInfo.value,
   *timeoutTypeInfo = &staticTimeoutTypeInfo.value,
   *bigIntOrFloatTypeInfo = &staticIntOrFloatTypeInfo.value,
   *bigIntFloatOrNumberTypeInfo = &staticIntFloatOrNumberTypeInfo.value,
   *floatOrNumberTypeInfo = &staticFloatOrNumberTypeInfo.value,

   *bigIntOrNothingTypeInfo = &staticBigIntOrNothingTypeInfo.value,
   *floatOrNothingTypeInfo = &staticFloatOrNothingTypeInfo.value,
   *numberOrNothingTypeInfo = &staticNumberOrNothingTypeInfo.value,
   *stringOrNothingTypeInfo = &staticStringOrNothingTypeInfo.value,
   *boolOrNothingTypeInfo = &staticBoolOrNothingTypeInfo.value,
   *charOrNothingTypeInfo = &staticCharOrNothingTypeInfo.value,
   *binaryOrNothingTypeInfo = &staticBinaryOrNothingTypeInfo.value,
   *objectOrNothingTypeInfo = &staticObjectOrNothingTypeInfo.value,
   *dateOrNothingTypeInfo = &staticDateOrNothingTypeInfo.value,
   *dateAbsoluteOrNothingTypeInfo = &staticAbsoluteDateOrNothingTypeInfo.value,
   *dateRelativeOrNothingTypeInfo = &staticRelativeDateOrNothingTypeInfo.value,
   *hashOrNothingTypeInfo = &staticHashOrNothingTypeInfo.value,
   *autoHashOrNothingTypeInfo = &staticAutoHashOrNothingTypeInfo.value,
   *autoNoNarrowHashOrNothingTypeInfo = &staticAutoNoNarrowHashOrNothingTypeInfo.value,
   *listOrNothingTypeInfo = &staticListOrNothingTypeInfo.value,
   *bufferOrNothingTypeInfo = &staticBufferOrNothingTypeInfo.value,
   *autoListOrNothingTypeInfo = &staticAutoListOrNothingTypeInfo.value,
   *autoNoNarrowListOrNothingTypeInfo = &staticAutoNoNarrowListOrNothingTypeInfo.value,
   *nullOrNothingTypeInfo = &staticNullOrNothingTypeInfo.value,
   *codeOrNothingTypeInfo = &staticCodeOrNothingTypeInfo.value,
   *dataOrNothingTypeInfo = &staticDataOrNothingTypeInfo.value,
   *referenceOrNothingTypeInfo = &staticReferenceOrNothingTypeInfo.value,

   *hexBinaryOrNothingTypeInfo = &staticHexBinaryOrNothingTypeInfo.value,
   *base64BinaryOrNothingTypeInfo = &staticBase64BinaryOrNothingTypeInfo.value,
   *base64UrlBinaryOrNothingTypeInfo = &staticBase64UrlBinaryOrNothingTypeInfo.value,
   *softBinaryOrNothingTypeInfo = &staticSoftBinaryOrNothingTypeInfo.value,
   *softBigIntOrNothingTypeInfo = &staticSoftBigIntOrNothingTypeInfo.value,
   *softFloatOrNothingTypeInfo = &staticSoftFloatOrNothingTypeInfo.value,
   *softNumberOrNothingTypeInfo = &staticSoftNumberOrNothingTypeInfo.value,
   *softBoolOrNothingTypeInfo = &staticSoftBoolOrNothingTypeInfo.value,
   *softCharOrNothingTypeInfo = &staticSoftCharOrNothingTypeInfo.value,
   *softStringOrNothingTypeInfo = &staticSoftStringOrNothingTypeInfo.value,
   *softDateOrNothingTypeInfo = &staticSoftDateOrNothingTypeInfo.value,
   *softListOrNothingTypeInfo = &staticSoftListOrNothingTypeInfo.value,
   *softAutoListOrNothingTypeInfo = &staticSoftAutoListOrNothingTypeInfo.value,
   *timeoutOrNothingTypeInfo = &staticTimeoutOrNothingTypeInfo.value;

QoreListNode* emptyList;
QoreHashNode* emptyHash;
QoreStringNode* NullString;
DateTimeNode* ZeroDate, * OneDate;
QoreNumberNode* ZeroNumber, * NaNumber, * InfinityNumber, * piNumber;

// map from names used when parsing to types
typedef std::map<const char* , const QoreTypeInfo* , ltstr> str_typeinfo_map_t;
static QoreNeverDestroyed<str_typeinfo_map_t> str_typeinfo_map_storage;
static str_typeinfo_map_t& str_typeinfo_map = str_typeinfo_map_storage.value;
static QoreNeverDestroyed<str_typeinfo_map_t> str_ornothingtypeinfo_map_storage;
static str_typeinfo_map_t& str_ornothingtypeinfo_map = str_ornothingtypeinfo_map_storage.value;

// map from types to type info
typedef std::map<qore_type_t, const QoreTypeInfo* > type_typeinfo_map_t;
static QoreNeverDestroyed<type_typeinfo_map_t> type_typeinfo_map_storage;
static type_typeinfo_map_t& type_typeinfo_map = type_typeinfo_map_storage.value;
static QoreNeverDestroyed<type_typeinfo_map_t> type_ornothingtypeinfo_map_storage;
static type_typeinfo_map_t& type_ornothingtypeinfo_map = type_ornothingtypeinfo_map_storage.value;

// global external type map
static QoreNeverDestroyed<type_typeinfo_map_t> extern_type_info_map_storage;
static type_typeinfo_map_t& extern_type_info_map = extern_type_info_map_storage.value;

// map from types to names
typedef std::map<qore_type_t, const char* > type_str_map_t;
static QoreNeverDestroyed<type_str_map_t> type_str_map_storage;
static type_str_map_t& type_str_map = type_str_map_storage.value;

// map from "or nothing" types to simple types
typedef std::map<const QoreTypeInfo*, const QoreTypeInfo*> typeinfo_map_t;
static QoreNeverDestroyed<typeinfo_map_t> typeinfo_or_nothing_map_storage;
static typeinfo_map_t& typeinfo_or_nothing_map = typeinfo_or_nothing_map_storage.value;

// the or-nothing types of the builtin types, found with QoreTypeInfo::getBuiltinOrNothingIndex() - 1; filled by
// init_qore_types() before other threads run
static QoreNeverDestroyed<std::vector<const QoreTypeInfo*>> builtin_or_nothing_types_storage;
static std::vector<const QoreTypeInfo*>& builtin_or_nothing_types = builtin_or_nothing_types_storage.value;

static void set_builtin_or_nothing_type(const QoreTypeInfo* typeInfo, const QoreTypeInfo* orNothingTypeInfo) {
    builtin_or_nothing_types.push_back(orNothingTypeInfo);
    // the index is stored as a 16-bit value; there are a few dozen builtin types
    assert(builtin_or_nothing_types.size() < 0xffff);
    typeInfo->setBuiltinOrNothingIndex(static_cast<uint16_t>(builtin_or_nothing_types.size()));
}

//! Returns the attributes of the complex type lock
/** An error-checking lock in debug builds: a thread that takes it again (ex: that releases the last reference to a
    declaration while it holds it) fails an assertion instead of waiting for itself.  Not where a child process created
    with fork() needs a lock that it can release (see QoreForkThreadLock::child()):
    - with ThreadSanitizer, for its record of the lock
    - with musl, where a thread has a list of the error-checking and recursive locks that it holds.  A lock that is
      initialized again while the forking thread holds it stays in the list; when the thread takes it again, its entry
      refers to itself, and the thread never ends: pthread_exit() goes through the list with a lock of the C library
      held, for which the other threads of the child then wait.  musl defines no macro of its own
*/
static const pthread_mutexattr_t* complex_type_lock_attr() {
#if !defined(NDEBUG) && !defined(QORE_FORK_TSAN) && (!defined(__linux__) || defined(__GLIBC__))
    static const pthread_mutexattr_t* attr = [] () -> const pthread_mutexattr_t* {
        static pthread_mutexattr_t a;
        if (pthread_mutexattr_init(&a) || pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK)) {
            return nullptr;
        }
        return &a;
    }();
    return attr;
#else
    return nullptr;
#endif
}

// complex type lock
static QoreNeverDestroyed<QoreThreadLock> ctl_storage(complex_type_lock_attr());
static QoreThreadLock& ctl = ctl_storage.value;
// the type caches can be used in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> ctl_fork_handler(ctl, QFLR_LEAF, "complex_types", QFLM_ACQUIRE, false,
    std::initializer_list<QoreCondition*>{}, complex_type_lock_attr());

const type_vec_t* QoreLegacyTypeVec::make(const orphanable_type_vec_t& src) const {
    // under the lock that refresh() takes: a copy made while the types are orphaned reads their tombstones
    AutoLocker al(ctl);
    type_vec_t* rv = vec.load(std::memory_order_relaxed);
    if (!rv) {
        std::unique_ptr<type_vec_t> copy(new type_vec_t(orphanable_type_vec_view_t(src).toVector()));
        rv = copy.release();
        vec.store(rv, std::memory_order_release);
    }
    return rv;
}

void QoreLegacyTypeVec::refresh(const orphanable_type_vec_t& src) const {
    AutoLocker al(ctl);
    type_vec_t* v = vec.load(std::memory_order_relaxed);
    if (!v) {
        return;
    }
    assert(v->size() == src.size());
    for (size_t i = 0, e = src.size(); i < e; ++i) {
        const QoreTypeInfo* ti = src[i].get();
        // the element is read without the lock by the callers of the deprecated reflection functions
        std::atomic_ref<const QoreTypeInfo*> elem((*v)[i]);
        if (elem.load(std::memory_order_relaxed) != ti) {
            elem.store(ti, std::memory_order_release);
        }
    }
}

namespace {
//! The owner of an element that a conversion takes out of its container to convert it (qore#8117)
/** A conversion of a container's values takes each element out of its slot, converts it and puts it back.  If the
    conversion of the element is left with an exception (a std::bad_alloc of memory that could not be allocated), the
    destructor puts the element back, as it is then, so that the container owns it and it is released with the
    container; without it, the element had no owner and leaked.  Putting it back allocates nothing (it replaces the
    value of an existing slot).
*/
template <typename PutBack>
class ConversionElementOwner {
public:
    ConversionElementOwner(QoreValue& v, PutBack put_back) : v(v), put_back(put_back) {
    }

    ~ConversionElementOwner() {
        if (owned) {
            put_back(v);
        }
    }

    ConversionElementOwner(const ConversionElementOwner&) = delete;
    ConversionElementOwner& operator=(const ConversionElementOwner&) = delete;

    //! puts the element back in its container now
    void putBack() {
        owned = false;
        put_back(v);
    }

private:
    QoreValue& v;
    PutBack put_back;
    bool owned = true;
};
}

namespace {
class QoreAOTDeferredTypeInfo : public QoreTypeInfo {
public:
    QoreAOTDeferredTypeInfo(std::string qore_path, std::string name, bool hashdecl,
            bool or_nothing)
            : QoreTypeInfo(name.c_str(), makeAcceptVec(hashdecl, or_nothing),
                makeReturnVec(hashdecl, or_nothing)),
            qore_path(std::move(qore_path)), type_path(std::move(name)), hashdecl(hashdecl),
            or_nothing(or_nothing) {
        // As for a resolved type, getPath() roots the name inside object<...> or hash<...>. Class
        // signatures use this path even when the declaration is in a later compilation unit (qore#7473).
        type_path.insert(type_path.find('<') + 1, "::");
        aot_deferred_placeholder = true;
    }

    const char* classPath() const {
        return hashdecl ? nullptr : qore_path.c_str();
    }

    bool samePlaceholder(const QoreAOTDeferredTypeInfo& other) const {
        return hashdecl == other.hashdecl
            && or_nothing == other.or_nothing
            && qore_path == other.qore_path
            && type_path == other.type_path;
    }

    bool matchesResolvedType(const QoreTypeInfo* ti) const {
        if (!ti) {
            return false;
        }
        const char* path = QoreTypeInfo::getPath(ti);
        return path && (type_path == path || !strcmp(QoreTypeInfo::getName(this), path));
    }

protected:
    std::string qore_path;
    std::string type_path;
    bool hashdecl;
    bool or_nothing;

    static q_accept_vec_t makeAcceptVec(bool hashdecl, bool or_nothing) {
        q_accept_vec_t rv;
        rv.emplace_back(QoreTypeSpec(hashdecl ? NT_HASH : NT_OBJECT), nullptr, !or_nothing);
        if (or_nothing) {
            rv.emplace_back(QoreTypeSpec(NT_NOTHING), nullptr);
            rv.emplace_back(QoreTypeSpec(NT_NULL),
                [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); });
        }
        return rv;
    }

    static q_return_vec_t makeReturnVec(bool hashdecl, bool or_nothing) {
        q_return_vec_t rv;
        rv.emplace_back(QoreTypeSpec(hashdecl ? NT_HASH : NT_OBJECT), !or_nothing);
        if (or_nothing) {
            rv.emplace_back(QoreTypeSpec(NT_NOTHING));
        }
        return rv;
    }

    virtual void getThisTypeImpl(QoreString& str) const {
        concatName(str);
    }

    virtual const char* getPathImpl() const {
        return type_path.c_str();
    }

    virtual bool hasDefaultValueImpl() const {
        return hashdecl && !or_nothing;
    }

    virtual QoreValue getDefaultQoreValueImpl() const {
        return hashdecl && !or_nothing ? emptyHash->hashRefSelf() : QoreValue();
    }

    virtual bool canConvertToScalarImpl() const {
        return false;
    }
};

static QoreNeverDestroyed<std::mutex> aot_deferred_type_info_mutex_storage;
static std::mutex& aot_deferred_type_info_mutex = aot_deferred_type_info_mutex_storage.value;
static QoreNeverDestroyed<std::unordered_map<std::string, std::unique_ptr<QoreAOTDeferredTypeInfo>>>
    aot_deferred_type_info_map_storage;
static std::unordered_map<std::string, std::unique_ptr<QoreAOTDeferredTypeInfo>>& aot_deferred_type_info_map
    = aot_deferred_type_info_map_storage.value;
static QoreNeverDestroyed<QoreForkStdMutex> aot_deferred_type_info_fork_handler(aot_deferred_type_info_mutex,
    QFLR_LEAF, "aot_deferred_types");

static std::string aotDeferredTypeQorePath(const char* qore_path) {
    if (!qore_path) {
        return std::string();
    }
    while (qore_path[0] == ':' && qore_path[1] == ':') {
        qore_path += 2;
    }
    return qore_path;
}

//! Renders a deferred type using the unrooted spelling of whole-group AOT contracts.
/** A type this parse cannot see yet and the same type resolved in a whole-group parse must
    have the same serialized spelling, or every signature and declaration hash that names it differs
    between a whole-group parse and a parse against preloaded shells -- and the scheduler then
    rebuilds the whole closure of an edit for a difference that changes no declaration.

    The placeholder keeps this spelling as its name and returns the rooted spelling from getPath().
*/
static std::string aotDeferredTypePath(const std::string& qore_path, bool hashdecl, bool or_nothing) {
    std::string rv;
    if (or_nothing) {
        rv += '*';
    }
    rv += hashdecl ? "hash<" : "object<";
    rv += qore_path;
    rv += '>';
    return rv;
}
} // namespace

const QoreTypeInfo* qore_get_aot_deferred_type_info(const QoreProgramLocation* loc, const char* qore_path,
        bool or_nothing, bool hashdecl) {
    std::string deferred_path = qore_aot_get_deferred_source_symbol_path(loc, qore_path,
        hashdecl ? QoreAOTSourceSymbolKind::HashDecl : QoreAOTSourceSymbolKind::Class);
    std::string clean_path = aotDeferredTypeQorePath(deferred_path.empty() ? qore_path : deferred_path.c_str());
    if (clean_path.empty()) {
        return hashdecl
            ? (or_nothing ? hashOrNothingTypeInfo : hashTypeInfo)
            : (or_nothing ? objectOrNothingTypeInfo : objectTypeInfo);
    }

    std::string type_path = aotDeferredTypePath(clean_path, hashdecl, or_nothing);
    if (qore_aot_source_parse_active()) {
        if (QoreProgram* pgm = getProgram()) {
            qore_program_private::recordSourceParseTypeImport(pgm, loc, clean_path.c_str(), type_path.c_str(),
                hashdecl, or_nothing);
        }
    }

    std::string key = hashdecl ? "hashdecl:" : "class:";
    key += or_nothing ? "ornothing:" : "required:";
    key += clean_path;

    std::lock_guard<std::mutex> lock(aot_deferred_type_info_mutex);
    auto i = aot_deferred_type_info_map.find(key);
    if (i != aot_deferred_type_info_map.end()) {
        return i->second.get();
    }

    auto inserted = aot_deferred_type_info_map.emplace(key, std::make_unique<QoreAOTDeferredTypeInfo>(
        std::move(clean_path), std::move(type_path), hashdecl, or_nothing));
    return inserted.first->second.get();
}

bool qore_type_info_is_aot_deferred(const QoreTypeInfo* ti) {
    return ti && ti->isAotDeferredPlaceholder();
}

const char* qore_aot_deferred_class_path(const QoreTypeInfo* ti) {
    return qore_type_info_is_aot_deferred(ti) ? static_cast<const QoreAOTDeferredTypeInfo*>(ti)->classPath() : nullptr;
}

bool qore_type_info_aot_deferred_compare(const QoreTypeInfo* a, const QoreTypeInfo* b, bool& result) {
    // neither type is a placeholder: the comparison is not deferred (the common case, without a dynamic_cast)
    if (!qore_type_info_is_aot_deferred(a) && !qore_type_info_is_aot_deferred(b)) {
        return false;
    }
    const QoreAOTDeferredTypeInfo* da = qore_type_info_is_aot_deferred(a)
        ? static_cast<const QoreAOTDeferredTypeInfo*>(a) : nullptr;
    const QoreAOTDeferredTypeInfo* db = qore_type_info_is_aot_deferred(b)
        ? static_cast<const QoreAOTDeferredTypeInfo*>(b) : nullptr;
    if (!da && !db) {
        return false;
    }
    if (da && db) {
        result = da->samePlaceholder(*db);
        return true;
    }
    result = da ? da->matchesResolvedType(b) : db->matchesResolvedType(a);
    return true;
}

// True if ti is auto or auto! - both behave identically for runtime acceptance and
// parse-time match logic; auto! is only distinct as a parse-time narrowing marker.
static inline bool is_auto_vti(const QoreTypeInfo* ti) {
    return ti == autoTypeInfo || ti == autoNoNarrowTypeInfo;
}

qore_type_t QoreAcceptSpec::getFastType(const QoreTypeSpec& spec) {
    switch (spec.getTypeSpec()) {
        case QTS_TYPE:
            return spec.getRuntimeBaseType();
        // the spec's type is the type of the container's values: auto accepts every value as it is; not auto!, as a
        // union with such a member keeps a value as it is only through an exact member (hasExactMember()), which
        // auto! is not, so that the fast path would not give the result of the full acceptance there (a soft list
        // spec always has a map, so it never has a fast type)
        case QTS_COMPLEXHASH:
            return spec.getComplexHash() == autoTypeInfo ? NT_HASH : static_cast<qore_type_t>(-1);
        case QTS_COMPLEXLIST:
            return spec.getComplexList() == autoTypeInfo ? NT_LIST : static_cast<qore_type_t>(-1);
        default:
            return -1;
    }
}

typedef std::map<const QoreTypeInfo*, QoreTypeInfo*> tmap_t;
static QoreNeverDestroyed<tmap_t> ch_map_storage;
tmap_t& ch_map = ch_map_storage.value;                                  // complex hash map
static QoreNeverDestroyed<tmap_t> chon_map_storage;
tmap_t& chon_map = chon_map_storage.value;                              // complex hash or nothing map
static QoreNeverDestroyed<tmap_t> cl_map_storage;
tmap_t& cl_map = cl_map_storage.value;                                  // complex list map
static QoreNeverDestroyed<tmap_t> clon_map_storage;
tmap_t& clon_map = clon_map_storage.value;                              // complex list or nothing map
static QoreNeverDestroyed<tmap_t> chr_map_storage;
tmap_t& chr_map = chr_map_storage.value;                                // complex hard reference map
static QoreNeverDestroyed<tmap_t> cr_map_storage;
tmap_t& cr_map = cr_map_storage.value;                                  // complex reference map
static QoreNeverDestroyed<tmap_t> cron_map_storage;
tmap_t& cron_map = cron_map_storage.value;                              // complex reference or nothing map
static QoreNeverDestroyed<tmap_t> csl_map_storage;
tmap_t& csl_map = csl_map_storage.value;                                // complex softlist map
static QoreNeverDestroyed<tmap_t> cslon_map_storage;
tmap_t& cslon_map = cslon_map_storage.value;                            // complex softlist or nothing map

struct ComplexBufferCacheKey {
    QoreBufferElementType elementType;
    bool nullableElements;

    bool operator<(const ComplexBufferCacheKey& other) const {
        if (elementType != other.elementType) {
            return elementType < other.elementType;
        }
        return nullableElements < other.nullableElements;
    }
};

typedef std::map<ComplexBufferCacheKey, QoreTypeInfo*> complex_buffer_map_t;
static QoreNeverDestroyed<complex_buffer_map_t> cb_map_storage;
static complex_buffer_map_t& cb_map = cb_map_storage.value;             // complex buffer map
static QoreNeverDestroyed<complex_buffer_map_t> cbon_map_storage;
static complex_buffer_map_t& cbon_map = cbon_map_storage.value;         // complex buffer or nothing map

// Cache for union types - keyed by sorted vector of member types
typedef std::map<type_vec_t, QoreUnionTypeInfo*> union_map_t;
static QoreNeverDestroyed<union_map_t> union_map_storage;
static union_map_t& union_map = union_map_storage.value;                // union types
static QoreNeverDestroyed<union_map_t> union_on_map_storage;
static union_map_t& union_on_map = union_on_map_storage.value;          // union or-nothing types

// Cache key for typed callable types: (returnType, paramTypes, varargs, or_nothing)
struct ComplexCodeCacheKey {
    const QoreTypeInfo* returnType;
    type_vec_t paramTypes;
    bool varargs;
    bool orNothing;

    bool operator<(const ComplexCodeCacheKey& other) const {
        if (returnType != other.returnType) return returnType < other.returnType;
        if (paramTypes.size() != other.paramTypes.size()) return paramTypes.size() < other.paramTypes.size();
        for (size_t i = 0; i < paramTypes.size(); ++i) {
            if (paramTypes[i] != other.paramTypes[i]) return paramTypes[i] < other.paramTypes[i];
        }
        if (varargs != other.varargs) return varargs < other.varargs;
        return orNothing < other.orNothing;
    }
};

// Cache for typed callable types
typedef std::map<ComplexCodeCacheKey, QoreComplexCodeTypeInfo*> complex_code_map_t;
static QoreNeverDestroyed<complex_code_map_t> complex_code_map_storage;
static complex_code_map_t& complex_code_map = complex_code_map_storage.value;

struct ParameterizedClassCacheKey {
    const QoreClass* baseClass;
    type_vec_t typeArgs;
    bool orNothing;

    bool operator<(const ParameterizedClassCacheKey& other) const {
        if (baseClass != other.baseClass) return baseClass < other.baseClass;
        if (typeArgs.size() != other.typeArgs.size()) return typeArgs.size() < other.typeArgs.size();
        for (size_t i = 0; i < typeArgs.size(); ++i) {
            if (typeArgs[i] != other.typeArgs[i]) return typeArgs[i] < other.typeArgs[i];
        }
        return orNothing < other.orNothing;
    }
};

typedef std::map<ParameterizedClassCacheKey, QoreParameterizedClassTypeInfo*> parameterized_class_map_t;
static QoreNeverDestroyed<parameterized_class_map_t> parameterized_class_map_storage;
static parameterized_class_map_t& parameterized_class_map = parameterized_class_map_storage.value;

enum TypeParameterOwnerKind : unsigned {
    TPO_CLASS = 0,
    TPO_HASHDECL = 1,
    TPO_SIGNATURE = 2,
};

struct TypeParameterCacheKey {
    const void* owner;
    unsigned ownerKind;
    size_t index;
    bool orNothing;

    bool operator<(const TypeParameterCacheKey& other) const {
        if (ownerKind != other.ownerKind) return ownerKind < other.ownerKind;
        if (owner != other.owner) return owner < other.owner;
        if (index != other.index) return index < other.index;
        return orNothing < other.orNothing;
    }
};

typedef std::map<TypeParameterCacheKey, QoreTypeParameterTypeInfo*> type_parameter_map_t;
static QoreNeverDestroyed<type_parameter_map_t> type_parameter_map_storage;
static type_parameter_map_t& type_parameter_map = type_parameter_map_storage.value;

struct WildcardTypeCacheKey {
    QoreWildcardKind kind;
    const QoreTypeInfo* bound;

    bool operator<(const WildcardTypeCacheKey& other) const {
        if (kind != other.kind) {
            return kind < other.kind;
        }
        return bound < other.bound;
    }
};

typedef std::map<WildcardTypeCacheKey, QoreWildcardTypeInfo*> wildcard_type_map_t;
static QoreNeverDestroyed<wildcard_type_map_t> wildcard_type_map_storage;
static wildcard_type_map_t& wildcard_type_map = wildcard_type_map_storage.value;

//! Every type and type-parameter owner some derived-type cache entry is keyed by, guarded by ctl
/** Lets qore_purge_derived_types() return at once for the great majority of destroyed types, which no
    derived type was ever built on, instead of scanning every cache for each one.
*/
static QoreNeverDestroyed<std::unordered_set<const void*>> derived_type_keys_storage;
static std::unordered_set<const void*>& derived_type_keys = derived_type_keys_storage.value;

//! The declarations (and signatures) that own a type parameter type of type_parameter_map, guarded by ctl
/** Kept apart from derived_type_keys: a declaration's own type parameter types do not name it for the decision to
    keep it after its last reference is released (type_owner_derived()), as only its own code and the types derived
    from them use them; they are orphaned and retired when it is destroyed (issue #6419)
*/
static QoreNeverDestroyed<std::unordered_set<const void*>> type_param_owner_keys_storage;
static std::unordered_set<const void*>& type_param_owner_keys = type_param_owner_keys_storage.value;

//! Records the keys of a new derived-type cache entry; the caller holds ctl
static void noteDerivedTypeKeys(const void* first, const type_vec_t& types) {
    if (first) {
        derived_type_keys.insert(first);
    }
    for (const QoreTypeInfo* t : types) {
        derived_type_keys.insert(t);
    }
}

// rwlock for global type map
static QoreNeverDestroyed<QoreRWLock> extern_type_info_map_lock_storage;
static QoreRWLock& extern_type_info_map_lock = extern_type_info_map_lock_storage.value;
static QoreNeverDestroyed<QoreForkRWLock> extern_type_info_map_fork_handler(extern_type_info_map_lock, QFLR_LEAF,
    "external_types");

static void do_maps(qore_type_t t, const char* name, const QoreTypeInfo* typeInfo,
        const QoreTypeInfo* orNothingTypeInfo) {
   str_typeinfo_map[name]                     = typeInfo;
   str_ornothingtypeinfo_map[name]            = orNothingTypeInfo;
   type_typeinfo_map[t]                       = typeInfo;
   type_ornothingtypeinfo_map[t]              = orNothingTypeInfo;
   type_str_map[t]                            = name;
   typeinfo_or_nothing_map[orNothingTypeInfo] = typeInfo;
   set_builtin_or_nothing_type(typeInfo, orNothingTypeInfo);
}

static void do_maps(const QoreTypeInfo* typeInfo, const QoreTypeInfo* orNothingTypeInfo) {
   typeinfo_or_nothing_map[orNothingTypeInfo] = typeInfo;
   set_builtin_or_nothing_type(typeInfo, orNothingTypeInfo);
}

// at least the NullString must be created after the default character encoding is set
void init_qore_types() {
    // initialize global default values
    NullString     = new QoreStringNode;
    ZeroDate       = DateTimeNode::makeAbsolute(0, 0, 0);
    OneDate        = DateTimeNode::makeAbsolute(0, 0, 0, 0, 0, 1);
    ZeroNumber     = new QoreNumberNode;
    NaNumber       = qore_number_private::getNaNumber();
    InfinityNumber = qore_number_private::getInfinity();
    piNumber       = qore_number_private::getPi();

    emptyList      = new QoreListNode;
    // a second permanent reference, released in delete_qore_types(): the empty list is given to a builtin that reads
    // its argument list as the list of a call with no argument (CodeEvaluationHelper::setBuiltinNoArgs()), and is
    // therefore never unique (QoreListNode::is_unique()), so that no code takes it for a list that it can edit in place
    // (qore#9594)
    emptyList->ref();
    emptyHash      = new QoreHashNode;

    do_maps(NT_INT,             "int", bigIntTypeInfo, bigIntOrNothingTypeInfo);
    do_maps(NT_STRING,          "string", stringTypeInfo, stringOrNothingTypeInfo);
    do_maps(NT_CHAR,            "char", charTypeInfo, charOrNothingTypeInfo);
    do_maps(NT_BOOLEAN,         "bool", boolTypeInfo, boolOrNothingTypeInfo);
    do_maps(NT_FLOAT,           "float", floatTypeInfo, floatOrNothingTypeInfo);
    do_maps(NT_NUMBER,          "number", numberTypeInfo, numberOrNothingTypeInfo);
    do_maps(NT_BINARY,          "binary", binaryTypeInfo, binaryOrNothingTypeInfo);
    do_maps(NT_LIST,            "list", listTypeInfo, listOrNothingTypeInfo);
    do_maps(NT_BUFFER,          "buffer", bufferTypeInfo, bufferOrNothingTypeInfo);
    do_maps(NT_HASH,            "hash", hashTypeInfo, hashOrNothingTypeInfo);
    do_maps(NT_OBJECT,          "object", objectTypeInfo, objectOrNothingTypeInfo);
    do_maps(NT_ALL,             "any", anyTypeInfo, anyTypeInfo);
    do_maps(NT_ALL,             "auto", autoTypeInfo, autoTypeInfo);
    // auto! - marker type for auto with no type narrowing; uses same or_nothing type as auto
    // (auto! already accepts nothing, so *auto! is the same as auto!)
    str_typeinfo_map["auto!"] = autoNoNarrowTypeInfo;
    str_ornothingtypeinfo_map["auto!"] = autoNoNarrowTypeInfo;
    do_maps(NT_DATE,            "date", dateTypeInfo, dateOrNothingTypeInfo);
    do_maps(dateAbsoluteTypeInfo, dateAbsoluteOrNothingTypeInfo);
    do_maps(dateRelativeTypeInfo, dateRelativeOrNothingTypeInfo);
    do_maps(NT_CODE,            "code", codeTypeInfo, codeOrNothingTypeInfo);
    do_maps(NT_DATA,            "data", dataTypeInfo, dataOrNothingTypeInfo);
    do_maps(NT_REFERENCE,       "reference", referenceTypeInfo, referenceOrNothingTypeInfo);
    do_maps(NT_NULL,            "null", nullTypeInfo, nullOrNothingTypeInfo);
    do_maps(NT_NOTHING,         "nothing", nothingTypeInfo, nothingTypeInfo);

    do_maps(NT_SOFTINT,         "softint", softBigIntTypeInfo, softBigIntOrNothingTypeInfo);
    do_maps(NT_SOFTFLOAT,       "softfloat", softFloatTypeInfo, softFloatOrNothingTypeInfo);
    do_maps(NT_SOFTNUMBER,      "softnumber", softNumberTypeInfo, softNumberOrNothingTypeInfo);
    do_maps(NT_SOFTBOOLEAN,     "softbool", softBoolTypeInfo, softBoolOrNothingTypeInfo);
    do_maps(NT_SOFTCHAR,        "softchar", softCharTypeInfo, softCharOrNothingTypeInfo);
    do_maps(NT_SOFTSTRING,      "softstring", softStringTypeInfo, softStringOrNothingTypeInfo);
    do_maps(NT_SOFTDATE,        "softdate", softDateTypeInfo, softDateOrNothingTypeInfo);
    do_maps(NT_SOFTLIST,        "softlist", softListTypeInfo, softListOrNothingTypeInfo);
    do_maps(NT_SOFTBINARY,      "softbinary", softBinaryTypeInfo, softBinaryOrNothingTypeInfo);
    do_maps(NT_HEXBINARY,       "hexbinary", hexBinaryTypeInfo, hexBinaryOrNothingTypeInfo);
    do_maps(NT_BASE64BINARY,    "base64binary", base64BinaryTypeInfo, base64BinaryOrNothingTypeInfo);
    do_maps(NT_BASE64URLBINARY, "base64urlbinary", base64UrlBinaryTypeInfo, base64UrlBinaryOrNothingTypeInfo);

    do_maps(NT_TIMEOUT,         "timeout", timeoutTypeInfo, timeoutOrNothingTypeInfo);

    // map the closure and callref strings to codeTypeInfo to ensure that these
    // types are always interchangeable
    do_maps(NT_RUNTIME_CLOSURE, "closure", codeTypeInfo, codeOrNothingTypeInfo);
    do_maps(NT_FUNCREF, "callref", codeTypeInfo, codeOrNothingTypeInfo);

    do_maps(autoListTypeInfo, autoListOrNothingTypeInfo);
    do_maps(autoHashTypeInfo, autoHashOrNothingTypeInfo);
    // Keep the canonical no-narrow marker when adding/removing NOTHING, including substitution of *T.
    do_maps(autoNoNarrowListTypeInfo, autoNoNarrowListOrNothingTypeInfo);
    do_maps(autoNoNarrowHashTypeInfo, autoNoNarrowHashOrNothingTypeInfo);
    do_maps(softAutoListTypeInfo, softAutoListOrNothingTypeInfo);
}

//! derived types removed from the caches because a type they refer to was destroyed; deleted at library cleanup
static QoreNeverDestroyed<std::vector<QoreTypeInfo*>> retired_derived_types_storage;
static std::vector<QoreTypeInfo*>& retired_derived_types = retired_derived_types_storage.value;
//! the retirement epoch of each element of retired_derived_types (see qore_type_retire_epoch), guarded by ctl
static QoreNeverDestroyed<std::vector<uint64_t>> retired_derived_type_epochs_storage;
static std::vector<uint64_t>& retired_derived_type_epochs = retired_derived_type_epochs_storage.value;

std::atomic<uint64_t> qore_type_retire_epoch{1};

//! Adds a retired item and its epoch; an exception (from an allocation) leaves both vectors as they were
template <typename T>
static void push_retired(std::vector<T*>& items, std::vector<uint64_t>& epochs, T* item, uint64_t epoch) {
    if (epochs.size() == epochs.capacity()) {
        epochs.reserve(epochs.empty() ? 16 : epochs.size() * 2);
    }
    items.push_back(item);
    epochs.push_back(epoch);
}

static bool qore_record_retired_derived_type(QoreTypeInfo* ti, uint64_t epoch);

namespace {
//! The registry of the generic caches by the types that their keys name (issue #5765)
class QoreGenericCacheRegistry {
public:
    void insert(QoreGenericTypeCache* cache, const std::vector<const QoreTypeInfo*>& types,
            const std::function<void()>& insert_entry) {
        std::lock_guard<std::mutex> lock(m);
        // the types are registered first: if that fails, no entry is added (a type registered without an entry is
        // only an index entry for nothing); if the entry is added, it is always registered
        std::unordered_set<const QoreTypeInfo*>& cache_types = by_cache[cache];
        for (const QoreTypeInfo* ti : types) {
            if (ti && cache_types.insert(ti).second) {
                by_type[ti].insert(cache);
            }
        }
        updateEmpty();
        insert_entry();
    }

    //! Registers the types of an entry that does not keep its types named (see qore_generic_cache_insert_weak())
    void insertWeak(QoreGenericTypeCache* cache, const std::vector<const QoreTypeInfo*>& types,
            const std::function<void()>& insert_entry) {
        std::lock_guard<std::mutex> lock(m);
        std::unordered_set<const QoreTypeInfo*>& cache_types = weak_by_cache[cache];
        for (const QoreTypeInfo* ti : types) {
            if (ti && cache_types.insert(ti).second) {
                weak_by_type[ti].insert(cache);
            }
        }
        updateEmpty();
        insert_entry();
    }

    void unregister(QoreGenericTypeCache* cache) {
        std::lock_guard<std::mutex> lock(m);
        unregisterIntern(cache, by_cache, by_type);
        unregisterIntern(cache, weak_by_cache, weak_by_type);
        updateEmpty();
    }

    size_t registeredTypeCount() {
        std::lock_guard<std::mutex> lock(m);
        return by_type.size();
    }

    //! the number of types registered weakly (qore_generic_cache_insert_weak())
    size_t weakRegisteredTypeCount() {
        std::lock_guard<std::mutex> lock(m);
        return weak_by_type.size();
    }

#ifdef DEBUG
    //! the registry's lock, for qore_type_dbg_fork_lock()
    std::mutex& dbgMutex() {
        return m;
    }
#endif

    //! Returns true if an entry of a cache names one of the given types
    bool hasType(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
        if (empty.load(std::memory_order_acquire)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(m);
        return (ti1 && by_type.count(ti1)) || (ti2 && by_type.count(ti2));
    }

    //! Returns true if an entry of a cache names or identifies one of the given types (as evict() finds them)
    /** Allocates no memory (qore#7708)
    */
    bool registersType(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
        if (empty.load(std::memory_order_acquire)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(m);
        for (const type_map_t* tm : {&by_type, &weak_by_type}) {
            if ((ti1 && tm->count(ti1)) || (ti2 && tm->count(ti2))) {
                return true;
            }
        }
        return false;
    }

    //! Evicts the entries that name a dead type from every cache that registered one
    /** @param release receives what the caches removed, to be released by the caller after the lock is released

        @return true if every entry that names a dead type was evicted; false if memory could not be allocated, and
        entries were left in the caches: the dead types stay registered with the caches that can still have one, so
        that a later eviction finds them.  A caller that deletes the types afterwards must not do so then, as a later
        type at the same address would match an entry left (issue #6419); the callers in destructors cannot retry,
        and their dead types are declarations' types, whose addresses no later type takes
    */
    bool evict(const std::set<const QoreTypeInfo*>& dead, qore_generic_cache_release_list_t& release) {
        // every class, hashdecl and enum destruction purges its types: no lock while no cache has an entry
        if (empty.load(std::memory_order_acquire)) {
            return true;
        }
        std::lock_guard<std::mutex> lock(m);
        std::unordered_set<QoreGenericTypeCache*> caches;
        try {
#ifdef DEBUG
            qore_dbg_retirement_alloc(QRAP_CACHE_EVICT);
#endif
            for (const QoreTypeInfo* ti : dead) {
                for (const type_map_t* tm : {&by_type, &weak_by_type}) {
                    auto t = tm->find(ti);
                    if (t != tm->end()) {
                        caches.insert(t->second.begin(), t->second.end());
                    }
                }
            }
        } catch (std::bad_alloc&) {
            return false;
        }
        bool complete = true;
        for (QoreGenericTypeCache* cache : caches) {
            if (!cache->evictDeadTypes(dead, release)) {
                complete = false;
            }
        }
        if (!complete) {
            // the entries left are found again by a later eviction
            return false;
        }
        evictTypes(dead, by_cache, by_type);
        evictTypes(dead, weak_by_cache, weak_by_type);
        updateEmpty();
        return true;
    }

private:
    typedef std::unordered_map<const QoreTypeInfo*, std::unordered_set<QoreGenericTypeCache*>> type_map_t;
    typedef std::unordered_map<QoreGenericTypeCache*, std::unordered_set<const QoreTypeInfo*>> cache_map_t;

    std::mutex m;
    //! the caches that have an entry whose key names each type
    type_map_t by_type;
    //! the types that each cache registered
    cache_map_t by_cache;
    //! the caches that have an entry that identifies each type without naming it (qore_generic_cache_insert_weak()):
    //! evicted like the others, but they do not keep the declaration of the type (hasType() does not see them)
    type_map_t weak_by_type;
    //! the types that each cache registered weakly
    cache_map_t weak_by_cache;
    //! true while no type is registered
    std::atomic<bool> empty{true};
    //! taken with the complex types lock held; its holders take only the locks of the caches, and a child of fork()
    //! gets it free (qore#7549)
    QoreForkStdMutex fork_handler{m, QFLR_GENERIC_CACHE_REGISTRY, "generic_cache_registry"};

    //! the caller holds the lock
    void updateEmpty() {
        empty.store(by_type.empty() && weak_by_type.empty(), std::memory_order_release);
    }

    //! the caller holds the lock
    static void unregisterIntern(QoreGenericTypeCache* cache, cache_map_t& cm, type_map_t& tm) {
        auto i = cm.find(cache);
        if (i == cm.end()) {
            return;
        }
        for (const QoreTypeInfo* ti : i->second) {
            auto t = tm.find(ti);
            assert(t != tm.end());
            t->second.erase(cache);
            if (t->second.empty()) {
                tm.erase(t);
            }
        }
        cm.erase(i);
    }

    //! removes the registrations of the dead types; the caller holds the lock
    static void evictTypes(const std::set<const QoreTypeInfo*>& dead, cache_map_t& cm, type_map_t& tm) {
        for (const QoreTypeInfo* ti : dead) {
            auto t = tm.find(ti);
            if (t == tm.end()) {
                continue;
            }
            for (QoreGenericTypeCache* cache : t->second) {
                auto c = cm.find(cache);
                assert(c != cm.end());
                c->second.erase(ti);
            }
            tm.erase(t);
        }
    }
};

//! the generic cache registry; never destroyed, as caches unregister during library cleanup
QoreGenericCacheRegistry& qore_generic_cache_registry() {
    static QoreGenericCacheRegistry* registry = new QoreGenericCacheRegistry;
    return *registry;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreGenericCacheRegistry& qore_generic_cache_registry_init = qore_generic_cache_registry();
}

void qore_generic_cache_insert(QoreGenericTypeCache* cache, const std::vector<const QoreTypeInfo*>& types,
        const std::function<void()>& insert) {
    qore_generic_cache_registry().insert(cache, types, insert);
}

void qore_generic_cache_insert_weak(QoreGenericTypeCache* cache, const std::vector<const QoreTypeInfo*>& types,
        const std::function<void()>& insert) {
    qore_generic_cache_registry().insertWeak(cache, types, insert);
}

#ifdef DEBUG
namespace {
//! A generic cache for the tests, whose entries are only the types of their keys, registered weakly, as the IR guard
//! type profiles register theirs (issue #6419)
/** An entry can be made for any type at any time, also for a mortal derived type after its declaration was retired,
    which the retirement's eviction did not see; the free of the type's group must evict it
*/
class QoreDbgTestTypeCache : public QoreGenericTypeCache {
public:
    virtual bool evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
            qore_generic_cache_release_list_t& release) {
        std::lock_guard<std::mutex> lock(m);
        for (auto i = entries.begin(), e = entries.end(); i != e;) {
            i = dead.count(*i) ? entries.erase(i) : std::next(i);
        }
        return true;
    }

    void insert(const QoreTypeInfo* ti) {
        qore_generic_cache_insert_weak(this, {ti}, [this, ti] () {
            std::lock_guard<std::mutex> lock(m);
            entries.insert(ti);
        });
    }

    size_t size() {
        std::lock_guard<std::mutex> lock(m);
        return entries.size();
    }

private:
    //! the cache's own lock (not registered: taken with the registry's lock held, as the locks of the other caches)
    std::mutex m;
    //! the types of the entries; only compared, never read
    std::set<const QoreTypeInfo*> entries;
};

//! never destroyed, so never unregistered
QoreDbgTestTypeCache& qore_dbg_test_type_cache() {
    static QoreNeverDestroyedLocal<QoreDbgTestTypeCache> c;
    return c.get();
}
}

void qore_dbg_generic_cache_test_insert(const QoreTypeInfo* ti) {
    qore_dbg_test_type_cache().insert(ti);
}

size_t qore_dbg_generic_cache_test_count() {
    return qore_dbg_test_type_cache().size();
}
#endif

std::atomic<int64_t> qore_live_generic_specializations{0};
std::atomic<int64_t> qore_live_parameterized_hashdecls{0};

size_t qore_generic_cache_registered_type_count() {
    return qore_generic_cache_registry().registeredTypeCount();
}

size_t qore_generic_cache_weak_registered_type_count() {
    return qore_generic_cache_registry().weakRegisteredTypeCount();
}

void qore_generic_cache_unregister(QoreGenericTypeCache* cache) {
    qore_generic_cache_registry().unregister(cache);
}

//! Purges the derived types; \a dead receives the destroyed types and every derived type retired with them
/** @param retired_out if not null, receives the derived types retired, which the caller orphans and then records
    (qore_record_retired_derived_types()); otherwise they are recorded here, with the epoch taken after they were
    removed from the caches
*/
static void qore_purge_derived_types_intern(const void* owner, std::set<const QoreTypeInfo*>& dead,
        std::vector<QoreTypeInfo*>* retired_out = nullptr) {

    auto any_dead = [&dead](const type_vec_t& types) -> bool {
        for (const QoreTypeInfo* t : types) {
            if (dead.count(t)) {
                return true;
            }
        }
        return false;
    };

    AutoLocker al(ctl);

    // dead holds the destroyed types here (at most two)
    bool keyed = owner && (derived_type_keys.count(owner) || type_param_owner_keys.count(owner));
    for (auto i = dead.begin(), e = dead.end(); !keyed && i != e; ++i) {
        keyed = derived_type_keys.count(*i);
    }
    if (!keyed) {
        return;
    }

    // one pass removes the entries built directly on a dead type or owner and marks what they produced as
    // dead in turn; passes repeat until one removes nothing, which reaches every derived type however deeply
    // it nests (list<list<hash<X>>>, a union containing one, a callable returning one, ...)
    //
    // There is deliberately no qore_check_cancel() in these loops: this runs in the destructor of the type's
    // owner, and stopping part way would leave entries keyed by an address about to be freed
    // the derived types retired here, recorded after the loop (see qore_type_retire_epoch)
    std::vector<QoreTypeInfo*> retired_now;
    bool removed;
    do {
        removed = false;
        // returns false for a mortal derived type, which is kept in its cache until it is freed with the first of
        // its bases (issue #6419): it is retired (the retirement of the base marks every type in its derived list)
        auto retire = [&](QoreTypeInfo* ti) -> bool {
            if (QoreTypeInfo::isMortal(ti)) {
                return false;
            }
            retired_now.push_back(ti);
            dead.insert(ti);
            removed = true;
            return true;
        };
        for (tmap_t* m : {&ch_map, &chon_map, &cl_map, &clon_map, &chr_map, &cr_map, &cron_map, &csl_map,
                &cslon_map}) {
            for (tmap_t::iterator i = m->begin(); i != m->end();) {
                if (dead.count(i->first) && retire(i->second)) {
                    // the key is not freed yet: a destroyed type is purged before it is freed, and a retired one
                    // is freed only after the threads that can read it have passed its epoch; a retired type
                    // keeps no cached reference type that cr_map no longer holds for it
                    if (m == &cr_map && i->first) {
                        i->first->setComplexReferenceTypeCache(nullptr);
                    }
                    i = m->erase(i);
                } else {
                    ++i;
                }
            }
        }
        for (union_map_t* m : {&union_map, &union_on_map}) {
            for (union_map_t::iterator i = m->begin(); i != m->end();) {
                if (any_dead(i->first) && retire(i->second)) {
                    i = m->erase(i);
                } else {
                    ++i;
                }
            }
        }
        for (complex_code_map_t::iterator i = complex_code_map.begin(); i != complex_code_map.end();) {
            if ((dead.count(i->first.returnType) || any_dead(i->first.paramTypes)) && retire(i->second)) {
                i = complex_code_map.erase(i);
            } else {
                ++i;
            }
        }
        for (parameterized_class_map_t::iterator i = parameterized_class_map.begin();
                i != parameterized_class_map.end();) {
            if (((owner && i->first.baseClass == owner) || any_dead(i->first.typeArgs)) && retire(i->second)) {
                i = parameterized_class_map.erase(i);
            } else {
                ++i;
            }
        }
        for (type_parameter_map_t::iterator i = type_parameter_map.begin(); i != type_parameter_map.end();) {
            if (owner && i->first.owner == owner) {
                // the type outlives its declaration (issue #6419)
                i->second->orphan();
                retire(i->second);
                i = type_parameter_map.erase(i);
            } else {
                ++i;
            }
        }
        for (wildcard_type_map_t::iterator i = wildcard_type_map.begin(); i != wildcard_type_map.end();) {
            if (i->first.bound && dead.count(i->first.bound) && retire(i->second)) {
                i = wildcard_type_map.erase(i);
            } else {
                ++i;
            }
        }
    } while (removed);

    // the dead addresses no longer key any entry; the retired types are never freed before cleanup, so their
    // addresses cannot be reused, but the destroyed owner's and types' addresses can
    if (owner) {
        derived_type_keys.erase(owner);
        type_param_owner_keys.erase(owner);
    }
    for (const QoreTypeInfo* t : dead) {
        derived_type_keys.erase(t);
    }

    if (retired_out) {
        retired_out->swap(retired_now);
    } else if (!retired_now.empty()) {
        uint64_t epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
        for (QoreTypeInfo* ti : retired_now) {
            qore_record_retired_derived_type(ti, epoch);
        }
    }
}

//! Removes every cache entry whose value is one of the derived types \a ds, or whose key is one, and the keys that
//! the entries had from derived_type_keys; the caller holds ctl (issue #6419)
/** Called for the mortal derived types that are freed, and for the ones that become immortal, which are removed from
    the caches as a retired derived type is in stage 1; the keys of an entry that a freed type is the value of can be
    types that outlive it (a reference type cached in its key's type is cleared)
*/
static void qore_remove_derived_types_from_caches(const std::set<const QoreTypeInfo*>& ds) {
    auto in = [&ds](const QoreTypeInfo* t) -> bool {
        return t && ds.count(t);
    };
    auto any_in = [&in](const type_vec_t& types) -> bool {
        for (const QoreTypeInfo* t : types) {
            if (in(t)) {
                return true;
            }
        }
        return false;
    };
    for (tmap_t* m : {&ch_map, &chon_map, &cl_map, &clon_map, &chr_map, &cr_map, &cron_map, &csl_map,
            &cslon_map}) {
        for (tmap_t::iterator i = m->begin(); i != m->end();) {
            if (in(i->second) || in(i->first)) {
                if (m == &cr_map && i->first && !in(i->first)) {
                    i->first->setComplexReferenceTypeCache(nullptr);
                }
                i = m->erase(i);
            } else {
                ++i;
            }
        }
    }
    for (union_map_t* m : {&union_map, &union_on_map}) {
        for (union_map_t::iterator i = m->begin(); i != m->end();) {
            if (in(i->second) || any_in(i->first)) {
                i = m->erase(i);
            } else {
                ++i;
            }
        }
    }
    for (complex_code_map_t::iterator i = complex_code_map.begin(); i != complex_code_map.end();) {
        if (in(i->second) || in(i->first.returnType) || any_in(i->first.paramTypes)) {
            i = complex_code_map.erase(i);
        } else {
            ++i;
        }
    }
    for (parameterized_class_map_t::iterator i = parameterized_class_map.begin();
            i != parameterized_class_map.end();) {
        if (in(i->second) || any_in(i->first.typeArgs)) {
            i = parameterized_class_map.erase(i);
        } else {
            ++i;
        }
    }
    for (type_parameter_map_t::iterator i = type_parameter_map.begin(); i != type_parameter_map.end();) {
        if (in(i->second)) {
            i = type_parameter_map.erase(i);
        } else {
            ++i;
        }
    }
    for (wildcard_type_map_t::iterator i = wildcard_type_map.begin(); i != wildcard_type_map.end();) {
        if (in(i->second) || in(i->first.bound)) {
            i = wildcard_type_map.erase(i);
        } else {
            ++i;
        }
    }
    for (const QoreTypeInfo* t : ds) {
        derived_type_keys.erase(t);
    }
}

//! Unlinks the mortal derived type \a d from the derived lists of all its bases; the caller holds ctl (issue #6419)
namespace {
//! A chunk of the shard arena of the reference counts of the mortal derived types: row i holds shard i of
//! QORE_TYPE_REF_SLOTS types (issue #6419)
struct alignas(4096) QoreTypeRefChunk {
    QoreTypeRefShard rows[QORE_TYPE_REF_SHARDS][QORE_TYPE_REF_SLOTS];
};

//! The shard arena, changed under ctl; its chunks are kept until the process exits, as a type freed at library
//! cleanup does not return its entry
struct QoreTypeRefArena {
    //! the chunks
    std::vector<QoreTypeRefChunk*> chunks;
    //! the free entries (in row 0); its capacity is at least the number of entries, so that a release never allocates
    std::vector<QoreTypeRefShard*> free;
};

QoreTypeRefArena& type_ref_arena() {
    static QoreTypeRefArena* a = new QoreTypeRefArena;
    return *a;
}

//! the next shard to assign to a thread
std::atomic<unsigned> type_ref_next_shard{0};
}

thread_local constinit ptrdiff_t qore_type_ref_shard_offset = -1;

ptrdiff_t qore_assign_type_ref_shard() {
    unsigned s = type_ref_next_shard.fetch_add(1, std::memory_order_relaxed) % QORE_TYPE_REF_SHARDS;
    return qore_type_ref_shard_offset = static_cast<ptrdiff_t>(s * QORE_TYPE_REF_SLOTS);
}

//! Returns an entry of the shard arena with zero counters for a new mortal derived type; the caller holds ctl
/** @throw std::bad_alloc nothing was changed
*/
static QoreTypeRefShard* qore_alloc_type_ref_shards() {
    QoreTypeRefArena& a = type_ref_arena();
    if (a.free.empty()) {
        std::unique_ptr<QoreTypeRefChunk> c(new QoreTypeRefChunk);
        a.chunks.reserve(a.chunks.size() + 1);
        a.free.reserve((a.chunks.size() + 1) * QORE_TYPE_REF_SLOTS);
        // nothing below can fail
        for (size_t i = QORE_TYPE_REF_SLOTS; i; --i) {
            a.free.push_back(&c->rows[0][i - 1]);
        }
        a.chunks.push_back(c.release());
    }
    QoreTypeRefShard* s = a.free.back();
    a.free.pop_back();
    // the counters of a type freed before: nothing reads them any more
    for (unsigned i = 0; i < QORE_TYPE_REF_SHARDS; ++i) {
        s[i * QORE_TYPE_REF_SLOTS].refs.store(0, std::memory_order_relaxed);
        s[i * QORE_TYPE_REF_SLOTS].derefs.store(0, std::memory_order_relaxed);
    }
    return s;
}

//! Returns the entry of the mortal derived type \a d to the arena when nothing counts it any more (it is freed, or
//! it was never published); the caller holds ctl
static void qore_release_type_ref_shards(const QoreTypeInfo* d) noexcept {
    if (QoreTypeRefShard* s = d->takeRefShards()) {
        QoreTypeRefArena& a = type_ref_arena();
        // never allocates: see QoreTypeRefArena::free
        assert(a.free.size() < a.free.capacity());
        a.free.push_back(s);
    }
}

static void qore_unlink_derived_type(const QoreTypeInfo* d) {
    QoreDerivedTypeLink* links = d->getBaseLinks();
    assert(links);
    size_t n = d->getBaseOwners()->size();
    for (size_t i = 0; i < n; ++i) {
        QoreDerivedTypeLink& l = links[i];
        if (!l.base) {
            // already unlinked
            continue;
        }
        if (l.prev) {
            l.prev->next = l.next;
        } else {
            assert(l.base->type_owner_derived_head == &l);
            l.base->type_owner_derived_head = l.next;
        }
        if (l.next) {
            l.next->prev = l.prev;
        }
        l.prev = l.next = nullptr;
        l.base = nullptr;
    }
}

//! Records a derived type retired by the stage 1 orphaning; the caller holds ctl (issue #6419)
/** An immortal type that was mortal is still linked to its bases: it is unlinked here, so that a scan does not hand it
    to the stage 1 orphaning again; one that is not linked anymore was recorded by an earlier retirement and is not
    recorded twice.  It is recorded before it is unlinked: if that fails, it stays linked.  The retired bases that it is
    unlinked from take \a epoch, which the caller took under the lock after its orphaning stores: the link kept them,
    and the type can still name them until they are orphaned from it (issue #8442)

    @return true if the type was recorded
*/
static bool qore_record_retired_derived_type(QoreTypeInfo* ti, uint64_t epoch) {
    QoreDerivedTypeLink* links = ti->getBaseLinks();
    size_t n = links ? ti->getBaseOwners()->size() : 0;
    if (links) {
        bool linked = false;
        for (size_t i = 0; i < n; ++i) {
            if (links[i].base) {
                linked = true;
                break;
            }
        }
        if (!linked) {
            return false;
        }
    }
    push_retired(retired_derived_types, retired_derived_type_epochs, ti, epoch);
    if (links) {
        for (size_t i = 0; i < n; ++i) {
            QoreTypeOwner* b = links[i].base;
            // 0 while it is being retired: it takes its epoch after this
            if (b && b->type_owner_retired && b->type_owner_retire_epoch) {
                b->type_owner_retire_epoch = epoch;
            }
        }
        qore_unlink_derived_type(ti);
    }
    return true;
}

//! The class, hashdecl and enum declarations retired and not freed yet (issue #5790; see QoreTypeOwner), guarded by
//! ctl
static QoreNeverDestroyed<std::vector<QoreTypeOwner*>> retired_type_owners_storage;
static std::vector<QoreTypeOwner*>& retired_type_owners = retired_type_owners_storage.value;
//! true while retired declarations wait to be freed, read without the lock (see qore_type_retirement_free())
std::atomic<bool> qore_type_retirement_pending{false};
//! true once library cleanup has started: retired declarations are no longer orphaned or freed before it (issue #6419)
static std::atomic<bool> type_retirement_off{false};

void qore_type_retirement_shutdown() {
    type_retirement_off.store(true, std::memory_order_release);
}
//! the number of retired declarations freed before library cleanup (issue #6419)
static std::atomic<int64_t> qore_freed_retired_type_owners{0};
//! true once library cleanup frees the retired declarations: no declaration is retired anymore
/** Read without the lock first: a Program held at static scope can be deleted by a static destructor after library
    cleanup, when the containers above can already have been destroyed
*/
static std::atomic<bool> type_owner_cleanup{false};

//! Returns true if a derived type or a generic cache entry names the types of the declaration; the caller holds ctl
static bool type_owner_derived(const QoreTypeOwner* o) {
    // the mortal derived types built on it keep it until they are freed (issue #6419)
    if (o->type_owner_derived_head) {
        return true;
    }
    const void* key = o->getTypeOwnerKey();
    const QoreTypeInfo* t1 = o->getTypeOwnerType();
    const QoreTypeInfo* t2 = o->getTypeOwnerOrNothingType();
    if ((key && derived_type_keys.count(key)) || (t1 && derived_type_keys.count(t1))
            || (t2 && derived_type_keys.count(t2))) {
        return true;
    }
    // a generic cache entry is keyed by the types it names (ex: hash<HD<*Foo>>)
    return qore_generic_cache_registry().hasType(t1, t2);
}

#ifdef DEBUG
namespace {
//! the declarations that are not freed, for the assertions of the bookkeeping of the declarations that name each other
struct QoreTypeOwnerRegistry {
    std::mutex m;
    std::set<const QoreTypeOwner*> live;
    //! taken whenever a declaration is created or destroyed; a child of fork() gets it free (qore#7549)
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_DEBUG_REGISTRIES, "type_owner_registry"};
};

// not destroyed: declarations are freed at library cleanup and at static destruction
QoreTypeOwnerRegistry& type_owner_registry() {
    static QoreTypeOwnerRegistry* registry = new QoreTypeOwnerRegistry;
    return *registry;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreTypeOwnerRegistry& type_owner_registry_init = type_owner_registry();
}

QoreTypeOwner::QoreTypeOwner() {
    QoreTypeOwnerRegistry& r = type_owner_registry();
    std::lock_guard<std::mutex> lock(r.m);
    r.live.insert(this);
}

QoreTypeOwner::~QoreTypeOwner() {
    QoreTypeOwnerRegistry& r = type_owner_registry();
    std::lock_guard<std::mutex> lock(r.m);
    r.live.erase(this);
}

size_t qore_count_live_user_type_owners() {
    QoreTypeOwnerRegistry& r = type_owner_registry();
    std::lock_guard<std::mutex> lock(r.m);
    size_t count = 0;
    for (const QoreTypeOwner* o : r.live) {
        if (!o->isTypeOwnerSystem()) {
            ++count;
        }
    }
    return count;
}

bool qore_type_owner_is_live(const QoreTypeOwner* owner) {
    QoreTypeOwnerRegistry& r = type_owner_registry();
    std::lock_guard<std::mutex> lock(r.m);
    return r.live.count(owner) > 0;
}

namespace {
//! the types that are not freed
struct QoreTypeInfoRegistry {
    std::mutex m;
    std::set<const QoreTypeInfo*> live;
    //! taken whenever a type is created or destroyed; a child of fork() gets it free (qore#7549)
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_DEBUG_REGISTRIES, "type_info_registry"};
};

// not destroyed: types are freed at library cleanup and at static destruction
QoreTypeInfoRegistry& type_info_registry() {
    static QoreTypeInfoRegistry* registry = new QoreTypeInfoRegistry;
    return *registry;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreTypeInfoRegistry& type_info_registry_init = type_info_registry();
}

void qore_type_info_created(const QoreTypeInfo* ti) {
    QoreTypeInfoRegistry& r = type_info_registry();
    std::lock_guard<std::mutex> lock(r.m);
    r.live.insert(ti);
}

void qore_type_info_destroyed(const QoreTypeInfo* ti) {
    QoreTypeInfoRegistry& r = type_info_registry();
    std::lock_guard<std::mutex> lock(r.m);
    r.live.erase(ti);
}

bool qore_type_info_is_live(const QoreTypeInfo* ti) {
    QoreTypeInfoRegistry& r = type_info_registry();
    std::lock_guard<std::mutex> lock(r.m);
    return r.live.count(ti) > 0;
}

std::mutex* qore_type_dbg_fork_lock(const char* name) {
    if (!strcmp(name, "type_tombstones")) {
        return qore_type_tombstone_dbg_fork_lock();
    }
    if (!strcmp(name, "generic_cache_registry")) {
        return &qore_generic_cache_registry().dbgMutex();
    }
    if (!strcmp(name, "type_owner_registry")) {
        return &type_owner_registry().m;
    }
    if (!strcmp(name, "type_info_registry")) {
        return &type_info_registry().m;
    }
    if (std::mutex* m = qore_thread_type_dbg_fork_lock(name)) {
        return m;
    }
    // a stripe of the locks of the per-object caches of generics (qore#7554)
    static const char stripe_prefix[] = "cache_stripe:";
    if (!strncmp(name, stripe_prefix, sizeof(stripe_prefix) - 1)) {
        const char* num = name + sizeof(stripe_prefix) - 1;
        char* end = nullptr;
        unsigned long i = strtoul(num, &end, 10);
        return end == num || *end ? nullptr : qore_cache_stripe_dbg_lock(i);
    }
    // the mutex of any other fork handler of a std::mutex
    if (QoreForkStdMutex* sm = dynamic_cast<QoreForkStdMutex*>(qore_fork_find_handler(name))) {
        return &sm->dbgMutex();
    }
    return nullptr;
}
#endif

//! A group of declarations that survived the deletion of their Program together; guarded by ctl (see QoreTypeOwner)
struct QoreTypeOwnerGroup {
    //! the members
    std::vector<QoreTypeOwner*> members;
    //! the number of live members
    size_t live = 0;
    //! the number of holds and retirements of members since the last sweep (type_owner_group_hold())
    size_t holds_since_sweep = 0;
    //! the number of scans that found holds not swept since the last sweep (qore_drain_unswept_groups())
    size_t drain_passes = 0;
    //! the last scan that counted in drain_passes: a scan counts once, however often it drains (qore#8923)
    uint64_t drain_scan = 0;
};

//! The sequence number of the scans (qore_type_retirement_free()), which count each group at most once in its
//! drain_passes (qore#8923)
static std::atomic<uint64_t> qore_type_drain_scan_seq{0};

//! A scan drains a group with holds not swept when this times the number of scans that found them reaches the number
//! of its members (qore_drain_unswept_groups()), so that the drain costs a constant per scan on average (qore#8923)
static constexpr size_t QORE_TYPE_GROUP_DRAIN_RATE = 16;

//! The groups not collected yet, guarded by ctl
static QoreNeverDestroyed<std::set<QoreTypeOwnerGroup*>> type_owner_groups_storage;
static std::set<QoreTypeOwnerGroup*>& type_owner_groups = type_owner_groups_storage.value;

//! The declarations whose names are counted (they hold references to the declarations that they name), guarded by ctl
/** Not destroyed: declarations are freed at static destruction too.  Library cleanup frees the declarations that only
    each other keep (delete_qore_types())
*/
static std::set<QoreTypeOwner*>& type_owner_counted_registry() {
    static std::set<QoreTypeOwner*>* registry = new std::set<QoreTypeOwner*>;
    return *registry;
}

//! References the declarations that a declaration names, if they are known, except the members of its group; the
//! caller holds ctl
static void type_owner_count_names(QoreTypeOwner* o) {
    if (o->type_owner_names_counted || !o->type_owner_names_known) {
        return;
    }
    for (QoreTypeOwner* n : o->type_owner_names) {
        if (o->type_owner_group && n->type_owner_group == o->type_owner_group) {
            continue;
        }
        n->refTypeOwner();
        o->type_owner_refs.push_back(n);
    }
    o->type_owner_names_counted = true;
    type_owner_counted_registry().insert(o);
}

//! Makes \a keeper keep \a n (see QoreTypeOwner::type_owner_kept_by); the caller holds ctl
static void type_owner_keep(QoreTypeOwner* keeper, QoreTypeOwner* n) {
    if (n == keeper || std::find(keeper->type_owner_keeps.begin(), keeper->type_owner_keeps.end(), n)
            != keeper->type_owner_keeps.end()) {
        return;
    }
    keeper->type_owner_keeps.push_back(n);
    ++n->type_owner_kept_by;
}

//! Generation of retired_type_owners and negative/witness caches, guarded by ctl (qore#8923, qore#9410)
static_assert(std::is_trivially_destructible_v<QoreTypeRetirementMin>);
static uint64_t retired_type_owners_gen = 0;
static uint64_t cycle_search_neg_gen = 0;
static QoreTypeRetirementMin cycle_search_neg_min;
static bool cycle_search_neg_valid = false;
//! Cached epoch-blocking witness for qore_free_derived_type_groups(), guarded by ctl (qore#9410)
static uint64_t derived_group_block_gen = 0;
static QoreTypeRetirementMin derived_group_block_min;
static bool derived_group_block_valid = false;
//! Cached epoch-blocking witness for non-cyclic declarations in qore_free_retired_type_owners(), guarded by ctl (qore#9410)
static uint64_t non_cyclic_block_gen = 0;
static QoreTypeRetirementMin non_cyclic_block_min;
static bool non_cyclic_block_valid = false;
#ifdef DEBUG
static std::atomic<int64_t> qore_dbg_witness_cache_hits{0};
#endif
//! The scans that check the blockers of the negative result (type_owner_neg_blockers_unchanged()): one in this many,
//! the first scan of a burst (see type_scan_state) and every scan that drains all (the two scans of
//! dbg_type_retirement_free(); qore#8923); not the scans in a pause
static constexpr uint64_t QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE = 16;
//! The mortal derived types that were referenced when the negative result was cached, with the retired declaration
//! that each is linked to, guarded by ctl (qore#8923)
/** The release of a reference to a retired derived type does not drop the negative result: a release writes no
    shared state for it, so that threads that release values of retired types do not contend on it.  The reference
    counts of the blockers are read again instead, by one scan in \c QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE (the scans
    whose sequence number is a multiple of it), by the first scan of a burst (see type_scan_state) and by every scan
    that drains all (the debug hooks), but by no scan in a pause (type_owner_neg_blockers_unchanged()), whatever the
    order of the release and of the retirement or of the caching of the result.  A released blocker therefore drops the
    result at the next such scan, which searches the cycles again: the cycle is freed then if nothing else keeps it
    (another referenced derived type, an older active epoch, a declaration with an extra reference), and otherwise when
    that is released.  As long as nothing changes, the other scans cost a comparison, and the checks cost one read of
    each blocker per \c QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE scans on average, and one per burst.  The blockers cannot be
    freed while the result is valid: only a scan frees a retired declaration's derived types, and it invalidates the
    result (type_owner_cycle_cache_invalidate())
*/
using type_owner_cycle_blocker_list_t = std::vector<std::pair<QoreTypeOwner*, const QoreTypeInfo*>>;
static QoreNeverDestroyed<type_owner_cycle_blocker_list_t> cycle_search_neg_blockers_storage;
static type_owner_cycle_blocker_list_t& cycle_search_neg_blockers = cycle_search_neg_blockers_storage.value;
//! The numbers of cycle searches answered by the cached negative result, and of results dropped because a blocker
//! changed (qore_type_retirement_info()) (qore#8923)
static std::atomic<int64_t> cycle_search_neg_hits{0};
static std::atomic<int64_t> cycle_search_neg_blocker_invalidations{0};

static inline void type_owner_cycle_cache_invalidate() {
    ++retired_type_owners_gen;
    cycle_search_neg_valid = false;
    cycle_search_neg_min = QoreTypeRetirementMin{};
    // never deallocates: no stale pointer is kept
    cycle_search_neg_blockers.clear();
    derived_group_block_valid = false;
    derived_group_block_min = QoreTypeRetirementMin{};
    non_cyclic_block_valid = false;
    non_cyclic_block_min = QoreTypeRetirementMin{};
}

//! With fewer retired declarations than this, every scan examines all of them
static constexpr size_t QORE_TYPE_SCAN_ALL_MAX = 256;
//! The full scans in a row that end a pause: a snapshot taken by one is confirmed by a later one
static constexpr unsigned QORE_TYPE_SCAN_BURST = 3;
//! A pause has one scan for this many retired declarations, and new ones are examined by at least this many scans
static constexpr size_t QORE_TYPE_SCAN_PAUSE_RATE = 64;
//! The longest pause, far below QORE_DERIVED_GROUP_MAX_WINDOW, so that a snapshot can be used after a pause
static constexpr std::chrono::seconds QORE_TYPE_SCAN_PAUSE_MAX(60);
//! The state of the scans of many retired declarations, guarded by ctl
/** Of many retired declarations, most cannot be freed yet, so not every scan examines them all: full scans (a burst)
    alternate with a pause, whose scans examine only the ones retired lately.  While waits are frequent, the cost of
    scans that run one after another is therefore bounded on average, however many are left; every scan that begins
    during a burst is full, also when many threads scan at once, and only one of them counts.  The first \c old ones
    are not examined in a pause; the ones before \c mark join them when \c aged reaches QORE_TYPE_SCAN_PAUSE_RATE.  A
    retirement appends to the list and changes nothing here.  A pause also ends when the list is twice as long as at its
    start, as its scans free no new cycles; the new declarations pay for the full scans then
*/
struct QoreTypeScanState {
    size_t old = 0;
    size_t mark = 0;
    size_t aged = 0;
    //! the scans left in the pause
    size_t pause = 0;
    //! the number of retired declarations when the pause started
    size_t pause_size = 0;
    //! the full scans left in the burst; 0 = in a pause
    unsigned burst = QORE_TYPE_SCAN_BURST;
    //! changes when a burst starts and when a scan counts for it
    uint64_t seq = 0;
    std::chrono::steady_clock::time_point pause_start;
};
static_assert(std::is_trivially_destructible_v<QoreTypeScanState>,
    "no destructor runs at exit: a declaration can be retired and scanned then");
static QoreTypeScanState type_scan_state;
#ifdef DEBUG
static std::atomic<int64_t> qore_dbg_partial_scans{0};
//! the pauses that ended because of their time
static std::atomic<int64_t> qore_dbg_timed_scan_bursts{0};
#endif

//! What a scan examines
struct QoreTypeScanPlan {
    bool decided = false;
    bool full = true;
    //! the full scans that were left in the burst when the scan began; 0 = the scan does not count for a burst
    unsigned burst = 0;
    //! type_scan_state.seq when the scan began
    uint64_t seq = 0;

    //! Returns the index of the first retired declaration to examine; the caller holds ctl
    size_t first() const {
        return full ? 0 : type_scan_state.old;
    }

    //! A scan that could not do its work does not count for a burst; returns 0, the number of declarations freed
    size_t abandon() {
        burst = 0;
        return 0;
    }
};

//! Decides what a scan examines; the caller holds ctl
static void type_owner_scan_begin(QoreTypeScanPlan& plan, bool drain_all) {
    plan.decided = true;
    size_t n = retired_type_owners.size();
    auto& st = type_scan_state;
    if (n < QORE_TYPE_SCAN_ALL_MAX) {
        st.burst = QORE_TYPE_SCAN_BURST;
        ++st.seq;
        return;
    }
    if (drain_all) {
        return;
    }
    if (!st.burst) {
        bool timed = st.pause && std::chrono::steady_clock::now() - st.pause_start >= QORE_TYPE_SCAN_PAUSE_MAX;
        if (st.pause && !timed && n / 2 < st.pause_size) {
            --st.pause;
            if (++st.aged >= QORE_TYPE_SCAN_PAUSE_RATE) {
                st.aged = 0;
                st.old = st.mark;
                st.mark = n;
            }
            plan.full = false;
#ifdef DEBUG
            qore_dbg_partial_scans.fetch_add(1, std::memory_order_relaxed);
#endif
            return;
        }
#ifdef DEBUG
        if (timed) {
            qore_dbg_timed_scan_bursts.fetch_add(1, std::memory_order_relaxed);
        }
#endif
        st.burst = QORE_TYPE_SCAN_BURST;
        ++st.seq;
    }
    plan.burst = st.burst;
    plan.seq = st.seq;
}

//! Counts a full scan of a burst that freed \a freed declarations; the caller does not hold ctl
/** Only a scan that began after the last one that counted does, so that the scans of a burst run one after another.  A
    scan that frees many does not count, as it can make others freeable
*/
static void type_owner_scan_end(const QoreTypeScanPlan& plan, size_t freed) {
    if (!plan.burst) {
        return;
    }
    AutoLocker al(ctl);
    auto& st = type_scan_state;
    size_t n = retired_type_owners.size();
    if (st.seq != plan.seq || n < QORE_TYPE_SCAN_ALL_MAX || freed >= n / QORE_TYPE_SCAN_PAUSE_RATE) {
        return;
    }
    ++st.seq;
    if (--st.burst) {
        return;
    }
    st.pause = n / QORE_TYPE_SCAN_PAUSE_RATE;
    st.old = st.mark = st.pause_size = n;
    st.aged = 0;
    st.pause_start = std::chrono::steady_clock::now();
}

#ifdef DEBUG
bool qore_dbg_type_scan_pause_expire() {
    AutoLocker al(ctl);
    if (type_scan_state.burst) {
        return false;
    }
    type_scan_state.pause_start -= QORE_TYPE_SCAN_PAUSE_MAX;
    return true;
}
#endif

//! Returns the place of a pointer among the retired declarations, or the end; the caller holds ctl
/** In a pause, the ones that are freed are near the end; the pointer is only compared
*/
static std::vector<QoreTypeOwner*>::iterator type_owner_find_retired(const QoreTypeOwner* o, bool full) {
    auto& v = retired_type_owners;
    if (full) {
        return std::find(v.begin(), v.end(), o);
    }
    auto i = std::find(v.rbegin(), v.rend(), o);
    return i == v.rend() ? v.end() : std::prev(i.base());
}

//! Takes a declaration that is freed off the retired ones; the caller holds ctl
static void type_owner_erase_retired(std::vector<QoreTypeOwner*>::iterator i) {
    assert(i != retired_type_owners.end());
    size_t pos = i - retired_type_owners.begin();
    type_scan_state.old -= pos < type_scan_state.old;
    type_scan_state.mark -= pos < type_scan_state.mark;
    retired_type_owners.erase(i);
    type_owner_cycle_cache_invalidate();
}

//! Returns true if every derived type that was referenced when the negative result of the cycle search was cached is
//! still linked to its retired declaration, mortal and referenced; the caller holds ctl and has checked that the
//! result is valid (qore#8923)
/** A mortal blocker's type is neither freed nor unlinked from its declaration while the result is valid: only a scan
    frees or unlinks a retired declaration's mortal derived types, and every free, unlink and retirement invalidates the
    result (type_owner_cycle_cache_invalidate()), so the type is read directly.  A read of its counts while another
    thread changes them can be wrong either way, and costs no more than that: a type found referenced when it is not
    uses the cached result once more, and the cycle is freed by a later scan; a type found unreferenced when it is
    referenced drops the result, and the next search finds the same blockers again.  The check reads every blocker, so
    it is made by one scan in QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE, by the first scan of a burst and by the scans that
    drain all; the scans in a pause do not search for cycles and do not make it
*/
static bool type_owner_neg_blockers_unchanged() {
    for (auto& b : cycle_search_neg_blockers) {
        // a type made immortal is never freed, and is unlinked when it is recorded (qore_record_retired_derived_type())
        if (b.second->isImmortalDerived()) {
            return false;
        }
#ifdef DEBUG
        {
            QoreDerivedTypeLink* l = b.first->type_owner_derived_head;
            while (l && l->type != b.second) {
                l = l->next;
            }
            // the invariant above: the result is invalidated before a mortal blocker's type is unlinked
            assert(l);
        }
#endif
        QoreTypeRefCounts counts;
        if (!b.second->readRefCounts(counts)) {
            return false;
        }
    }
    return true;
}

//! Releases what a declaration keeps; the caller holds ctl
/** What a retired declaration held and keeps without references (QoreTypeOwner::type_owner_retired_held) is referenced
    again first, while it is kept: it is then freed after the declaration, which releases it when it is destroyed, and
    not by a scan that finds it no longer kept before that (qore#8817)
*/
static void type_owner_release_keeps(QoreTypeOwner* keeper) {
    for (QoreTypeOwner* n : keeper->type_owner_retired_held) {
        n->refTypeOwner();
    }
    keeper->type_owner_retired_held.clear();
    if (!keeper->type_owner_keeps.empty()) {
        for (QoreTypeOwner* n : keeper->type_owner_keeps) {
            assert(n->type_owner_kept_by);
            --n->type_owner_kept_by;
        }
        keeper->type_owner_keeps.clear();
        keeper->type_owner_names_kept = false;
        type_owner_cycle_cache_invalidate();
    }
}

//! Returns true if a declaration is retired, not freed, when its last reference is released; the caller holds ctl
static bool type_owner_retires(const QoreTypeOwner* o) {
    // a type that is kept until library cleanup can point to a declaration that is kept as well
    return o->type_owner_kept_by || o->type_owner_retire_always || o->type_owner_unfreeable || type_owner_derived(o);
}

//! Adds the declarations that a declaration keeps until it is freed, once it is retired, to \a names; the caller
//! holds ctl
/** Those that a hashdecl names, as it keeps its members.  A class keeps no members, but the type checks read the types
    of its generic base classes, and its tombstone, and that of each declaration that names it, is made from them and
    from the bounds and the defaults of its type parameters
*/
static void type_owner_get_kept_names(const QoreTypeOwner* o, std::vector<QoreTypeOwner*>& names) {
    if (o->keepsTypeOwnerMembers()) {
        names.insert(names.end(), o->type_owner_names.begin(), o->type_owner_names.end());
    } else if (const QoreTypeOwnerOf<qore_class_private>* co
            = dynamic_cast<const QoreTypeOwnerOf<qore_class_private>*>(o)) {
        const qore_class_private* qc = co->getOwner();
        for (const type_vec_t* v
                : {&qc->type_param_bound_types, &qc->type_param_default_types, &qc->parameterized_vparents}) {
            for (const QoreTypeInfo* ti : *v) {
                qore_type_owner_add_name(names, ti, o, false);
            }
        }
    }
}

//! Makes a declaration that is retired, or that will be when it is released, keep what it needs of what it names
//! (type_owner_get_kept_names()) until it is freed, and makes each declaration that it reaches so do the same; the
//! caller holds ctl
/** Each one keeps what it names itself (QoreTypeOwner::type_owner_names_kept), once, however many others keep it:
    what a declaration names is then kept as long as the declaration exists, whichever of its keepers is freed first,
    and the cost is proportional to the number of names.  That a declaration is kept does not show that what it names
    is: a concrete declaration of a generic hashdecl keeps its generic hashdecl and the declarations of the types that
    it is compared by without a walk (qore_type_owner_keep_names()).

    It is called while every declaration that the declaration reaches is alive: before the first one of the declarations
    that are released together is released (QoreTypeOwnerBatch, type_owner_group_sweep(), type_owner_collect_group()),
    or while the declaration holds what it names (qore_type_owner_release_last()).

    If an exception is thrown (std::bad_alloc), what is kept by then stays counted, and each of them is walked again by
    the next call, which counts nothing twice
*/
static void type_owner_walk_names(QoreTypeOwner* o) {
    // the declarations walked, and to be walked from i on
    std::vector<QoreTypeOwner*> work;
    auto add = [&work] (QoreTypeOwner* n) {
        assert(qore_type_owner_is_live(n));
        if (!n->type_owner_names_kept && n->type_owner_names_known) {
            work.push_back(n);
            n->type_owner_names_kept = true;
        }
    };
    try {
        add(o);
        std::vector<QoreTypeOwner*> held;
        std::vector<QoreTypeOwner*> names;
        for (size_t i = 0; i < work.size(); ++i) {
            QoreTypeOwner* m = work[i];
            // the base classes, the parent and the source of a copy are not kept here: the declaration that holds one
            // references it until it is retired and keeps it from then on (type_owner_retire_held()), so it is retired
            // after it, when what it names can have been released
            held.clear();
            m->getTypeOwnerHeldRefs(held);
            for (QoreTypeOwner* n : held) {
                add(n);
            }
            names.clear();
            type_owner_get_kept_names(m, names);
            for (QoreTypeOwner* n : names) {
                type_owner_keep(m, n);
                add(n);
            }
        }
    } catch (...) {
        for (QoreTypeOwner* m : work) {
            m->type_owner_names_kept = false;
        }
        throw;
    }
}

//! Makes the members that leave a group together, and that are retired when they are released, keep what they name; the
//! caller holds ctl
/** The members name each other without references and are released one after the other: one that is freed first would
    otherwise be missing when one that names it is retired after it.  \a reach: the members that stay, or nullptr
*/
static void type_owner_group_walk_names(QoreTypeOwnerGroup* g, const std::set<QoreTypeOwner*>* reach) {
    for (QoreTypeOwner* m : g->members) {
        if (!m->type_owner_names_kept && !(reach && reach->count(m)) && type_owner_retires(m)) {
            type_owner_walk_names(m);
        }
    }
}

//! Gives the references to the declarations that a declaration names to \a release_list; the caller holds ctl
/** The caller releases them after the lock is released (type_owner_release())
*/
static void type_owner_uncount_names(QoreTypeOwner* o, std::vector<QoreTypeOwner*>& release_list) {
    if (!o->type_owner_names_counted) {
        return;
    }
    o->type_owner_names_counted = false;
    release_list.insert(release_list.end(), o->type_owner_refs.begin(), o->type_owner_refs.end());
    o->type_owner_refs.clear();
}

//! Returns true if a member of a group that is not retired is referenced other than by its own hold for the group;
//! the caller holds ctl (a retired member names the members that it keeps without references: they are marked)
static bool type_owner_group_referenced(const QoreTypeOwner* m) {
    return !m->type_owner_retired && m->getTypeOwnerReferenceCount() > (m->type_owner_group_hold ? 1 : 0);
}

//! Empties the list of the members of its group that a member holds without a reference
//! (QoreTypeOwner::type_owner_group_held); the caller holds ctl
static void type_owner_group_clear_held(QoreTypeOwner* o) {
    for (QoreTypeOwner* n : o->type_owner_group_held) {
        assert(n->type_owner_group_held_by);
        --n->type_owner_group_held_by;
    }
    o->type_owner_group_held.clear();
}

//! Takes again the references to other members of its group that a member held without a reference
//! (QoreTypeOwner::type_owner_group_held), when it leaves the group or before it is destroyed; the
//! caller holds ctl (qore#8817)
/** Each of them is a member of the group, or a former member that the declaration kept alive with the group until now:
    it is referenced (live), held for the group, or being decided by the caller (qore_type_owner_release_last())
*/
static void type_owner_group_retake_held(QoreTypeOwner* o) {
    for (QoreTypeOwner* n : o->type_owner_group_held) {
        n->refTypeOwner();
    }
    type_owner_group_clear_held(o);
}

//! Makes a retired declaration keep what it holds without references (QoreTypeOwner::type_owner_retired_held); the
//! caller holds ctl (qore#8817)
/** The references that it held are given to \a release_list, to be released by the caller after the lock is released;
    those that it held without a reference as a member of a group are kept the same way.  A declaration that is not
    mortal (a builtin one, or one of a Program that is not deleted before library cleanup) keeps its reference.
    Without memory for the lists, it keeps its references, which keep what it holds until it is freed
*/
static void type_owner_retire_held(QoreTypeOwner* o, std::vector<QoreTypeOwner*>& release_list) {
    std::vector<QoreTypeOwner*> refs;
    try {
        o->getTypeOwnerHeldRefs(refs);
        // the members of its group that it holds without a reference are not referenced
        for (QoreTypeOwner* n : o->type_owner_group_held) {
            auto i = std::find(refs.begin(), refs.end(), n);
            assert(i != refs.end());
            refs.erase(i);
        }
        for (auto i = refs.begin(); i != refs.end();) {
            if (!(*i)->type_owner_deletable_pgm || (*i)->isTypeOwnerSystem()) {
                i = refs.erase(i);
            } else {
                ++i;
            }
        }
        size_t n = o->type_owner_group_held.size() + refs.size();
        o->type_owner_retired_held.reserve(o->type_owner_retired_held.size() + n);
        o->type_owner_keeps.reserve(o->type_owner_keeps.size() + n);
        release_list.reserve(release_list.size() + refs.size());
    } catch (std::bad_alloc&) {
        type_owner_group_retake_held(o);
        return;
    }
    // no allocation from here on: the capacity is reserved
    o->type_owner_had_uncounted.store(true, std::memory_order_release);
    auto keep = [o] (QoreTypeOwner* n) {
        o->type_owner_retired_held.push_back(n);
        if (std::find(o->type_owner_keeps.begin(), o->type_owner_keeps.end(), n) == o->type_owner_keeps.end()) {
            o->type_owner_keeps.push_back(n);
            ++n->type_owner_kept_by;
        }
    };
    for (QoreTypeOwner* n : o->type_owner_group_held) {
        keep(n);
    }
    type_owner_group_clear_held(o);
    for (QoreTypeOwner* n : refs) {
        keep(n);
        release_list.push_back(n);
    }
}

//! Makes room for \a more entries in \a v, growing it geometrically so that repeated calls cost linear time in all;
//! throws std::bad_alloc with \a v unchanged (qore#8923)
static void type_owner_reserve_more(std::vector<QoreTypeOwner*>& v, size_t more) {
    size_t need = v.size() + more;
    if (need > v.capacity()) {
        v.reserve(std::max(need, 2 * v.capacity()));
    }
}

//! Returns the members of a group that its live members, or the members referenced otherwise, name or hold,
//! transitively, with those roots; the caller holds ctl
static std::set<QoreTypeOwner*> type_owner_group_reach(QoreTypeOwnerGroup* g) {
    std::set<QoreTypeOwner*> reach;
    std::vector<QoreTypeOwner*> work;
    for (QoreTypeOwner* m : g->members) {
        if (m->type_owner_group_live || type_owner_group_referenced(m)) {
            work.push_back(m);
        }
    }
    while (!work.empty()) {
        QoreTypeOwner* m = work.back();
        work.pop_back();
        if (!reach.insert(m).second) {
            continue;
        }
        // a retired declaration keeps what it names until library cleanup itself (type_owner_walk_names())
        if (m->type_owner_retired || !m->type_owner_names_known) {
            continue;
        }
        for (QoreTypeOwner* n : m->type_owner_names) {
            // a declaration that a member of a group names must not be freed while the member exists: its references
            // are held for the member, except those of the members of the group itself
            assert(qore_type_owner_is_live(n));
            if (n->type_owner_group == g) {
                work.push_back(n);
            }
        }
        // the members that it holds without a reference: its base classes, for example (qore#8817)
        for (QoreTypeOwner* n : m->type_owner_group_held) {
            assert(n->type_owner_group == g);
            work.push_back(n);
        }
    }
    return reach;
}

//! Releases the members of a group that no live or referenced member names anymore (\a reach: the members that one
//! does, type_owner_group_reach()); the caller holds ctl
/** A member that is reached keeps its hold; the others leave the group, and their holds are given to
    \a release_list, to be released by the caller after the lock is released.

    The lists are allocated before the group is changed; without memory for them, returns false with the group
    unchanged, and the holds stay counted for a later sweep (qore#8923).  What members keep of what they name by then
    (type_owner_group_walk_names()) stays counted, and they give it up when they are freed, as otherwise
*/
static bool type_owner_group_sweep(QoreTypeOwnerGroup* g, const std::set<QoreTypeOwner*>& reach,
        std::vector<QoreTypeOwner*>& release_list) {
    // only members are reached
    assert(reach.size() <= g->members.size());
    size_t leaving = g->members.size() - reach.size();
    std::vector<QoreTypeOwner*> kept;
    if (leaving) {
        try {
#ifdef DEBUG
            qore_dbg_retirement_alloc(QRAP_GROUP_SWEEP);
#endif
            kept.reserve(reach.size());
            type_owner_reserve_more(release_list, leaving);
            type_owner_group_walk_names(g, &reach);
        } catch (std::bad_alloc&) {
            return false;
        }
        // no allocation from here on: the capacity is reserved
        for (QoreTypeOwner* m : g->members) {
            if (reach.count(m)) {
                kept.push_back(m);
                continue;
            }
            m->type_owner_group = nullptr;
            type_owner_group_retake_held(m);
            if (m->type_owner_group_hold) {
                m->type_owner_group_hold = false;
                release_list.push_back(m);
            }
        }
        assert(kept.size() == reach.size());
        g->members.swap(kept);
        type_owner_cycle_cache_invalidate();
    }
    g->holds_since_sweep = 0;
    g->drain_passes = 0;
    return true;
}

//! Sweeps a group (type_owner_group_sweep()); returns false with nothing changed without memory; the caller holds ctl
//! (qore#8923)
static bool type_owner_group_try_sweep(QoreTypeOwnerGroup* g, std::vector<QoreTypeOwner*>& release_list) {
    std::set<QoreTypeOwner*> reach;
    try {
        reach = type_owner_group_reach(g);
    } catch (std::bad_alloc&) {
        return false;
    }
    return type_owner_group_sweep(g, reach, release_list);
}

//! Makes the next scan examine the groups and retired declarations; the caller holds ctl
static void type_owner_set_retirement_pending() {
    // only written when it is not set (see qore_deref_derived_type())
    if (!qore_type_retirement_pending.load(std::memory_order_relaxed)) {
        qore_type_retirement_pending.store(true, std::memory_order_release);
    }
}

//! Clears the flag that makes the scans run when no retired declaration is left and no group needs a scan (one with
//! holds not swept, or whose collection failed without memory); the caller holds ctl (qore#8923)
/** A group that needs a scan keeps the flag set whatever the order of the steps of a scan: a step that clears it
    after the last retired declaration is freed never leaves such a group without the scans that drain it
*/
static void type_owner_clear_retirement_pending_if_idle() {
    if (!retired_type_owners.empty()) {
        return;
    }
    for (QoreTypeOwnerGroup* g : type_owner_groups) {
        if (!g->live || g->holds_since_sweep) {
            return;
        }
    }
    qore_type_retirement_pending.store(false, std::memory_order_relaxed);
}

//! Counts a hold or a retirement of a member of a group with live members, and sweeps the group when they reach half
//! the number of its members; the caller holds ctl (qore#8923)
/** Without memory for the sweep, the holds stay counted: the next hold, or the next scan, sweeps it
    (qore_drain_unswept_groups())
*/
static void type_owner_group_count_hold(QoreTypeOwnerGroup* g, std::vector<QoreTypeOwner*>& release_list) {
    if (!g->live) {
        // its collection failed without memory: the next scan collects it (qore_drain_unswept_groups()), which a
        // sweep would only do in part
        type_owner_set_retirement_pending();
        return;
    }
    if (++g->holds_since_sweep < std::max<size_t>(1, g->members.size() / 2)
            || !type_owner_group_try_sweep(g, release_list)) {
        // a scan drains the group if no hold sweeps it before (qore_drain_unswept_groups())
        type_owner_set_retirement_pending();
    }
}

//! A member of a group with live members that was released holds a reference to itself for the group; the caller
//! holds ctl
/** The group is swept (type_owner_group_sweep()) when the holds since the last sweep reach half the number of its
    members (at the first hold for a group of up to three members), so the cost of a sweep, which is proportional to
    the size of the group, is paid by as many holds and the cost of a release is constant on average however large the
    group, and a member that no live or referenced member reaches anymore is released after a bounded number of holds
*/
static void type_owner_group_hold(QoreTypeOwnerGroup* g, QoreTypeOwner* owner,
        std::vector<QoreTypeOwner*>& release_list) {
    owner->refTypeOwner();
    owner->type_owner_group_hold = true;
    type_owner_group_count_hold(g, release_list);
}

//! Collects a group whose last live member was released; the caller holds ctl
/** A member that is referenced again (beyond its hold: ex: by the reflection API) becomes a live member again, and its
    hold is given to \a release_list (the release of that reference decides it again); if there is none, the group is
    dissolved and the holds of its members are given to \a release_list, to be released by the caller after the lock
    is released, which frees the members that nothing references then (or retires the marked ones).

    Without memory for \a release_list, or for what the members keep, returns false with the group unchanged, and
    makes the next scan collect the group (qore_drain_unswept_groups()) (qore#8923); as for a sweep, what members keep
    by then stays counted
*/
static bool type_owner_collect_group(QoreTypeOwnerGroup* g, std::vector<QoreTypeOwner*>& release_list) {
    try {
#ifdef DEBUG
        qore_dbg_retirement_alloc(QRAP_GROUP_COLLECT);
#endif
        // each member gives its hold at most once
        type_owner_reserve_more(release_list, g->members.size());
        type_owner_group_walk_names(g, nullptr);
    } catch (std::bad_alloc&) {
        type_owner_set_retirement_pending();
        return false;
    }
    // no allocation from here on: the capacity is reserved
    for (QoreTypeOwner* m : g->members) {
        if (type_owner_group_referenced(m)) {
            m->type_owner_group_live = true;
            ++g->live;
            if (m->type_owner_group_hold) {
                m->type_owner_group_hold = false;
                release_list.push_back(m);
            }
        }
    }
    if (g->live) {
        return true;
    }
    for (QoreTypeOwner* m : g->members) {
        m->type_owner_group = nullptr;
        m->type_owner_group_live = false;
        type_owner_group_retake_held(m);
        if (m->type_owner_group_hold) {
            m->type_owner_group_hold = false;
            release_list.push_back(m);
        }
    }
    type_owner_cycle_cache_invalidate();
    type_owner_groups.erase(g);
    delete g;
    return true;
}

namespace {
//! The releases of the current thread that wait for the release being made (type_owner_release())
struct QoreTypeOwnerReleaseQueue {
    bool active = false;
    std::vector<QoreTypeOwner*> pending;
};

//! Marks the queue of the thread active while it is drained, also if a release throws
class QoreTypeOwnerReleaseQueueHelper {
public:
    QoreTypeOwnerReleaseQueueHelper(QoreTypeOwnerReleaseQueue& q) : q(q) {
        q.active = true;
    }

    ~QoreTypeOwnerReleaseQueueHelper() {
        q.active = false;
    }

private:
    QoreTypeOwnerReleaseQueue& q;
};

struct type_owner_release_queue_tag {};
//! the release queue of the thread; not a thread_local object with a destructor, as code run at exit by the static
//! objects releases declarations after exit() destroyed the thread-local objects of its thread (qore#8448)
using type_owner_release_queue_tls = QoreTeardownSafeTls<QoreTypeOwnerReleaseQueue, type_owner_release_queue_tag>;
}

//! Releases references to declarations; the caller does not hold ctl
/** A release can free a declaration whose destructor releases others in turn: they are queued and released here, so a
    chain of declarations is freed without recursion
*/
static void type_owner_release(std::vector<QoreTypeOwner*>& release_list) {
    if (release_list.empty()) {
        return;
    }
    // called by destructors: it must not throw, so without the queue (no memory for it), the references are released
    // here, and a chain of declarations is then freed with recursion
    QoreTypeOwnerReleaseQueue* qp = type_owner_release_queue_tls::tryGet();
    if (!qp) {
        for (QoreTypeOwner* o : release_list) {
            o->derefTypeOwner();
        }
        release_list.clear();
        return;
    }
    QoreTypeOwnerReleaseQueue& q = *qp;
    if (q.active) {
        try {
#ifdef DEBUG
            qore_dbg_retirement_alloc(QRAP_RELEASE_QUEUE);
#endif
            // appended at the end: without memory, the queue is unchanged
            q.pending.insert(q.pending.end(), release_list.begin(), release_list.end());
        } catch (std::bad_alloc&) {
            // without memory for the queue, the references are released here, with recursion, as without the queue:
            // no hold is lost (qore#8923)
            for (QoreTypeOwner* o : release_list) {
                o->derefTypeOwner();
            }
            release_list.clear();
        }
        return;
    }
    QoreTypeOwnerReleaseQueueHelper qh(q);
    std::vector<QoreTypeOwner*> work;
    work.swap(release_list);
    while (!work.empty()) {
        for (QoreTypeOwner* o : work) {
            o->derefTypeOwner();
        }
        work.clear();
        work.swap(q.pending);
    }
}

namespace {
//! Returns the declaration of a user (not builtin) class, hashdecl or enum, or nullptr
static QoreTypeOwner* qore_user_class_owner(const QoreClass* qc) {
    if (!qc) {
        return nullptr;
    }
    qore_class_private* p = qore_class_private::get(*const_cast<QoreClass*>(qc));
    return p && !p->type_owner.isTypeOwnerSystem() ? &p->type_owner : nullptr;
}

static QoreTypeOwner* qore_user_hashdecl_owner(const TypedHashDecl* hd) {
    if (!hd) {
        return nullptr;
    }
    typed_hash_decl_private* p = typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hd));
    return !p->type_owner.isTypeOwnerSystem() ? &p->type_owner : nullptr;
}

static QoreTypeOwner* qore_user_enum_owner(const QoreEnumDecl* ed) {
    if (!ed) {
        return nullptr;
    }
    qore_enum_decl_private* p = qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(ed));
    return !p->type_owner.isTypeOwnerSystem() ? &p->type_owner : nullptr;
}

//! Returns the user declaration whose own type (or or-nothing type) \a ti is, or nullptr
static QoreTypeOwner* qore_user_decl_type_owner(const QoreTypeInfo* ti) {
    if (!ti) {
        return nullptr;
    }
    if (const QoreClassTypeInfo* cti = dynamic_cast<const QoreClassTypeInfo*>(ti)) {
        // the type of a Program-scoped pending class is its placeholder's, also once its specs name the class bound
        // (qore#7703)
        if (const QoreClass* ph = cti->getPendingPlaceholder()) {
            return qore_user_class_owner(ph);
        }
        return qore_user_class_owner(ti->getNamingSpec().getClass());
    }
    if (dynamic_cast<const QoreHashDeclTypeInfo*>(ti)) {
        return qore_user_hashdecl_owner(ti->getNamingSpec().getHashDecl());
    }
    if (dynamic_cast<const QoreEnumTypeInfo*>(ti)) {
        return qore_user_enum_owner(ti->getNamingSpec().getEnum());
    }
    return nullptr;
}

//! Orphans retired derived types from the declaration being retired (issue #6419; see lib/QoreTypeTombstone.cpp)
/** Each pointer that a retired derived type has to the declaration being retired or to one of its own types is
    repointed to the declaration's tombstone.  A pointer to another user declaration, which is alive, is left as it is:
    the code that compares declarations by identity (the substitution of a generic class's type parameters, for example)
    must still find it; it is recorded (named), and orphaned when that declaration is retired in turn.  A pointer to a
    declaration being destroyed (skip_key) is left; one that cannot be orphaned (no tombstone can be made) makes its
    declaration unfreeable.  The caller holds no type lock.
*/
class QoreDerivedTypeOrphaner {
public:
    //! \a retiring: the declaration being retired, if any; \a skip_key, \a skip1 and \a skip2: the key and the
    //! types of a declaration being destroyed, whose pointers are left; compared without being read, as the
    //! declaration can be partly destroyed
    QoreDerivedTypeOrphaner(QoreTypeOwner* retiring, const void* skip_key = nullptr,
            const QoreTypeInfo* skip1 = nullptr, const QoreTypeInfo* skip2 = nullptr) : retiring(retiring),
            skip_key(skip_key), skip1(skip1), skip2(skip2) {
        // an enum has no key: its declaration is found in its type, which is destroyed after the purge
        if (skip1 && !skip_key && dynamic_cast<const QoreEnumTypeInfo*>(skip1)) {
            skip_enum = skip1->getNamingSpec().getEnum();
        }
    }

    //! Returns an orphaner that orphans nothing and makes every user declaration that a type names unfreeable
    /** For a derived type whose orphaning or bookkeeping failed (an allocation failed): what it names is kept until
        library cleanup (issue #8442).  It allocates nothing and takes no lock; the caller holds ctl
    */
    static QoreDerivedTypeOrphaner keeper() {
        QoreDerivedTypeOrphaner rv(nullptr);
        rv.keep = true;
        return rv;
    }

    //! Returns an orphaner that orphans nothing and collects the user declarations that a type names (named)
    /** It takes no lock; the caller holds ctl
    */
    static QoreDerivedTypeOrphaner collector() {
        QoreDerivedTypeOrphaner rv(nullptr);
        rv.keep = true;
        rv.collect = true;
        return rv;
    }

    //! the declarations that a pointer could not be orphaned from
    std::vector<QoreTypeOwner*> unfreeable;
    //! the other user declarations that the derived types name, with the derived types
    std::vector<std::pair<QoreTypeOwner*, const QoreTypeInfo*>> named;

    void orphan(const QoreTypeInfo* ti, int depth = 0) {
        if (!ti || depth > 4) {
            return;
        }
        if (!depth) {
            cur = ti;
        }
        for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
            orphanSpec(as.spec);
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            orphanSpec(rs.spec);
        }
        if (const QoreParameterizedClassTypeInfo* pti = dynamic_cast<const QoreParameterizedClassTypeInfo*>(ti)) {
            const QoreOrphanablePtr<const QoreClass>& base = pti->getOrphanableBaseClass();
            if (QoreTypeOwner* o = isSkipped(base.get()) ? nullptr : qore_user_class_owner(base.get())) {
                if (isRetiring(o)) {
                    const QoreClass* t = qore_class_tombstone(base.get());
                    if (t) {
                        base.orphan(t);
                    } else {
                        unfreeable.push_back(o);
                    }
                }
            }
            for (const QoreOrphanablePtr<const QoreTypeInfo>& arg : pti->getTypeArgs().getOrphanable()) {
                orphanType(arg);
            }
            // the copy that the deprecated reflection function returns (issue #6936)
            if (!keep) {
                pti->refreshLegacyTypeArgs();
            }
        } else if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
            for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableMemberTypes()) {
                orphanType(m);
            }
            for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableExactMembers()) {
                orphanType(m);
            }
        } else if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
            orphanType(cti->getOrphanableReturnType());
            for (const QoreOrphanablePtr<const QoreTypeInfo>& p : cti->getParamTypes().getOrphanable()) {
                orphanType(p);
            }
            // the copy that the deprecated reflection function returns (issue #6936)
            if (!keep) {
                cti->refreshLegacyParamTypes();
            }
        } else if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
            orphanType(wti->getOrphanableBound());
        } else if (const QoreTypeParameterTypeInfo* tpi = dynamic_cast<const QoreTypeParameterTypeInfo*>(ti)) {
            // its pointer to its declaration has no tombstone: it is cleared, as qore_purge_derived_types_intern() does
            // for the type parameter types in the cache, which one that became immortal has left
            const QoreClass* qc = tpi->getOwnerClass();
            const TypedHashDecl* hd = tpi->getOwnerHashDecl();
            if (isSkipped(qc) || isSkipped(hd)) {
                if (!keep) {
                    tpi->orphan();
                }
            } else {
                QoreTypeOwner* o = qc ? qore_user_class_owner(qc) : qore_user_hashdecl_owner(hd);
                if (o && isRetiring(o)) {
                    tpi->orphan();
                }
            }
        } else if (const QoreComplexSoftListTypeInfo* sti = dynamic_cast<const QoreComplexSoftListTypeInfo*>(ti)) {
            // a soft list type made from its accept and return specs (the soft auto list singletons) has no element
            // cell: its specs, walked above, are all that it names (qore#7533)
            if (const QoreOrphanablePtr<const QoreTypeInfo>* cell = sti->getOrphanableElementCell()) {
                orphanType(*cell);
            }
        } else if (const QoreComplexSoftListOrNothingTypeInfo* sti
                = dynamic_cast<const QoreComplexSoftListOrNothingTypeInfo*>(ti)) {
            if (const QoreOrphanablePtr<const QoreTypeInfo>* cell = sti->getOrphanableElementCell()) {
                orphanType(*cell);
            }
        } else if (const QoreComplexReferenceTypeInfo* rti = dynamic_cast<const QoreComplexReferenceTypeInfo*>(ti)) {
            // the hard reference type made on demand and owned by the type names the same element type, which the
            // specs above already name (its lock is not taken under ctl in keep mode)
            if (!keep) {
                orphan(rti->getCreatedHardReference(), depth + 1);
            }
        }
    }

private:
    QoreTypeOwner* retiring;
    //! true: nothing is orphaned or recorded, every user declaration found is made unfreeable (see keeper())
    bool keep = false;
    //! true (with \a keep): the user declarations found are recorded and not made unfreeable (see collector())
    bool collect = false;
    //! the retired derived type being orphaned
    const QoreTypeInfo* cur = nullptr;
    const void* skip_key;
    const QoreTypeInfo* skip1;
    const QoreTypeInfo* skip2;
    const QoreEnumDecl* skip_enum = nullptr;

    bool isSkipped(const void* p) const {
        return p && p == skip_key;
    }

    //! Returns true if the pointer to \a o is orphaned; otherwise it is recorded
    bool isRetiring(QoreTypeOwner* o) {
        if (collect) {
            named.emplace_back(o, cur);
            return false;
        }
        if (keep) {
            o->type_owner_unfreeable = true;
            return false;
        }
        if (o == retiring) {
            return true;
        }
        named.emplace_back(o, cur);
        return false;
    }

    bool isSkippedType(const QoreTypeInfo* ti) const {
        return ti && (ti == skip1 || ti == skip2);
    }

    const QoreTypeInfo* tombType(const QoreTypeInfo* ti, QoreTypeOwner* o) {
        bool ok;
        const QoreTypeInfo* t = qore_type_tombstone(ti, ok, o);
        if (!ok || t == ti) {
            unfreeable.push_back(o);
            return nullptr;
        }
        return t;
    }

    void orphanType(const QoreOrphanablePtr<const QoreTypeInfo>& p) {
        const QoreTypeInfo* ti = p.get();
        if (isSkippedType(ti)) {
            return;
        }
        QoreTypeOwner* o = qore_user_decl_type_owner(ti);
        if (!o || !isRetiring(o)) {
            return;
        }
        if (const QoreTypeInfo* t = tombType(ti, o)) {
            p.orphan(t);
        }
    }

    void orphanSpec(const QoreTypeSpec& spec) {
        switch (spec.getTypeSpec()) {
            case QTS_CLASS: {
                const QoreClass* qc = spec.getClass();
                QoreTypeOwner* o = isSkipped(qc) ? nullptr : qore_user_class_owner(qc);
                if (o && isRetiring(o)) {
                    if (const QoreClass* t = qore_class_tombstone(qc)) {
                        spec.orphanClass(t);
                    } else {
                        unfreeable.push_back(o);
                    }
                }
                break;
            }
            case QTS_HASHDECL: {
                const TypedHashDecl* hd = spec.getHashDecl();
                QoreTypeOwner* o = isSkipped(hd) ? nullptr : qore_user_hashdecl_owner(hd);
                if (o && isRetiring(o)) {
                    if (const TypedHashDecl* t = qore_hashdecl_tombstone(hd)) {
                        spec.orphanHashDecl(t);
                    } else {
                        unfreeable.push_back(o);
                    }
                }
                break;
            }
            case QTS_ENUM: {
                const QoreEnumDecl* ed = spec.getEnum();
                QoreTypeOwner* o = ed && ed == skip_enum ? nullptr : qore_user_enum_owner(ed);
                if (o && isRetiring(o)) {
                    if (const QoreEnumDecl* t = qore_enum_tombstone(ed)) {
                        spec.orphanEnum(t);
                    } else {
                        unfreeable.push_back(o);
                    }
                }
                break;
            }
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXSOFTLIST:
            case QTS_COMPLEXHARDREF:
            case QTS_COMPLEXREF: {
                const QoreTypeInfo* elem = spec.getOrphanableTypeInfo();
                QoreTypeOwner* o = isSkippedType(elem) ? nullptr : qore_user_decl_type_owner(elem);
                if (o && isRetiring(o)) {
                    if (const QoreTypeInfo* t = tombType(elem, o)) {
                        spec.orphanTypeInfo(t);
                    }
                }
                break;
            }
            default:
                break;
        }
    }
};
}

#ifdef DEBUG
namespace {
//! The holds of the retirement and free of declarations at the points of QoreTypeRetirementHoldPoint, for the tests of
//! concurrent retirements (issue #8442)
struct QoreTypeRetirementHold {
    std::mutex m;
    std::condition_variable cond;
    //! the fast path: no lock is taken while no hold is armed
    std::atomic<bool> any_armed{false};
    struct Point {
        bool armed = false;
        //! the thread held, 0 for any thread
        int tid = 0;
        bool held = false;
        bool released = false;
        //! true once the held thread completed what the point guards
        bool done = false;
    };
    Point points[QTRH_COUNT];
    //! a debug lock taken by no other code; a child of fork() gets it free and its condition initialized again
    QoreForkStdMutex fork_handler{m, QFLR_TYPE_DEBUG_REGISTRIES, "type_retirement_hold", QFLM_ACQUIRE, {&cond}};

    void updateArmed() {
        bool a = false;
        for (const Point& p : points) {
            a = a || p.armed;
        }
        any_armed.store(a, std::memory_order_release);
    }
};

// not destroyed: retirements run at static destruction too
QoreTypeRetirementHold& type_retirement_hold() {
    static QoreTypeRetirementHold* h = new QoreTypeRetirementHold;
    return *h;
}

// created during static initialization, so that its fork handler is not registered while another registered lock is
// held (see design/fork-handlers.md)
[[maybe_unused]] QoreTypeRetirementHold& type_retirement_hold_init = type_retirement_hold();
}

bool qore_type_dbg_retirement_hold_arm(int point, int tid) {
    if (point < 0 || point >= QTRH_COUNT) {
        return false;
    }
    QoreTypeRetirementHold& h = type_retirement_hold();
    std::lock_guard<std::mutex> lock(h.m);
    h.points[point] = QoreTypeRetirementHold::Point();
    h.points[point].armed = true;
    h.points[point].tid = tid;
    h.updateArmed();
    return true;
}

bool qore_type_dbg_retirement_hold_wait(int point, int64_t timeout_ms) {
    if (point < 0 || point >= QTRH_COUNT) {
        return false;
    }
    QoreTypeRetirementHold& h = type_retirement_hold();
    std::unique_lock<std::mutex> lock(h.m);
    return h.cond.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&h, point]() {
        return h.points[point].held;
    });
}

bool qore_type_dbg_retirement_hold_release(int point, int64_t done_timeout_ms) {
    if (point < 0 || point >= QTRH_COUNT) {
        return false;
    }
    QoreTypeRetirementHold& h = type_retirement_hold();
    std::unique_lock<std::mutex> lock(h.m);
    QoreTypeRetirementHold::Point& p = h.points[point];
    p.armed = false;
    h.updateArmed();
    p.released = true;
    h.cond.notify_all();
    if (done_timeout_ms <= 0) {
        return true;
    }
    return h.cond.wait_for(lock, std::chrono::milliseconds(done_timeout_ms), [&p]() { return p.done; });
}

//! Holds the calling thread at \a point if it is armed for it, until it is released; returns true if it was held
/** The caller holds no type lock
*/
bool qore_type_dbg_retirement_hold(int point, void (*start)()) {
    QoreTypeRetirementHold& h = type_retirement_hold();
    if (!h.any_armed.load(std::memory_order_acquire)) {
        return false;
    }
    std::unique_lock<std::mutex> lock(h.m);
    QoreTypeRetirementHold::Point& p = h.points[point];
    if (!p.armed || (p.tid && p.tid != q_gettid())) {
        return false;
    }
    // once only
    p.armed = false;
    h.updateArmed();
    if (start) {
        // it takes the type lock, which is never taken with this one held
        lock.unlock();
        start();
        lock.lock();
    }
    p.held = true;
    h.cond.notify_all();
    // a test releases it in every case; the limit is reached only if one does not
    h.cond.wait_for(lock, std::chrono::minutes(5), [&p]() { return p.released; });
    return true;
}

//! Signals that the thread held at \a point completed what the point guards
static void qore_type_dbg_retirement_hold_done(int point) {
    QoreTypeRetirementHold& h = type_retirement_hold();
    std::lock_guard<std::mutex> lock(h.m);
    h.points[point].done = true;
    h.cond.notify_all();
}

//! What the declarations' lifetimes decide while a thread is held at QTRH_RELEASE_LAST; guarded by the type lock
/** The held thread has a reference to its declaration, so no other thread may decide it.  Declarations are entered by
    address, and the held thread compares only the address of its own.
*/
struct QoreTypeDecisionRecord {
    bool on = false;
    std::vector<const QoreTypeOwner*> decided;
    int64_t twice = 0;

    //! Enters a declaration that the caller decided to free or to retire; the type lock is held
    void add(const QoreTypeOwner* owner) {
        if (on) {
            decided.push_back(owner);
        }
    }

    //! Ends the record for the thread that was held; returns true if another thread decided \a owner
    /** The type lock is held; nothing is read from \a owner
    */
    bool end(const QoreTypeOwner* owner) {
        on = false;
        if (std::find(decided.begin(), decided.end(), owner) == decided.end()) {
            return false;
        }
        ++twice;
        return true;
    }
};
// not destroyed: declarations are released at static destruction too
static QoreNeverDestroyed<QoreTypeDecisionRecord> dbg_type_decisions_storage;
static QoreTypeDecisionRecord& dbg_type_decisions = dbg_type_decisions_storage.value;

//! Starts an empty record of decisions, when a thread is held
static void dbg_type_decisions_start() {
    AutoLocker al(ctl);
    dbg_type_decisions.decided.clear();
    dbg_type_decisions.on = true;
}

int64_t qore_type_dbg_decided_twice() {
    AutoLocker al(ctl);
    int64_t rv = dbg_type_decisions.twice;
    dbg_type_decisions.twice = 0;
    return rv;
}

//! One-shot ABA simulation state for qore_type_retirement_free() (qore#9622): >= 0 armed for that tid (0: any), -1 disarmed
static std::atomic<int> dbg_retirement_aba_tid{-1};
static std::atomic<int64_t> dbg_retirement_aba_count{0};
static std::atomic<int64_t> dbg_retirement_aba_retargeted{0};
static std::atomic<int64_t> dbg_retirement_aba_genuine_reuse{0};
static std::atomic<uint64_t> dbg_retirement_aba_min_epoch{0};
static std::atomic<uint64_t> dbg_retirement_aba_max_cand_epoch{0};
static std::atomic<uint64_t> dbg_retirement_aba_min_live_epoch{0};

void qore_type_dbg_retirement_aba_arm(int tid) {
    dbg_retirement_aba_retargeted.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_genuine_reuse.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_min_epoch.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_max_cand_epoch.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_min_live_epoch.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_count.store(0, std::memory_order_relaxed);
    dbg_retirement_aba_tid.store(tid, std::memory_order_release);
}

int64_t qore_type_dbg_retirement_aba_count() {
    return dbg_retirement_aba_count.load(std::memory_order_acquire);
}

QoreTypeRetirementAbaInfo qore_type_dbg_retirement_aba_info() {
    QoreTypeRetirementAbaInfo info;
    info.count = dbg_retirement_aba_count.load(std::memory_order_acquire);
    info.retargeted = dbg_retirement_aba_retargeted.load(std::memory_order_relaxed);
    info.genuine_reuse = dbg_retirement_aba_genuine_reuse.load(std::memory_order_relaxed);
    info.min_epoch = dbg_retirement_aba_min_epoch.load(std::memory_order_relaxed);
    info.max_cand_epoch = dbg_retirement_aba_max_cand_epoch.load(std::memory_order_relaxed);
    info.min_live_epoch = dbg_retirement_aba_min_live_epoch.load(std::memory_order_relaxed);
    return info;
}

void qore_type_dbg_decl_spec_tombstones(const QoreTypeInfo* ti, std::vector<bool>& out, int depth) {
    if (!ti) {
        return;
    }
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        const QoreTypeSpec& spec = as.spec;
        switch (spec.getTypeSpec()) {
            case QTS_CLASS:
                out.push_back(qore_is_type_tombstone(spec.getClass()));
                break;
            case QTS_HASHDECL:
                out.push_back(qore_is_type_tombstone(spec.getHashDecl()));
                break;
            case QTS_ENUM:
                out.push_back(qore_is_type_tombstone(spec.getEnum()));
                break;
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXSOFTLIST:
            case QTS_COMPLEXHARDREF:
            case QTS_COMPLEXREF:
                if (!depth) {
                    qore_type_dbg_decl_spec_tombstones(spec.getOrphanableTypeInfo(), out, depth + 1);
                }
                break;
            default:
                break;
        }
    }
}
#endif

//! The retired derived types that still name a live user declaration, by declaration, guarded by ctl (issue #6419)
/** A retired derived type is orphaned from the declaration whose retirement retired it; the pointers to the other user
    declarations that it names are orphaned when they are retired in turn (see QoreDerivedTypeOrphaner)
*/
static QoreNeverDestroyed<std::map<QoreTypeOwner*, std::set<const QoreTypeInfo*>>> retired_derived_naming_storage;
static std::map<QoreTypeOwner*, std::set<const QoreTypeInfo*>>& retired_derived_naming
    = retired_derived_naming_storage.value;

//! The number of retirements that collected retired derived types to orphan and have not ended their orphaning,
//! guarded by ctl (issue #6419)
/** A retirement takes the types from retired_derived_naming and the pending classes under ctl, but enters its epoch
    only after it releases ctl: a scan in another thread could free a mortal one of them in between (the scan's epoch
    check does not see it), so the scans free no group while one is active; a later scan frees them
*/
static size_t qore_type_orphanings_active = 0;

QoreThreadLock& qore_complex_type_lock() {
    return ctl;
}

void qore_type_note_derived_key_locked(const void* key) {
    derived_type_keys.insert(key);
}

void qore_type_note_named_locked(QoreTypeOwner* owner, const QoreTypeInfo* ti) {
    retired_derived_naming[owner].insert(ti);
}

void qore_type_unnote_named(const QoreTypeInfo* t1, const QoreTypeInfo* t2) {
    AutoLocker al(ctl);
    qore_type_unnote_named_locked(t1, t2);
}

void qore_type_unnote_named_locked(const QoreTypeInfo* t1, const QoreTypeInfo* t2) {
    for (auto i = retired_derived_naming.begin(), e = retired_derived_naming.end(); i != e;) {
        i->second.erase(t1);
        i->second.erase(t2);
        if (i->second.empty()) {
            i = retired_derived_naming.erase(i);
        } else {
            ++i;
        }
    }
}

//! Removes the records of a compound type that was made and is freed without having been published or linked to its
//! bases: its registrations with the pending classes (qore#7703) and its records as naming a declaration; the caller
//! holds ctl and frees the type
static void qore_unregister_unpublished_type(QoreTypeInfo* ti) noexcept {
    assert(!ti->getBaseLinks());
    qore_type_unnote_named_locked(ti, nullptr);
    qore_pending_class_untrack_copied_type(ti);
}

//! Removes the records of the mortal derived types \a dead, which are freed: their registrations with the pending
//! classes whose specs they copied (qore#7703) and their records as naming a declaration; the caller holds ctl, and
//! \a dead_vec has the types of \a dead (made before, as this allocates nothing) (issue #6419)
static void qore_unregister_freed_derived_types(const std::set<const QoreTypeInfo*>& dead,
        const std::vector<QoreTypeInfo*>& dead_vec) noexcept {
    for (auto i = retired_derived_naming.begin(), e = retired_derived_naming.end(); i != e;) {
        for (auto j = i->second.begin(), je = i->second.end(); j != je;) {
            j = dead.count(*j) ? i->second.erase(j) : std::next(j);
        }
        if (i->second.empty()) {
            i = retired_derived_naming.erase(i);
        } else {
            ++i;
        }
    }
    qore_pending_class_untrack_copied_types(dead_vec);
}

typedef std::vector<std::pair<QoreTypeOwner*, const QoreTypeInfo*>> qore_named_pair_vec_t;

//! Makes every user declaration that a derived type names unfreeable; the caller holds ctl (issue #8442)
/** For a derived type whose orphaning or bookkeeping failed: nothing that it names is freed before library cleanup
*/
static void qore_keep_named_decls(const QoreTypeInfo* ti) noexcept {
    QoreDerivedTypeOrphaner::keeper().orphan(ti);
}

//! Records a declaration that an orphaned derived type names, for its retirement; the caller holds ctl
/** A declaration whose retirement has taken its record already (a concurrent retirement) is added to \a late with the
    derived type instead, to be orphaned from it by the caller, unless it is unfreeable (its pointers need no
    orphaning: it is kept until library cleanup); \a late has room for it (issue #8442)
*/
static void qore_record_named_decl(const std::pair<QoreTypeOwner*, const QoreTypeInfo*>& n,
        qore_named_pair_vec_t& late) noexcept {
    QoreTypeOwner* o = n.first;
    if (o->type_owner_unfreeable) {
        return;
    }
    if (o->type_owner_naming_taken) {
        assert(late.size() < late.capacity());
        late.push_back(n);
        return;
    }
    try {
        retired_derived_naming[o].insert(n.second);
        // it is retired when it is released, not freed at once, so that the type is orphaned from it: a type parameter
        // type has no entry in derived_type_keys that shows this (see type_owner_derived())
        o->type_owner_retire_always = true;
    } catch (std::bad_alloc&) {
        // not recorded: kept until library cleanup
        o->type_owner_unfreeable = true;
    }
}

//! Records what an orphaner found; the caller holds ctl, and \a late has room for its named declarations
static void qore_record_orphaned_derived_types(const QoreDerivedTypeOrphaner& orphaner,
        qore_named_pair_vec_t& late) noexcept {
    for (QoreTypeOwner* o : orphaner.unfreeable) {
        o->type_owner_unfreeable = true;
    }
    for (auto& i : orphaner.named) {
        qore_record_named_decl(i, late);
    }
}

//! Makes the declarations of the pairs left unprocessed unfreeable with everything their types name; the caller holds
//! ctl
static void qore_keep_late_pairs(qore_named_pair_vec_t& late) noexcept {
    for (auto& i : late) {
        i.first->type_owner_unfreeable = true;
        qore_keep_named_decls(i.second);
    }
    late.clear();
}

//! Orphans derived types from declarations whose retirement has taken its record already (issue #8442)
/** The caller holds no type lock and has published its epoch since before the derived types were removed from the
    caches, so that the declarations are not freed while they are read; the epoch of a declaration retired meanwhile
    is taken again after the orphaning stores, so that a thread that reads it reads the tombstones.

    Each pair is processed once, so the loop ends: an orphaning that finds another declaration whose retirement has
    taken its record adds a pair, and the pairs are those of the declarations that the types name.  If an allocation
    fails, the declarations of the pairs left and everything their types name are kept until library cleanup.
*/
static void qore_orphan_late_derived_types(qore_named_pair_vec_t& late) noexcept {
    if (late.empty()) {
        return;
    }
#ifdef DEBUG
    qore_type_dbg_retirement_hold(QTRH_LATE);
#endif
    try {
        std::set<std::pair<QoreTypeOwner*, const QoreTypeInfo*>> done;
        while (!late.empty()) {
            std::pair<QoreTypeOwner*, const QoreTypeInfo*> p = late.back();
            if (!done.insert(p).second) {
                AutoLocker al(ctl);
                late.pop_back();
                continue;
            }
            QoreDerivedTypeOrphaner orphaner(p.first);
            orphaner.orphan(p.second);
            late.reserve(late.size() + orphaner.named.size());
            AutoLocker al(ctl);
            late.pop_back();
            qore_record_orphaned_derived_types(orphaner, late);
            // 0 while it is being retired: its epoch is taken after this
            if (p.first->type_owner_retire_epoch) {
                p.first->type_owner_retire_epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
            }
        }
    } catch (std::bad_alloc&) {
        AutoLocker al(ctl);
        qore_keep_late_pairs(late);
    }
}

//! Purges the derived types built on a declaration's types and orphans the derived types retired (issue #6419)
/** @param key the declaration's key in the caches (see qore_purge_derived_types())
    @param retiring the declaration being retired, if any: the retired derived types that name it are orphaned from it
    @param destroyed if not null, the declaration is being destroyed, not retired: its own pointers are not orphaned;
    receives the dead types
*/
static void qore_purge_and_orphan_derived_types(const void* key, const QoreTypeInfo* ti1, const QoreTypeInfo* ti2,
        QoreTypeOwner* retiring, std::set<const QoreTypeInfo*>* destroyed) {
    std::set<const QoreTypeInfo*> local_dead;
    std::set<const QoreTypeInfo*>& dead = destroyed ? *destroyed : local_dead;
    if (ti1) {
        dead.insert(ti1);
    }
    if (ti2) {
        dead.insert(ti2);
    }
    // nothing is freed from library cleanup on: the derived types are recorded as before
    bool orphan = !type_owner_cleanup.load(std::memory_order_acquire)
        && !type_retirement_off.load(std::memory_order_acquire);
    // the declarations that the derived types removed from the caches name are not freed while this thread reads
    // them (see qore_type_retire_epoch): the epoch is published before the purge and kept until they are orphaned
    // (issue #8442)
    QoreTypeEpochEntryHelper epoch_entry(orphan);
    std::vector<QoreTypeInfo*> retired;
    qore_purge_derived_types_intern(key, dead, orphan ? &retired : nullptr);
    // the retired derived types are not bound with the pending classes whose specs they copied (qore#7703)
    qore_pending_class_untrack_copied_types(retired);
    // the derived types retired before that name the declaration being retired
    std::set<const QoreTypeInfo*> named_before;
    // the placeholder classes of the pending classes of a Program bound to the declaration, kept while their types
    // are orphaned (qore#7703)
    std::vector<const QoreClass*> held;
    ON_BLOCK_EXIT([&held] () { qore_pending_class_release_held(held); });
    // the types collected are not freed by a scan until they are orphaned (see qore_type_orphanings_active); the count
    // is ended below, or here if the orphaning fails
    bool orphaning_counted = false;
    ON_BLOCK_EXIT([&orphaning_counted] () {
        if (orphaning_counted) {
            AutoLocker al(ctl);
            assert(qore_type_orphanings_active);
            --qore_type_orphanings_active;
        }
    });
    if (orphan && retiring) {
        AutoLocker al(ctl);
        auto i = retired_derived_naming.find(retiring);
        if (i != retired_derived_naming.end()) {
            named_before.swap(i->second);
            retired_derived_naming.erase(i);
        }
        // the types of the pending classes of a Program bound to the class, and their copies (qore#7703)
        qore_pending_class_collect_named_locked(retiring, named_before, held);
        if (!named_before.empty()) {
            ++qore_type_orphanings_active;
            orphaning_counted = true;
        }
        // nothing is recorded for it from now on: the derived types found to name it are orphaned from it at once
        retiring->type_owner_naming_taken = true;
    }
    if (!retired.empty() || !named_before.empty()) {
#ifdef DEBUG
        if (orphaning_counted) {
            qore_dbg_pending_orphaning_hold();
        }
        if (retiring) {
            qore_type_dbg_retirement_hold(QTRH_PURGED);
        }
#endif
        qore_named_pair_vec_t late;
        try {
            // the declaration being destroyed, if any, whose pointers are left
            QoreDerivedTypeOrphaner orphaner = destroyed ? QoreDerivedTypeOrphaner(nullptr, key, ti1, ti2)
                : QoreDerivedTypeOrphaner(retiring);
            for (QoreTypeInfo* ti : retired) {
                orphaner.orphan(ti);
            }
            for (const QoreTypeInfo* ti : named_before) {
                orphaner.orphan(ti);
            }
#ifdef DEBUG
            if (retiring && !orphaner.named.empty()) {
                qore_type_dbg_retirement_hold(QTRH_ORPHANED);
            }
#endif
            late.reserve(orphaner.named.size());
            AutoLocker al(ctl);
            qore_record_orphaned_derived_types(orphaner, late);
            if (orphaning_counted) {
                // the types orphaned are recorded again where a scan that frees them finds them
                --qore_type_orphanings_active;
                orphaning_counted = false;
            }
            // after the orphaning stores: a thread that reads this epoch reads the tombstones
            uint64_t epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
            for (QoreTypeInfo* ti : retired) {
                qore_record_retired_derived_type(ti, epoch);
            }
        } catch (std::bad_alloc&) {
            // what the types name, including the declaration being retired, is kept until library cleanup (issue
            // #8442)
            AutoLocker al(ctl);
            for (QoreTypeInfo* ti : retired) {
                qore_keep_named_decls(ti);
            }
            for (const QoreTypeInfo* ti : named_before) {
                qore_keep_named_decls(ti);
            }
            if (retiring) {
                retiring->type_owner_unfreeable = true;
            }
        }
        qore_orphan_late_derived_types(late);
    }
    // the types are orphaned
    epoch_entry.leave();
    // issue #5765: the generic caches drop the entries made for the destroyed types; what they removed is released
    // after the registry's lock is released, as releasing it can purge types in turn
    if (!dead.empty()) {
        qore_generic_cache_release_list_t release;
        qore_generic_cache_registry().evict(dead, release);
    }
}

QoreTypeOwnerRelease qore_type_owner_release_last(QoreTypeOwner* owner, const QoreTypeOwnerReferenceCounter& refs,
        bool destroying) {
    // not decided, so released without the lock; read before the release, as the caller's reference keeps the
    // declaration until then.  type_owner_freeing: a retired declaration freed by qore_type_retirement_free(), in this
    // thread
    if (destroying || type_owner_cleanup.load(std::memory_order_acquire) || owner->isTypeOwnerSystem()
            || owner->type_owner_freeing) {
        return refs.ROdereference() ? QoreTypeOwnerRelease::Free : QoreTypeOwnerRelease::Referenced;
    }
    std::vector<QoreTypeOwner*> release_list;
    // the mortal derived types retired with it, whose entries the generic caches drop (below)
    std::set<const QoreTypeInfo*> retired_mortal;
    bool rv;
#ifdef DEBUG
    // a test can hold the release here, while the caller still has its reference
    bool held = qore_type_dbg_retirement_hold(QTRH_RELEASE_LAST, dbg_type_decisions_start);
#endif
    {
        // the lock is held from before the release until the declaration is decided: code that references a declaration
        // again under the lock without having a reference to it (the maps of derived types, a member of its group)
        // finds the declaration either referenced or decided.  Some references are taken without the lock: the count is
        // read again below
        AutoLocker al(ctl);
#ifdef DEBUG
        if (held && dbg_type_decisions.end(owner)) {
            // decided by another thread, which never happens: counted for the test, and nothing of it is read
            return QoreTypeOwnerRelease::Kept;
        }
#endif
        if (!refs.ROdereference()) {
            return QoreTypeOwnerRelease::Referenced;
        }
        // a reference taken meanwhile in another thread (ex: by the reflection API) decides when it is released
        if (owner->hasTypeOwnerReferences()) {
            return QoreTypeOwnerRelease::Kept;
        }
        if (owner->type_owner_retired) {
            // a reference taken to the declaration while it was being retired was released; the retiring thread
            // decides
            return QoreTypeOwnerRelease::Kept;
        }
        bool derived = type_owner_retires(owner);
        QoreTypeOwnerGroup* g = owner->type_owner_group;
        if (g && owner->type_owner_group_live) {
            owner->type_owner_group_live = false;
            --g->live;
            // a member that is not retired and holds it without a reference (a subclass, for example) can use all of
            // it, as a retired declaration cannot be used: it is then kept for the group as it is, also if it is
            // retired otherwise, and is retired when it is released after it left the group
            if (!derived || owner->type_owner_group_held_by) {
                derived = false;
                if (g->live) {
                    // live members can name or hold it: it is kept for the group until a sweep finds that none does
                    type_owner_group_hold(g, owner, release_list);
                    rv = true;
                    goto release;
                }
                // the last live member: the group is collected unless a member is referenced again; this
                // declaration is freed then (it is not referenced: checked above)
                type_owner_collect_group(g, release_list);
                if (owner->type_owner_group_live) {
                    // a reference to it was taken meanwhile in another thread: it is live again, and that reference
                    // decides it when it is released
                    rv = true;
                } else if (owner->type_owner_group) {
                    // a referenced member keeps the group, or its collection failed without memory (the next scan
                    // collects it: qore_drain_unswept_groups()); this one is kept for it
                    type_owner_group_hold(g, owner, release_list);
                    rv = true;
                } else if (owner->hasTypeOwnerReferences()) {
                    // a former member that held it without a reference (a subclass, for example) references it
                    // again: the release of that reference decides it (qore#8817)
                    rv = true;
                } else if (!type_owner_retires(owner)) {
                    rv = false;
                } else {
                    // a former member that is retired when it is released (below) keeps it, or a derived type names
                    // it: it is retired
                    derived = true;
                }
                if (!derived) {
#ifdef DEBUG
                    if (!rv) {
                        dbg_type_decisions.add(owner);
                    }
#endif
                    goto release;
                }
            }
        } else if (!derived) {
            // a declaration that other declarations name directly is referenced by them; only a derived type, which
            // is never freed before library cleanup, can name the types of a declaration without a reference
#ifdef DEBUG
            dbg_type_decisions.add(owner);
#endif
            return QoreTypeOwnerRelease::Free;
        }
        // no member that is not retired holds it without a reference
        assert(!owner->type_owner_group_held_by);
        owner->type_owner_retired = true;
#ifdef DEBUG
        dbg_type_decisions.add(owner);
#endif
        // a retired declaration keeps what it holds until it is freed, without references: its type checks read its
        // base classes, for example (qore#8817)
        type_owner_retire_held(owner, release_list);
        // every mortal derived type built on it is retired with it: no cache validated by the method dispatch epoch
        // is filled with one from now on (issue #6419)
        for (QoreDerivedTypeLink* l = owner->type_owner_derived_head; l; l = l->next) {
            l->type->setRetiredDerived();
            try {
                retired_mortal.insert(l->type);
            } catch (std::bad_alloc&) {
                // its entries are dropped when it is freed (qore_free_derived_type_groups())
            }
        }
        // no other thread frees it while it is retired without the lock
        owner->type_owner_retiring = true;
        // its epoch is taken once the derived types that name it are orphaned (below)
        retired_type_owners.push_back(owner);
        type_owner_cycle_cache_invalidate();
        // a retired declaration keeps what it needs of what it names until it is freed, without references, which would
        // keep them whole: they are retired when they are released; counted now, while the lock decides them
        type_owner_walk_names(owner);
    }
#ifdef DEBUG
    // a test can hold the retirement of a placeholder class of a pending class here, while its count is zero
    // (qore#7703)
    qore_dbg_pending_placeholder_retiring(owner);
    qore_type_dbg_retirement_hold(QTRH_RETIRED);
#endif
    // the caches drop the entries built on the types; the derived types are retired, as their addresses are kept, and
    // orphaned: they name the declaration's tombstone from now on (issue #6419)
    qore_purge_and_orphan_derived_types(owner->getTypeOwnerKey(), owner->getTypeOwnerType(),
        owner->getTypeOwnerOrNothingType(), owner, nullptr);
    // the generic caches drop the entries made for its mortal derived types now, as for the derived types that the
    // purge retires (issue #5765): a specialization made for a type built on a deleted Program's declarations is freed
    // with the Program, while the types themselves are freed by a later scan; an entry made for one afterwards is
    // dropped when it is freed
    if (!retired_mortal.empty()) {
        qore_generic_cache_release_list_t release;
        qore_generic_cache_registry().evict(retired_mortal, release);
    }
    owner->retireTypeOwner();
    {
        AutoLocker al(ctl);
        owner->type_owner_retiring = false;
        // no derived type leads to it anymore: a thread that reads the epoch from now on can no longer reach it
        owner->type_owner_retire_epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
        type_owner_cycle_cache_invalidate();
        qore_type_retirement_pending.store(true, std::memory_order_relaxed);
        // what it names is marked (above), or it names nothing (a retired class keeps no members)
        type_owner_uncount_names(owner, release_list);
        // the references taken and released by other code from now on never bring its count to zero, so the
        // declaration is decided only at library cleanup
        owner->refTypeOwner();
        owner->type_owner_retirement_ref = true;
        // a group whose last live member was this one is collected; otherwise, the retirement is counted as a hold
        // (type_owner_group_hold()), so that the cost of a retirement is constant on average (qore#8923)
        QoreTypeOwnerGroup* g = owner->type_owner_group;
        if (g) {
            if (!g->live) {
                type_owner_collect_group(g, release_list);
            } else {
                type_owner_group_count_hold(g, release_list);
            }
        }
    }
    rv = true;
release:
    type_owner_release(release_list);
    // no scan here: this thread usually runs Qore code since before the retirement, which holds it back, and the
    // caller can hold locks of the Program being deleted; the declaration is freed by a later scan (see
    // qore_type_retirement_free())
    return rv ? QoreTypeOwnerRelease::Kept : QoreTypeOwnerRelease::Free;
}

void qore_type_owner_destroying(QoreTypeOwner* owner) {
    // what a retired declaration keeps (type_owner_retired_held) is not freed before it is (type_owner_kept_by)
    auto retake = [owner] () {
        type_owner_group_retake_held(owner);
        for (QoreTypeOwner* n : owner->type_owner_retired_held) {
            n->refTypeOwner();
        }
        owner->type_owner_retired_held.clear();
    };
    // at library cleanup, the groups were dissolved and the retired declarations referenced again what they kept
    // (delete_qore_types()), and the lock may be gone
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        assert(owner->type_owner_group_held.empty());
        assert(owner->type_owner_retired_held.empty());
        return;
    }
    // a declaration that never held another one without a reference has nothing to take again, and none can be
    // added now (see type_owner_had_uncounted): most are destroyed without the type lock
    if (!owner->type_owner_had_uncounted.load(std::memory_order_acquire)) {
        assert(owner->type_owner_group_held.empty());
        assert(owner->type_owner_retired_held.empty());
        return;
    }
    AutoLocker al(ctl);
    retake();
}

void qore_type_owner_destroyed(QoreTypeOwner* owner) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        // at library cleanup (or after it, at static destruction), the declarations that this one referenced are
        // released directly: the lock and the release queue may be gone; no other thread decides then, and the
        // registry is not locked for the same reason (the threads of the library have ended, and no declaration is
        // decided by another thread once type_owner_cleanup is set)
        type_owner_counted_registry().erase(owner);
        owner->type_owner_keeps.clear();
        if (owner->type_owner_names_counted) {
            owner->type_owner_names_counted = false;
            std::vector<QoreTypeOwner*> refs;
            refs.swap(owner->type_owner_refs);
            for (QoreTypeOwner* n : refs) {
                n->derefTypeOwner();
            }
        }
        // the binary module declarations that it named (qore#7533)
        std::vector<QoreTypeOwner*> mod_refs;
        mod_refs.swap(owner->type_owner_module_refs);
        for (QoreTypeOwner* n : mod_refs) {
            n->derefTypeOwner();
        }
        // and the declarations of other Programs (qore#7680)
        std::vector<QoreTypeOwner*> xrefs;
        xrefs.swap(owner->type_owner_xrefs);
        for (QoreTypeOwner* n : xrefs) {
            n->derefTypeOwner();
        }
        return;
    }
    std::vector<QoreTypeOwner*> release_list;
    // the binary module declarations that it named (qore#7533), released after the lock is released
    std::vector<QoreTypeOwner*> mod_refs;
    // and the declarations of other Programs (qore#7680)
    std::vector<QoreTypeOwner*> xrefs;
    {
        AutoLocker al(ctl);
        type_owner_counted_registry().erase(owner);
        type_owner_release_keeps(owner);
        retired_derived_naming.erase(owner);
        type_owner_uncount_names(owner, release_list);
        mod_refs.swap(owner->type_owner_module_refs);
        xrefs.swap(owner->type_owner_xrefs);
        // a member of a group is freed only when the group has been collected, unless it is deleted with its class
        // object (qore_class_private::deref() with in_del): it leaves its group then
        // what it held without a reference for its group was referenced again before its destructor released it
        // (qore_type_owner_destroying())
        assert(owner->type_owner_group_held.empty());
        QoreTypeOwnerGroup* g = owner->type_owner_group;
        if (g) {
            auto i = std::find(g->members.begin(), g->members.end(), owner);
            assert(i != g->members.end());
            g->members.erase(i);
            if (owner->type_owner_group_live) {
                --g->live;
            }
            owner->type_owner_group = nullptr;
            if (!g->live) {
                type_owner_collect_group(g, release_list);
            }
        }
    }
    type_owner_release(release_list);
    for (QoreTypeOwner* n : mod_refs) {
        n->derefTypeOwner();
    }
    for (QoreTypeOwner* n : xrefs) {
        n->derefTypeOwner();
    }
}

//! Returns the declaration (class, hashdecl or enum) whose own type or or-nothing type \a ti is, or nullptr
static QoreTypeOwner* type_owner_of_decl_type(const QoreTypeInfo* ti) {
    if (const QoreClassTypeInfo* cti = dynamic_cast<const QoreClassTypeInfo*>(ti)) {
        // the type of a Program-scoped pending class is its placeholder's, also once its specs name the class bound
        // (qore#7703)
        const QoreClass* qc = cti->getPendingPlaceholder();
        if (!qc) {
            qc = QoreTypeInfo::getReturnClass(ti);
        }
        if (qc) {
            qore_class_private* priv = qore_class_private::get(*const_cast<QoreClass*>(qc));
            if (priv) {
                return &priv->type_owner;
            }
        }
    } else if (dynamic_cast<const QoreHashDeclTypeInfo*>(ti)) {
        const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(ti);
        if (hd) {
            return &typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hd))->type_owner;
        }
    } else if (dynamic_cast<const QoreEnumTypeInfo*>(ti)) {
        const QoreEnumDecl* ed = QoreTypeInfo::getReturnEnum(ti);
        if (ed) {
            return &qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(ed))->type_owner;
        }
    }
    return nullptr;
}

std::atomic<uint64_t> qore_derived_type_free_epoch{1};

bool qore_type_owner_has_derived_types(const QoreTypeOwner* o) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        return false;
    }
    AutoLocker al(ctl);
    return o->type_owner_derived_head;
}

//! the depth of the Program constructor copies of this thread (see QoreTypeOwnerProgramCopyScope)
static thread_local unsigned qore_type_owner_program_copy_depth = 0;

QoreTypeOwnerProgramCopyScope::QoreTypeOwnerProgramCopyScope() {
    ++qore_type_owner_program_copy_depth;
}

QoreTypeOwnerProgramCopyScope::~QoreTypeOwnerProgramCopyScope() {
    assert(qore_type_owner_program_copy_depth);
    --qore_type_owner_program_copy_depth;
}

bool qore_type_owner_in_deletable_program() {
    // a copy made by a Program's constructor: the Program's private data are not complete
    if (qore_type_owner_program_copy_depth) {
        return false;
    }
    // a thread unknown to Qore, which a binary module can make a declaration on (an instance of a generic hashdecl,
    // for example), has no Program (qore#8866)
    QoreProgram* pgm = qore_thread_current_program_if_any();
    if (!pgm) {
        return false;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    return pp->deletable_decls.load(std::memory_order_acquire) && !pp->module_program.load(std::memory_order_acquire);
}

//! Returns true if \a o makes the derived types that are built on it mortal: a declaration of a Program that can be
//! deleted before library cleanup, or a retired declaration; the caller holds ctl (issue #6419)
/** The types built on a declaration that is not deletable itself (a copy made by the constructor of a Program, for
    example) are orphaned from it when it is retired; one that is made afterwards, on a declaration that another type
    keeps, is not: it must keep the declaration, too
*/
static bool qore_type_owner_is_mortal_base(const QoreTypeOwner* o) {
    return (o->type_owner_deletable_pgm || o->type_owner_retired) && !o->isTypeOwnerSystem();
}

//! Adds the mortal declaration that \a ti is the own type of, or that owns the type parameter type \a ti, or the
//! base set of the derived type \a ti, to \a owners; returns false if a type built on \a ti cannot be mortal: \a ti
//! is an AOT placeholder, whose resolved type is not known, or an immortal derived type (issue #6419)
static bool qore_add_type_base_owners(std::vector<QoreTypeOwner*>& owners, const QoreTypeInfo* ti) {
    if (!ti) {
        return true;
    }
    if (QoreTypeOwner* o = type_owner_of_decl_type(ti)) {
        if (qore_type_owner_is_mortal_base(o)) {
            owners.push_back(o);
        }
        return true;
    }
    if (const QoreTypeParameterTypeInfo* tpi = dynamic_cast<const QoreTypeParameterTypeInfo*>(ti)) {
        QoreTypeOwner* o = nullptr;
        if (const QoreClass* qc = tpi->getOwnerClass()) {
            o = &qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner;
        } else if (const TypedHashDecl* hd = tpi->getOwnerHashDecl()) {
            o = &typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hd))->type_owner;
        }
        if (o && qore_type_owner_is_mortal_base(o)) {
            owners.push_back(o);
        }
        return true;
    }
    if (dynamic_cast<const QoreAOTDeferredTypeInfo*>(ti)) {
        return false;
    }
    if (const std::vector<QoreTypeOwner*>* b = ti->getBaseOwners()) {
        if (!QoreTypeInfo::isMortal(ti)) {
            return false;
        }
        owners.insert(owners.end(), b->begin(), b->end());
    }
    return true;
}

//! Calls \a f with each type that the derived type \a ti is built on (its components), as made at its creation
static void qore_for_each_derived_type_component(const QoreTypeInfo* ti,
        const std::function<void(const QoreTypeInfo*)>& f) {
    if (const QoreParameterizedClassTypeInfo* pti = dynamic_cast<const QoreParameterizedClassTypeInfo*>(ti)) {
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            f(arg);
        }
    } else if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
        for (const QoreTypeInfo* m : uti->getMemberTypes()) {
            f(m);
        }
    } else if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
        f(cti->getReturnType());
        for (const QoreTypeInfo* p : cti->getParamTypes()) {
            f(p);
        }
    } else if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
        f(wti->getBound());
    } else {
        // the container and reference types: their element or referenced type
        ti->anyNamingSpec([&f] (const QoreTypeSpec& spec) {
            const QoreTypeInfo* c = spec.getElementType();
            if (!c) {
                c = spec.getComplexReference();
            }
            if (!c) {
                return false;
            }
            f(c);
            return true;
        });
    }
}

//! Calls \a f with each derived type that \a ti has a pointer to: its components, and the types made from them that it
//! names (the value types of the members of a union, and the type that an or-nothing type is for); a type can be given
//! more than once
static void qore_for_each_derived_type_named(const QoreTypeInfo* ti,
        const std::function<void(const QoreTypeInfo*)>& f) {
    qore_for_each_derived_type_component(ti, f);
    if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
        for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableExactMembers()) {
            f(m.get());
        }
    }
    ti->anyNamingSpec([&f] (const QoreTypeSpec& spec) {
        if (const QoreTypeInfo* t = spec.getParameterizedClassTypeInfo()) {
            f(t);
        } else if (const QoreTypeInfo* t = spec.getTypeParameterTypeInfo()) {
            f(t);
        }
        return false;
    });
}

//! Makes the derived type \a ti and every mortal derived type that it is built on, transitively, immortal; the
//! caller holds ctl (issue #6419)
/** An immortal type is kept until library cleanup, and the stage 1 orphaning repoints only its pointers to
    declarations, not to the derived types that it is built on: they must be kept as long as it is, so they are made
    immortal with it.  So are the types that it caches for lock-free reads (its or-nothing list type and its
    reference type), which a thread reads without touching them; the caches are filled under ctl, so a type cached
    later is made immortal when it is stored (see qore_keep_cached_type())

    Each type is examined once, as a type can cache itself (the or-nothing list type of a list type whose element
    type takes NOTHING is the list type) or another type that refers back to it.  The types are collected first and
    made immortal only then, with no allocation: if the collection fails with \c std::bad_alloc, no type was made
    immortal, and an immortal type always has immortal components and cached types
*/
#ifdef DEBUG
//! the countdown of qore_dbg_fail_immortal_cascade(): 0 = off
static std::atomic<int> dbg_immortal_cascade_fail{0};
//! the thread whose allocations the countdown counts (another thread, such as a background JIT compile, does not
//! consume it)
static std::atomic<int> dbg_immortal_cascade_fail_tid{0};

int qore_dbg_fail_immortal_cascade(int n) {
    dbg_immortal_cascade_fail_tid.store(q_gettid(), std::memory_order_relaxed);
    return dbg_immortal_cascade_fail.exchange(n, std::memory_order_relaxed);
}

//! an allocation of the collection of qore_make_derived_type_immortal(): fails when the countdown of the thread that
//! armed it reaches it
static void qore_dbg_immortal_cascade_alloc() {
    if (dbg_immortal_cascade_fail.load(std::memory_order_relaxed) > 0
            && dbg_immortal_cascade_fail_tid.load(std::memory_order_relaxed) == q_gettid()
            && dbg_immortal_cascade_fail.fetch_sub(1, std::memory_order_relaxed) == 1) {
        throw std::bad_alloc();
    }
}
#endif

static void qore_make_derived_type_immortal(const QoreTypeInfo* ti) {
    std::vector<const QoreTypeInfo*> work {ti};
    std::unordered_set<const QoreTypeInfo*> seen {ti};
    std::vector<const QoreTypeInfo*> keep;
    auto add = [&work, &seen](const QoreTypeInfo* c) {
        if (c && c->getBaseLinks() && !seen.count(c)) {
#ifdef DEBUG
            qore_dbg_immortal_cascade_alloc();
#endif
            seen.insert(c);
            work.push_back(c);
        }
    };
    while (!work.empty()) {
        const QoreTypeInfo* t = work.back();
        work.pop_back();
        if (!t->getBaseLinks()) {
            continue;
        }
        if (t->isImmortalDerived()) {
            // already immortal, with its components and cached types
            continue;
        }
#ifdef DEBUG
        qore_dbg_immortal_cascade_alloc();
#endif
        keep.push_back(t);
        qore_for_each_derived_type_named(t, add);
        add(t->getOrNothingListTypeCache());
        add(t->getComplexReferenceTypeCache());
    }
    for (const QoreTypeInfo* t : keep) {
        t->setImmortal();
    }
}

//! Makes \a cached immortal if it is a mortal derived type that is stored in the lock-free cache of the immortal
//! type \a key; the caller holds ctl (issue #6419)
static void qore_keep_cached_type(const QoreTypeInfo* key, const QoreTypeInfo* cached) {
    // a derived type that was never mortal is immortal, too: a mortal type can be built on it while a declaration that
    // it names is being retired (see qore_set_derived_type_base_owners()); the type of a declaration is freed with it
    if (key && QoreTypeInfo::isMortal(cached) && !QoreTypeInfo::isMortal(key)
            && (QoreTypeInfo::hasBaseLinks(key) || !type_owner_of_decl_type(key))) {
        qore_make_derived_type_immortal(cached);
    }
}

void qore_set_or_nothing_list_type_cache(const QoreTypeInfo* lti, const QoreTypeInfo* rv) {
    AutoLocker al(ctl);
    // kept before it is stored: if keeping it fails, it is not cached
    qore_keep_cached_type(lti, rv);
    lti->setOrNothingListTypeCache(rv);
}

//! the numbers of mortal derived types made and freed (issue #6419)
static std::atomic<int64_t> qore_made_mortal_derived_types{0};
static std::atomic<int64_t> qore_freed_derived_types{0};

#ifdef DEBUG
namespace {
//! the hold of qore_dbg_hold_derived_deref()
struct DbgDerivedDerefHold {
    std::mutex m;
    std::condition_variable cv;
    bool armed = false;
    bool held = false;
    bool released = false;
    //! true if the thread is held with its published epoch (qore_dbg_hold_derived_deref_in_code())
    bool keep_epoch = false;
    //! true if the thread is held before the release (qore_dbg_hold_derived_deref_before_release())
    bool before = false;
    //! the type that the held thread released
    const QoreTypeInfo* type = nullptr;
    //! the thread to hold
    int tid = 0;
};
DbgDerivedDerefHold& dbg_derived_deref_hold() {
    static DbgDerivedDerefHold* h = new DbgDerivedDerefHold;
    return *h;
}
std::atomic<bool> dbg_derived_deref_hold_armed{false};
}

std::atomic<bool> qore_dbg_derived_read_check{false};
static std::atomic<int64_t> dbg_derived_reads_after_free{0};

void qore_dbg_check_derived_read(const QoreTypeInfo* ti) {
    if (!qore_type_info_is_live(ti)) {
        dbg_derived_reads_after_free.fetch_add(1, std::memory_order_relaxed);
    }
}

int64_t qore_dbg_derived_reads_after_free() {
    return dbg_derived_reads_after_free.load(std::memory_order_relaxed);
}

//! arms the hold of qore_dbg_hold_derived_deref(), qore_dbg_hold_derived_deref_in_code() and
//! qore_dbg_hold_derived_deref_before_release()
static void qore_dbg_arm_derived_deref_hold(int tid, bool keep_epoch, bool before = false) {
    DbgDerivedDerefHold& h = dbg_derived_deref_hold();
    std::lock_guard<std::mutex> l(h.m);
    h.tid = tid;
    h.keep_epoch = keep_epoch;
    h.before = before;
    h.armed = true;
    h.held = false;
    h.released = false;
    // a thread held before the release still holds its reference: the type cannot be freed while it is held
    if (!before) {
        qore_dbg_derived_read_check.store(true, std::memory_order_release);
    }
    dbg_derived_deref_hold_armed.store(true, std::memory_order_release);
}

bool qore_dbg_derived_deref_held_type_live() {
    DbgDerivedDerefHold& h = dbg_derived_deref_hold();
    std::lock_guard<std::mutex> l(h.m);
    assert(h.held && !h.released);
    // the pointer is only compared
    return h.type && qore_type_info_is_live(h.type);
}

void qore_dbg_hold_derived_deref(int tid) {
    qore_dbg_arm_derived_deref_hold(tid, false);
}

void qore_dbg_hold_derived_deref_in_code(int tid) {
    qore_dbg_arm_derived_deref_hold(tid, true);
}

void qore_dbg_hold_derived_deref_before_release(int tid) {
    qore_dbg_arm_derived_deref_hold(tid, false, true);
}

bool qore_dbg_wait_derived_deref_held(int timeout_ms) {
    DbgDerivedDerefHold& h = dbg_derived_deref_hold();
    std::unique_lock<std::mutex> l(h.m);
    return h.cv.wait_for(l, std::chrono::milliseconds(timeout_ms), [&h] () { return h.held; });
}

void qore_dbg_release_derived_deref() {
    DbgDerivedDerefHold& h = dbg_derived_deref_hold();
    std::lock_guard<std::mutex> l(h.m);
    h.armed = false;
    h.released = true;
    dbg_derived_deref_hold_armed.store(false, std::memory_order_release);
    if (!h.held) {
        // disarmed before a thread was held: no thread leaves the hold point to end the check
        qore_dbg_derived_read_check.store(false, std::memory_order_release);
    }
    h.cv.notify_all();
}

//! the hold point of qore_dbg_hold_derived_deref(), right after the release of a reference to the derived type \a ti
//! by the thread that the hold is armed for (\a before false), or of qore_dbg_hold_derived_deref_before_release(),
//! right before it, after the thread read whether the type is retired (\a before true); returns true if the thread
//! was held: after the release, the caller then ends the check of reads of freed types when it is done with the type
/** It runs at every release of a reference to a mortal derived type, retired or not: an armed hold holds the armed
    thread at its first release of a reference to any mortal derived type
*/
static bool qore_dbg_derived_deref_hold_point(const QoreTypeInfo* ti, bool before) {
    if (!dbg_derived_deref_hold_armed.load(std::memory_order_acquire)) {
        return false;
    }
    DbgDerivedDerefHold& h = dbg_derived_deref_hold();
    // held without a published epoch, as a thread that releases a type in its thread-local cleanup or a foreign
    // thread: a scan in another thread can free the type meanwhile; the helper is left after the lock is released;
    // or held with its epoch, as a thread in Qore code that still uses the type
    bool keep_epoch;
    {
        std::lock_guard<std::mutex> l(h.m);
        if (!h.armed || h.tid != q_gettid() || h.before != before) {
            return false;
        }
        h.armed = false;
        keep_epoch = h.keep_epoch;
        h.type = ti;
        dbg_derived_deref_hold_armed.store(false, std::memory_order_release);
    }
    std::optional<QoreTypeQuiescentWaitHelper> qwh;
    if (!keep_epoch) {
        qwh.emplace();
    }
    std::unique_lock<std::mutex> l(h.m);
    h.held = true;
    h.cv.notify_all();
    h.cv.wait(l, [&h] () { return h.released; });
    return true;
}

namespace {
//! the hold of qore_dbg_hold_type_scan()
DbgDerivedDerefHold& dbg_type_scan_hold() {
    static DbgDerivedDerefHold* h = new DbgDerivedDerefHold;
    return *h;
}
std::atomic<bool> dbg_type_scan_hold_armed{false};
//! the minimum epoch that the held scan read
uint64_t dbg_type_scan_held_min_epoch = 0;
}

uint64_t qore_dbg_type_scan_held_min_epoch() {
    DbgDerivedDerefHold& h = dbg_type_scan_hold();
    std::lock_guard<std::mutex> l(h.m);
    return dbg_type_scan_held_min_epoch;
}

void qore_dbg_hold_type_scan(int tid) {
    DbgDerivedDerefHold& h = dbg_type_scan_hold();
    std::lock_guard<std::mutex> l(h.m);
    h.tid = tid;
    h.armed = true;
    h.held = false;
    h.released = false;
    dbg_type_scan_hold_armed.store(true, std::memory_order_release);
}

bool qore_dbg_wait_type_scan_held(int timeout_ms) {
    DbgDerivedDerefHold& h = dbg_type_scan_hold();
    std::unique_lock<std::mutex> l(h.m);
    return h.cv.wait_for(l, std::chrono::milliseconds(timeout_ms), [&h] () { return h.held; });
}

void qore_dbg_release_type_scan() {
    DbgDerivedDerefHold& h = dbg_type_scan_hold();
    std::lock_guard<std::mutex> l(h.m);
    h.armed = false;
    h.released = true;
    dbg_type_scan_hold_armed.store(false, std::memory_order_release);
    h.cv.notify_all();
}

//! the hold point of qore_dbg_hold_type_scan(), in the second phase of a scan after the epochs of the threads were
//! read (\a min_epoch, 0 if no thread is in Qore code); the caller holds no lock
static void qore_dbg_type_scan_hold_point(uint64_t min_epoch) {
    if (!dbg_type_scan_hold_armed.load(std::memory_order_acquire)) {
        return;
    }
    DbgDerivedDerefHold& h = dbg_type_scan_hold();
    std::unique_lock<std::mutex> l(h.m);
    if (!h.armed || h.tid != q_gettid()) {
        return;
    }
    h.armed = false;
    dbg_type_scan_hold_armed.store(false, std::memory_order_release);
    dbg_type_scan_held_min_epoch = min_epoch;
    h.held = true;
    h.cv.notify_all();
    h.cv.wait(l, [&h] () { return h.released; });
}
#endif

void qore_deref_derived_type(const QoreTypeInfo* ti) {
    // the flag is read before the reference is released: once the count is 0, a scan in another thread can free the
    // type, and a thread that releases it is not always in Qore code with a published epoch (thread-local cleanup, a
    // foreign thread)
    bool retired = ti->isRetiredDerived();
#ifdef DEBUG
    // between the read of the flag and the release: the type can be retired meanwhile (qore#8923)
    qore_dbg_derived_deref_hold_point(ti, true);
#endif
    ti->derefDerived();
#ifdef DEBUG
    // right after the release: a read of the type after it comes after the hold, while the type can be freed
    bool held = qore_dbg_derived_deref_hold_point(ti, false);
#endif
    // the next scan examines the groups of retired derived types again; the flag is cleared only under the type lock
    // when no retired declaration is left, so it stays set while this type's declaration is retired: it is only
    // written when it is not set, so that threads that release values of retired types do not all write its line.
    // The release does not drop the negative result of the cycle search: the scans read the count of the type again
    // (qore_free_retired_cycles(): the blockers of the negative result), also after a release that read the flag
    // before the type was retired
    if (retired) {
        if (!qore_type_retirement_pending.load(std::memory_order_relaxed)) {
            qore_type_retirement_pending.store(true, std::memory_order_release);
        }
    }
#ifdef DEBUG
    if (held) {
        // the type is not read after this point
        qore_dbg_derived_read_check.store(false, std::memory_order_release);
    }
#endif
}

#ifdef DEBUG
std::vector<const QoreTypeInfo*> qore_dbg_derived_type_components(const QoreTypeInfo* ti) {
    std::vector<const QoreTypeInfo*> rv;
    qore_for_each_derived_type_component(ti, [&rv] (const QoreTypeInfo* c) {
        if (c) {
            rv.push_back(c);
        }
    });
    return rv;
}

//! the countdown of qore_dbg_fail_derived_group_snapshot(): 0 = off
static std::atomic<int> dbg_derived_snapshot_fail{0};

int qore_dbg_fail_derived_group_snapshot(int n) {
    return dbg_derived_snapshot_fail.exchange(n, std::memory_order_relaxed);
}
#endif

bool qore_make_derived_type_immortal_now(const QoreTypeInfo* ti) {
    if (!ti || !ti->getBaseLinks()) {
        return false;
    }
    {
        AutoLocker al(ctl);
        if (ti->isImmortalDerived()) {
            return false;
        }
        qore_make_derived_type_immortal(ti);
    }
    return true;
}

//! the innermost capture of derived types of this thread (issue #6419)
static thread_local QoreDerivedTypeCapture* qore_derived_type_capture = nullptr;

QoreDerivedTypeCapture::QoreDerivedTypeCapture() : prev(qore_derived_type_capture) {
    qore_derived_type_capture = this;
}

QoreDerivedTypeCapture::~QoreDerivedTypeCapture() {
    qore_derived_type_capture = prev;
}

void QoreDerivedTypeCapture::getBaseOwners(std::vector<QoreTypeOwner*>& owners) const {
    // the types are held by the capture, so their base sets are read safely
    set.forEach([&owners] (const QoreTypeInfo* ti) {
        if (const std::vector<QoreTypeOwner*>* b = ti->getBaseOwners()) {
            for (QoreTypeOwner* o : *b) {
                if (std::find(owners.begin(), owners.end(), o) == owners.end()) {
                    owners.push_back(o);
                }
            }
        }
    });
}

//! Adds the mortal derived type \a d to the parse set of the Program being parsed in this thread, if any, and to the
//! capture of the thread, if any; the caller holds ctl (issue #6419)
/** \a is_new: \a d was just made, so the capture did not hold it: if adding it to the parse set fails, the capture
    releases it again, and no reference to \a d is left when this throws
*/
static void qore_note_parse_derived_type(const QoreTypeInfo* d, bool is_new = false) {
    if (!QoreTypeInfo::isMortal(d)) {
        return;
    }
    QoreDerivedTypeCapture* capture = qore_derived_type_capture;
    if (capture) {
        capture->add(d);
    }
    // the thread that compiles IR in the background is not a Qore thread and has no current Program: it parses nothing.
    // The types that it looks up are not freed meanwhile: the Program of the code references their declarations until
    // its teardown, which waits for the lowering, and specialized code has an epoch hold (issue #9691)
    QoreProgram* pgm = qore_thread_current_program_if_any();
    if (!pgm) {
        return;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    if (pp->parsing_in_progress.load(std::memory_order_relaxed)) {
        try {
            pp->parse_type_refs.add(d);
        } catch (...) {
            if (capture && is_new) {
                capture->remove(d);
            }
            throw;
        }
    }
}

//! Returns \a d, found in a derived-type cache; the caller holds ctl
/** A retired mortal derived type is kept in the caches until it is freed, so that the same type is returned for
    the same key (a type parameter, wildcard or buffer type is compared by pointer); returning it marks its group as
    touched, so that a free decided by two scans that this happened between restarts (issue #6419)
*/
template <typename T>
static __attribute__((noinline)) T* qore_touch_derived_based(T* d) {
    qore_note_parse_derived_type(d);
    if (d && d->isRetiredDerived()) {
        const std::vector<QoreTypeOwner*>* b = d->getBaseOwners();
        assert(b);
        for (QoreTypeOwner* o : *b) {
            ++o->type_owner_derived_link_gen;
        }
    }
    return d;
}

//! Returns \a d, found in a derived-type cache; the caller holds ctl
/** A type without a base set is neither mortal nor retired, so a cache hit on it (the common case: the derived types
    of builtin types) changes nothing and costs no call; one with a base set is touched by qore_touch_derived_based()
    (issue #6419)
*/
template <typename T>
static inline __attribute__((always_inline)) T* qore_touch_derived(T* d) {
    if (__builtin_expect(!d || !d->getBaseOwners(), 1)) {
        return d;
    }
    return qore_touch_derived_based(d);
}

//! Sets the base set of the new derived type \a d, built on the class \a qc (a parameterized class type) and the
//! types \a first and \a types, and links it into the derived lists of its bases, before it is published; the
//! caller holds ctl (issue #6419)
/** The types that \a d is built on already have their base sets, so the base set is the union of theirs, not a walk
    of the type, and of those of the mortal derived types that \a d names besides them, and of the declarations that
    \a d itself names, also those that do not make it mortal: it is not orphaned from them.  It can have copies of the
    pointers of an immortal type that it is built on, which has no base set (a union has the ones of its members).
    They are read in \a d, not in the types that they were copied from, which a retirement can orphan meanwhile
    without the lock.

    A derived type built on a type whose base set is not known (see qore_add_type_base_owners()) is immortal, as every
    derived type was before.  An immortal type is orphaned from a declaration when that is retired; one that names a
    declaration that is already retired is linked to what it names all the same, and a scan hands it to the stage 1
    orphaning (qore_free_derived_type_groups())
*/
static void qore_set_derived_type_base_owners(QoreTypeInfo* d, const QoreClass* qc, const QoreTypeInfo* first,
        const type_vec_t* types) {
    std::vector<QoreTypeOwner*> owners;
    if (qc) {
        QoreTypeOwner* o = &qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner;
        if (qore_type_owner_is_mortal_base(o)) {
            owners.push_back(o);
        }
    }
    bool mortal = qore_add_type_base_owners(owners, first);
    if (mortal && types) {
        for (const QoreTypeInfo* t : *types) {
            if (!qore_add_type_base_owners(owners, t)) {
                mortal = false;
                break;
            }
        }
    }
    if (!mortal) {
        // the type is kept until cleanup, so the mortal types that it is built on are too
        auto keep = [](const QoreTypeInfo* c) {
            if (QoreTypeInfo::isMortal(c)) {
                qore_make_derived_type_immortal(c);
            }
        };
        qore_for_each_derived_type_named(d, keep);
        // the base set of an immortal type can have freed declarations: only what the type itself names counts
        owners.clear();
    } else {
        // a mortal derived type that d names is freed with the first of its bases, so they are bases of d, too: they
        // are not always those of the types that d is built on, which can have been made, immortal, before a base was
        // retired, while the type that d names was made afterwards (the value type of a member of a union, made while
        // another thread retires the base)
        qore_for_each_derived_type_named(d, [&owners] (const QoreTypeInfo* c) {
            if (QoreTypeInfo::isMortal(c)) {
                const std::vector<QoreTypeOwner*>* b = c->getBaseOwners();
                owners.insert(owners.end(), b->begin(), b->end());
            }
        });
    }
    QoreDerivedTypeOrphaner names = QoreDerivedTypeOrphaner::collector();
    names.orphan(d);
    for (auto& i : names.named) {
        owners.push_back(i.first);
    }
    // a type built on no declaration that makes it mortal is immortal: it is orphaned from the others when they are
    // retired
    if (std::none_of(owners.begin(), owners.end(), [mortal] (const QoreTypeOwner* o) {
            return mortal ? qore_type_owner_is_mortal_base(o) : o->type_owner_retired;
        })) {
        // the retirement of a declaration finds the type in the caches by the types that it is built on; a derived
        // type among them can have left the caches already, or leave them before (see
        // qore_remove_derived_types_from_caches()): the declarations that the type names are recorded for it then
        auto derived = [d] (const QoreTypeInfo* c) {
            return c && c != d && !type_owner_of_decl_type(c);
        };
        if (!names.named.empty() && (derived(first)
                || (types && std::any_of(types->begin(), types->end(), derived)))) {
            for (auto& i : names.named) {
                try {
                    qore_type_note_named_locked(i.first, d);
                } catch (std::bad_alloc&) {
                    // not recorded: kept until library cleanup
                    i.first->type_owner_unfreeable = true;
                }
            }
        }
        return;
    }
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    owners.shrink_to_fit();
    size_t n = owners.size();
    // everything is allocated before the type is linked: nothing is linked if an allocation fails
    std::unique_ptr<QoreDerivedTypeLink[]> links(new QoreDerivedTypeLink[n]);
    auto set = std::make_unique<const std::vector<QoreTypeOwner*>>(std::move(owners));
    // the last allocation: it is returned to the arena only by a scan that frees the type or below
    QoreTypeRefShard* shards = qore_alloc_type_ref_shards();
    bool retired = false;
    for (size_t i = 0; i < n; ++i) {
        QoreTypeOwner* o = (*set)[i];
        QoreDerivedTypeLink& l = links[i];
        l.base = o;
        l.type = d;
        l.next = o->type_owner_derived_head;
        if (l.next) {
            l.next->prev = &l;
        }
        o->type_owner_derived_head = &l;
        ++o->type_owner_derived_link_gen;
        if (o->type_owner_retired) {
            retired = true;
        }
    }
    d->setBaseOwners(std::move(set), std::move(links), shards);
    d->setDerivedIdentitySerial(qore_get_next_class_instance_serial());
    if (!mortal) {
        d->setImmortal();
    }
    try {
        qore_note_parse_derived_type(d, true);
    } catch (...) {
        // no reference to the type is left: it is unlinked, and the caller frees it
        qore_unlink_derived_type(d);
        qore_release_type_ref_shards(d);
        throw;
    }
    if (mortal) {
        qore_made_mortal_derived_types.fetch_add(1, std::memory_order_relaxed);
    }
    // a type made on a retired base is retired from its creation, so that no cache that is validated by the method
    // dispatch epoch is filled with it (issue #6419)
    if (retired) {
        d->setRetiredDerived();
    }
}

namespace {
//! Collects the binary module declarations that a type names, directly or through the types that it is made of
/** A compound type (list<ModEnum>, hash<string, hash<ModHd>>, a union, a parameterized class, a code type) names the
    declarations of its element, member, argument, parameter and return types; the walk follows the types as
    QoreDerivedTypeOrphaner does, and not the declarations that it finds (what a declaration names is its own), nor
    type parameters, which belong to the declaration that declares them (qore#7533)
*/
class QoreModuleTypeOwnerCollector {
public:
    QoreModuleTypeOwnerCollector(std::vector<QoreTypeOwner*>& names) : names(names) {
    }

    void add(const QoreTypeInfo* ti) {
        // every type is walked once: a type can be reached by several paths
        if (!ti || !visited.insert(ti).second) {
            return;
        }
        if (QoreTypeOwner* o = type_owner_of_decl_type(ti)) {
            addOwner(o);
            return;
        }
        for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
            addSpec(as.spec);
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            addSpec(rs.spec);
        }
        // the orphanable views, which QoreDerivedTypeOrphaner walks, not the legacy copies kept for the deprecated
        // reflection functions (qore#7533)
        if (const QoreParameterizedClassTypeInfo* pti = dynamic_cast<const QoreParameterizedClassTypeInfo*>(ti)) {
            addClass(pti->getOrphanableBaseClass().get());
            for (const QoreOrphanablePtr<const QoreTypeInfo>& arg : pti->getTypeArgs().getOrphanable()) {
                add(arg.get());
            }
        } else if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
            for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableMemberTypes()) {
                add(m.get());
            }
            for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableExactMembers()) {
                add(m.get());
            }
        } else if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
            add(cti->getOrphanableReturnType().get());
            for (const QoreOrphanablePtr<const QoreTypeInfo>& p : cti->getParamTypes().getOrphanable()) {
                add(p.get());
            }
        } else if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
            add(wti->getOrphanableBound().get());
        } else if (const QoreComplexSoftListTypeInfo* sti = dynamic_cast<const QoreComplexSoftListTypeInfo*>(ti)) {
            // a soft list type made from its accept and return specs has no element cell (qore#7533)
            if (const QoreOrphanablePtr<const QoreTypeInfo>* cell = sti->getOrphanableElementCell()) {
                add(cell->get());
            }
        } else if (const QoreComplexSoftListOrNothingTypeInfo* sti
                = dynamic_cast<const QoreComplexSoftListOrNothingTypeInfo*>(ti)) {
            if (const QoreOrphanablePtr<const QoreTypeInfo>* cell = sti->getOrphanableElementCell()) {
                add(cell->get());
            }
        }
    }

private:
    std::vector<QoreTypeOwner*>& names;
    std::set<const QoreTypeInfo*> visited;

    void addOwner(QoreTypeOwner* o) {
        if (o->isTypeOwnerModule() && std::find(names.begin(), names.end(), o) == names.end()) {
            names.push_back(o);
        }
    }

    void addClass(const QoreClass* qc) {
        if (!qc) {
            return;
        }
        qore_class_private* priv = qore_class_private::get(*const_cast<QoreClass*>(qc));
        if (priv) {
            addOwner(&priv->type_owner);
        }
    }

    void addSpec(const QoreTypeSpec& spec) {
        switch (spec.getTypeSpec()) {
            case QTS_CLASS:
                addClass(spec.getClass());
                break;
            case QTS_HASHDECL:
                if (const TypedHashDecl* hd = spec.getHashDecl()) {
                    addOwner(&typed_hash_decl_private::get(*const_cast<TypedHashDecl*>(hd))->type_owner);
                }
                break;
            case QTS_ENUM:
                if (const QoreEnumDecl* ed = spec.getEnum()) {
                    addOwner(&qore_enum_decl_private::get(*const_cast<QoreEnumDecl*>(ed))->type_owner);
                }
                break;
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXSOFTLIST:
            case QTS_COMPLEXHARDREF:
            case QTS_COMPLEXREF:
            case QTS_COMPLEXBUFFER:
            case QTS_PARAMCLASS:
            case QTS_WILDCARD:
                add(spec.getOrphanableTypeInfo());
                break;
            default:
                break;
        }
    }
};
}

void qore_type_owner_add_module_names(std::vector<QoreTypeOwner*>& names, const QoreTypeInfo* ti) {
    if (!ti) {
        return;
    }
    assert(qore_type_info_is_live(ti));
    QoreModuleTypeOwnerCollector(names).add(ti);
}

void qore_type_owner_add_module_class_names(std::vector<QoreTypeOwner*>& names,
        qore_type_owner_module_names_cache_t* cache) {
    // only the declarations listed when called are walked: what a declaration that they name names is not
    std::vector<QoreTypeOwner*> sig_names;
    for (size_t i = 0, e = names.size(); i < e; ++i) {
        const QoreTypeOwner* o = names[i];
        assert(o->isTypeOwnerModule());
        const std::vector<QoreTypeOwner*>* found;
        if (cache) {
            qore_type_owner_module_names_cache_t::iterator ci = cache->find(o);
            if (ci == cache->end()) {
                std::vector<QoreTypeOwner*> v;
                o->getTypeOwnerModuleSignatureNames(v);
                ci = cache->emplace(o, std::move(v)).first;
            }
            found = &ci->second;
        } else {
            sig_names.clear();
            o->getTypeOwnerModuleSignatureNames(sig_names);
            found = &sig_names;
        }
        for (QoreTypeOwner* n : *found) {
            if (std::find(names.begin(), names.end(), n) == names.end()) {
                names.push_back(n);
            }
        }
    }
}

void qore_type_owner_add_name(std::vector<QoreTypeOwner*>& names, const QoreTypeInfo* ti, const QoreTypeOwner* self,
        bool module_names) {
    if (!ti) {
        return;
    }
    // a declaration names the types of its members by pointer: the owner of a type that it names must outlive it, or
    // be kept by a reference or retired (QoreTypeOwnerBatch)
    assert(qore_type_info_is_live(ti));
    QoreTypeOwner* o = type_owner_of_decl_type(ti);
    if (o && !o->isTypeOwnerSystem()) {
        if (o != self) {
            names.push_back(o);
        }
        return;
    }
    // a mortal derived type lives as long as all of its bases: the declaration names them, so that none is freed
    // while it lives (issue #6419)
    if (QoreTypeInfo::isMortal(ti)) {
        for (QoreTypeOwner* b : *ti->getBaseOwners()) {
            if (b != self) {
                names.push_back(b);
            }
        }
    }
    // the binary module declarations that it names, directly or through a compound type (qore#7533)
    if (module_names) {
        QoreModuleTypeOwnerCollector(names).add(ti);
    }
}

//! Returns the binary module declarations that a declaration of a Program names (qore#7533): its names that are
//! module declarations, and what the module classes among them name in their own types; the caller holds ctl
static std::vector<QoreTypeOwner*> type_owner_module_names(const std::vector<QoreTypeOwner*>& names,
        qore_type_owner_module_names_cache_t* module_class_names) {
    std::vector<QoreTypeOwner*> mod_names;
    for (QoreTypeOwner* n : names) {
        if (n->isTypeOwnerModule() && std::find(mod_names.begin(), mod_names.end(), n) == mod_names.end()) {
            mod_names.push_back(n);
        }
    }
    // a class's type is shared with its copies, so the declaration names a module's original class, whose member and
    // signature types the code of its Program reads (qore#7533)
    qore_type_owner_add_module_class_names(mod_names, module_class_names);
    return mod_names;
}

//! Gives a declaration the references to the binary module declarations that it names (type_owner_module_refs);
//! does not throw; the caller holds ctl
static void type_owner_set_module_refs(QoreTypeOwner* o, std::vector<QoreTypeOwner*>& mod_names) {
    assert(o->type_owner_module_refs.empty());
    for (QoreTypeOwner* n : mod_names) {
        n->refTypeOwner();
    }
    o->type_owner_module_refs.swap(mod_names);
    o->type_owner_module_refs_taken = true;
}

//! true once a builtin declaration became mortal at run time (qore_runtime_mortal_decls_exist(); qore#7680)
static std::atomic<bool> runtime_mortal_decls_exist{false};

bool qore_runtime_mortal_decls_exist() {
    return runtime_mortal_decls_exist.load(std::memory_order_acquire);
}

void qore_set_runtime_mortal_decls_exist() {
    if (!runtime_mortal_decls_exist.load(std::memory_order_relaxed)) {
        runtime_mortal_decls_exist.store(true, std::memory_order_release);
    }
}

#ifdef DEBUG
//! the number of the next calls of qore_type_owner_take_runtime_refs() that fail (qore_dbg_fail_next_runtime_refs())
static std::atomic<int> dbg_fail_runtime_refs{0};

void qore_dbg_fail_next_runtime_refs(int count) {
    dbg_fail_runtime_refs.store(count, std::memory_order_relaxed);
}

//! the number of builtin declarations added at run time to a namespace that no Program owns that name a mortal
//! declaration (qore_dbg_unowned_program_local_names())
static std::atomic<int64> dbg_unowned_program_local_names{0};

//! the number of refused builtin variants (qore_dbg_refused_shared_variants())
static std::atomic<int64> dbg_refused_shared_variants{0};

int64 qore_dbg_refused_shared_variants() {
    return dbg_refused_shared_variants.load(std::memory_order_relaxed);
}

void qore_dbg_count_refused_shared_variant() {
    dbg_refused_shared_variants.fetch_add(1, std::memory_order_relaxed);
}

int64 qore_dbg_unowned_program_local_names() {
    return dbg_unowned_program_local_names.load(std::memory_order_relaxed);
}

void qore_dbg_check_unowned_names(const QoreTypeOwner* owner) {
    std::vector<QoreTypeOwner*> names;
    AutoLocker al(ctl);
    owner->getTypeOwnerNames(names);
    for (QoreTypeOwner* n : names) {
        if (!n->isTypeOwnerSystem()) {
            dbg_unowned_program_local_names.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}
#endif

size_t qore_type_owner_set_refs_pending(const std::vector<QoreTypeOwner*>& owners) {
    size_t count = 0;
    AutoLocker al(ctl);
    for (QoreTypeOwner* o : owners) {
        if (!o->type_owner_module_refs_taken && !o->type_owner_refs_pending) {
            o->type_owner_refs_pending = true;
            ++count;
        }
    }
    return count;
}

void qore_type_owner_get_refs_pending(const std::vector<QoreTypeOwner*>& all, std::vector<QoreTypeOwner*>& pending) {
    AutoLocker al(ctl);
    for (QoreTypeOwner* o : all) {
        if (o->type_owner_refs_pending) {
            pending.push_back(o);
        }
    }
}

const QoreProgram* qore_type_owner_ns_program(const qore_ns_private* ns) {
    return ns ? ns->getProgram() : nullptr;
}

qore_program_id_t qore_type_owner_ns_program_id(const qore_ns_private* ns) {
    // the Program is allocated while it owns the namespace: it clears the namespaces of its declarations under their
    // locks before it is freed (qore_root_ns_private::clearClassNamespaces())
    const QoreProgram* pgm = qore_type_owner_ns_program(ns);
    return pgm ? pgm->getProgramId() : 0;
}

bool qore_type_owner_take_runtime_refs(const std::vector<QoreTypeOwner*>& owners, const qore_root_ns_private* root,
        qore_program_id_t own_pgm_id) {
    // every caller passes the root namespace of a Program (that of the namespaces of declarations that the Program
    // owns, of a Program-local hashdecl, or of the Program that imports a class), or nullptr: the declarations of the
    // tree of root are those of its Program, so the root namespace of a declaration, which that Program clears under
    // the lock of the declaration, is not read (qore#8591)
    assert(!root || root->pgm);
    if (owners.empty() || type_owner_cleanup.load(std::memory_order_acquire)) {
        return true;
    }
    AutoLocker al(ctl);
    qore_type_owner_module_names_cache_t module_class_names;
    // every list is made before any reference is taken, so that a failed allocation takes none
    struct Refs {
        QoreTypeOwner* owner;
        std::vector<QoreTypeOwner*> mod_names;
        std::vector<QoreTypeOwner*> xrefs;
    };
    std::vector<Refs> refs;
    try {
#ifdef DEBUG
        if (dbg_fail_runtime_refs.load(std::memory_order_relaxed) > 0) {
            dbg_fail_runtime_refs.fetch_sub(1, std::memory_order_relaxed);
            throw std::bad_alloc();
        }
#endif
        refs.reserve(owners.size());
        std::vector<QoreTypeOwner*> names;
        for (QoreTypeOwner* o : owners) {
            // a concrete declaration made before its builtin generic hashdecl was marked keeps it from now on
            QoreTypeOwner* generic = o->getTypeOwnerGeneric();
            if (generic && !generic->isTypeOwnerSystem()) {
                type_owner_keep(o, generic);
            }
            if (o->type_owner_module_refs_taken) {
                continue;
            }
            names.clear();
            o->getTypeOwnerNames(names);
            refs.push_back(Refs{o, type_owner_module_names(names, &module_class_names), {}});
            std::vector<QoreTypeOwner*>& xrefs = refs.back().xrefs;
            for (QoreTypeOwner* n : names) {
                // a declaration of its own Program is decided with it by its Program's batch
                if (n->isTypeOwnerSystem() || std::find(owners.begin(), owners.end(), n) != owners.end()
                        || std::find(xrefs.begin(), xrefs.end(), n) != xrefs.end()) {
                    continue;
                }
                // the declarations of the namespace tree of root: one root namespace is that of one Program, whose
                // namespace of a class is not dereferenced, as the Program can destroy it in another thread (qore#8155)
                if (root && n->getTypeOwnerProgram() == root->pgm) {
                    continue;
                }
                // or of the Program with the ID given, which no declaration of a deleted Program has (qore#8866)
                if (!root && own_pgm_id && n->getTypeOwnerProgramId() == own_pgm_id) {
                    continue;
                }
                xrefs.push_back(n);
            }
        }
    } catch (std::bad_alloc&) {
        return false;
    }
    // nothing is thrown from here on
    for (Refs& i : refs) {
        type_owner_set_module_refs(i.owner, i.mod_names);
        assert(i.owner->type_owner_xrefs.empty());
        for (QoreTypeOwner* n : i.xrefs) {
            n->refTypeOwner();
        }
        i.owner->type_owner_xrefs.swap(i.xrefs);
    }
    for (QoreTypeOwner* o : owners) {
        o->type_owner_refs_pending = false;
    }
    return true;
}

QoreTypeOwnerBatch::QoreTypeOwnerBatch(qore_ns_private& ns) {
    // after library cleanup, declarations are freed when their last reference is released
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        return;
    }
    std::vector<QoreTypeOwner*> all;
    ns.getTypeOwners(all);
    init(all);
}

QoreTypeOwnerBatch::QoreTypeOwnerBatch(const std::vector<QoreTypeOwner*>& all) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        return;
    }
    init(all);
}

#ifdef DEBUG
//! armed by qore_dbg_fail_next_type_owner_batch(): the next batch made in the thread fails after its references
static thread_local bool qore_dbg_fail_type_owner_batch = false;
//! set when an armed batch failed, until qore_dbg_type_owner_batch_failed() reads it
static thread_local bool qore_dbg_type_owner_batch_did_fail = false;

void qore_dbg_fail_next_type_owner_batch() {
    qore_dbg_fail_type_owner_batch = true;
    qore_dbg_type_owner_batch_did_fail = false;
}

bool qore_dbg_type_owner_batch_failed() {
    bool rv = qore_dbg_type_owner_batch_did_fail;
    qore_dbg_fail_type_owner_batch = false;
    qore_dbg_type_owner_batch_did_fail = false;
    return rv;
}
#endif

void QoreTypeOwnerBatch::init(const std::vector<QoreTypeOwner*>& all) {
    // the destructor does not run if the constructor fails (std::bad_alloc): the references taken are released then,
    // and each declaration is decided when its last reference is released, as without a batch (qore#8772); declared
    // before the locks below, which are released first
    struct OwnerRefs {
        std::vector<QoreTypeOwner*>& owners;
        bool done = false;
        ~OwnerRefs() {
            if (!done) {
                for (QoreTypeOwner* o : owners) {
                    o->derefTypeOwner();
                }
                owners.clear();
            }
        }
    } owner_refs{owners};
    std::set<QoreTypeOwner*> seen;
    owners.reserve(all.size());
    for (QoreTypeOwner* o : all) {
        if (seen.insert(o).second) {
            o->refTypeOwner();
            owners.push_back(o);
        }
    }
#ifdef DEBUG
    // a test fails the batch here, after its references (qore#8772)
    if (qore_dbg_fail_type_owner_batch) {
        qore_dbg_fail_type_owner_batch = false;
        qore_dbg_type_owner_batch_did_fail = true;
        throw std::bad_alloc();
    }
#endif
    // the references to declarations of this batch that a declaration took as module references before a later
    // attach marked them, released after the lock is released: this batch references each of them, so no release
    // frees one (qore#7680)
    struct SameBatchRefs {
        std::vector<QoreTypeOwner*> refs;
        ~SameBatchRefs() {
            for (QoreTypeOwner* n : refs) {
                n->derefTypeOwner();
            }
        }
    } same_batch;
    // what each declaration names is taken now, while every type is valid; a declaration whose names are counted
    // (one that survived another Program sharing it) keeps them
    AutoLocker al(ctl);
    std::vector<QoreTypeOwner*> names;
    // what each binary module class named by the declarations names in its own types, walked once (qore#7533)
    qore_type_owner_module_names_cache_t module_class_names;
    for (QoreTypeOwner* o : owners) {
        bool user = !o->type_owner_names_counted;
        bool module = !o->type_owner_module_refs_taken;
        if (!user && !module) {
            continue;
        }
        names.clear();
        o->getTypeOwnerNames(names);
        if (user) {
            // unknown until the list is complete, as filling it can fail (qore#8772)
            o->type_owner_names_known = false;
            o->type_owner_names_kept = false;
            o->type_owner_names.clear();
            for (QoreTypeOwner* n : names) {
                if (!n->isTypeOwnerSystem()) {
                    o->type_owner_names.push_back(n);
                }
            }
            o->type_owner_names_known = true;
        }
        if (module) {
            // the binary module declarations that it names are not decided with the declarations of Programs: they
            // are referenced until it is destroyed, as their module can be deleted before it; a hashdecl copy, which
            // references them itself, does not list them (qore#7533)
            std::vector<QoreTypeOwner*> mod_names = type_owner_module_names(names, &module_class_names);
            type_owner_set_module_refs(o, mod_names);
        }
    }
    // a builtin declaration that another declaration referenced as a module's while it was not marked yet, and that a
    // later attach marked in the same Program, is decided with it by this batch: the reference is released, so that
    // two such declarations that name each other do not keep each other until library cleanup (qore#7680)
    for (QoreTypeOwner* o : owners) {
        std::vector<QoreTypeOwner*>& mod = o->type_owner_module_refs;
        for (auto i = mod.begin(); i != mod.end();) {
            if (!(*i)->isTypeOwnerSystem() && seen.count(*i)) {
                same_batch.refs.push_back(*i);
                i = mod.erase(i);
            } else {
                ++i;
            }
        }
    }
    owner_refs.done = true;
}

QoreTypeOwnerBatch::~QoreTypeOwnerBatch() {
    if (owners.empty()) {
        return;
    }
    // the tombstones of the declarations that do not make the types built on them mortal (those of a Program that an
    // embedder creates, for example) are made now, if derived types name them: each of these types is kept until
    // library cleanup and is orphaned (issue #6419).  The types built on the others are freed with them and need no
    // tombstone; one that is made immortal gets it when it is orphaned: everything that a tombstone is made from is
    // kept until the declaration is freed (type_owner_walk_names(), qore_type_owner_keep_names())
    if (!type_owner_cleanup.load(std::memory_order_acquire) && !type_retirement_off.load(std::memory_order_acquire)) {
        // and the concrete declarations of the Program's generic hashdecls (HD<X>), which their caches hold and
        // release when the generic hashdecl is destroyed (referenced here while their tombstones are made)
        std::vector<QoreTypeOwner*> concrete;
        for (QoreTypeOwner* o : owners) {
            o->getTypeOwnerCachedDecls(concrete);
        }
        std::vector<QoreTypeOwner*> named;
        {
            AutoLocker al(ctl);
            for (std::vector<QoreTypeOwner*>* v : {&owners, &concrete}) {
                for (QoreTypeOwner* o : *v) {
                    if (!qore_type_owner_is_mortal_base(o) && type_owner_retires(o)) {
                        named.push_back(o);
                    }
                }
            }
        }
        if (!named.empty()) {
            QoreTypeEpochEntryHelper epoch_entry;
            for (QoreTypeOwner* o : named) {
                qore_type_owner_make_tombstone(o);
            }
        }
#ifdef DEBUG
        qore_type_dbg_retirement_hold(QTRH_BATCH);
#endif
        std::vector<QoreTypeOwner*> release_concrete;
        release_concrete.swap(concrete);
        type_owner_release(release_concrete);
    }
    std::vector<QoreTypeOwner*> release_list;
    {
        AutoLocker al(ctl);
        // the declarations that something other than this batch still references survive the Program, and so do
        // the hashdecls retired below (derived types name their types), which keep their members; each one keeps
        // what it names with a reference, and a declaration of the Program kept so survives in turn; the others are
        // destroyed together and do not keep each other
        std::set<QoreTypeOwner*> batch(owners.begin(), owners.end());
        // the references that the declarations of the batch hold on each other beyond their names (the base classes of
        // a class, for example) are not references from outside: a class that only its subclasses of the same Program
        // reference does not survive it, as they do not (qore#8817)
        std::map<QoreTypeOwner*, std::vector<QoreTypeOwner*>> held;
        std::map<QoreTypeOwner*, int> internal;
        {
            std::vector<QoreTypeOwner*> refs;
            for (QoreTypeOwner* o : owners) {
                refs.clear();
                o->getTypeOwnerHeldRefs(refs);
                // except those that it holds without a reference: as a member of the group of another Program's
                // survivors (a declaration that the Programs share), or as a retired declaration; they are not in its
                // target's reference count, as for type_owner_find_cyclic_survivors()
                for (const std::vector<QoreTypeOwner*>* uncounted
                        : {&o->type_owner_group_held, &o->type_owner_retired_held}) {
                    for (QoreTypeOwner* n : *uncounted) {
                        auto i = std::find(refs.begin(), refs.end(), n);
                        assert(i != refs.end());
                        if (i != refs.end()) {
                            refs.erase(i);
                        }
                    }
                }
                for (QoreTypeOwner* n : refs) {
                    if (batch.count(n)) {
                        held[o].push_back(n);
                        ++internal[n];
                    }
                }
            }
        }
        std::set<QoreTypeOwner*> survivors;
        std::vector<QoreTypeOwner*> work;
        for (QoreTypeOwner* o : owners) {
            auto i = internal.find(o);
            if (o->getTypeOwnerReferenceCount() > 1 + (i == internal.end() ? 0 : i->second)) {
                survivors.insert(o);
                work.push_back(o);
            } else if (type_owner_retires(o)) {
                // a declaration retired below keeps what it names until it is freed: also one that only a retired
                // declaration of another Program holds (the source of a copy, or its parent)
                type_owner_walk_names(o);
            }
        }

        while (!work.empty()) {
            QoreTypeOwner* o = work.back();
            work.pop_back();
            // what a survivor holds survives with it (qore#8817)
            auto hi = held.find(o);
            if (hi != held.end()) {
                for (QoreTypeOwner* n : hi->second) {
                    if (survivors.insert(n).second) {
                        work.push_back(n);
                    }
                }
            }
            if (o->type_owner_names_counted) {
                continue;
            }
            for (QoreTypeOwner* n : o->type_owner_names) {
                if (batch.count(n) && survivors.insert(n).second) {
                    work.push_back(n);
                }
            }
        }
        // the survivors whose names are not counted yet (declarations that survived another Program sharing them
        // already belong to it) and that name or are named by another one form a group, in which they name each
        // other without references
        std::set<QoreTypeOwner*> linked;
        for (QoreTypeOwner* o : survivors) {
            if (o->type_owner_names_counted || o->type_owner_group || !o->type_owner_names_known) {
                continue;
            }
            for (QoreTypeOwner* n : o->type_owner_names) {
                if (n != o && survivors.count(n) && !n->type_owner_names_counted && !n->type_owner_group) {
                    linked.insert(o);
                    linked.insert(n);
                }
            }
        }
        QoreTypeOwnerGroup* g = nullptr;
        for (QoreTypeOwner* o : linked) {
            if (!g) {
                g = new QoreTypeOwnerGroup;
                type_owner_groups.insert(g);
            }
            g->members.push_back(o);
            o->type_owner_group = g;
            o->type_owner_group_live = true;
            ++g->live;
        }
        // the members hold each other without references, as they name each other: the group keeps what a live or
        // referenced member holds (type_owner_group_reach()), and the references are taken again when a member leaves
        // the group (qore#8817); the batch references every member, so their release below frees none of them
        if (g) {
            for (QoreTypeOwner* o : g->members) {
                auto hi = held.find(o);
                if (hi == held.end()) {
                    continue;
                }
                for (QoreTypeOwner* n : hi->second) {
                    if (n->type_owner_group != g) {
                        continue;
                    }
                    // without memory for the lists, the member keeps the reference, which keeps the group until
                    // library cleanup, as a reference from outside would
                    o->type_owner_had_uncounted.store(true, std::memory_order_release);
                    try {
                        o->type_owner_group_held.push_back(n);
                    } catch (std::bad_alloc&) {
                        continue;
                    }
                    try {
                        release_list.push_back(n);
                    } catch (std::bad_alloc&) {
                        o->type_owner_group_held.pop_back();
                        continue;
                    }
                    ++n->type_owner_group_held_by;
                }
            }
        }
        for (QoreTypeOwner* o : survivors) {
            type_owner_count_names(o);
        }
        // a declaration destroyed with the Program no longer keeps what it named as a survivor of another Program;
        // one that is a member of a group of another Program's survivors is released below like the others, but the
        // group can keep it (type_owner_group_hold()) with the names that it lists: it keeps its references to them,
        // which it gives up when it is freed (qore_type_owner_destroyed()) or retired, as the names that a group
        // sweeps are read while it exists
        for (QoreTypeOwner* o : owners) {
            if (!survivors.count(o) && !o->type_owner_group) {
                type_owner_uncount_names(o, release_list);
            }
        }
    }
    type_owner_release(release_list);
    for (QoreTypeOwner* o : owners) {
        o->derefTypeOwner();
    }
}

//! true while this thread runs qore_type_retirement_free(): the frees it makes can retire and release declarations,
//! which call it again
static thread_local bool qore_type_retirement_freeing = false;

#ifdef DEBUG
bool qore_type_retirement_is_freeing() {
    return qore_type_retirement_freeing;
}

//! armed by dbg_type_retirement_clobber_errno(): each free sets errno, as a failing system call in it would, so that
//! a test can check that the callers that must keep errno do (qore#8758)
static std::atomic<bool> qore_dbg_free_clobbers_errno{false};

bool qore_dbg_type_retirement_clobber_errno(bool arm) {
    return qore_dbg_free_clobbers_errno.exchange(arm, std::memory_order_acq_rel);
}
#endif

//! Returns true if the retired declaration \a o is kept only by the mortal derived types built on it, which can be
//! freed with it as a group; the caller holds ctl (issue #6419)
static bool type_owner_derived_group_ready(const QoreTypeOwner* o) {
    return o->type_owner_derived_head && o->type_owner_retire_epoch && !o->type_owner_retiring
        && !o->type_owner_unfreeable && !o->type_owner_kept_by && !o->type_owner_group
        && o->type_owner_retirement_ref && o->getTypeOwnerReferenceCount() == 1;
}

#ifdef DEBUG
namespace {
//! the point armed by qore_dbg_fail_retirement_alloc() in this thread: 0 = none
thread_local int dbg_retirement_alloc_point = 0;
//! the countdown of qore_dbg_fail_retirement_alloc() in this thread: 0 = off
thread_local int dbg_retirement_alloc_fail = 0;
}

int qore_dbg_fail_retirement_alloc(int point, int n) {
    int rv = dbg_retirement_alloc_fail;
    dbg_retirement_alloc_point = n ? point : 0;
    dbg_retirement_alloc_fail = n;
    return rv;
}

void qore_dbg_retirement_alloc(int point) {
    // only the passes of the thread that armed the point count; the pass that takes the countdown to 0 fails and
    // disarms the point
    if (dbg_retirement_alloc_fail > 0 && dbg_retirement_alloc_point == point && !--dbg_retirement_alloc_fail) {
        dbg_retirement_alloc_point = 0;
        throw std::bad_alloc();
    }
}
#endif

//! Keeps derived types made immortal whose hand-off failed with what they name; the caller holds ctl (issue #8442)
/** The bases of each type still linked and every declaration that it names are kept until library cleanup, and so are
    the declarations of the pairs left to orphan; nothing is allocated.  A type still linked to its bases is not handed
    off again, as their groups are never ready.  A type that is not linked anymore was recorded, by a retirement of one
    of its bases, which orphans it, or by the hand-off itself before the failure: its bases are no longer kept by it
    and can have been freed, so neither they nor what the type names are read
*/
static void qore_keep_immortal_handoff(const std::vector<const QoreTypeInfo*>& immortal, qore_named_pair_vec_t& late)
        noexcept {
    for (const QoreTypeInfo* d : immortal) {
        QoreDerivedTypeLink* links = d->getBaseLinks();
        if (!links) {
            continue;
        }
        bool linked = false;
        for (size_t j = 0, n = d->getBaseOwners()->size(); j < n; ++j) {
            QoreTypeOwner* o = links[j].base;
            if (!o) {
                continue;
            }
            // the link keeps it
            assert(qore_type_owner_is_live(o));
            o->type_owner_unfreeable = true;
            linked = true;
        }
        if (linked) {
            qore_keep_named_decls(d);
        }
    }
    qore_keep_late_pairs(late);
}

//! Hands derived types that became immortal to the stage 1 orphaning; the caller holds no type lock (issue #6419)
/** They are still linked, so their bases are kept while they are orphaned from the retired ones; then they are
    recorded as retired derived types (kept until library cleanup), removed from the caches and unlinked.  The retired
    bases take their epochs again after the orphaning stores, and a type that a retirement of one of its bases recorded
    meanwhile is skipped (issue #8442).  If an allocation fails, the types and what they name are kept until library
    cleanup
*/
static void qore_retire_immortal_derived_types(const std::vector<const QoreTypeInfo*>& immortal) {
    if (immortal.empty()) {
        return;
    }
#ifdef DEBUG
    qore_type_dbg_retirement_hold(QTRH_IMMORTAL_START);
#endif
    // the declarations read here are not freed while this thread reads them, also by the orphaning of the declarations
    // whose retirement has taken its record (see qore_type_retire_epoch, issue #8442)
    QoreTypeEpochEntryHelper epoch_entry;
    qore_named_pair_vec_t late;
    try {
#ifdef DEBUG
        qore_dbg_retirement_alloc(QRAP_HANDOFF_START);
#endif
        // the retired bases of each type that is still linked, read under the lock: a type that a retirement of one of
        // its bases recorded meanwhile is unlinked, and its bases are no longer kept by it (issue #8442)
        std::vector<std::vector<QoreTypeOwner*>> retired_bases(immortal.size());
        std::vector<bool> linked(immortal.size(), false);
        {
            AutoLocker al(ctl);
            for (size_t i = 0; i < immortal.size(); ++i) {
                QoreDerivedTypeLink* links = immortal[i]->getBaseLinks();
                if (!links) {
                    continue;
                }
                for (size_t j = 0, n = immortal[i]->getBaseOwners()->size(); j < n; ++j) {
                    QoreTypeOwner* o = links[j].base;
                    if (!o) {
                        continue;
                    }
                    linked[i] = true;
                    if (o->type_owner_retired) {
                        retired_bases[i].push_back(o);
                    }
                }
            }
        }
        std::vector<QoreTypeOwner*> unfreeable;
        qore_named_pair_vec_t named;
        for (size_t i = 0; i < immortal.size(); ++i) {
            if (!linked[i]) {
                continue;
            }
            if (retired_bases[i].empty()) {
                QoreDerivedTypeOrphaner orphaner(nullptr);
                orphaner.orphan(immortal[i]);
                named.insert(named.end(), orphaner.named.begin(), orphaner.named.end());
                continue;
            }
            for (QoreTypeOwner* o : retired_bases[i]) {
                QoreDerivedTypeOrphaner orphaner(o);
                orphaner.orphan(immortal[i]);
                unfreeable.insert(unfreeable.end(), orphaner.unfreeable.begin(), orphaner.unfreeable.end());
                for (auto& n : orphaner.named) {
                    if (std::find(retired_bases[i].begin(), retired_bases[i].end(), n.first)
                            == retired_bases[i].end()) {
                        named.push_back(n);
                    }
                }
            }
        }
#ifdef DEBUG
        qore_type_dbg_retirement_hold(QTRH_IMMORTAL_ORPHANED);
        qore_dbg_retirement_alloc(QRAP_HANDOFF_ORPHANED);
#endif
        std::set<const QoreTypeInfo*> ds(immortal.begin(), immortal.end());
        late.reserve(named.size());
        AutoLocker al(ctl);
        for (QoreTypeOwner* o : unfreeable) {
            o->type_owner_unfreeable = true;
        }
        // a declaration retired meanwhile whose purge has not taken its record yet finds the type there; one whose
        // retirement has taken it gets it orphaned below (issue #8442)
        for (auto& n : named) {
            qore_record_named_decl(n, late);
        }
#ifdef DEBUG
        qore_dbg_retirement_alloc(QRAP_HANDOFF_RECORDED);
#endif
        qore_remove_derived_types_from_caches(ds);
        // after the orphaning stores: a thread that reads this epoch reads the tombstones
        uint64_t epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
        // the retired bases take it too: a thread that read a pointer to one of them before the orphaning can have
        // published a later epoch than its retirement's, and the base can be freed as soon as the types are unlinked
        // (issue #8442)
        for (const std::vector<QoreTypeOwner*>& bases : retired_bases) {
            for (QoreTypeOwner* o : bases) {
                // 0 while it is being retired: it takes its epoch after this
                if (o->type_owner_retire_epoch) {
                    o->type_owner_retire_epoch = epoch;
                }
            }
        }
        for (const QoreTypeInfo* d : immortal) {
            // a retirement of a base meanwhile may have recorded it already
            qore_record_retired_derived_type(const_cast<QoreTypeInfo*>(d), epoch);
        }
    } catch (std::bad_alloc&) {
        // only allocations fail here: the locks are std::mutex locks taken in a valid state, whose failure is a broken
        // process that std::terminate() reports (issue #8442)
        AutoLocker al(ctl);
        qore_keep_immortal_handoff(immortal, late);
        return;
    }
    qore_orphan_late_derived_types(late);
}

//! the longest time between the scan that takes the snapshot of a group of derived types and the scan that frees the
//! group: an older snapshot is dropped and taken again; the counters of the shards are 64-bit and only grow, so they
//! cannot wrap in any window: this only bounds the age of a snapshot
static constexpr std::chrono::seconds QORE_DERIVED_GROUP_MAX_WINDOW(3600);

//! Returns true if every counter of a type is as in the snapshot of its group (issue #6419)
/** Every counter, not their sums: each counter only grows, so a counter that is unchanged was constant from its read
    in the snapshot to its read here, and all of the first reads come before all of the second, so there was an
    instant, which includes the bump of the epoch, at which the count was 0; sums that are equal could hide a
    reference taken in one shard and released in another between reads of a torn snapshot
*/
static bool qore_type_ref_counts_unchanged(const QoreTypeRefCounts& snap, const QoreTypeRefCounts& now) {
    return snap == now;
}

#ifdef DEBUG
bool qore_dbg_type_ref_counts_compare(const QoreTypeInfo* ti, bool& same_unchanged, bool& moved_unchanged) {
    if (!ti || !ti->getBaseLinks()) {
        return false;
    }
    QoreTypeRefCounts counts;
    ti->readRefCounts(counts);
    same_unchanged = qore_type_ref_counts_unchanged(counts, counts);
    // a reference counted in shard 0 instead of shard 1: the sums are the same (modulo 2^64)
    QoreTypeRefCounts moved = counts;
    ++moved[0];
    --moved[2];
    moved_unchanged = qore_type_ref_counts_unchanged(counts, moved);
    return true;
}
#endif

//! Frees the groups of mortal derived types of retired declarations that nothing references, with the declarations
//! that only they keep; the caller holds no type lock (issue #6419)
/** Two phases, in different scans:
    - phase 1: a scan takes a snapshot of each group that became ready, whose types all have a count of 0 (the
      reference counters of its types and the link generation of its declaration); it bumps the method dispatch epoch
      once in the group's lifetime and then the retire epoch, which the snapshot records, and the snapshot is kept
      with the declaration;
    - phase 2: a later scan, once every thread in Qore code has published that epoch or a later one (or this scan,
      when no thread is in Qore code), frees the group if its snapshot is unchanged; a group whose snapshot changed or
      is older than QORE_DERIVED_GROUP_MAX_WINDOW loses it, and a later scan takes a new one.

    A thread that published the epoch after the snapshot was taken reaches a type of the group only through a counted
    holder, which changes the type's reference counters, or through a cache, whose hit changes the link generation; one
    that has not published it can hold a type that it read before, so it holds the free back.  The scans run when a
    thread leaves Qore code or a quiescent wait (see QoreTypeQuiescentWaitHelper), so a group is freed once every
    thread in Qore code has passed one of these points after the snapshot.  The declaration is freed first, then its
    derived types, which its destructor can read.

    The first call of a scan decides what the scan examines (\a plan).

    @return the number of declarations freed
*/
static size_t qore_free_derived_type_groups(QoreTypeScanPlan& plan, bool drain_all) {
    std::vector<const QoreTypeInfo*> immortal;
    // true if a group has a snapshot that phase 2 can free
    bool have_snaps = false;
    uint64_t start_gen = 0;
    uint64_t min_snap_epoch = 0;
    QoreTypeRetirementMin cached_derived_min;
    try {
        // the snapshots of phase 1 are made before anything is changed, so that a failed allocation changes nothing
        std::vector<std::pair<QoreTypeOwner*, std::unique_ptr<QoreDerivedGroupSnapshot>>> fresh;
        AutoLocker al(ctl);
        if (!plan.decided) {
            type_owner_scan_begin(plan, drain_all);
        }
        start_gen = retired_type_owners_gen;
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        for (size_t i = plan.first(), e = retired_type_owners.size(); i < e; ++i) {
            QoreTypeOwner* o = retired_type_owners[i];
            if (!type_owner_derived_group_ready(o)) {
                continue;
            }
            if (o->type_owner_derived_snap
                    && now - o->type_owner_derived_snap->taken <= QORE_DERIVED_GROUP_MAX_WINDOW) {
                // examined by phase 2
                have_snaps = true;
                uint64_t req = std::max(o->type_owner_derived_snap->epoch, o->type_owner_retire_epoch);
                if (req && (!min_snap_epoch || req < min_snap_epoch)) {
                    min_snap_epoch = req;
                }
                continue;
            }
            std::unique_ptr<QoreDerivedGroupSnapshot> snap(new QoreDerivedGroupSnapshot {
                o->type_owner_derived_link_gen, 0, now, {}});
            bool ok = true;
            for (QoreDerivedTypeLink* l = o->type_owner_derived_head; l; l = l->next) {
                if (l->type->isImmortalDerived()) {
                    // never freed: handed to stage 1, unlinked from its group first; the types that it is built on
                    // and that it caches were made immortal with it
                    if (std::find(immortal.begin(), immortal.end(), l->type) == immortal.end()) {
                        immortal.push_back(l->type);
                    }
                    ok = false;
                    continue;
                }
                QoreTypeRefCounts counts;
                if (l->type->readRefCounts(counts)) {
                    // referenced: examined again by the next scan
                    ok = false;
                    break;
                }
                snap->words.emplace_back(l->type, counts);
            }
            if (ok) {
#ifdef DEBUG
                int f = dbg_derived_snapshot_fail.load(std::memory_order_relaxed);
                if (f > 0 && dbg_derived_snapshot_fail.fetch_sub(1, std::memory_order_relaxed) == 1) {
                    throw std::bad_alloc();
                }
#endif
                fresh.emplace_back(o, std::move(snap));
            }
        }
        if (!fresh.empty()) {
            // nothing below can fail
            bool bump_dispatch = false;
            for (auto& f : fresh) {
                if (!f.first->type_owner_derived_bumped) {
                    bump_dispatch = true;
                    break;
                }
            }
            // the caches validated by the method dispatch epoch drop their entries; none is filled with a retired
            // derived type afterwards; the dispatch epoch first, so that a thread that reads the new retire epoch
            // misses
            if (bump_dispatch) {
                qore_bump_method_dispatch_epoch();
                qore_derived_type_free_epoch.fetch_add(1, std::memory_order_seq_cst);
            }
            uint64_t epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
            for (auto& f : fresh) {
                // set only once the bump was made
                f.first->type_owner_derived_bumped = true;
                f.second->epoch = epoch;
                f.first->type_owner_derived_snap = std::move(f.second);
                uint64_t req = std::max(epoch, f.first->type_owner_retire_epoch);
                if (req && (!min_snap_epoch || req < min_snap_epoch)) {
                    min_snap_epoch = req;
                }
            }
            have_snaps = true;
        } else if (have_snaps && immortal.empty() && min_snap_epoch
                && derived_group_block_valid && derived_group_block_gen == start_gen
                && derived_group_block_min.epoch && derived_group_block_min.epoch < min_snap_epoch) {
            cached_derived_min = derived_group_block_min;
        }
    } catch (std::bad_alloc&) {
        // nothing was changed but immortal flags, which only keep types: a later scan takes the snapshots
        return plan.abandon();
    }
    if (!immortal.empty()) {
        try {
            qore_retire_immortal_derived_types(immortal);
        } catch (std::bad_alloc&) {
            // no memory: the retired declarations that the types are built on are kept until library cleanup, as
            // the types may have been orphaned from some of them only; the types stay linked and immortal, and a
            // later scan hands them off again; nothing is allocated here.  Only the bases that a type is still linked
            // to are marked, under ctl: a link keeps its base; a type that another retirement unlinked meanwhile was
            // recorded by it, and its bases, which are kept only until that retirement's epoch, can have been freed
            AutoLocker al(ctl);
            for (const QoreTypeInfo* d : immortal) {
                QoreDerivedTypeLink* links = d->getBaseLinks();
                if (!links) {
                    continue;
                }
                for (size_t j = 0, n = d->getBaseOwners()->size(); j < n; ++j) {
                    QoreTypeOwner* o = links[j].base;
                    if (o && o->type_owner_retired) {
                        o->type_owner_unfreeable = true;
                    }
                }
            }
            return plan.abandon();
        }
        // the generic caches drop the entries made for the types handed off, as the purge of a declaration does for
        // the derived types that it retires (issue #5765)
        try {
            std::set<const QoreTypeInfo*> ds(immortal.begin(), immortal.end());
            qore_generic_cache_release_list_t release;
            qore_generic_cache_registry().evict(ds, release);
        } catch (std::bad_alloc&) {
            // the entries stay; their keys are retired types, kept until library cleanup, which no other type takes
        }
    }
    if (!have_snaps) {
        return 0;
    }
    if (cached_derived_min.epoch) {
        if (qore_type_retirement_witness_holds(cached_derived_min)) {
#ifdef DEBUG
            qore_dbg_witness_cache_hits.fetch_add(1, std::memory_order_relaxed);
#endif
            return 0;
        }
        AutoLocker al(ctl);
        if (derived_group_block_valid && derived_group_block_gen == start_gen
                && derived_group_block_min.epoch == cached_derived_min.epoch
                && derived_group_block_min.witness_tid == cached_derived_min.witness_tid) {
            derived_group_block_valid = false;
            derived_group_block_min = QoreTypeRetirementMin{};
        }
    }
    // the epochs are read after the snapshots were published with the bump of the retire epoch; scans run in several
    // threads at once, so a snapshot that another thread takes after the threads were read is not covered by them:
    // its bump is newer than the retire epoch read here before them, and only the snapshots whose bump is at or
    // below it are freed (a thread that the scan did not see entered Qore code after that bump, with its epoch)
    uint64_t scan_epoch = qore_type_retire_epoch.load(std::memory_order_seq_cst);
    QoreTypeRetirementMin scan_min = qore_type_retirement_scan_min();
    uint64_t min_epoch = scan_min.epoch;
#ifdef DEBUG
    qore_dbg_type_scan_hold_point(min_epoch);
#endif
    std::vector<std::pair<QoreTypeOwner*, std::vector<const QoreTypeInfo*>>> to_free;
    // the derived types freed with the groups, each once
    std::set<const QoreTypeInfo*> dead;
    // the same types, for their removal from the pending classes (qore#7703), made before anything is changed
    std::vector<QoreTypeInfo*> dead_vec;
    // what the generic caches remove for the dead types, released after ctl (declared before its lock)
    qore_generic_cache_release_list_t release;
    {
        AutoLocker al(ctl);
        if (qore_type_orphanings_active) {
            // a retirement orphans types that it took from the records where this scan would find them: none is
            // freed meanwhile; the snapshots stay, and a later scan frees the groups
            return plan.abandon();
        }
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        try {
            for (size_t i = plan.first(), e = retired_type_owners.size(); i < e; ++i) {
                QoreTypeOwner* o = retired_type_owners[i];
                QoreDerivedGroupSnapshot* snap = o->type_owner_derived_snap.get();
                if (!snap || snap->epoch > scan_epoch || (min_epoch && min_epoch < snap->epoch)) {
                    // no snapshot, a snapshot taken after the threads were read, or a thread in Qore code has not
                    // passed its epoch yet
                    continue;
                }
                // the same for the declaration's own epoch, which is taken again when a derived type is orphaned from
                // it after its retirement (issue #8442)
                if (o->type_owner_retire_epoch > scan_epoch
                        || (min_epoch && min_epoch < o->type_owner_retire_epoch)) {
                    continue;
                }
                bool same = now - snap->taken <= QORE_DERIVED_GROUP_MAX_WINDOW && type_owner_derived_group_ready(o)
                    && o->type_owner_derived_link_gen == snap->gen;
                size_t n = 0;
                if (same) {
                    for (QoreDerivedTypeLink* l = o->type_owner_derived_head; l; l = l->next, ++n) {
                        if (n >= snap->words.size() || snap->words[n].first != l->type) {
                            same = false;
                            break;
                        }
                        // made immortal after the snapshot: never freed; the first phase of a later scan hands it to
                        // stage 1 (no path is known to reach this without changing the counters or the link
                        // generation; checked all the same)
                        if (l->type->isImmortalDerived()) {
                            same = false;
                            break;
                        }
                        // every counter unchanged: the count was 0 throughout, also when the epoch was bumped
                        QoreTypeRefCounts counts;
                        l->type->readRefCounts(counts);
                        if (!qore_type_ref_counts_unchanged(snap->words[n].second, counts)) {
                            same = false;
                            break;
                        }
                    }
                }
                if (!same || n != snap->words.size()) {
                    // a later scan takes a new snapshot
                    o->type_owner_derived_snap.reset();
                    continue;
                }
                std::vector<const QoreTypeInfo*> ds;
                ds.reserve(n);
                for (auto& w : snap->words) {
                    ds.push_back(w.first);
                }
                to_free.emplace_back(o, std::move(ds));
                for (const QoreTypeInfo* d : to_free.back().second) {
                    dead.insert(d);
                }
            }
            dead_vec.reserve(dead.size());
            for (const QoreTypeInfo* d : dead) {
                dead_vec.push_back(const_cast<QoreTypeInfo*>(d));
            }
        } catch (std::bad_alloc&) {
            // nothing was freed; the snapshots that were found changed were dropped, and a later scan takes them again
            return plan.abandon();
        }
        if (to_free.empty()) {
            if (scan_min.epoch && min_snap_epoch && scan_min.epoch < min_snap_epoch
                    && retired_type_owners_gen == start_gen) {
                derived_group_block_gen = start_gen;
                derived_group_block_min = scan_min;
                derived_group_block_valid = true;
            }
            return 0;
        }
        // the generic caches drop the entries made for the derived types (issue #5765: a specialization keyed by a
        // derived type argument, such as Box<list<Foo>>; also one made after the retirement of the declaration, which
        // its retirement did not evict), before their addresses can be reused; under ctl, as the registry's lock is
        // taken with it held, so that nothing is changed yet if an entry is left for lack of memory: the groups and
        // their snapshots stay, and a later scan frees them; what the caches removed is released after the locks are
        // released (release is destroyed after al), as the purge of a destroyed declaration's types does
        if (!qore_generic_cache_registry().evict(dead, release)) {
            return plan.abandon();
        }
        // the entries keyed by the types or naming them are removed before the types and the declarations are
        // freed, whose addresses can then be reused
        qore_remove_derived_types_from_caches(dead);
        // and so are their records with the pending classes whose specs they copied (a type made retired is
        // registered like any other) and as naming a declaration: a binding or a retirement of a class bound reads
        // them under ctl (qore#7703)
        qore_unregister_freed_derived_types(dead, dead_vec);
        for (auto& f : to_free) {
            for (const QoreTypeInfo* d : f.second) {
                qore_unlink_derived_type(d);
                qore_release_type_ref_shards(d);
            }
            QoreTypeOwner* o = f.first;
            assert(!o->type_owner_derived_head);
            o->type_owner_derived_snap.reset();
            type_owner_erase_retired(type_owner_find_retired(o, plan.full));
            o->type_owner_freeing = true;
            o->type_owner_retirement_ref = false;
            type_owner_release_keeps(o);
        }
        type_owner_clear_retirement_pending_if_idle();
    }
    // what the generic caches removed is released, after the locks
    release.clear();
    // the last references: every declaration is freed first, then the derived types, which their destructors could
    // read; a type built on more than one of the declarations is in each of their groups and deleted once
    for (auto& f : to_free) {
        f.first->derefTypeOwner();
    }
    for (const QoreTypeInfo* d : dead) {
        delete d;
    }
    qore_freed_derived_types.fetch_add(dead.size(), std::memory_order_relaxed);
    qore_freed_retired_type_owners.fetch_add(to_free.size(), std::memory_order_relaxed);
    return to_free.size();
}

//! Returns true if the retired declaration \a o, whose reference count is \a refs, is individually eligible to
//! participate in a closed cycle of retired declarations freed together; the caller holds ctl (qore#8923)
static bool type_owner_retired_cycle_eligible(const QoreTypeOwner* o, int refs) {
    return o->type_owner_retire_epoch && !o->type_owner_retiring && !o->type_owner_unfreeable
        && !o->type_owner_group && o->type_owner_retirement_ref && refs == 1;
}

#ifdef DEBUG
namespace {
/** The reference that qore_dbg_inject_owner_ref() makes the calling thread take in a scan (qore#8923); plain data
    without a destructor, so that code run at exit can use the thread-local object (qore#8448)
*/
struct DbgOwnerRefInjection {
    //! the name of the type of the retired declaration to reference (NUL-terminated)
    char type_name[QORE_DBG_INJECT_TYPE_NAME_MAX + 1];
    //! the phase of the cycle search to inject the reference in: 0 = not armed
    int phase = 0;
    //! the outcome of the scan that injected it
    QoreDbgOwnerRefInjection result;
    //! true while the call of qore_free_retired_cycles() that injected it runs
    bool recording = false;
};
static_assert(std::is_trivially_destructible_v<DbgOwnerRefInjection>,
    "the thread-local injection state is used by code run at exit");
thread_local DbgOwnerRefInjection dbg_owner_ref_injection;

//! Takes a second reference to the retired declaration armed by qore_dbg_inject_owner_ref() in the calling thread,
//! before its reference count is read in the eligibility pass of phase \a phase, and releases it when the pass is done
//! with the declaration, before anything is published; the caller holds ctl
class DbgOwnerRefInjectionGuard {
public:
    DbgOwnerRefInjectionGuard(QoreTypeOwner* o, int phase) {
        DbgOwnerRefInjection& d = dbg_owner_ref_injection;
        if (!d.phase || d.phase != phase || !o->type_owner_retirement_ref) {
            return;
        }
        const char* name = typeInfoGetName(o->getTypeOwnerType());
        if (!name || strcmp(d.type_name, name)) {
            return;
        }
        // one shot
        d.phase = 0;
        d.result.fired_phase = phase;
        d.result.count_before = o->getTypeOwnerReferenceCount();
        o->refTypeOwner();
        d.result.count_during = o->getTypeOwnerReferenceCount();
        d.recording = true;
        this->o = o;
    }

    ~DbgOwnerRefInjectionGuard() {
        if (o) {
            // never the last reference: the retirement reference is held
            o->derefTypeOwner();
            dbg_owner_ref_injection.result.count_after = o->getTypeOwnerReferenceCount();
        }
    }

private:
    QoreTypeOwner* o = nullptr;
};

//! Ends the recording of the outcome of the injected scan when the call of qore_free_retired_cycles() returns
class DbgOwnerRefInjectionCall {
public:
    ~DbgOwnerRefInjectionCall() {
        dbg_owner_ref_injection.recording = false;
    }
};

//! Records the outcome of the publication of a negative result in phase \a phase of the injected scan
void dbg_owner_ref_injection_publication(int phase, qore_dbg_neg_publication_e outcome) {
    DbgOwnerRefInjection& d = dbg_owner_ref_injection;
    if (d.recording) {
        (phase == 1 ? d.result.phase1 : d.result.phase2) = outcome;
    }
}
}

bool qore_dbg_inject_owner_ref(const char* type_name, size_t len, int phase) {
    if (len > QORE_DBG_INJECT_TYPE_NAME_MAX || memchr(type_name, '\0', len)) {
        qore_dbg_inject_owner_ref_reset();
        return false;
    }
    DbgOwnerRefInjection& d = dbg_owner_ref_injection;
    memcpy(d.type_name, type_name, len);
    d.type_name[len] = '\0';
    d.result = QoreDbgOwnerRefInjection();
    d.recording = false;
    d.phase = phase;
    return true;
}

void qore_dbg_inject_owner_ref_reset() {
    DbgOwnerRefInjection& d = dbg_owner_ref_injection;
    d.phase = 0;
    d.recording = false;
    d.result = QoreDbgOwnerRefInjection();
}

void qore_dbg_inject_owner_ref_clear() {
    DbgOwnerRefInjection& d = dbg_owner_ref_injection;
    d.phase = 0;
    d.recording = false;
}

QoreDbgOwnerRefInjection qore_dbg_inject_owner_ref_result() {
    return dbg_owner_ref_injection.result;
}
#endif

//! Finds the maximal subset of \c retired_type_owners that are not kept by anything outside the subset, given a
//! per-declaration \a is_root predicate marking declarations that cannot be freed in this pass; the caller holds ctl
//! (qore#8923)
/** Sets \a extra_ref_seen if a retired declaration has a reference besides its retirement reference at the read that
    decides its eligibility: it keeps what it keeps without a blocker, and its release of that reference (a plain
    decrement, no lock and no notification) is not seen by the checks of a cached negative result, so the caller must
    not cache one; \a phase is the phase of the cycle search (1 or 2; for the debug hooks)
*/
template <typename RootPred>
static std::vector<QoreTypeOwner*> type_owner_find_closed_retired_set([[maybe_unused]] int phase, bool& extra_ref_seen,
        RootPred&& is_root) {
    std::unordered_set<QoreTypeOwner*> retired_set(retired_type_owners.begin(), retired_type_owners.end());
    std::unordered_map<QoreTypeOwner*, size_t> internal_kept_by;
    internal_kept_by.reserve(retired_type_owners.size());
    for (QoreTypeOwner* k : retired_type_owners) {
        for (QoreTypeOwner* n : k->type_owner_keeps) {
            if (retired_set.count(n)) {
                ++internal_kept_by[n];
            }
        }
    }
    std::unordered_set<QoreTypeOwner*> keep;
    std::vector<QoreTypeOwner*> work;
    for (QoreTypeOwner* o : retired_type_owners) {
#ifdef DEBUG
        DbgOwnerRefInjectionGuard inject(o, phase);
#endif
        auto it = internal_kept_by.find(o);
        size_t internal = it == internal_kept_by.end() ? 0 : it->second;
        assert(o->type_owner_kept_by >= internal);
        bool external_keep = o->type_owner_kept_by > internal;
        // the one read of the count that decides the eligibility
        int refs = o->getTypeOwnerReferenceCount();
        if (refs != 1) {
            extra_ref_seen = true;
        }
        if (!type_owner_retired_cycle_eligible(o, refs) || external_keep || is_root(o)) {
            if (keep.insert(o).second) {
                work.push_back(o);
            }
        }
    }
    while (!work.empty()) {
        QoreTypeOwner* m = work.back();
        work.pop_back();
        for (QoreTypeOwner* n : m->type_owner_keeps) {
            if (retired_set.count(n) && keep.insert(n).second) {
                work.push_back(n);
            }
        }
    }
    std::vector<QoreTypeOwner*> closed;
    for (QoreTypeOwner* o : retired_type_owners) {
        if (!keep.count(o)) {
            closed.push_back(o);
        }
    }
    return closed;
}

static bool type_owner_any_retired_extra_ref() {
    for (QoreTypeOwner* o : retired_type_owners) {
        if (o->getTypeOwnerReferenceCount() != 1) {
            return true;
        }
    }
    return false;
}

//! Sweeps the groups whose holds no hold has swept, and collects the groups whose collection failed without memory;
//! returns true if a group changed: members left it (retired members too, which can be freed now), or it was
//! collected (qore#8923)
/** A member that no live member reaches anymore is released by a sweep when the holds since the last sweep reach
    half the number of members (type_owner_group_hold()), so a group whose members are released only rarely keeps the
    last ones until a scan drains it.  So that the cost of a drain, which is proportional to the size of the group, is
    constant per scan on average whatever the order of holds and scans, a scan drains a group only when the scans that
    found its holds not swept, times \c QORE_TYPE_GROUP_DRAIN_RATE, reach the number of its members: the members are
    released after at most members / \c QORE_TYPE_GROUP_DRAIN_RATE scans (at the first one for a group of up to 16
    members).  With \a drain_all, every such group is drained (the debug hooks).  A group keeps the sequence number
    of the last scan that counted for it (\a scan), so a scan that drains again after it freed something counts once
    as long as no other scan counted for the group in between: when scans of several threads interleave (A, B, A),
    a scan can count twice, which only drains the group earlier.

    The release of such members therefore depends on the number of scans, not on time: a process that runs no Qore
    code after a Program is deleted keeps them, and the retired declarations that only they keep, until scans run
    again.

    Without memory, the groups not drained stay counted, and a later scan drains them
*/
static bool qore_drain_unswept_groups(bool drain_all, uint64_t scan) {
    std::vector<QoreTypeOwner*> release_list;
    bool changed = false;
    {
        AutoLocker al(ctl);
        for (auto i = type_owner_groups.begin(), e = type_owner_groups.end(); i != e;) {
            // the group can be collected and erased below
            QoreTypeOwnerGroup* g = *i;
            ++i;
            if (!g->live) {
                // its last live member was released without memory to collect it
                if (!type_owner_collect_group(g, release_list)) {
                    break;
                }
                changed = true;
                continue;
            }
            if (!g->holds_since_sweep) {
                continue;
            }
            if (!drain_all) {
                // a scan that drains again after it freed something counts once, unless another scan counted in between
                if (g->drain_scan != scan) {
                    g->drain_scan = scan;
                    ++g->drain_passes;
                }
                if (g->drain_passes * QORE_TYPE_GROUP_DRAIN_RATE < g->members.size()) {
                    // a later scan sweeps it: the scans that free the last retired declarations clear the flag
                    type_owner_set_retirement_pending();
                    continue;
                }
            }
            size_t members = g->members.size();
            if (!type_owner_group_try_sweep(g, release_list)) {
                type_owner_set_retirement_pending();
                break;
            }
            if (g->members.size() != members) {
                changed = true;
            }
        }
    }
    if (!release_list.empty()) {
        type_owner_release(release_list);
    }
    return changed;
}

//! Frees closed cycles of retired declarations and their mortal derived types that keep only each other (qore#8923)
/** Called by qore_type_retirement_free() only when non-cyclic frees leave retired declarations with non-zero
    \c type_owner_kept_by. Repeated scans while a retired cycle is held back by an unchanged oldest active epoch
    or unchanged retired-set topology short-circuit via the negative cache (\c cycle_search_neg_valid) without
    rebuilding the cycle-search containers.  The release of a derived type that blocked the search does not drop the
    cached result: the scans that check its blockers (one in \c QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE, the first scan of a
    burst and every scan that drains all, but none in a pause) find it released and search again, so a cycle that only
    it kept is freed by such a scan, or by a scan after it once no thread runs from an epoch before the search.

    Lock order (identical to qore_free_derived_type_groups()):
    - Phase 1 acquires \c ctl only to compute the closed candidate set and attach derived-type snapshots, then releases
      \c ctl before calling qore_retire_immortal_derived_types() and qore_type_retirement_scan().
    - Phase 2 acquires \c ctl to re-verify the closed set, epochs and snapshots, then calls
      qore_generic_cache_registry().evict() under \c ctl (registry lock strictly inside \c ctl), unlinks derived types,
      removes declarations from \c retired_type_owners, and releases \c ctl before clearing \a release, dereferencing
      declarations (which frees them in dependency order via \c type_owner_retired_held), and deleting derived types.

    Exception safety: all snapshots and Phase-2 containers are allocated before any state is mutated; on
    \c std::bad_alloc or failed cache eviction, nothing is freed and a later scan retries.

    @return the number of declarations freed
*/
static size_t qore_free_retired_cycles(QoreTypeScanPlan& plan, bool check_blockers, uint64_t scan) {
#ifdef DEBUG
    DbgOwnerRefInjectionCall inject_call;
#endif
    uint64_t start_gen = 0;
    QoreTypeRetirementMin cached_neg_min;
    {
        AutoLocker al(ctl);
        start_gen = retired_type_owners_gen;
        if (cycle_search_neg_valid && cycle_search_neg_gen == start_gen) {
            if ((check_blockers || !(scan % QORE_TYPE_CYCLE_BLOCKER_CHECK_RATE))
                    && !type_owner_neg_blockers_unchanged()) {
                // a blocker was released
                type_owner_cycle_cache_invalidate();
                cycle_search_neg_blocker_invalidations.fetch_add(1, std::memory_order_relaxed);
                start_gen = retired_type_owners_gen;
            }
        }
        if (cycle_search_neg_valid && cycle_search_neg_gen == start_gen) {
            if (!cycle_search_neg_min.epoch) {
                cycle_search_neg_hits.fetch_add(1, std::memory_order_relaxed);
                return 0;
            }
            cached_neg_min = cycle_search_neg_min;
        }
    }
    if (cached_neg_min.epoch) {
        if (qore_type_retirement_witness_holds(cached_neg_min)) {
            cycle_search_neg_hits.fetch_add(1, std::memory_order_relaxed);
#ifdef DEBUG
            qore_dbg_witness_cache_hits.fetch_add(1, std::memory_order_relaxed);
#endif
            return 0;
        }
        AutoLocker al(ctl);
        if (cycle_search_neg_valid && cycle_search_neg_gen == start_gen
                && cycle_search_neg_min.epoch == cached_neg_min.epoch
                && cycle_search_neg_min.witness_tid == cached_neg_min.witness_tid) {
            type_owner_cycle_cache_invalidate();
        }
    }
    std::vector<const QoreTypeInfo*> immortal;
    // the referenced derived type that blocks each retired declaration in phase 1: a negative result is cached with
    // them, as their release is found by reading their counts again (type_owner_neg_blockers_unchanged())
    type_owner_cycle_blocker_list_t blockers;
    bool have_candidates = false;
    // a retired declaration had a reference besides its retirement reference in phase 1 (see
    // type_owner_find_closed_retired_set()): no negative result is cached by this scan
    bool phase1_extra_ref = false;
    try {
        std::vector<std::pair<QoreTypeOwner*, std::unique_ptr<QoreDerivedGroupSnapshot>>> fresh;
        AutoLocker al(ctl);
        start_gen = retired_type_owners_gen;
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        // Phase 1: find retired declarations whose only keepers are other retired declarations and whose mortal
        // derived types (if any) are all unreferenced and non-immortal
        std::unordered_map<QoreTypeOwner*, std::unique_ptr<QoreDerivedGroupSnapshot>> pending_snaps;
        std::vector<QoreTypeOwner*> closed = type_owner_find_closed_retired_set(1, phase1_extra_ref,
                [&](QoreTypeOwner* o) {
            if (!o->type_owner_derived_head) {
                return false;
            }
            if (o->type_owner_derived_snap
                    && now - o->type_owner_derived_snap->taken <= QORE_DERIVED_GROUP_MAX_WINDOW) {
                return false;
            }
            std::unique_ptr<QoreDerivedGroupSnapshot> snap(new QoreDerivedGroupSnapshot {
                o->type_owner_derived_link_gen, 0, now, {}});
#ifdef DEBUG
            qore_dbg_retirement_alloc(QRAP_CYCLE_PHASE1);
#endif
            bool ok = true;
            for (QoreDerivedTypeLink* l = o->type_owner_derived_head; l; l = l->next) {
                if (l->type->isImmortalDerived()) {
                    if (std::find(immortal.begin(), immortal.end(), l->type) == immortal.end()) {
                        immortal.push_back(l->type);
                    }
                    ok = false;
                    continue;
                }
                QoreTypeRefCounts counts;
                if (l->type->readRefCounts(counts)) {
                    // one referenced type blocks the declaration until it is released
                    blockers.emplace_back(o, l->type);
                    ok = false;
                    break;
                }
                snap->words.emplace_back(l->type, counts);
            }
            if (!ok) {
                return true;
            }
            pending_snaps.emplace(o, std::move(snap));
            return false;
        });
        for (QoreTypeOwner* o : closed) {
            have_candidates = true;
            auto it = pending_snaps.find(o);
            if (it != pending_snaps.end()) {
                fresh.emplace_back(o, std::move(it->second));
            }
        }
        if (!fresh.empty()) {
            bool bump_dispatch = false;
            for (auto& f : fresh) {
                if (!f.first->type_owner_derived_bumped) {
                    bump_dispatch = true;
                    break;
                }
            }
            if (bump_dispatch) {
                qore_bump_method_dispatch_epoch();
                qore_derived_type_free_epoch.fetch_add(1, std::memory_order_seq_cst);
            }
            uint64_t epoch = qore_type_retire_epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
            for (auto& f : fresh) {
                f.first->type_owner_derived_bumped = true;
                f.second->epoch = epoch;
                f.first->type_owner_derived_snap = std::move(f.second);
            }
        }
        if (!have_candidates && immortal.empty() && !qore_type_orphanings_active
                && retired_type_owners_gen == start_gen
                && !type_owner_any_retired_extra_ref()) {
            if (phase1_extra_ref) {
                // the declaration with the extra reference keeps others without a blocker
#ifdef DEBUG
                dbg_owner_ref_injection_publication(1, QDNP_VETOED);
#endif
            } else {
                cycle_search_neg_gen = start_gen;
                cycle_search_neg_min = QoreTypeRetirementMin{};
                cycle_search_neg_blockers.swap(blockers);
                cycle_search_neg_valid = true;
#ifdef DEBUG
                dbg_owner_ref_injection_publication(1, QDNP_PUBLISHED);
#endif
            }
        }
    } catch (std::bad_alloc&) {
        return plan.abandon();
    }
    if (!immortal.empty()) {
        try {
            qore_retire_immortal_derived_types(immortal);
        } catch (std::bad_alloc&) {
            AutoLocker al(ctl);
            for (const QoreTypeInfo* d : immortal) {
                QoreDerivedTypeLink* links = d->getBaseLinks();
                if (!links) {
                    continue;
                }
                for (size_t j = 0, n = d->getBaseOwners()->size(); j < n; ++j) {
                    QoreTypeOwner* o = links[j].base;
                    if (o && o->type_owner_retired) {
                        o->type_owner_unfreeable = true;
                    }
                }
            }
            return plan.abandon();
        }
        try {
            std::set<const QoreTypeInfo*> ds(immortal.begin(), immortal.end());
            qore_generic_cache_release_list_t release;
            qore_generic_cache_registry().evict(ds, release);
        } catch (std::bad_alloc&) {
        }
    }
    if (!have_candidates) {
        return 0;
    }
    uint64_t scan_epoch = qore_type_retire_epoch.load(std::memory_order_seq_cst);
    QoreTypeRetirementMin scan_min = qore_type_retirement_scan_min();
    uint64_t min_epoch = scan_min.epoch;
#ifdef DEBUG
    qore_dbg_type_scan_hold_point(min_epoch);
#endif
    std::vector<QoreTypeOwner*> to_free;
    std::set<const QoreTypeInfo*> dead;
    std::vector<QoreTypeInfo*> dead_vec;
    // declared before ctl lock so cache-evicted entries are released after ctl is unlocked
    qore_generic_cache_release_list_t release;
    {
        AutoLocker al(ctl);
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        bool snap_changed = false;
        bool phase2_extra_ref = false;
        try {
            to_free = type_owner_find_closed_retired_set(2, phase2_extra_ref, [&](QoreTypeOwner* o) {
                if (min_epoch && min_epoch < o->type_owner_retire_epoch) {
                    return true;
                }
                if (!o->type_owner_derived_head) {
                    return false;
                }
                if (qore_type_orphanings_active) {
                    plan.abandon();
                    return true;
                }
                QoreDerivedGroupSnapshot* snap = o->type_owner_derived_snap.get();
                if (!snap || snap->epoch > scan_epoch) {
                    snap_changed = true;
                    return true;
                }
                if (min_epoch && min_epoch < snap->epoch) {
                    return true;
                }
                bool same = now - snap->taken <= QORE_DERIVED_GROUP_MAX_WINDOW
                    && o->type_owner_derived_link_gen == snap->gen;
                size_t n = 0;
                if (same) {
                    for (QoreDerivedTypeLink* l = o->type_owner_derived_head; l; l = l->next, ++n) {
                        if (n >= snap->words.size() || snap->words[n].first != l->type
                                || l->type->isImmortalDerived()) {
                            same = false;
                            break;
                        }
                        QoreTypeRefCounts counts;
                        l->type->readRefCounts(counts);
                        if (!qore_type_ref_counts_unchanged(snap->words[n].second, counts)) {
                            same = false;
                            break;
                        }
                    }
                }
                if (!same || n != snap->words.size()) {
                    o->type_owner_derived_snap.reset();
                    snap_changed = true;
                    return true;
                }
                return false;
            });
            for (QoreTypeOwner* o : to_free) {
                for (QoreDerivedTypeLink* l = o->type_owner_derived_head; l; l = l->next) {
#ifdef DEBUG
                    qore_dbg_retirement_alloc(QRAP_CYCLE_PHASE2);
#endif
                    dead.insert(l->type);
                }
            }
            dead_vec.reserve(dead.size());
            for (const QoreTypeInfo* d : dead) {
                dead_vec.push_back(const_cast<QoreTypeInfo*>(d));
            }
        } catch (std::bad_alloc&) {
            return plan.abandon();
        }
        if (to_free.empty()) {
            if (min_epoch && !snap_changed && immortal.empty() && !qore_type_orphanings_active
                    && retired_type_owners_gen == start_gen
                    && !type_owner_any_retired_extra_ref()) {
                if (phase2_extra_ref) {
#ifdef DEBUG
                    dbg_owner_ref_injection_publication(2, QDNP_VETOED);
#endif
                } else if (phase1_extra_ref) {
                    // defensive: the blockers of phase 1 miss the declaration that had the extra reference then;
                    // phase 2 reads its count again, but the result rests on the blockers of phase 1
#ifdef DEBUG
                    dbg_owner_ref_injection_publication(2, QDNP_VETOED_PHASE1);
#endif
                } else {
                    // no type can be freed since phase 1 without a change of the generation: the blockers that phase
                    // 1 read are all valid
                    cycle_search_neg_gen = start_gen;
                    cycle_search_neg_min = scan_min;
                    cycle_search_neg_blockers.swap(blockers);
                    cycle_search_neg_valid = true;
#ifdef DEBUG
                    dbg_owner_ref_injection_publication(2, QDNP_PUBLISHED);
#endif
                }
            }
            return 0;
        }
        if (!dead.empty()) {
            if (!qore_generic_cache_registry().evict(dead, release)) {
                return plan.abandon();
            }
            qore_remove_derived_types_from_caches(dead);
            qore_unregister_freed_derived_types(dead, dead_vec);
            for (const QoreTypeInfo* d : dead) {
                qore_unlink_derived_type(d);
                qore_release_type_ref_shards(d);
            }
        }
        for (QoreTypeOwner* o : to_free) {
            assert(!o->type_owner_derived_head);
            o->type_owner_derived_snap.reset();
            type_owner_erase_retired(type_owner_find_retired(o, plan.full));
            o->type_owner_freeing = true;
            o->type_owner_retirement_ref = false;
            // re-references type_owner_retired_held (e.g., parent hashdecl) before dropping kept_by so each child
            // is destroyed before its parent regardless of the deref order below
            type_owner_release_keeps(o);
        }
        type_owner_cycle_cache_invalidate();
        type_owner_clear_retirement_pending_if_idle();
    }
    release.clear();
    for (QoreTypeOwner* o : to_free) {
        o->derefTypeOwner();
    }
    for (const QoreTypeInfo* d : dead) {
        delete d;
    }
    if (!dead.empty()) {
        qore_freed_derived_types.fetch_add(dead.size(), std::memory_order_relaxed);
    }
    qore_freed_retired_type_owners.fetch_add(to_free.size(), std::memory_order_relaxed);
    return to_free.size();
}

size_t qore_type_retirement_free(bool drain_all) {
    if (!qore_type_retirement_pending.load(std::memory_order_relaxed) || qore_type_retirement_freeing
            || type_owner_cleanup.load(std::memory_order_acquire)
            || type_retirement_off.load(std::memory_order_acquire)) {
        return 0;
    }
    qore_type_retirement_freeing = true;
#ifdef DEBUG
    if (qore_dbg_free_clobbers_errno.load(std::memory_order_acquire)) {
        errno = EDOM;
    }
#endif
    // reset on every exit, also an exception: the frees of this thread are never disabled
    struct FreeingReset {
        ~FreeingReset() {
            qore_type_retirement_freeing = false;
        }
    } freeing_reset;
    // the drains of this scan count once in the passes of a group (qore_drain_unswept_groups())
    uint64_t scan = qore_type_drain_scan_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    size_t freed = 0;
    QoreTypeScanPlan plan;
#ifdef DEBUG
    // true if this call was held after it read the candidates (the hold is signaled when it returns)
    bool dbg_held_free = false;
    ON_BLOCK_EXIT([&dbg_held_free] () {
        if (dbg_held_free) {
            qore_type_dbg_retirement_hold_done(QTRH_FREE_CANDIDATES);
        }
    });
#endif
    try {
        // a free releases what the declaration keeps, which can make another one freeable: repeated while it does
        while (true) {
            // the declarations that only their mortal derived types keep, freed with them (issue #6419)
            freed += qore_free_derived_type_groups(plan, drain_all);
            // the first scan of a burst checks the blockers of the cached result of the cycle search, as the scans
            // whose number says so can all be in the pauses
            bool check_blockers = drain_all || plan.burst == QORE_TYPE_SCAN_BURST;
            // the candidates are read before the threads are scanned (see qore_type_retirement_info())
            std::vector<std::pair<QoreTypeOwner*, uint64_t>> candidates;
            bool has_kept = false;
            bool has_unswept_groups = false;
            uint64_t start_gen = 0;
            uint64_t min_cand_epoch = 0;
            QoreTypeRetirementMin cached_non_cyclic_min;
            {
                AutoLocker al(ctl);
                start_gen = retired_type_owners_gen;
                for (QoreTypeOwnerGroup* g : type_owner_groups) {
                    if (!g->live || g->holds_since_sweep) {
                        has_unswept_groups = true;
                        break;
                    }
                }
                for (size_t i = plan.first(), e = retired_type_owners.size(); i < e; ++i) {
                    QoreTypeOwner* o = retired_type_owners[i];
                    if (o->type_owner_kept_by) {
                        // the cycles are searched among all retired declarations: not in a pause
                        has_kept = plan.full;
                        continue;
                    }
                    // a member of a group of survivors is named by the other members without references: it is freed
                    // once the group is collected
                    if (o->type_owner_retire_epoch && !o->type_owner_retiring && !o->type_owner_unfreeable
                            && !o->type_owner_group && !o->type_owner_derived_head) {
#ifdef DEBUG
                    qore_dbg_retirement_alloc(QRAP_FREE_CANDIDATE);
#endif
                    candidates.emplace_back(o, o->type_owner_retire_epoch);
                    if (!min_cand_epoch || o->type_owner_retire_epoch < min_cand_epoch) {
                        min_cand_epoch = o->type_owner_retire_epoch;
                    }
                    }
                }
                if (!candidates.empty() && min_cand_epoch && non_cyclic_block_valid
                        && non_cyclic_block_gen == start_gen
                        && non_cyclic_block_min.epoch && non_cyclic_block_min.epoch < min_cand_epoch) {
                    cached_non_cyclic_min = non_cyclic_block_min;
                }
                type_owner_clear_retirement_pending_if_idle();
            }
            if (candidates.empty()) {
                if (has_unswept_groups && qore_drain_unswept_groups(drain_all, scan)) {
                    continue;
                }
                if (has_kept) {
                    size_t cyc = qore_free_retired_cycles(plan, check_blockers, scan);
                    if (cyc) {
                        freed += cyc;
                        continue;
                    }
                }
                break;
            }
            if (cached_non_cyclic_min.epoch) {
                if (qore_type_retirement_witness_holds(cached_non_cyclic_min)) {
#ifdef DEBUG
                    qore_dbg_witness_cache_hits.fetch_add(1, std::memory_order_relaxed);
#endif
                    if (has_unswept_groups && qore_drain_unswept_groups(drain_all, scan)) {
                        continue;
                    }
                    if (has_kept) {
                        size_t cyc = qore_free_retired_cycles(plan, check_blockers, scan);
                        if (cyc) {
                            freed += cyc;
                            continue;
                        }
                    }
                    break;
                }
                AutoLocker al(ctl);
                if (non_cyclic_block_valid && non_cyclic_block_gen == start_gen
                        && non_cyclic_block_min.epoch == cached_non_cyclic_min.epoch
                        && non_cyclic_block_min.witness_tid == cached_non_cyclic_min.witness_tid) {
                    non_cyclic_block_valid = false;
                    non_cyclic_block_min = QoreTypeRetirementMin{};
                }
            }
#ifdef DEBUG
            if (qore_type_dbg_retirement_hold(QTRH_FREE_CANDIDATES)) {
                dbg_held_free = true;
            }
            qore_dbg_retirement_alloc(QRAP_FREE_SCAN);
#endif
            QoreTypeRetirementMin scan_min = qore_type_retirement_scan_min();
            uint64_t min_epoch = scan_min.epoch;
            std::vector<QoreTypeOwner*> to_free;
            // reserved before anything is changed: a declaration taken off retired_type_owners is always freed
#ifdef DEBUG
            qore_dbg_retirement_alloc(QRAP_FREE_TO_FREE);
#endif
            to_free.reserve(candidates.size());
            {
                AutoLocker al(ctl);
#ifdef DEBUG
                int aba_tid = dbg_retirement_aba_tid.load(std::memory_order_acquire);
                if (aba_tid >= 0 && (aba_tid == 0 || aba_tid == q_gettid())
                        && dbg_retirement_aba_tid.compare_exchange_strong(aba_tid, -1, std::memory_order_acq_rel)) {
                    QoreTypeRetirementAbaInfo aba_info;
                    aba_info.min_epoch = min_epoch;
                    auto aba_eligible = [](QoreTypeOwner* live, uint64_t cand_epoch) -> bool {
                        return live->type_owner_retire_epoch > cand_epoch && !live->type_owner_kept_by
                            && !live->type_owner_derived_head && !live->type_owner_unfreeable
                            && !live->type_owner_group && live->type_owner_retirement_ref
                            && live->getTypeOwnerReferenceCount() == 1;
                    };
                    auto record_aba = [&](uint64_t cand_epoch, uint64_t live_epoch) {
                        ++aba_info.count;
                        if (cand_epoch > aba_info.max_cand_epoch) {
                            aba_info.max_cand_epoch = cand_epoch;
                        }
                        if (!aba_info.min_live_epoch || live_epoch < aba_info.min_live_epoch) {
                            aba_info.min_live_epoch = live_epoch;
                        }
                    };
                    // Track matched live owners so each candidate maps to a distinct newer-epoch live owner,
                    // handling both genuine allocator address reuse and deterministic retargeting cleanly (qore#9622).
                    std::unordered_set<QoreTypeOwner*> used;
                    std::vector<bool> matched(candidates.size(), false);
                    for (size_t ci = 0; ci < candidates.size(); ++ci) {
                        auto& c = candidates[ci];
                        if (std::find(retired_type_owners.begin(), retired_type_owners.end(), c.first)
                                != retired_type_owners.end()
                                && !used.count(c.first) && aba_eligible(c.first, c.second)) {
                            used.insert(c.first);
                            matched[ci] = true;
                            ++aba_info.genuine_reuse;
                            record_aba(c.second, c.first->type_owner_retire_epoch);
                        }
                    }
                    size_t next_live = 0;
                    for (size_t ci = 0; ci < candidates.size(); ++ci) {
                        if (matched[ci]) {
                            continue;
                        }
                        auto& c = candidates[ci];
                        if (std::find(retired_type_owners.begin(), retired_type_owners.end(), c.first)
                                != retired_type_owners.end()) {
                            continue;
                        }
                        while (next_live < retired_type_owners.size()) {
                            QoreTypeOwner* live = retired_type_owners[next_live++];
                            if (!used.count(live) && aba_eligible(live, c.second)) {
                                c.first = live;
                                used.insert(live);
                                matched[ci] = true;
                                ++aba_info.retargeted;
                                record_aba(c.second, live->type_owner_retire_epoch);
                                break;
                            }
                        }
                    }
                    dbg_retirement_aba_retargeted.store(aba_info.retargeted, std::memory_order_relaxed);
                    dbg_retirement_aba_genuine_reuse.store(aba_info.genuine_reuse, std::memory_order_relaxed);
                    dbg_retirement_aba_min_epoch.store(aba_info.min_epoch, std::memory_order_relaxed);
                    dbg_retirement_aba_max_cand_epoch.store(aba_info.max_cand_epoch, std::memory_order_relaxed);
                    dbg_retirement_aba_min_live_epoch.store(aba_info.min_live_epoch, std::memory_order_relaxed);
                    dbg_retirement_aba_count.store(aba_info.count, std::memory_order_release);
                }
#endif
                for (auto& c : candidates) {
                    if (min_epoch && min_epoch < c.second) {
                        continue;
                    }
                    QoreTypeOwner* o = c.first;
                    // Check membership in retired_type_owners by pointer comparison before reading any field of o:
                    // a concurrent qore_type_retirement_free() can erase and free o while ctl was dropped, and a
                    // reused address subsequently retired into retired_type_owners is caught by the monotonic retire
                    // epoch check below (qore#9622).
                    auto i = type_owner_find_retired(o, plan.full);
                    if (i == retired_type_owners.end()) {
                        continue;
                    }
                    // its epoch is taken again when a derived type is orphaned from it after its retirement: one taken
                    // again since the candidates were read is left to a later scan, as a thread that this scan did not
                    // see can have read the pointer before the orphaning (issue #8442)
                    // only the retirement holds a reference: no thread can reach it anymore, so none can take one
                    if (o->type_owner_retire_epoch != c.second || o->type_owner_kept_by || o->type_owner_derived_head
                            || o->type_owner_unfreeable
                            || o->type_owner_group || !o->type_owner_retirement_ref
                            || o->getTypeOwnerReferenceCount() != 1) {
                        continue;
                    }
                    type_owner_erase_retired(i);
                    o->type_owner_freeing = true;
                    o->type_owner_retirement_ref = false;
                    type_owner_release_keeps(o);
                    to_free.push_back(o);
                }
                if (to_free.empty() && scan_min.epoch && min_cand_epoch && scan_min.epoch < min_cand_epoch
                        && retired_type_owners_gen == start_gen) {
                    non_cyclic_block_gen = start_gen;
                    non_cyclic_block_min = scan_min;
                    non_cyclic_block_valid = true;
                }
                type_owner_clear_retirement_pending_if_idle();
            }
            if (to_free.empty()) {
                if (has_unswept_groups && qore_drain_unswept_groups(drain_all, scan)) {
                    continue;
                }
                if (has_kept) {
                    size_t cyc = qore_free_retired_cycles(plan, check_blockers, scan);
                    if (cyc) {
                        freed += cyc;
                        continue;
                    }
                }
                break;
            }
            for (QoreTypeOwner* o : to_free) {
                // the last reference: qore_type_owner_release_last() decides nothing for it, and it is freed
                o->derefTypeOwner();
            }
            freed += to_free.size();
            qore_freed_retired_type_owners.fetch_add(to_free.size(), std::memory_order_relaxed);
        }
    } catch (std::bad_alloc&) {
        // nothing was changed by the step that failed: a later scan frees what is left
        plan.abandon();
    }
    type_owner_scan_end(plan, freed);
    return freed;
}

//! Adds the user declarations that the types name to \a owners, and those that a mortal derived type is freed with; the
//! caller holds ctl
/** The base set of a mortal derived type also has the declarations that it was orphaned from.

    Each type is read once, first where it is nested the least, however many of the types name it: the accept specs of a
    union are copies of those of its members, so they lead to the types nested in the members, too.  The bound of a
    wildcard type is at the depth of the wildcard, as they are one level of a type name; only a wildcard that is itself
    the bound of one is a level of its own.

    With \a type_param_owners, the declaration that a type parameter type belongs to is added also if the type is not
    mortal.

    @return the number of types read
*/
static size_t type_owner_collect_named(std::vector<QoreTypeOwner*>& owners,
        const std::vector<const QoreTypeInfo*>& types, int max_depth = QORE_TYPE_WALK_MAX_DEPTH,
        bool type_param_owners = false) {
    std::unordered_set<const QoreTypeInfo*> seen;
    // ordered by depth
    std::deque<std::pair<const QoreTypeInfo*, int>> todo;
    for (const QoreTypeInfo* t : types) {
        todo.emplace_back(t, 0);
    }
    // the bound of a wildcard is at the depth of the wildcard: read next, before the deeper ones
    auto add_bound = [&todo] (const QoreTypeInfo* bound, int depth) {
        if (bound && QoreTypeInfo::getWildcardType(bound) == bound) {
            todo.emplace_back(bound, depth + 1);
        } else {
            todo.emplace_front(bound, depth);
        }
    };
    while (!todo.empty()) {
        const QoreTypeInfo* ti = todo.front().first;
        int depth = todo.front().second;
        todo.pop_front();
        if (!ti || depth > max_depth || !seen.insert(ti).second) {
            continue;
        }
        if (QoreTypeOwner* o = qore_user_decl_type_owner(ti)) {
            owners.push_back(o);
            continue;
        }
        if (QoreTypeInfo::isMortal(ti)) {
            const std::vector<QoreTypeOwner*>* b = ti->getBaseOwners();
            owners.insert(owners.end(), b->begin(), b->end());
        } else if (type_param_owners) {
            if (const QoreTypeParameterTypeInfo* tpi = dynamic_cast<const QoreTypeParameterTypeInfo*>(ti)) {
                // null once the declaration is retired
                if (QoreTypeOwner* o = qore_user_class_owner(tpi->getOwnerClass())) {
                    owners.push_back(o);
                } else if (QoreTypeOwner* o = qore_user_hashdecl_owner(tpi->getOwnerHashDecl())) {
                    owners.push_back(o);
                }
            }
        }
        ti->anyNamingSpec([&] (const QoreTypeSpec& spec) {
            if (QoreTypeOwner* o = qore_user_class_owner(spec.getClass())) {
                owners.push_back(o);
            } else if (QoreTypeOwner* o = qore_user_hashdecl_owner(spec.getHashDecl())) {
                owners.push_back(o);
            } else if (QoreTypeOwner* o = qore_user_enum_owner(spec.getEnum())) {
                owners.push_back(o);
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                if (QoreTypeOwner* o = qore_user_class_owner(pti->getBaseClass())) {
                    owners.push_back(o);
                }
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    todo.emplace_back(arg, depth + 1);
                }
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                add_bound(wti->getBound(), depth);
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                todo.emplace_back(elem, depth + 1);
            } else if (const QoreTypeInfo* ref = spec.getComplexReference()) {
                todo.emplace_back(ref, depth + 1);
            }
            return false;
        });
        if (const QoreUnionTypeInfo* uti = dynamic_cast<const QoreUnionTypeInfo*>(ti)) {
            for (const QoreTypeInfo* m : uti->getMemberTypes()) {
                todo.emplace_back(m, depth + 1);
            }
        } else if (const QoreComplexCodeTypeInfo* cti = dynamic_cast<const QoreComplexCodeTypeInfo*>(ti)) {
            todo.emplace_back(cti->getReturnType(), depth + 1);
            for (const QoreTypeInfo* p : cti->getParamTypes()) {
                todo.emplace_back(p, depth + 1);
            }
        } else if (QoreTypeInfo::isRefused(ti)) {
            // the specs of a refused wildcard do not name it
            if (const QoreWildcardTypeInfo* wti = dynamic_cast<const QoreWildcardTypeInfo*>(ti)) {
                add_bound(wti->getBound(), depth);
            }
        }
    }
    return seen.size();
}

bool qore_types_name_user_decl(const std::vector<const QoreTypeInfo*>& types, bool& deletable) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        return false;
    }
    std::vector<QoreTypeOwner*> owners;
    AutoLocker al(ctl);
    type_owner_collect_named(owners, types);
    deletable = std::any_of(owners.begin(), owners.end(), qore_type_owner_is_mortal_base);
    return !owners.empty();
}

void qore_type_owner_keep_names(QoreTypeOwner* keeper, const std::vector<const QoreTypeInfo*>& types,
        QoreTypeOwner* generic) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        return;
    }
    AutoLocker al(ctl);
    std::vector<QoreTypeOwner*> owners;
    if (!generic->isTypeOwnerSystem()) {
        owners.push_back(generic);
    }
    // also those of the type parameters that are not mortal: a tombstone of the concrete declaration is made from them
    type_owner_collect_named(owners, types, QORE_TYPE_WALK_MAX_DEPTH, true);
    // each declaration once, however many of the types name it: type_owner_keep() searches what is kept already
    std::sort(owners.begin(), owners.end(), std::less<QoreTypeOwner*>());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    for (QoreTypeOwner* o : owners) {
        type_owner_keep(keeper, o);
    }
#ifdef DEBUG
    qore_dbg_retirement_alloc(QRAP_INSTANCE_KEPT);
#endif
}

bool qore_type_owner_set_retire_always(QoreTypeOwner* owner) {
    if (type_owner_cleanup.load(std::memory_order_acquire) || owner->isTypeOwnerSystem()) {
        return false;
    }
    AutoLocker al(ctl);
    owner->type_owner_retire_always = true;
    return true;
}

void qore_type_owner_release_kept(QoreTypeOwner* keeper) {
    if (type_owner_cleanup.load(std::memory_order_acquire)) {
        keeper->type_owner_keeps.clear();
        return;
    }
    AutoLocker al(ctl);
    type_owner_release_keeps(keeper);
}

size_t qore_retired_type_owner_count() {
    AutoLocker al(ctl);
    return retired_type_owners.size();
}

void qore_type_retirement_info(QoreTypeRetirementInfo& info) {
    info = QoreTypeRetirementInfo();
    std::vector<uint64_t> owner_epochs, derived_epochs;
    {
        AutoLocker al(ctl);
        owner_epochs.reserve(retired_type_owners.size());
        for (QoreTypeOwner* o : retired_type_owners) {
            // 0 while its derived types are orphaned: pending, not freeable
            owner_epochs.push_back(o->type_owner_retire_epoch);
            if (o->type_owner_unfreeable) {
                ++info.unfreeable_declarations;
            }
        }
        derived_epochs = retired_derived_type_epochs;
    }
    info.freed_declarations = qore_freed_retired_type_owners.load(std::memory_order_relaxed);
    info.freed_derived_types = qore_freed_derived_types.load(std::memory_order_relaxed);
    info.live_mortal_derived_types = qore_made_mortal_derived_types.load(std::memory_order_relaxed)
        - info.freed_derived_types;
    info.derived_free_epoch = qore_derived_type_free_epoch.load(std::memory_order_acquire);
    qore_type_tombstone_counts(info.tombstone_classes, info.tombstone_hashdecls, info.tombstone_enums,
        info.fingerprinted_declarations);
    info.retirement_pending = qore_type_retirement_pending.load(std::memory_order_acquire);
    info.neg_cycle_cache_hits = cycle_search_neg_hits.load(std::memory_order_relaxed);
    info.neg_cycle_cache_blocker_invalidations = cycle_search_neg_blocker_invalidations.load(std::memory_order_relaxed);
    info.retirement_scans = static_cast<int64_t>(qore_type_drain_scan_seq.load(std::memory_order_relaxed));
#ifdef DEBUG
    info.full_thread_scans = qore_dbg_type_retirement_full_scans();
    info.witness_cache_hits = qore_dbg_witness_cache_hits.load(std::memory_order_relaxed);
    info.partial_scans = qore_dbg_partial_scans.load(std::memory_order_relaxed);
    info.timed_scan_bursts = qore_dbg_timed_scan_bursts.load(std::memory_order_relaxed);
#endif
    // the threads are scanned after the items are read: a thread that entered Qore code since then published an epoch
    // after theirs, which cannot read them (see qore_type_retire_epoch)
    info.min_active_epoch = qore_type_retirement_scan(0, nullptr);
    info.epoch = qore_type_retire_epoch.load(std::memory_order_seq_cst);
    auto count = [&info](const std::vector<uint64_t>& epochs, size_t& pending, size_t& freeable) {
        pending = epochs.size();
        for (uint64_t e : epochs) {
            if (!e) {
                continue;
            }
            if (!info.oldest_pending_epoch || e < info.oldest_pending_epoch) {
                info.oldest_pending_epoch = e;
            }
            if (e > info.newest_pending_epoch) {
                info.newest_pending_epoch = e;
            }
            if (!info.min_active_epoch || info.min_active_epoch >= e) {
                ++freeable;
            }
        }
    };
    count(owner_epochs, info.pending_declarations, info.freeable_declarations);
    count(derived_epochs, info.pending_derived_types, info.freeable_derived_types);
}

size_t qore_type_owner_group_count() {
    AutoLocker al(ctl);
    return type_owner_groups.size();
}

void qore_type_retention_breakdown(std::map<std::string, int64_t>& out) {
    AutoLocker al(ctl);
    // the declarations kept until library cleanup, by kind
    for (const QoreTypeOwner* o : retired_type_owners) {
        ++out[std::string("retired declaration: ") + typeid(*o).name()];
    }
    // the derived types removed from the caches and kept until library cleanup, by kind
    for (const QoreTypeInfo* ti : retired_derived_types) {
        ++out[std::string("retired derived type: ") + typeid(*ti).name()];
    }
    // the live entries of the derived type caches
    size_t complex = 0;
    for (tmap_t* m : {&ch_map, &chon_map, &cl_map, &clon_map, &chr_map, &cr_map, &cron_map, &csl_map, &cslon_map}) {
        complex += m->size();
    }
    out["cache: complex types"] = complex;
    out["cache: union types"] = union_map.size() + union_on_map.size();
    out["cache: code types"] = complex_code_map.size();
    out["cache: parameterized class types"] = parameterized_class_map.size();
    out["cache: type parameter types"] = type_parameter_map.size();
    out["cache: type parameter owners"] = type_param_owner_keys.size();
    out["cache: wildcard types"] = wildcard_type_map.size();
    out["cache: derived type keys"] = derived_type_keys.size();
    out["generic cache registry types"] = qore_generic_cache_registry().registeredTypeCount();
    out["live generic specializations"] = qore_live_generic_specializations.load();
    out["live parameterized hashdecls"] = qore_live_parameterized_hashdecls.load();
}

bool qore_derived_types_keyed(const void* owner, const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    {
        AutoLocker al(ctl);
        // as the check of qore_purge_derived_types_intern()
        if (owner && (derived_type_keys.count(owner) || type_param_owner_keys.count(owner))) {
            return true;
        }
        if ((ti1 && derived_type_keys.count(ti1)) || (ti2 && derived_type_keys.count(ti2))) {
            return true;
        }
    }
    // the generic caches evicted by qore_purge_and_orphan_derived_types(); the registry is created during static
    // initialization (qore_generic_cache_registry_init), so that getting it allocates nothing here
    return qore_generic_cache_registry().registersType(ti1, ti2);
}

void qore_purge_derived_types(const void* owner, const QoreTypeInfo* ti1, const QoreTypeInfo* ti2) {
    // nothing is keyed by the great majority of the destroyed types: then nothing is purged, and no memory is
    // allocated (the purge of a failed copy of a class must not allocate; qore#7708)
    if (!qore_derived_types_keyed(owner, ti1, ti2)) {
        return;
    }
    std::set<const QoreTypeInfo*> dead;
    if (ti1) {
        dead.insert(ti1);
    }
    if (ti2) {
        dead.insert(ti2);
    }
    if (!owner && dead.empty()) {
        return;
    }
    // the destroyed declaration's own pointers are not orphaned: it is destroyed with them (issue #6419)
    qore_purge_and_orphan_derived_types(owner, ti1, ti2, nullptr, &dead);
}

//! Finds the survivors of deleted Programs that only each other keep, with the references that they hold for their names
//! and the others that they hold (base classes, import sources, parents of hashdecls); the caller holds ctl
/** Nothing else can free such a cycle: each declaration is referenced by another one, and no value references any of
    them.  A declaration that is referenced beyond the references that the declarations of the registry hold, or that
    is held or named by a declaration that is, is not found.  A reference that a declaration does not list counts as
    held from outside, which keeps the declaration and what it holds
*/
static void type_owner_find_cyclic_survivors(std::vector<QoreTypeOwner*>& garbage) {
    std::set<QoreTypeOwner*> counted;
    for (QoreTypeOwner* o : type_owner_counted_registry()) {
        // a declaration without a reference is being destroyed (its destructor has not reached the registry yet)
        if (o->type_owner_names_counted && !o->type_owner_retired && o->getTypeOwnerReferenceCount() > 0) {
            counted.insert(o);
        }
    }
    // the references that each declaration holds on declarations of the set
    std::map<QoreTypeOwner*, std::vector<QoreTypeOwner*>> held;
    std::map<QoreTypeOwner*, int> internal;
    for (QoreTypeOwner* o : counted) {
        std::vector<QoreTypeOwner*> refs(o->type_owner_refs);
        o->getTypeOwnerHeldRefs(refs);
        // except those that it holds without a reference as a member of a group (qore#8817)
        for (QoreTypeOwner* n : o->type_owner_group_held) {
            auto i = std::find(refs.begin(), refs.end(), n);
            assert(i != refs.end());
            refs.erase(i);
        }
        // the references to the declarations of other Programs, and to a builtin declaration that became mortal after
        // this one referenced it as a module's: two Programs whose declarations name each other keep each other's
        // until library cleanup, which frees them (qore#7680)
        refs.insert(refs.end(), o->type_owner_xrefs.begin(), o->type_owner_xrefs.end());
        refs.insert(refs.end(), o->type_owner_module_refs.begin(), o->type_owner_module_refs.end());
        std::vector<QoreTypeOwner*>& in_set = held[o];
        for (QoreTypeOwner* n : refs) {
            if (counted.find(n) != counted.end()) {
                in_set.push_back(n);
                ++internal[n];
            }
        }
    }
    std::set<QoreTypeOwner*> keep;
    std::vector<QoreTypeOwner*> work;
    for (QoreTypeOwner* o : counted) {
        auto i = internal.find(o);
        if (o->getTypeOwnerReferenceCount() > (i == internal.end() ? 0 : i->second)) {
            keep.insert(o);
            work.push_back(o);
        }
    }
    while (!work.empty()) {
        QoreTypeOwner* m = work.back();
        work.pop_back();
        for (QoreTypeOwner* n : held[m]) {
            if (keep.insert(n).second) {
                work.push_back(n);
            }
        }
        // a declaration that a kept one names must not be freed either, whether or not a reference is held for it
        // (the pointers are only compared with the set: a name can be a freed declaration)
        for (QoreTypeOwner* n : m->type_owner_names) {
            if (counted.find(n) != counted.end() && keep.insert(n).second) {
                work.push_back(n);
            }
        }
    }
    for (QoreTypeOwner* o : counted) {
        if (keep.find(o) == keep.end()) {
            garbage.push_back(o);
        }
    }
}

size_t qore_cyclic_type_owner_count() {
    std::vector<QoreTypeOwner*> garbage;
    AutoLocker al(ctl);
    type_owner_find_cyclic_survivors(garbage);
    return garbage.size();
}

//! Moves the references that a survivor in a cycle holds to the mortal declarations of other Programs
//! (type_owner_xrefs, and the mortal ones of type_owner_module_refs) to \a out (qore#7680); the caller holds ctl
static void type_owner_take_cross_program_refs(QoreTypeOwner* o, std::vector<QoreTypeOwner*>& out) {
    out.insert(out.end(), o->type_owner_xrefs.begin(), o->type_owner_xrefs.end());
    o->type_owner_xrefs.clear();
    std::vector<QoreTypeOwner*>& mod = o->type_owner_module_refs;
    for (auto i = mod.begin(); i != mod.end();) {
        if (!(*i)->isTypeOwnerSystem()) {
            out.push_back(*i);
            i = mod.erase(i);
        } else {
            ++i;
        }
    }
}

#ifdef DEBUG
size_t qore_dbg_type_owner_xrefs(const QoreTypeOwner* o) {
    AutoLocker al(ctl);
    return o->type_owner_xrefs.size();
}

//! The name of the declaration that \a o belongs to; the caller holds ctl
static std::string dbg_type_owner_name(const QoreTypeOwner* o) {
    if (auto c = dynamic_cast<const QoreTypeOwnerOf<qore_class_private>*>(o)) {
        return c->getOwner()->cls->getName();
    }
    if (auto h = dynamic_cast<const QoreTypeOwnerOf<typed_hash_decl_private>*>(o)) {
        return h->getOwner()->getHashDecl()->getName();
    }
    auto e = dynamic_cast<const QoreTypeOwnerOf<qore_enum_decl_private>*>(o);
    return e ? e->getOwner()->getName() : "?";
}

size_t qore_dbg_type_owner_names(const QoreTypeOwner* keeper, const std::vector<const QoreTypeInfo*>& types,
        int max_depth, std::set<std::string>& named, std::set<std::string>& kept) {
    std::vector<QoreTypeOwner*> owners;
    AutoLocker al(ctl);
    size_t rv = type_owner_collect_named(owners, types, max_depth < 0 ? QORE_TYPE_WALK_MAX_DEPTH : max_depth);
    for (const QoreTypeOwner* o : owners) {
        named.insert(dbg_type_owner_name(o));
    }
    for (const QoreTypeOwner* o : keeper->type_owner_keeps) {
        kept.insert(dbg_type_owner_name(o));
    }
    return rv;
}

size_t qore_dbg_cross_program_cycle_count() {
    std::vector<QoreTypeOwner*> garbage;
    AutoLocker al(ctl);
    type_owner_find_cyclic_survivors(garbage);
    size_t count = 0;
    for (QoreTypeOwner* o : garbage) {
        bool cross = !o->type_owner_xrefs.empty();
        for (QoreTypeOwner* n : o->type_owner_module_refs) {
            if (!n->isTypeOwnerSystem()) {
                cross = true;
            }
        }
        if (cross) {
            ++count;
        }
    }
    return count;
}
#endif

namespace {
//! Releases the references to declarations that it holds when it goes out of scope, also if an exception is thrown
class QoreTypeOwnerReleaseGuard {
public:
    QoreTypeOwnerReleaseGuard() = default;
    QoreTypeOwnerReleaseGuard(const QoreTypeOwnerReleaseGuard&) = delete;
    QoreTypeOwnerReleaseGuard& operator=(const QoreTypeOwnerReleaseGuard&) = delete;

    ~QoreTypeOwnerReleaseGuard() {
        // a release can free declarations, whose destructors do not throw
        for (QoreTypeOwner* o : refs) {
            o->derefTypeOwner();
        }
    }

    //! the references to release, in the order of the release
    std::vector<QoreTypeOwner*> refs;
};
}

void delete_qore_types() {
    // those that the deletion of the modules handed over
    qore_release_deferred_type_decl_refs();
    // the retired class, hashdecl and enum declarations are freed first, as their destructors purge their types
    // from the caches deleted below; from now on, a declaration whose last reference is released is freed
    {
        std::vector<QoreTypeOwner*> owners;
        // the groups not collected yet, dissolved below; each keeps the members that hold a reference for it, which
        // are released after the lock is released: nothing is allocated for them (qore#8923)
        std::set<QoreTypeOwnerGroup*> groups;
        {
            AutoLocker al(ctl);
            type_owner_cleanup.store(true, std::memory_order_release);
            owners.swap(retired_type_owners);
            type_scan_state = {};
            qore_type_retirement_pending.store(false, std::memory_order_relaxed);
            // the cycle scan's cached result and its blockers name the declarations taken above
            type_owner_cycle_cache_invalidate();
            // what a retired declaration keeps without references (its base classes, for example) is referenced again,
            // as the freeing below does not respect type_owner_kept_by: a declaration that it keeps is then freed after
            // it, when it releases them (qore#8817)
            for (QoreTypeOwner* o : owners) {
                for (QoreTypeOwner* n : o->type_owner_retired_held) {
                    n->refTypeOwner();
                }
                o->type_owner_retired_held.clear();
            }
            // the groups not collected yet are dissolved, and the holds of their members released below
            groups.swap(type_owner_groups);
            for (QoreTypeOwnerGroup* g : groups) {
                // the members that hold a reference for it are kept in place; shrinking never allocates
                size_t held = 0;
                for (size_t i = 0, n = g->members.size(); i < n; ++i) {
                    QoreTypeOwner* m = g->members[i];
                    m->type_owner_group = nullptr;
                    m->type_owner_group_live = false;
                    type_owner_group_retake_held(m);
                    if (m->type_owner_group_hold) {
                        g->members[held++] = m;
                    }
                }
                g->members.resize(held);
            }
        }
        for (QoreTypeOwnerGroup* g : groups) {
            for (QoreTypeOwner* m : g->members) {
                assert(m->type_owner_group_hold);
                m->type_owner_group_hold = false;
                m->derefTypeOwner();
            }
            delete g;
        }
        groups.clear();
        for (QoreTypeOwner* o : owners) {
            // the retirement reference is released: a declaration that is still referenced otherwise (ex: by a
            // reflection object of a Program deleted later) is freed when its last reference is released, as the
            // cleanup flag is set
            if (o->type_owner_retirement_ref) {
                o->type_owner_retirement_ref = false;
                o->derefTypeOwner();
            } else if (!o->hasTypeOwnerReferences() && !o->type_owner_retiring) {
                // one that another thread is retiring is freed when its last reference is released
                o->freeTypeOwner();
            }
        }
    }

    // the survivors of deleted Programs that only each other keep (a cycle of declarations that name each other, or
    // hold each other as base classes or sources) are freed now: they are in no list, and nothing else releases them
    // (the Program of a module that they belong to is freed with them); no other thread decides declarations now
    //
    // the scan is repeated until it finds no such cycle: a declaration that is not in the scan (a retired one that the
    // loop above did not free, as a survivor still held it) counts as a reference from outside for what it holds, so
    // a cycle that it holds is found only once the survivors that held it have been freed, and it with them
    // (qore#8996: a retired subclass that a survivor of another module held kept the cycle of its base class and the
    // declarations that the base class names, with the Program of their module, until the process ended); a scan
    // that finds a cycle frees it and takes its declarations out of the next scans (type_owner_names_counted), so the
    // loop ends
    for (bool found = true; found;) {
        // declared first, so that it is destroyed last: the holds keep every one of them until the references that they
        // hold for each other are released
        QoreTypeOwnerReleaseGuard holds;
        QoreTypeOwnerReleaseGuard names;
        {
            AutoLocker al(ctl);
            std::vector<QoreTypeOwner*> garbage;
            type_owner_find_cyclic_survivors(garbage);
            found = !garbage.empty();
            // a hold is recorded only when it is taken, so a failure leaves nothing to release that was not referenced
            holds.refs.reserve(garbage.size());
            names.refs.reserve(garbage.size());
            for (QoreTypeOwner* o : garbage) {
                o->refTypeOwner();
                holds.refs.push_back(o);
            }
            for (QoreTypeOwner* o : holds.refs) {
                names.refs.insert(names.refs.end(), o->type_owner_refs.begin(), o->type_owner_refs.end());
                o->type_owner_refs.clear();
                o->type_owner_names_counted = false;
                // and the references that keep the declarations of other Programs (qore#7680)
                type_owner_take_cross_program_refs(o, names.refs);
            }
        }
    }

    // the tombstones of the declarations freed after their retirement (issue #6419)
    qore_free_type_tombstones();
    // the pending classes and their placeholder classes, whose types derived types can name (qore#7703)
    qore_free_pending_classes();

    // dereference global default values
    NullString->deref();
    piNumber->deref();
    InfinityNumber->deref();
    NaNumber->deref();
    ZeroNumber->deref();
    OneDate->deref();
    ZeroDate->deref();
    // (the empty list has a second permanent reference: see init_qore_types())
    emptyList->deref(nullptr);
    emptyList->deref(nullptr);
    emptyHash->deref(nullptr);

    // delete stored type information; each cache is emptied, so that a type looked up after the cleanup (by code that
    // runs at exit, such as an atexit() handler of a host or a module) is made again instead of being returned freed
    //
    // a key of cr_map keeps its reference type in its own cache, which qore_get_complex_reference_type() returns
    // without a lookup, and a key can outlive the type (a builtin type such as bigIntTypeInfo, or the type of a
    // declaration that is still referenced): each cache is cleared before the loops below delete the types and the
    // derived keys
    //
    // only a live key is written: the declarations freed above purged their types from the caches, but a mortal
    // derived type stays in its entry, whose key is then the freed type of the declaration; such a purge removes the
    // dead types from derived_type_keys, which has every live key of the caches (issue #6419)
    for (auto& i : cr_map) {
        if (i.first && derived_type_keys.count(i.first)) {
            i.first->setComplexReferenceTypeCache(nullptr);
        }
    }
    for (auto& i : ch_map)
        delete i.second;
    ch_map.clear();
    for (auto& i : chon_map)
        delete i.second;
    chon_map.clear();
    for (auto& i : cl_map)
        delete i.second;
    cl_map.clear();
    for (auto& i : clon_map)
        delete i.second;
    clon_map.clear();
    for (auto& i : chr_map)
        delete i.second;
    chr_map.clear();
    for (auto& i : cr_map)
        delete i.second;
    cr_map.clear();
    for (auto& i : cron_map)
        delete i.second;
    cron_map.clear();
    for (auto& i : csl_map)
        delete i.second;
    csl_map.clear();
    for (auto& i : cslon_map)
        delete i.second;
    cslon_map.clear();
    for (auto& i : cb_map)
        delete i.second;
    cb_map.clear();
    for (auto& i : cbon_map)
        delete i.second;
    cbon_map.clear();
    // Clean up union type cache
    for (auto& i : union_map)
        delete i.second;
    union_map.clear();
    for (auto& i : union_on_map)
        delete i.second;
    union_on_map.clear();
    // Clean up typed callable type cache
    for (auto& i : complex_code_map)
        delete i.second;
    complex_code_map.clear();
    // Clean up parameterized class type cache
    for (auto& i : parameterized_class_map)
        delete i.second;
    parameterized_class_map.clear();
    // Clean up symbolic class type parameter cache
    for (auto& i : type_parameter_map)
        delete i.second;
    type_parameter_map.clear();
    // Clean up wildcard type argument cache
    for (auto& i : wildcard_type_map)
        delete i.second;
    wildcard_type_map.clear();
    // derived types removed from the caches when a type they were built on was destroyed
    for (QoreTypeInfo* i : retired_derived_types)
        delete i;
    retired_derived_types.clear();
    retired_derived_type_epochs.clear();
    // the types that keyed the derived types of the emptied caches, and the type parameter cache
    derived_type_keys.clear();
    type_param_owner_keys.clear();
    // the derived types named by declarations, which the loops above deleted
    retired_derived_naming.clear();
    // the tombstones of the type parameters of functions, which the derived types deleted above can name
    qore_free_type_param_tombstones();
}

void add_to_type_map(qore_type_t t, const QoreTypeInfo* typeInfo) {
   QoreAutoRWWriteLocker al(extern_type_info_map_lock);
   assert(extern_type_info_map.find(t) == extern_type_info_map.end());
   extern_type_info_map[t] = typeInfo;
}

// Given a parameterized class in the first return spec, distinguish *C<T> from a mixed union.
// A symbolic type parameter can also have NT_NOTHING as its type code.
static bool is_nullable_parameterized_class(const QoreTypeInfo* ti) {
    return ti->return_vec.size() == 2 && ti->return_vec[1].spec.isRuntimeBaseType(NT_NOTHING);
}

// A symbolic member may accept NOTHING. Until substitution, conversion between the declared value
// type and its or-nothing type must preserve the distinction between union<C<int>, T> and *union<C<int>, T>.
static bool type_accepts_nothing_for_conversion(const QoreTypeInfo* ti) {
    if (!QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)) {
        return false;
    }
    const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(ti);
    return !uti || uti->isOrNothing();
}

static const QoreTypeInfo* get_value_type_intern(const QoreTypeInfo* typeInfo) {
    assert(type_accepts_nothing_for_conversion(typeInfo));

    // the map holds only builtin types (see do_maps()), which have no base set: read without the type lock and not
    // touched (issue #6419)
    typeinfo_map_t::iterator i = typeinfo_or_nothing_map.find(typeInfo);
    if (i != typeinfo_or_nothing_map.end()) {
        assert(!i->second->getBaseOwners() && !i->first->getBaseOwners());
        return i->second;
    }

    if (const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(typeInfo)) {
        type_vec_t members = uti->getMemberTypes();
        members.erase(std::remove(members.begin(), members.end(), nothingTypeInfo), members.end());
        for (const QoreTypeInfo*& member : members) {
            if (qore_get_type_parameter_type_info(member)) {
                member = member->return_vec.front().spec.getTypeParameterTypeInfo();
            } else if (QoreTypeInfo::getUnionType(member)) {
                member = get_value_type(member);
            } else {
                member = get_or_nothing_base_type(member);
            }
        }
        return qore_get_union_type(members);
    }

    // see if we have a complex type
    {
        const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(typeInfo);
        if (hd) {
            return hd->getTypeInfo();
        }
    }

    {
        const QoreClass* qc = QoreTypeInfo::getReturnClass(typeInfo);
        if (qc) {
            // the spec of a parameterized class type (*C<int>) also gives its base class (QoreTypeSpec::getClass()),
            // whose type (object<C>) does not have the type arguments; tested in the class case, so that the value
            // type of a plain class costs only the test of the type spec (qore#7136)
            if (const QoreParameterizedClassTypeInfo* pti = typeInfo->return_vec[0].spec
                    .getParameterizedClassTypeInfo()) {
                if (is_nullable_parameterized_class(typeInfo)) {
                    return pti;
                }
            }
            return qc->getTypeInfo();
        }
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexHashOrNothing(typeInfo);
        if (ti) {
            return qore_get_complex_hash_type(ti);
        }
    }

    // a soft list must be tested before a list, since its return spec also describes a complex list
    {
        const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexSoftListOrNothing(typeInfo);
        if (ti) {
            return qore_get_complex_softlist_type(ti);
        }
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexListOrNothing(typeInfo);
        if (ti) {
            return qore_get_complex_list_type(ti);
        }
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexBufferOrNothing(typeInfo);
        if (ti) {
            const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(ti);
            assert(bti);
            return qore_get_complex_buffer_type(bti->getBufferElementType(), bti->hasNullableElements());
        }
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getReferenceTarget(typeInfo);
        if (ti) {
            return qore_get_complex_reference_type(ti);
        }
    }

    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(typeInfo)) {
        return qore_get_complex_code_type(cti->getReturnType(), cti->getParamTypes(), cti->hasVarArgs());
    }

    // *enum<E>; a union, which can also have an enum as its first type, is handled above
    if (const QoreEnumDecl* ed = QoreTypeInfo::getReturnEnum(typeInfo)) {
        return ed->getTypeInfo();
    }

    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    return autoTypeInfo;
}

const QoreTypeInfo* get_value_type(const QoreTypeInfo* typeInfo) {
   return !type_accepts_nothing_for_conversion(typeInfo) ? typeInfo : get_value_type_intern(typeInfo);
}

const QoreTypeInfo* get_or_nothing_base_type(const QoreTypeInfo* typeInfo) {
    if (!QoreTypeInfo::hasType(typeInfo) || !type_accepts_nothing_for_conversion(typeInfo)) {
        return typeInfo;
    }
    const QoreTypeInfo* vti = get_value_type_intern(typeInfo);
    // the type is *T only if T is a type without NOTHING whose or-nothing type is the type given; types such as
    // any, auto and nothing have no such T
    if (!QoreTypeInfo::hasType(vti) || type_accepts_nothing_for_conversion(vti)
        || get_or_nothing_type(vti) != typeInfo) {
        return typeInfo;
    }
    return vti;
}

// public API
const QoreTypeInfo* qore_get_value_type(const QoreTypeInfo* typeInfo) {
    return get_value_type(typeInfo);
}

// public API
const QoreTypeInfo* qore_get_or_nothing_type(const QoreTypeInfo* typeInfo) {
   return get_or_nothing_type_check(typeInfo);
}

const QoreTypeInfo* get_or_nothing_type_check(const QoreTypeInfo* typeInfo) {
   return type_accepts_nothing_for_conversion(typeInfo) ? typeInfo : get_or_nothing_type(typeInfo);
}

const QoreTypeInfo* get_or_nothing_type(const QoreTypeInfo* typeInfo) {
    assert(!type_accepts_nothing_for_conversion(typeInfo));

    // a builtin type holds its or-nothing type, which is read without a map lookup (issue #6126)
    if (unsigned index = typeInfo ? typeInfo->getBuiltinOrNothingIndex() : 0) {
        assert(index <= builtin_or_nothing_types.size());
        return builtin_or_nothing_types[index - 1];
    }

    // a type that could not be made accepts no value, with or without NOTHING
    if (QoreTypeInfo::isRefused(typeInfo)) [[unlikely]] {
        return typeInfo;
    }

    if (const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(typeInfo)) {
        return qore_get_union_or_nothing_type(uti->getMemberTypes());
    }

    // see if we have a complex type
    {
        const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(typeInfo);
        if (hd)
            return hd->getTypeInfo(true);
    }

    {
        const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(typeInfo);
        if (qc) {
            // the spec of a parameterized class type (C<int>) also gives its base class (QoreTypeSpec::getClass()),
            // whose or-nothing type (*object<C>) does not have the type arguments and does not accept the objects of
            // the specialized class (qore#7136); tested in the class case, so that the or-nothing type of a plain
            // class, which list literals fold at run time, costs only the test of the type spec
            const QoreTypeSpec& spec = typeInfo->return_vec[0].spec;
            if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                return qore_get_parameterized_class_type(pti->getBaseClass(), pti->getTypeArgs(), true);
            }
            return qc->getOrNothingTypeInfo();
        }
    }

    // a type whose first return alternative is a parameterized class but that returns other types too
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(typeInfo)) {
        return qore_get_parameterized_class_type(pti->getBaseClass(), pti->getTypeArgs(), true);
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexHash(typeInfo);
        if (ti)
            return qore_get_complex_hash_or_nothing_type(ti);
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexSoftList(typeInfo);
        if (ti)
            return qore_get_complex_softlist_or_nothing_type(ti);
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexList(typeInfo);
        if (ti)
            return qore_get_complex_list_or_nothing_type(ti);
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexBuffer(typeInfo);
        if (ti) {
            const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(ti);
            assert(bti);
            return qore_get_complex_buffer_or_nothing_type(bti->getBufferElementType(),
                bti->hasNullableElements());
        }
    }

    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexReference(typeInfo);
        if (ti)
            return qore_get_complex_reference_or_nothing_type(ti);
    }

    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(typeInfo)) {
        return qore_get_complex_code_or_nothing_type(cti->getReturnType(), cti->getParamTypes(), cti->hasVarArgs());
    }

    if (const QoreEnumDecl* ed = QoreTypeInfo::getUniqueReturnEnum(typeInfo)) {
        return ed->getTypeInfo(true);
    }

    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    return autoTypeInfo;
}

// Container types are also derived from the types of the values in containers, so that building deeply nested data
// would create a type for each level, each with a name as long as its nesting; a type nested more deeply than this
// accepts values of any type instead
static constexpr unsigned QORE_MAX_CONTAINER_TYPE_NESTING = 64;

//! follows the first part of a name that was shortened; no name of a type contains it otherwise
static constexpr const char* QORE_SHORTENED_TYPE_NAME = "...#";

//! if QoreTypeBeyondLimitException is thrown for a type beyond a limit; see QoreTypeLimitRefusalHelper
static thread_local constinit bool refuse_types_beyond_limit = false;

// the thread-local value below can be used by code that runs while a thread ends
static_assert(std::is_trivially_destructible_v<QoreTypeTextState>);

//! why the last text of a type was not resolved at run time in this thread
static thread_local constinit QoreTypeTextState type_text_failure = QoreTypeTextState::Ok;

QoreTypeLimitRefusalHelper::QoreTypeLimitRefusalHelper(bool refuse) : old(refuse_types_beyond_limit) {
    refuse_types_beyond_limit = refuse;
}

QoreTypeLimitRefusalHelper::~QoreTypeLimitRefusalHelper() {
    refuse_types_beyond_limit = old;
}

namespace {
//! Stands for a type that could not be made, in the types that are made of it too; accepts no value
class QoreRefusedTypeInfo : public QoreTypeInfo {
public:
    //! a type that is made of it is known by the text in its name
    QoreRefusedTypeInfo(const char* name) : QoreTypeInfo(name, q_accept_vec_t {{NT_NEVER, nullptr}},
            q_return_vec_t {{NT_NEVER}}) {
        beyond_limit = true;
    }

protected:
    virtual bool canConvertToScalarImpl() const {
        return false;
    }
};
}

//! the name of the type for lack of stack starts with QORE_SHORTENED_TYPE_NAME
static constexpr const char* QORE_NO_STACK_TYPE_NAME = "...#stack";

//! stands for a type argument that is beyond a limit of types
static const QoreNeverDestroyed<QoreRefusedTypeInfo> staticBeyondLimitTypeInfo(QORE_SHORTENED_TYPE_NAME);
//! stands for a type that could not be made within the stack of the thread
static const QoreNeverDestroyed<QoreRefusedTypeInfo> staticBeyondStackTypeInfo(QORE_NO_STACK_TYPE_NAME);

// The rule for every place that keeps a type (a cache, a member, a constant of compiled code): a refusal for lack of
// stack only holds for the moment and is never kept; only a refusal that comes from the type itself may be kept.
//! see qore_get_type_refusals()
static thread_local constinit unsigned type_refusals = 0;
//! see qore_get_type_stack_refusals()
static thread_local constinit unsigned type_stack_refusals = 0;
//! if the last type counted by type_refusals was refused for lack of stack
static thread_local constinit bool last_type_refusal_stack = false;

//! returns true if a refused type was refused for lack of stack
static bool qore_is_type_refused_for_stack(const QoreTypeInfo* ti) {
    return strstr(QoreTypeInfo::getName(ti), QORE_NO_STACK_TYPE_NAME);
}

static void qore_count_type_refusal(bool stack) {
    ++type_refusals;
    last_type_refusal_stack = stack;
}

//! returns the number of '<' in the text of a type, or of those that follow "object"
/** counts in blocks of a constant size, which compilers turn into vector instructions
*/
static size_t qore_count_type_brackets(const char* str, size_t len, bool object) {
    constexpr size_t Block = 64;
    size_t rv = 0;
    // "object" is before the bracket
    size_t i = object ? 6 : 0;
    for (; i + Block <= len; i += Block) {
        const char* p = str + i;
        uint8_t n = 0;
        if (object) {
            for (size_t j = 0; j < Block; ++j) {
                n += (p[j] == '<') & (p[j - 1] == 't') & (p[j - 2] == 'c') & (p[j - 3] == 'e') & (p[j - 4] == 'j')
                    & (p[j - 5] == 'b') & (p[j - 6] == 'o');
            }
        } else {
            for (size_t j = 0; j < Block; ++j) {
                n += p[j] == '<';
            }
        }
        rv += n;
    }
    for (; i < len; ++i) {
        rv += str[i] == '<' && (!object || !strncmp(str + i - 6, "object", 6));
    }
    return rv;
}

//! returns true if the text of a type is nested more deeply than the limit
/** object<...>, which the names of generic class types have around the class, is not a level
*/
static bool qore_type_text_too_deep(const char* str) {
    // called for each type that is made: nearly all names have too few brackets, however they are nested
    size_t len = strlen(str);
    if (len <= QORE_MAX_TYPE_NESTING) {
        return false;
    }
    if (!memchr(str, '?', len)) {
        size_t brackets = qore_count_type_brackets(str, len, false);
        if (brackets <= QORE_MAX_TYPE_NESTING || (brackets <= 2 * QORE_MAX_TYPE_NESTING + 1
                && brackets - qore_count_type_brackets(str, len, true) <= QORE_MAX_TYPE_NESTING)) {
            return false;
        }
    }
    // the levels of each open bracket
    std::vector<unsigned> open;
    unsigned depth = 0;
    // the wildcards directly before this position, each of which has the text after it as its bound; the first one of a
    // type argument is not a level, and each further one is
    unsigned wildcards = 0;
    for (const char* p = str; *p; ++p) {
        switch (*p) {
            case '<': {
                unsigned levels = p - str < 6 || strncmp(p - 6, "object", 6) ? 1 : 0;
                depth += levels;
                // the wildcards before the bracket end with it
                if (wildcards > 1) {
                    levels += wildcards - 1;
                }
                wildcards = 0;
                open.push_back(levels);
                // each level can have one object<...> around it
                if (depth > QORE_MAX_TYPE_NESTING || open.size() > 2 * QORE_MAX_TYPE_NESTING + 1) {
                    return true;
                }
                break;
            }
            case '>':
            case ',':
                if (wildcards > 1) {
                    depth -= wildcards - 1;
                }
                wildcards = 0;
                if (*p == '>' && !open.empty()) {
                    depth -= open.back();
                    open.pop_back();
                }
                break;
            case '?':
                if (++wildcards > 1 && ++depth > QORE_MAX_TYPE_NESTING) {
                    return true;
                }
                break;
            default:
                break;
        }
    }
    return false;
}

void qore_limit_type_name(QoreString& name) {
    if (name.size() <= QORE_MAX_TYPE_NAME_LEN && !qore_type_text_too_deep(name.c_str())) {
        return;
    }
    static std::atomic<uint64_t> serial{0};
    name.terminate(QORE_TYPE_TEXT_SHOWN);
    name.sprintf("%s" QLLD ">", QORE_SHORTENED_TYPE_NAME, (long long)++serial);
}

void qore_check_type_limits(QoreTypeInfo* ti, bool limited) {
    for (const char* name : {QoreTypeInfo::getName(ti), QoreTypeInfo::getPath(ti)}) {
        // no other name has a '#'
        const char* shortened = strchr(name, '#');
        if ((shortened && strstr(name, QORE_SHORTENED_TYPE_NAME))
                || (!limited && (strlen(name) > QORE_MAX_TYPE_NAME_LEN || qore_type_text_too_deep(name)))) {
            // the type has not been entered in a cache
            if (refuse_types_beyond_limit) {
                throw QoreTypeBeyondLimitException();
            }
            ti->setBeyondLimit();
            return;
        }
    }
}

const QoreTypeInfo* qore_limit_type_arg(const QoreTypeInfo* ti) {
    if (!QoreTypeInfo::isBeyondLimit(ti)) {
        return ti;
    }
    bool stack = QoreTypeInfo::isRefused(ti) && qore_is_type_refused_for_stack(ti);
    qore_count_type_refusal(stack);
    return stack ? &staticBeyondStackTypeInfo.value : &staticBeyondLimitTypeInfo.value;
}

//! counts that there was not enough stack for a type; see qore_get_type_stack_refusals()
static void qore_count_type_stack_refusal() {
    ++type_stack_refusals;
}

const QoreTypeInfo* qore_get_type_beyond_stack() {
    qore_count_type_refusal(true);
    qore_count_type_stack_refusal();
    return &staticBeyondStackTypeInfo.value;
}

void qore_count_refused_type(const QoreTypeInfo* ti) {
    qore_count_type_refusal(qore_is_type_refused_for_stack(ti));
}

unsigned qore_get_type_refusals() {
    return type_refusals;
}

unsigned qore_get_type_stack_refusals() {
    return type_stack_refusals;
}

//! marks a new type that is made of the types given; it accepts no value if one of them does not
static void qore_check_type_limits(QoreTypeInfo* ti, const type_vec_t& types, const QoreTypeInfo* type = nullptr) {
    qore_check_type_limits(ti, true);
    if (QoreTypeInfo::isRefused(type) || std::any_of(types.begin(), types.end(), QoreTypeInfo::isRefused)) {
        ti->setRefused();
    }
}

#ifdef DEBUG
static thread_local constinit int64 dbg_type_stack_checks = 0;

int64 qore_dbg_refuse_type_stack(int64 n) {
    int64 rv = dbg_type_stack_checks;
    dbg_type_stack_checks = n;
    return rv;
}

static thread_local constinit bool dbg_refuse_captured_type = false;

void qore_dbg_refuse_captured_type(bool refuse) {
    dbg_refuse_captured_type = refuse;
}

bool qore_dbg_take_refused_captured_type() {
    bool rv = dbg_refuse_captured_type;
    dbg_refuse_captured_type = false;
    return rv;
}
#endif

bool qore_type_stack_used() {
#ifdef DEBUG
    if (dbg_type_stack_checks > 0) {
        --dbg_type_stack_checks;
        return true;
    }
#endif
#ifdef QORE_MANAGE_STACK
    return is_valid_qore_thread() && !q_thread_stack_remaining();
#else
    return false;
#endif
}

//! checks the text of a type against the limits for types that are compared level by level
/** Counts each level of a soft list and of a reference, and each level of a name that has a generic class; see
    QORE_MAX_TYPE_COMPARED_NESTING and QORE_MAX_TYPE_COMPARED_SIZE
*/
static QoreTypeTextState qore_check_type_text_compared(const char* str) {
    //! what opened a level
    enum class Level : unsigned char { Other, Object, Hash, Counted };
    //! the name before a level or at the end of a way down
    struct Word {
        const char* str;
        size_t len;

        bool is(const char* s) const {
            return strlen(s) == len && !strncmp(str, s, len);
        }
    };
    // the levels and the size if only soft lists and references count, and if all levels do
    unsigned counted = 0, all = 0, max_counted = 0, max_all = 0;
    size_t size_counted = 0, size_all = 0;
    bool generic_class = false;
    std::vector<Level> open;
    // the last character that is not white space before the current name
    char prev = 0;
    auto is_name = [] (char c) -> bool {
        return qore_isalnum(c) || c == '_' || c == ':' || (c & 0x80);
    };
    // no size needs more than this to be beyond the limit
    auto weight = [] (unsigned levels) -> size_t {
        return (size_t)1 << (levels < 16 ? levels : 16);
    };
    for (const char* p = str; *p;) {
        if (is_name(*p)) {
            Word w{p, 0};
            while (is_name(*p)) {
                ++p;
            }
            w.len = p - w.str;
            while (qore_isspace(*p)) {
                ++p;
            }
            bool in_hash = prev == '<' && !open.empty() && open.back() == Level::Hash;
            if (*p == '<') {
                Level level = Level::Other;
                if (w.is("softlist") || w.is("reference")) {
                    level = Level::Counted;
                } else if (w.is("hash")) {
                    level = Level::Hash;
                } else if (w.is("object")) {
                    level = Level::Object;
                } else if (!in_hash && !w.is("list") && !w.is("union") && !w.is("code") && !w.is("date")
                        && !w.is("enum") && !w.is("buffer") && !w.is("data")) {
                    generic_class = true;
                }
                open.push_back(level);
                if (level == Level::Counted) {
                    max_counted = std::max(max_counted, ++counted);
                }
                if (level != Level::Object) {
                    max_all = std::max(max_all, ++all);
                }
                prev = *p++;
                continue;
            }
            // the key type of a hash has no alternatives
            if (!(in_hash && *p == ',') && !w.is("extends") && !w.is("super")) {
                size_counted += weight(counted);
                size_all += weight(all);
            }
            prev = 'a';
            continue;
        }
        if (*p == '>' && !open.empty()) {
            if (open.back() == Level::Counted) {
                --counted;
            }
            if (open.back() != Level::Object) {
                --all;
            }
            open.pop_back();
        }
        if (!qore_isspace(*p)) {
            prev = *p;
        }
        ++p;
    }
    if ((generic_class ? max_all : max_counted) > QORE_MAX_TYPE_COMPARED_NESTING) {
        return QoreTypeTextState::TooDeepToCompare;
    }
    return (generic_class ? size_all : size_counted) > QORE_MAX_TYPE_COMPARED_SIZE
        ? QoreTypeTextState::TooLargeToCompare : QoreTypeTextState::Ok;
}

//! returns true if the text of a type is longer than a text that is read
static bool qore_type_text_too_long(const char* str) {
    return strnlen(str, QORE_MAX_TYPE_TEXT_LEN + 1) > QORE_MAX_TYPE_TEXT_LEN;
}

//! checks the text of a type against all limits that depend on the text alone
/** For the text that is read, and for the one that is written to serialized data
*/
static QoreTypeTextState qore_check_type_text_limits(const char* str, bool nested) {
    if (qore_type_text_too_long(str)) {
        return QoreTypeTextState::TooLong;
    }
    if (qore_type_text_too_deep(str)) {
        return QoreTypeTextState::TooDeep;
    }
    return nested ? QoreTypeTextState::Ok : qore_check_type_text_compared(str);
}

QoreTypeTextState qore_get_type_text_state(const char* str, bool nested) {
    QoreTypeTextState state = qore_check_type_text_limits(str, nested);
    // a type without type arguments is only looked up
    if (state != QoreTypeTextState::Ok || !strchr(str, '<') || !qore_type_stack_used()) {
        return state;
    }
    qore_count_type_stack_refusal();
    return QoreTypeTextState::NoStack;
}

QoreParseTypeInfo* qore_check_type_text(const char* str, bool nested) {
    QoreTypeTextState state = qore_get_type_text_state(str, nested);
    if (state == QoreTypeTextState::Ok) {
        return nullptr;
    }
    QoreParseTypeInfo* rv = new QoreParseTypeInfo(strdup(qore_get_type_text_shown(str).c_str()), false);
    rv->text_state = state;
    // it is not a plain name
    rv->has_explicit_subtypes = true;
    return rv;
}

const QoreTypeInfo* qore_resolve_type_text(QoreParseTypeInfo* pti) {
    type_text_failure = QoreTypeTextState::Ok;
    QoreTypeLimitRefusalHelper refusal(true);
    try {
        const QoreTypeInfo* rv = QoreParseTypeInfo::resolveRuntime(pti);
        // the name has the types that the text names by other names
        if (rv) {
            type_text_failure = qore_check_type_text_compared(QoreTypeInfo::getName(rv));
        }
        return type_text_failure == QoreTypeTextState::Ok ? rv : nullptr;
    } catch (const QoreTypeBeyondLimitException&) {
        type_text_failure = QoreTypeTextState::TooLong;
        return nullptr;
    }
}

bool qore_accept_type_text(const char* str) {
    type_text_failure = qore_get_type_text_state(str);
    return type_text_failure == QoreTypeTextState::Ok;
}

const QoreTypeInfo* qore_get_refused_type_of_text() {
    switch (type_text_failure) {
        case QoreTypeTextState::Ok:
            return nullptr;
        case QoreTypeTextState::NoStack:
            return qore_get_type_beyond_stack();
        default:
            return &staticBeyondLimitTypeInfo.value;
    }
}

std::string qore_get_type_text_shown(const char* str) {
    size_t len = strnlen(str, QORE_TYPE_TEXT_SHOWN + 1);
    if (len <= (size_t)QORE_TYPE_TEXT_SHOWN) {
        return std::string(str, len);
    }
    // the text is not cut within a UTF-8 character
    size_t shown = QORE_TYPE_TEXT_SHOWN;
    while (shown && ((unsigned char)str[shown] & 0xc0) == 0x80) {
        --shown;
    }
    return std::string(str, shown) + "...";
}

//! returns the text for errors of the limits of types
static std::string qore_get_type_limit_text(QoreTypeTextState state) {
    if (state == QoreTypeTextState::NoStack) {
        return "there is not enough stack left for its type arguments";
    }
    if (state == QoreTypeTextState::TooDeepToCompare) {
        QoreString rv;
        rv.sprintf("its soft lists or references are nested too deeply; these, and all type arguments in the name of a "
            "type with a generic class, can be nested in at most %d levels", (int)QORE_MAX_TYPE_COMPARED_NESTING);
        return rv.c_str();
    }
    if (state == QoreTypeTextState::TooLargeToCompare) {
        QoreString rv;
        rv.sprintf("it has too many types; the types in a name can have a total of at most %d, where each soft list and "
            "reference around a type doubles it, as does each type argument in the name of a type with a generic class",
            (int)QORE_MAX_TYPE_COMPARED_SIZE);
        return rv.c_str();
    }
    QoreString rv;
    if (state == QoreTypeTextState::TooDeep) {
        rv = "its type arguments are nested too deeply; ";
    } else if (state == QoreTypeTextState::TooLong) {
        rv = "it is too long; ";
    }
    rv.sprintf("the name of a type can have at most %d characters, and its type arguments can be nested in at most "
        "%d levels", (int)QORE_MAX_TYPE_NAME_LEN, (int)QORE_MAX_TYPE_NESTING);
    return rv.c_str();
}

int qore_check_serialized_type(const QoreTypeInfo* ti, const char* what, ExceptionSink* xsink) {
    if (!ti) {
        return 0;
    }
    const char* path = QoreTypeInfo::getPath(ti);
    // the path gets longer when a binary module publishes the namespace of a declaration in it: its length is checked
    // each time, and is no part of the answer that is stored
    bool too_long = qore_type_text_too_long(path);
    unsigned char readable = ti->text_readable.load(std::memory_order_relaxed);
    if (readable == 1 && !too_long) {
        return 0;
    }
    // the name and the path of a type that is beyond a limit are shortened
    bool ok = !QoreTypeInfo::isBeyondLimit(ti) && !too_long;
    QoreTypeTextState state = too_long ? QoreTypeTextState::TooLong : QoreTypeTextState::Ok;
    if (ok) {
        // the checks for reading: of the text, and of the name of the type that it gives (see qore_resolve_type_text())
        state = qore_check_type_text_limits(path, false);
        if (state == QoreTypeTextState::Ok) {
            state = qore_check_type_text_compared(QoreTypeInfo::getName(ti));
        }
        ok = state == QoreTypeTextState::Ok;
    }
    if (!readable && !too_long) {
        // the levels and the types in the name and the path do not change: all threads store the same answer
        ti->text_readable.store(ok ? 1 : 2, std::memory_order_relaxed);
    }
    if (ok) {
        return 0;
    }
    xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize %s type '%s', as the type could not be read back: "
        "%s", what, qore_get_type_text_shown(QoreTypeInfo::getName(ti)).c_str(),
        qore_get_type_limit_text(state).c_str());
    return -1;
}

std::string qore_get_type_text_reason(const char* str) {
    QoreTypeTextState state = qore_get_type_text_state(str);
    if (state == QoreTypeTextState::Ok) {
        state = type_text_failure;
    }
    return state == QoreTypeTextState::Ok ? std::string() : ": " + qore_get_type_limit_text(state);
}

//! raises the parse error of the limits of types; returns the type to go on with
static const QoreTypeInfo* qore_parse_type_limit_error(const QoreProgramLocation* loc, const char* name, int& err,
        QoreTypeTextState state = QoreTypeTextState::Ok) {
    parseException(*loc, "PARSE-TYPE-ERROR", "cannot use type '%s': %s", qore_get_type_text_shown(name).c_str(),
        qore_get_type_limit_text(state).c_str());
    err = -1;
    return autoTypeInfo;
}

int qore_parse_raise_type_limit_error(const QoreProgramLocation* loc, const char* name) {
    int err = 0;
    qore_parse_type_limit_error(loc, name, err);
    return err;
}

//! returns the type that was resolved, or raises the parse error if it is beyond a limit of types
static const QoreTypeInfo* qore_parse_check_type_limits(const QoreProgramLocation* loc, const char* name,
        const QoreTypeInfo* ti, int& err) {
    if (QoreTypeInfo::isBeyondLimit(ti)) {
        return qore_parse_type_limit_error(loc, name, err);
    }
    // the name has the types that the text names by other names
    QoreTypeTextState compared = ti ? qore_check_type_text_compared(QoreTypeInfo::getName(ti)) : QoreTypeTextState::Ok;
    return compared == QoreTypeTextState::Ok ? ti : qore_parse_type_limit_error(loc, name, err, compared);
}

int qore_raise_type_limit_error(ExceptionSink* xsink, const char* what, const char* name, const QoreTypeInfo* ti) {
    if (qore_is_type_refused_for_stack(ti)) {
        xsink->raiseException("TYPE-LIMIT-ERROR", "cannot %s '%s': there is not enough stack left in this thread for "
            "its type", what, name);
        return -1;
    }
    xsink->raiseException("TYPE-LIMIT-ERROR", "cannot %s '%s' with type '%.*s...': the name of a type can have at "
        "most %d characters, and its type arguments can be nested in at most %d levels", what, name,
        QORE_TYPE_TEXT_SHOWN, QoreTypeInfo::getName(ti), (int)QORE_MAX_TYPE_NAME_LEN, (int)QORE_MAX_TYPE_NESTING);
    return -1;
}

void qore_raise_type_refusal_error(ExceptionSink* xsink, const char* what, const char* name) {
    if (last_type_refusal_stack) {
        xsink->raiseException("TYPE-LIMIT-ERROR", "cannot %s '%s': there is not enough stack left in this thread for "
            "its types", what, name);
        return;
    }
    xsink->raiseException("TYPE-LIMIT-ERROR", "cannot %s '%s': one of its types is beyond a limit; the name of a type "
        "can have at most %d characters, and its type arguments can be nested in at most %d levels", what, name,
        (int)QORE_MAX_TYPE_NAME_LEN, (int)QORE_MAX_TYPE_NESTING);
}

static bool qore_container_type_too_deep(const QoreTypeInfo* vti) {
    // a container of a type that could not be made is never one of any values
    return QoreTypeInfo::getContainerNesting(vti) >= QORE_MAX_CONTAINER_TYPE_NESTING && !QoreTypeInfo::isRefused(vti);
}

// returns a new container type for the given value type, with the nesting of the value type plus one
template <typename T>
static T* qore_new_container_type(const QoreTypeInfo* vti) {
    std::unique_ptr<T> ti(new T(vti));
    ti->setContainerNesting(QoreTypeInfo::getContainerNesting(vti) + 1);
    qore_check_type_limits(ti.get());
    // an empty container would be accepted by the types of all containers of refused types
    if (QoreTypeInfo::isRefused(vti)) {
        ti->setRefused();
    }
    qore_set_derived_type_base_owners(ti.get(), nullptr, vti, nullptr);
    return ti.release();
}

// The type of a reference expression (\x) is the hard reference type of its lvalue, which tells parse-time matching
// that the expression gives a reference; a container whose value type is derived from it (the literal {"a": \x})
// holds reference values, whose type at run time is the (soft) reference type of the same lvalue, as is the value
// type of a declared container type (hash<string, reference<T>>).  Both types are named reference<T>, so a container
// type is not built on a hard reference type but on the reference type: otherwise the values that have the
// container's value type would not be the same type, and each would be checked and accepted again when stored or
// passed (qore#6575).  No container type is cached for a hard reference type, so that only parse time, when the
// container types of reference expressions are derived, pays for the conversion

//! returns true if the type is a hard reference type (reference<T> or *reference<T> of a reference expression)
static bool qore_is_complex_hard_reference_type(const QoreTypeInfo* vti) {
    return !vti->return_vec.empty() && vti->return_vec[0].spec.getTypeSpec() == QTS_COMPLEXHARDREF;
}

//! returns the container type that \a get returns for the reference type of the hard reference type \a vti; must be
//! called without the complex type lock; out of line, as only parse time gets here
static __attribute__((noinline)) const QoreTypeInfo* qore_get_complex_container_type_of_reference(
        const QoreTypeInfo* (*get)(const QoreTypeInfo*), const QoreTypeInfo* vti) {
    assert(qore_is_complex_hard_reference_type(vti));
    const QoreTypeInfo* target = vti->return_vec[0].spec.getComplexReference();
    assert(target);
    if (vti->return_vec.size() == 1) {
        return get(qore_get_complex_reference_type(target));
    }
    assert(vti->return_vec.size() == 2 && vti->return_vec[1].spec.match(NT_NOTHING) == QTI_IDENT);
    return get(qore_get_complex_reference_or_nothing_type(target));
}

const QoreTypeInfo* qore_get_complex_hash_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return autoHashTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return hashTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = ch_map.lower_bound(vti);
        if (i != ch_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexHashTypeInfo* ti = qore_new_container_type<QoreComplexHashTypeInfo>(vti);
            derived_type_keys.insert(vti);
            ch_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_hash_type, vti);
}

const QoreTypeInfo* qore_get_complex_hash_or_nothing_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return autoHashOrNothingTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return hashOrNothingTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = chon_map.lower_bound(vti);
        if (i != chon_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexHashOrNothingTypeInfo* ti = qore_new_container_type<QoreComplexHashOrNothingTypeInfo>(vti);
            derived_type_keys.insert(vti);
            chon_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_hash_or_nothing_type, vti);
}

const QoreTypeInfo* qore_get_complex_list_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return autoListTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return listTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = cl_map.lower_bound(vti);
        if (i != cl_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexListTypeInfo* ti = qore_new_container_type<QoreComplexListTypeInfo>(vti);
            derived_type_keys.insert(vti);
            cl_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_list_type, vti);
}

const QoreTypeInfo* qore_get_complex_list_or_nothing_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return autoListOrNothingTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return listOrNothingTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = clon_map.lower_bound(vti);
        if (i != clon_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexListOrNothingTypeInfo* ti = qore_new_container_type<QoreComplexListOrNothingTypeInfo>(vti);
            derived_type_keys.insert(vti);
            clon_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_list_or_nothing_type, vti);
}

static QoreString qore_make_complex_buffer_name(QoreBufferElementType element_type, bool nullable_elements,
        bool or_nothing) {
    QoreString rv;
    if (or_nothing) {
        rv.concat('*');
    }
    rv.concat("buffer<");
    if (nullable_elements) {
        rv.concat('*');
    }
    rv.concat(qore_buffer_element_type_name(element_type));
    rv.concat('>');
    return rv;
}

const QoreTypeInfo* qore_get_complex_buffer_type(QoreBufferElementType elementType, bool nullableElements) {
    assert(elementType != QoreBufferElementType::Invalid);

    AutoLocker al(ctl);

    ComplexBufferCacheKey key{elementType, nullableElements};
    complex_buffer_map_t::iterator i = cb_map.lower_bound(key);
    if (i != cb_map.end() && !(key < i->first)) {
        return i->second;
    }

    QoreComplexBufferTypeInfo* ti = new QoreComplexBufferTypeInfo(elementType, nullableElements);
    cb_map.insert(i, complex_buffer_map_t::value_type(key, ti));
    return ti;
}

const QoreTypeInfo* qore_get_complex_buffer_or_nothing_type(QoreBufferElementType elementType,
        bool nullableElements) {
    assert(elementType != QoreBufferElementType::Invalid);

    const QoreTypeInfo* value_type = qore_get_complex_buffer_type(elementType, nullableElements);

    AutoLocker al(ctl);

    ComplexBufferCacheKey key{elementType, nullableElements};
    complex_buffer_map_t::iterator i = cbon_map.lower_bound(key);
    if (i != cbon_map.end() && !(key < i->first)) {
        return i->second;
    }

    QoreComplexBufferOrNothingTypeInfo* ti = new QoreComplexBufferOrNothingTypeInfo(elementType, nullableElements,
        value_type);
    cbon_map.insert(i, complex_buffer_map_t::value_type(key, ti));
    return ti;
}

const QoreTypeInfo* qore_get_complex_softlist_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return softAutoListTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return softListTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = csl_map.lower_bound(vti);
        if (i != csl_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexSoftListTypeInfo* ti = qore_new_container_type<QoreComplexSoftListTypeInfo>(vti);
            derived_type_keys.insert(vti);
            csl_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_softlist_type, vti);
}

const QoreTypeInfo* qore_get_complex_softlist_or_nothing_type(const QoreTypeInfo* vti) {
    if (vti == autoTypeInfo || qore_container_type_too_deep(vti)) {
        return softAutoListOrNothingTypeInfo;
    }
    if (vti == anyTypeInfo || !vti) {
        return softListOrNothingTypeInfo;
    }

    {
        AutoLocker al(ctl);

        tmap_t::iterator i = cslon_map.lower_bound(vti);
        if (i != cslon_map.end() && i->first == vti) {
            return qore_touch_derived(i->second);
        }

        if (__builtin_expect(!qore_is_complex_hard_reference_type(vti), 1)) {
            QoreComplexSoftListOrNothingTypeInfo* ti
                = qore_new_container_type<QoreComplexSoftListOrNothingTypeInfo>(vti);
            derived_type_keys.insert(vti);
            cslon_map.insert(i, tmap_t::value_type(vti, ti));
            return ti;
        }
    }
    return qore_get_complex_container_type_of_reference(qore_get_complex_softlist_or_nothing_type, vti);
}

const QoreTypeInfo* qore_get_complex_hard_reference_type(const QoreTypeInfo* vti) {
    if (qore_container_type_too_deep(vti)) {
        vti = autoTypeInfo;
    }

    AutoLocker al(ctl);

    tmap_t::iterator i = chr_map.lower_bound(vti);
    if (i != chr_map.end() && i->first == vti) {
        return qore_touch_derived(i->second);
    }

    QoreComplexHardReferenceTypeInfo* ti = qore_new_container_type<QoreComplexHardReferenceTypeInfo>(vti);
    derived_type_keys.insert(vti);
    chr_map.insert(i, tmap_t::value_type(vti, ti));
    return ti;
}

const QoreTypeInfo* qore_get_complex_reference_type(const QoreTypeInfo* vti) {
    // every reference created at run time looks up its type here: the type cached in the value type is the entry of
    // cr_map for it, so no lock is taken once the type exists (qore#7269); only a key of cr_map has it cached, which
    // a type nested too deeply never is
    if (vti) {
        const QoreTypeInfo* rv = vti->getComplexReferenceTypeCache();
        if (rv) {
            return rv;
        }
    }

    if (qore_container_type_too_deep(vti)) {
        vti = autoTypeInfo;
    }

    AutoLocker al(ctl);

    tmap_t::iterator i = cr_map.lower_bound(vti);
    if (i != cr_map.end() && i->first == vti) {
        if (vti) {
            // kept before it is stored: if keeping it fails, it is not cached
            qore_keep_cached_type(vti, i->second);
            vti->setComplexReferenceTypeCache(i->second);
        }
        return qore_touch_derived(i->second);
    }

    QoreComplexReferenceTypeInfo* ti = qore_new_container_type<QoreComplexReferenceTypeInfo>(vti);
    derived_type_keys.insert(vti);
    cr_map.insert(i, tmap_t::value_type(vti, ti));
    if (vti) {
        // kept before it is stored: if keeping it fails, it is not cached (the type stays in cr_map)
        qore_keep_cached_type(vti, ti);
        vti->setComplexReferenceTypeCache(ti);
    }
    return ti;
}

const QoreTypeInfo* qore_get_complex_reference_or_nothing_type(const QoreTypeInfo* vti) {
    if (qore_container_type_too_deep(vti)) {
        vti = autoTypeInfo;
    }

    AutoLocker al(ctl);

    tmap_t::iterator i = cron_map.lower_bound(vti);
    if (i != cron_map.end() && i->first == vti) {
        return qore_touch_derived(i->second);
    }

    QoreComplexReferenceOrNothingTypeInfo* ti = qore_new_container_type<QoreComplexReferenceOrNothingTypeInfo>(vti);
    derived_type_keys.insert(vti);
    cron_map.insert(i, tmap_t::value_type(vti, ti));
    return ti;
}

static type_vec_t normalize_parameterized_class_args(const std::vector<const QoreTypeInfo*>& args) {
    type_vec_t rv;
    rv.reserve(args.size());
    for (const QoreTypeInfo* arg : args) {
        rv.push_back(arg == autoNoNarrowTypeInfo ? autoTypeInfo : qore_limit_type_arg(arg));
    }
    return rv;
}

static QoreString build_parameterized_class_name(const QoreClass* qc, const type_vec_t& args, bool or_nothing,
        bool path) {
    QoreString rv;
    if (or_nothing) {
        rv.concat('*');
    }
    rv.concat("object<");
    rv.concat(path ? qc->getPath() : qc->getName());
    rv.concat('<');
    for (size_t i = 0; i < args.size() && rv.size() <= QORE_MAX_TYPE_NAME_LEN; ++i) {
        if (i) {
            rv.concat(", ");
        }
        rv.concat(path ? QoreTypeInfo::getPath(args[i]) : QoreTypeInfo::getName(args[i]));
    }
    rv.concat(">>");
    qore_limit_type_name(rv);
    return rv;
}

static q_accept_vec_t make_parameterized_class_accept_vec(const QoreParameterizedClassTypeInfo* ti,
        bool or_nothing) {
    q_accept_vec_t rv {{QoreParameterizedClassTypeSpec(ti), nullptr, !or_nothing}};
    if (or_nothing) {
        rv.emplace_back(QoreTypeSpec(NT_NOTHING), nullptr);
        rv.emplace_back(QoreTypeSpec(NT_NULL),
            [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); });
    }
    return rv;
}

static q_return_vec_t make_parameterized_class_return_vec(const QoreParameterizedClassTypeInfo* ti,
        bool or_nothing) {
    q_return_vec_t rv {{QoreParameterizedClassTypeSpec(ti), !or_nothing}};
    if (or_nothing) {
        rv.emplace_back(QoreTypeSpec(NT_NOTHING));
    }
    return rv;
}

QoreParameterizedClassTypeInfo::QoreParameterizedClassTypeInfo(const QoreClass* qc,
        const std::vector<const QoreTypeInfo*>& type_args, bool n_or_nothing,
        const QoreParameterizedClassTypeInfo* value_type)
        : QoreTypeInfo(
            make_parameterized_class_accept_vec(n_or_nothing ? value_type : this, n_or_nothing),
            make_parameterized_class_return_vec(n_or_nothing ? value_type : this, n_or_nothing),
            build_parameterized_class_name(qc, normalize_parameterized_class_args(type_args), n_or_nothing, false)),
        base_class(qc),
        type_args(qore_orphanable_vec(normalize_parameterized_class_args(type_args))),
        or_nothing(n_or_nothing) {
    assert(base_class);
    assert(!this->type_args.empty());
    assert(!or_nothing || value_type);
    std::vector<const QoreTypeInfo*> args = getTypeArgs().toVector();
    pname = build_parameterized_class_name(base_class, args, or_nothing, true).c_str();
    for (const QoreTypeInfo* arg : args) {
        if (qore_type_needs_decl_pin(arg)) {
            user_type_args.store(true, std::memory_order_relaxed);
            unsafe_receiver.store(true, std::memory_order_relaxed);
            // tested with the type parameter flags by the calls with this receiver
            setUnsafeReceiverCache();
            break;
        }
    }
}

void QoreParameterizedClassTypeInfo::upgradeUserTypeArgs() {
    if (user_type_args.load(std::memory_order_relaxed)) {
        return;
    }
    // the view of the type arguments is read in place: nothing is allocated under the type lock
    for (const QoreTypeInfo* arg : getTypeArgs()) {
        if (qore_type_needs_decl_pin(arg)) {
            // stored before the value of the cache is read; see setUnsafeReceiverCache()
            unsafe_receiver.store(true, std::memory_order_seq_cst);
            user_type_args.store(true, std::memory_order_relaxed);
            setUnsafeReceiverCache();
            return;
        }
    }
}

#ifdef DEBUG
//! the number of scans of qore_upgrade_program_local_derived_types(), for the tests of its gate
static std::atomic<int64> program_local_derived_type_scans{0};

int64 qore_dbg_program_local_derived_type_scans() {
    return program_local_derived_type_scans.load(std::memory_order_relaxed);
}
#endif

void qore_upgrade_program_local_derived_types(const type_vec_t& marked_types, bool all) {
    AutoLocker al(ctl);
    // a type that names a declaration, directly or in a type that it contains, is a derived type of one of its types,
    // which is then a key of derived_type_keys: the parameterized class types are scanned only if one is (or if \a all:
    // the completion of a marking event that did not complete, whose marked types are not known)
    bool keyed = all;
    for (const QoreTypeInfo* t : marked_types) {
        if (keyed) {
            break;
        }
        if (t && derived_type_keys.count(t)) {
            keyed = true;
        }
    }
    if (!keyed) {
        return;
    }
#ifdef DEBUG
    program_local_derived_type_scans.fetch_add(1, std::memory_order_relaxed);
#endif
    for (auto& i : parameterized_class_map) {
        i.second->upgradeUserTypeArgs();
    }
}

QoreParameterizedClassTypeSpec::QoreParameterizedClassTypeSpec(const QoreParameterizedClassTypeInfo* ti)
        : QoreTypeSpec(static_cast<const QoreTypeInfo*>(ti), QTS_PARAMCLASS) {
}

static QoreString build_type_parameter_name(const char* name, bool or_nothing) {
    QoreString rv;
    if (or_nothing) {
        rv.concat('*');
    }
    rv.concat(name);
    return rv;
}

static q_accept_vec_t make_type_parameter_accept_vec(const QoreTypeParameterTypeInfo* ti, bool or_nothing) {
    q_accept_vec_t rv {{QoreTypeParameterTypeSpec(ti), nullptr, !or_nothing}};
    if (or_nothing) {
        rv.emplace_back(QoreTypeSpec(NT_NOTHING), nullptr);
        rv.emplace_back(QoreTypeSpec(NT_NULL),
            [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); });
    }
    return rv;
}

static q_return_vec_t make_type_parameter_return_vec(const QoreTypeParameterTypeInfo* ti, bool or_nothing) {
    q_return_vec_t rv {{QoreTypeParameterTypeSpec(ti), !or_nothing}};
    if (or_nothing) {
        rv.emplace_back(QoreTypeSpec(NT_NOTHING));
    }
    return rv;
}

const QoreTypeInfo* QoreTypeParameterTypeInfo::getBoundTypeInfo() const {
    if (const UserSignature* sig = getOwnerSignature()) {
        return sig->getTypeParameterBoundTypeInfo(index);
    }
    if (const QoreClass* cls = getOwnerClass()) {
        return qore_class_private::get(*cls)->getTypeParamBoundTypeInfo(index);
    }
    return nullptr;
}

bool QoreTypeInfo::returnsNothingImpl() const {
    bool rv = parseReturnsInline(this, NT_NOTHING) != QTI_NOT_EQUAL;
    // the bound of a type parameter type decides what it returns; other types return what their return specs, which
    // never change, return
    if (!getTypeParameterSourceType(this)) {
        returns_nothing_cache.store(rv ? 1 : 0, std::memory_order_relaxed);
    }
    return rv;
}

const QoreTypeInfo* QoreTypeInfo::getTypeParameterSourceType(const QoreTypeInfo* ti) {
    if (!ti || ti->return_vec.size() > 2) {
        return nullptr;
    }
    const QoreTypeParameterTypeInfo* tp = ti->return_vec[0].spec.getTypeParameterTypeInfo();
    if (!tp) {
        return nullptr;
    }
    bool or_nothing = false;
    if (ti->return_vec.size() > 1) {
        // *T: the type parameter and NOTHING (see make_type_parameter_return_vec())
        if (ti->return_vec[1].spec.getTypeSpec() != QTS_TYPE || ti->return_vec[1].spec.getType() != NT_NOTHING) {
            return nullptr;
        }
        or_nothing = true;
    }
    const QoreTypeInfo* bound = tp->getBoundTypeInfo();
    if (!bound) {
        return autoTypeInfo;
    }
    // a bound that accepts values with a conversion (softint, number, softlist<...>) accepts type arguments that it
    // converts (C<string> for T: softint), but a value bound to T is not converted, so its type is only known at run
    // time
    for (auto& i : bound->getAcceptSpecs()) {
        if (i.map) {
            return autoTypeInfo;
        }
    }
    return or_nothing ? get_or_nothing_type(bound) : bound;
}

QoreTypeParameterTypeInfo::QoreTypeParameterTypeInfo(const QoreClass* owner, size_t n_index, const char* name,
        bool n_or_nothing, const QoreTypeParameterTypeInfo* value_type)
        : QoreTypeInfo(
            make_type_parameter_accept_vec(n_or_nothing ? value_type : this, n_or_nothing),
            make_type_parameter_return_vec(n_or_nothing ? value_type : this, n_or_nothing),
            build_type_parameter_name(name, n_or_nothing)),
        owner_class(owner),
        index(n_index),
        param_name(name),
        or_nothing(n_or_nothing),
        owner_serial(qore_class_private::get(*owner)->getInstanceSerial()) {
    assert(getOwnerClass());
    assert(name && *name);
    assert(!or_nothing || value_type);
    pname = tname.c_str();
    type_parameter = true;
}

QoreTypeParameterTypeInfo::QoreTypeParameterTypeInfo(const TypedHashDecl* owner, size_t n_index,
        const char* name, bool n_or_nothing, const QoreTypeParameterTypeInfo* value_type)
        : QoreTypeInfo(
            make_type_parameter_accept_vec(n_or_nothing ? value_type : this, n_or_nothing),
            make_type_parameter_return_vec(n_or_nothing ? value_type : this, n_or_nothing),
            build_type_parameter_name(name, n_or_nothing)),
        owner_hashdecl(owner),
        index(n_index),
        param_name(name),
        or_nothing(n_or_nothing),
        owner_serial(typed_hash_decl_private::get(*owner)->getInstanceSerial()) {
    assert(getOwnerHashDecl());
    assert(name && *name);
    assert(!or_nothing || value_type);
    pname = tname.c_str();
    type_parameter = true;
}

QoreTypeParameterTypeInfo::QoreTypeParameterTypeInfo(const UserSignature* owner, size_t n_index,
        const char* name, bool n_or_nothing, const QoreTypeParameterTypeInfo* value_type)
        : QoreTypeInfo(
            make_type_parameter_accept_vec(n_or_nothing ? value_type : this, n_or_nothing),
            make_type_parameter_return_vec(n_or_nothing ? value_type : this, n_or_nothing),
            build_type_parameter_name(name, n_or_nothing)),
        owner_signature(owner),
        index(n_index),
        param_name(name),
        or_nothing(n_or_nothing),
        owner_serial(0) {
    assert(getOwnerSignature());
    assert(name && *name);
    assert(!or_nothing || value_type);
    pname = tname.c_str();
    type_parameter = true;
}

QoreTypeParameterTypeInfo::QoreTypeParameterTypeInfo(size_t n_index, const char* name,
        const QoreTypeParameterTypeInfo* value_type)
        : QoreTypeInfo(
            make_type_parameter_accept_vec(value_type ? value_type : this, value_type),
            make_type_parameter_return_vec(value_type ? value_type : this, value_type),
            build_type_parameter_name(name, value_type)),
        index(n_index),
        param_name(name),
        or_nothing(value_type),
        owner_serial(0) {
    assert(isOrphaned());
    assert(name && *name);
    assert(!value_type || (value_type->isOrphaned() && !value_type->isOrNothing()));
    pname = tname.c_str();
    type_parameter = true;
}

QoreTypeParameterTypeSpec::QoreTypeParameterTypeSpec(const QoreTypeParameterTypeInfo* ti)
        : QoreTypeSpec(static_cast<const QoreTypeInfo*>(ti), QTS_TYPEPARAM) {
}

static QoreString build_wildcard_type_name(QoreWildcardKind kind, const QoreTypeInfo* bound, bool path) {
    QoreString rv("?");
    if (kind == QoreWildcardKind::Extends) {
        rv.concat(" extends ");
        rv.concat(path ? QoreTypeInfo::getPath(bound) : QoreTypeInfo::getName(bound));
    } else if (kind == QoreWildcardKind::Super) {
        rv.concat(" super ");
        rv.concat(path ? QoreTypeInfo::getPath(bound) : QoreTypeInfo::getName(bound));
    }
    qore_limit_type_name(rv);
    return rv;
}

static q_accept_vec_t make_wildcard_accept_vec(const QoreWildcardTypeInfo* ti, QoreWildcardKind kind,
        const QoreTypeInfo* bound) {
    q_accept_vec_t rv {{QoreWildcardTypeSpec(ti), nullptr, true}};
    if (kind != QoreWildcardKind::Super || !bound) {
        return rv;
    }
    rv.reserve(bound->getAcceptVecSize() + 1);
    for (const QoreAcceptSpec& spec : bound->getAcceptSpecs()) {
        rv.push_back(spec);
    }
    return rv;
}

static q_return_vec_t make_wildcard_return_vec(QoreWildcardKind kind, const QoreTypeInfo* bound) {
    if (kind == QoreWildcardKind::Extends && bound) {
        q_return_vec_t rv;
        rv.reserve(bound->return_vec.size());
        for (const QoreReturnSpec& spec : bound->return_vec) {
            rv.push_back(spec);
        }
        return rv;
    }
    return q_return_vec_t {{NT_ALL}};
}

QoreWildcardTypeInfo::QoreWildcardTypeInfo(QoreWildcardKind n_kind, const QoreTypeInfo* n_bound)
        : QoreTypeInfo(make_wildcard_accept_vec(this, n_kind, n_bound),
            make_wildcard_return_vec(n_kind, n_bound),
            build_wildcard_type_name(n_kind, n_bound, false)),
        kind(n_kind),
        bound(n_bound) {
    assert(kind == QoreWildcardKind::Unbounded || bound);
    pname = build_wildcard_type_name(kind, bound, true).c_str();
}

QoreWildcardTypeSpec::QoreWildcardTypeSpec(const QoreWildcardTypeInfo* ti)
        : QoreTypeSpec(static_cast<const QoreTypeInfo*>(ti), QTS_WILDCARD) {
}

const QoreTypeInfo* qore_get_parameterized_class_type(const QoreClass* qc,
        const std::vector<const QoreTypeInfo*>& args, bool or_nothing) {
    assert(qc);
    assert(!args.empty());

    type_vec_t normalized_args = normalize_parameterized_class_args(args);
    const QoreParameterizedClassTypeInfo* value_type = nullptr;
    if (or_nothing) {
        value_type = static_cast<const QoreParameterizedClassTypeInfo*>(
            qore_get_parameterized_class_type(qc, normalized_args, false));
    }

    AutoLocker al(ctl);

    ParameterizedClassCacheKey key {qc, normalized_args, or_nothing};
    parameterized_class_map_t::iterator i = parameterized_class_map.lower_bound(key);
    if (i != parameterized_class_map.end() && !(key < i->first)) {
        return qore_touch_derived(i->second);
    }

    std::unique_ptr<QoreParameterizedClassTypeInfo> new_ti(new QoreParameterizedClassTypeInfo(qc, normalized_args,
        or_nothing, value_type));
    qore_check_type_limits(new_ti.get(), normalized_args);
    qore_set_derived_type_base_owners(new_ti.get(), qc, nullptr, &key.typeArgs);
    QoreParameterizedClassTypeInfo* ti = new_ti.release();
    noteDerivedTypeKeys(key.baseClass, key.typeArgs);
    parameterized_class_map.insert(i, parameterized_class_map_t::value_type(key, ti));
    return ti;
}

const QoreTypeInfo* qore_get_type_parameter_type(const QoreClass* owner, size_t index, const char* name,
        bool or_nothing) {
    assert(owner);
    assert(name && *name);

    const QoreTypeParameterTypeInfo* value_type = nullptr;
    if (or_nothing) {
        value_type = static_cast<const QoreTypeParameterTypeInfo*>(
            qore_get_type_parameter_type(owner, index, name, false));
    }

    AutoLocker al(ctl);

    TypeParameterCacheKey key {owner, TPO_CLASS, index, or_nothing};
    type_parameter_map_t::iterator i = type_parameter_map.lower_bound(key);
    if (i != type_parameter_map.end() && !(key < i->first)) {
        return qore_touch_derived(i->second);
    }

    std::unique_ptr<QoreTypeParameterTypeInfo> new_ti(new QoreTypeParameterTypeInfo(owner, index, name, or_nothing,
        value_type));
    // freed with its declaration if that is a mortal base (issue #6419)
    qore_set_derived_type_base_owners(new_ti.get(), nullptr, new_ti.get(), nullptr);
    QoreTypeParameterTypeInfo* ti = new_ti.release();
    type_param_owner_keys.insert(key.owner);
    type_parameter_map.insert(i, type_parameter_map_t::value_type(key, ti));
    return ti;
}

const QoreTypeInfo* qore_get_hashdecl_type_parameter_type(const TypedHashDecl* owner, size_t index,
        const char* name, bool or_nothing) {
    assert(owner);
    assert(name && *name);

    const QoreTypeParameterTypeInfo* value_type = nullptr;
    if (or_nothing) {
        value_type = static_cast<const QoreTypeParameterTypeInfo*>(
            qore_get_hashdecl_type_parameter_type(owner, index, name, false));
    }

    AutoLocker al(ctl);

    TypeParameterCacheKey key {owner, TPO_HASHDECL, index, or_nothing};
    type_parameter_map_t::iterator i = type_parameter_map.lower_bound(key);
    if (i != type_parameter_map.end() && !(key < i->first)) {
        return qore_touch_derived(i->second);
    }

    std::unique_ptr<QoreTypeParameterTypeInfo> new_ti(new QoreTypeParameterTypeInfo(owner, index, name, or_nothing,
        value_type));
    // freed with its declaration if that is a mortal base (issue #6419)
    qore_set_derived_type_base_owners(new_ti.get(), nullptr, new_ti.get(), nullptr);
    QoreTypeParameterTypeInfo* ti = new_ti.release();
    type_param_owner_keys.insert(key.owner);
    type_parameter_map.insert(i, type_parameter_map_t::value_type(key, ti));
    return ti;
}

const QoreTypeInfo* qore_get_signature_type_parameter_type(const UserSignature* owner, size_t index,
        const char* name, bool or_nothing) {
    assert(owner);
    assert(name && *name);

    const QoreTypeParameterTypeInfo* value_type = nullptr;
    if (or_nothing) {
        value_type = static_cast<const QoreTypeParameterTypeInfo*>(
            qore_get_signature_type_parameter_type(owner, index, name, false));
    }

    AutoLocker al(ctl);

    TypeParameterCacheKey key {owner, TPO_SIGNATURE, index, or_nothing};
    type_parameter_map_t::iterator i = type_parameter_map.lower_bound(key);
    if (i != type_parameter_map.end() && !(key < i->first)) {
        return i->second;
    }

    QoreTypeParameterTypeInfo* ti = new QoreTypeParameterTypeInfo(owner, index, name, or_nothing, value_type);
    type_param_owner_keys.insert(key.owner);
    type_parameter_map.insert(i, type_parameter_map_t::value_type(key, ti));
    return ti;
}

static const QoreTypeInfo* qore_get_wildcard_type_intern(QoreWildcardKind kind, const QoreTypeInfo* bound) {
    assert(kind == QoreWildcardKind::Unbounded || bound);

    if (kind == QoreWildcardKind::Unbounded) {
        bound = nullptr;
    } else if (bound == autoNoNarrowTypeInfo) {
        bound = autoTypeInfo;
    } else {
        bound = qore_limit_type_arg(bound);
    }

    AutoLocker al(ctl);

    WildcardTypeCacheKey key {kind, bound};
    wildcard_type_map_t::iterator i = wildcard_type_map.lower_bound(key);
    if (i != wildcard_type_map.end() && !(key < i->first)) {
        return qore_touch_derived(i->second);
    }

    std::unique_ptr<QoreWildcardTypeInfo> ti(new QoreWildcardTypeInfo(kind, bound));
    qore_check_type_limits(ti.get(), {}, bound);
    derived_type_keys.insert(key.bound);
    // a wildcard type with a bound copies its specs: the copies of the specs of a pending class's types are bound with
    // it (qore#7703); the registration registers all of them or none
    if (bound) {
        qore_pending_class_track_copied_specs(ti.get());
    }
    // the type is linked into the derived lists of its bases last, when nothing can fail any more: a linked mortal
    // type belongs to the scans that free it (issue #6419); before that, a failure undoes the registration
    try {
        wildcard_type_map_t::iterator ni = wildcard_type_map.insert(i, wildcard_type_map_t::value_type(key,
            ti.get()));
        try {
            qore_set_derived_type_base_owners(ti.get(), nullptr, bound, nullptr);
        } catch (...) {
            // qore_set_derived_type_base_owners() left nothing linked
            wildcard_type_map.erase(ni);
            throw;
        }
    } catch (...) {
        qore_unregister_unpublished_type(ti.get());
        throw;
    }
    return ti.release();
}

const QoreTypeInfo* qore_get_wildcard_type() {
    return qore_get_wildcard_type_intern(QoreWildcardKind::Unbounded, nullptr);
}

const QoreTypeInfo* qore_get_wildcard_extends_type(const QoreTypeInfo* bound) {
    assert(bound);
    return qore_get_wildcard_type_intern(QoreWildcardKind::Extends, bound);
}

const QoreTypeInfo* qore_get_wildcard_super_type(const QoreTypeInfo* bound) {
    assert(bound);
    return qore_get_wildcard_type_intern(QoreWildcardKind::Super, bound);
}

bool qore_type_contains_wildcard(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    if (QoreTypeInfo::getWildcardType(ti)) {
        return true;
    }
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            if (qore_type_contains_wildcard(arg)) {
                return true;
            }
        }
        return false;
    }
    if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(ti)) {
        const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
        if (hp->isParameterizedHashDecl()) {
            for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                if (qore_type_contains_wildcard(arg)) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool qore_type_info_contains_aot_deferred(const QoreTypeInfo* ti) {
    // Walk type arguments, not the fields of a class or hashdecl. Keep the native stack bounded even for
    // mixed code, union and container types, and visit shared subtrees only once (qore#10014).
    std::vector<const QoreTypeInfo*> pending;
    std::unordered_set<const QoreTypeInfo*> seen;
    auto add = [&](const QoreTypeInfo* child) {
        if (child && seen.insert(child).second) {
            pending.push_back(child);
        }
    };
    while (ti) {
        if (qore_type_info_is_aot_deferred(ti)) {
            return true;
        }
        if (const auto* u = QoreTypeInfo::getUnionType(ti)) {
            for (const auto* member : orphanable_type_vec_view_t(u->getOrphanableMemberTypes())) {
                add(member);
            }
        } else if (const auto* pc = QoreTypeInfo::getParameterizedClassType(ti)) {
            for (const auto* arg : pc->getTypeArgs()) {
                add(arg);
            }
        } else if (const auto* wc = QoreTypeInfo::getWildcardType(ti)) {
            add(wc->getBound());
        } else if (const auto* hd = QoreTypeInfo::getTypedHash(ti)) {
            const auto* hp = typed_hash_decl_private::get(*hd);
            if (hp->isParameterizedHashDecl()) {
                for (const auto* arg : hp->getTypeArgs()) {
                    add(arg);
                }
            }
        } else if (const auto* code = QoreTypeInfo::getComplexCodeType(ti)) {
            add(code->getReturnType());
            for (const auto* param : code->getParamTypes()) {
                add(param);
            }
        } else {
            add(QoreTypeInfo::getReturnComplexHashOrNothing(ti));
            add(QoreTypeInfo::getReturnComplexListOrNothing(ti));
            add(QoreTypeInfo::getReturnComplexReferenceOrNothing(ti));
        }
        if (pending.empty()) {
            break;
        }
        ti = pending.back();
        pending.pop_back();
    }
    return false;
}

bool qore_type_contains_type_parameter(const QoreTypeInfo* ti) {
    if (!ti || !QoreTypeInfo::hasType(ti)) {
        return false;
    }

    signed char cached = ti->getContainsTypeParameterCache();
    if (cached != -1) {
        return cached & 1;
    }

    if (const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(ti)) {
        for (const QoreTypeInfo* member : orphanable_type_vec_view_t(uti->getOrphanableMemberTypes())) {
            if (qore_type_contains_type_parameter(member)) {
                ti->setContainsTypeParameterCache(true);
                return true;
            }
        }
        ti->setContainsTypeParameterCache(false);
        return false;
    }

    if (qore_get_type_parameter_type_info(ti)) {
        ti->setContainsTypeParameterCache(true);
        return true;
    }

    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            if (qore_type_contains_type_parameter(arg)) {
                ti->setContainsTypeParameterCache(true);
                return true;
            }
        }
        ti->setContainsTypeParameterCache(false);
        return false;
    }

    if (const QoreWildcardTypeInfo* wti = QoreTypeInfo::getWildcardType(ti)) {
        bool rv = qore_type_contains_type_parameter(wti->getBound());
        ti->setContainsTypeParameterCache(rv);
        return rv;
    }

    if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(ti)) {
        const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
        if (hp->isParameterizedHashDecl()) {
            for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                if (qore_type_contains_type_parameter(arg)) {
                    ti->setContainsTypeParameterCache(true);
                    return true;
                }
            }
        }
        ti->setContainsTypeParameterCache(false);
        return false;
    }

    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
        if (qore_type_contains_type_parameter(cti->getReturnType())) {
            ti->setContainsTypeParameterCache(true);
            return true;
        }
        for (const QoreTypeInfo* param : cti->getParamTypes()) {
            if (qore_type_contains_type_parameter(param)) {
                ti->setContainsTypeParameterCache(true);
                return true;
            }
        }
        ti->setContainsTypeParameterCache(false);
        return false;
    }

    // a container of a type parameter, also an or-nothing one (*list<T>, *hash<string, T>, *reference<T>; qore#5849)
    const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexHashOrNothing(ti);
    if (subtype && qore_type_contains_type_parameter(subtype)) {
        ti->setContainsTypeParameterCache(true);
        return true;
    }

    subtype = QoreTypeInfo::getReturnComplexListOrNothing(ti);
    if (subtype && qore_type_contains_type_parameter(subtype)) {
        ti->setContainsTypeParameterCache(true);
        return true;
    }

    subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(ti);
    bool rv = subtype && qore_type_contains_type_parameter(subtype);
    ti->setContainsTypeParameterCache(rv);
    return rv;
}

//! The declarations that a QoreExternalTypeDeclRefs object keeps
class qore_type_decl_refs_private {
public:
    std::vector<const TypedHashDecl*> hashdecls;
    std::vector<QoreClass*> classes;
    std::vector<const QoreEnumDecl*> enums;
    //! the next one in the list of qore_deferred_type_decl_refs
    qore_type_decl_refs_private* next_deferred = nullptr;

    //! References the declarations that \a ti and the types in it refer to; \a p is created with the first one
    /** A type is a finite tree of types: the declarations are not entered, so no type is visited twice on a path

        @return true if the walk finds a declaration (also one that \a p references already), false if it finds none,
        in which case the type at the root of the walk is marked with QoreTypeInfo::setNamesNoDeclarations() (issue
        #6126)
    */
    DLLLOCAL static bool add(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreTypeInfo* ti, int depth) {
        return walk<false>(&p, ti, depth);
    }

    //! Returns true if the walk of \a ti finds a declaration, ignoring the marks and without referencing anything
    /** A debug build checks the marks that it relies on with it (see qore_type_names_no_declarations()); the caller
        holds the type lock
    */
    DLLLOCAL static bool probe(const QoreTypeInfo* ti) {
        return walk<true>(nullptr, ti, 0);
    }

    //! Appends the parts of a wildcard or union type that its return specs do not lead to, with their depths, and
    //! returns -1 if wildcard and union types are nested in it more deeply than the walks read
    /** The specs of "? extends X" and of a union are copies of those of X and of the members, also through nested
        unions and wildcards, so they lead to all but the signature of a code type and the target of a reference type
        that is not the first one (\a target is that of the first one, or null); those of "? super X" do not lead to X.
        The other parts are not given, as the types nested in them would then be visited twice for each such type on a
        path.  Each nested union or wildcard is read once, and first where it is nested the least.
    */
    DLLLOCAL static int addHiddenParts(std::vector<std::pair<const QoreTypeInfo*, int>>& parts,
            const QoreTypeInfo* ti, const QoreTypeInfo* target, int depth) {
        // a wildcard or union type: its own parts are read in its place; a union is told by its flag, as
        // QoreTypeInfo::getUnionType() gives none for a union whose first member takes any value
        auto is_open = [] (const QoreTypeInfo* t) -> bool {
            return t->isUnion() || QoreTypeInfo::getWildcardType(t) == t;
        };
        // before anything is allocated, as most types are neither
        if (!is_open(ti)) {
            return 0;
        }
        std::vector<std::pair<const QoreTypeInfo*, int>> todo {{ti, depth}};
        std::unordered_set<const QoreTypeInfo*> seen {ti};
        std::unordered_set<const QoreTypeInfo*> seen_targets {target};
        auto part = [&parts, &todo, &seen, &seen_targets, &is_open] (const QoreTypeInfo* t, int d) {
            if (!t) {
                return;
            }
            if (is_open(t)) {
                if (seen.insert(t).second) {
                    todo.emplace_back(t, d);
                }
            } else if (t->isComplexCode()) {
                if (seen.insert(t).second) {
                    parts.emplace_back(t, d);
                }
            } else if (const QoreTypeInfo* rt = QoreTypeInfo::getReferenceTarget(t)) {
                if (seen_targets.insert(rt).second) {
                    parts.emplace_back(t, d);
                }
            }
        };
        for (size_t i = 0; i < todo.size(); ++i) {
            const auto [t, d] = todo[i];
            if (d > QORE_TYPE_WALK_MAX_DEPTH) {
                return -1;
            }
            if (t->isUnion()) {
                const QoreUnionTypeInfo* uti = static_cast<const QoreUnionTypeInfo*>(t);
                for (const QoreOrphanablePtr<const QoreTypeInfo>& m : uti->getOrphanableMemberTypes()) {
                    part(m.get(), d + 1);
                }
                continue;
            }
            // is_open() was true, so a type that is not a union is a wildcard type itself
            assert(QoreTypeInfo::getWildcardType(t) == t);
            const QoreWildcardTypeInfo* wti = static_cast<const QoreWildcardTypeInfo*>(t);
            const QoreTypeInfo* bound = wti->getBound();
            if (wti->getKind() != QoreWildcardKind::Super) {
                part(bound, d + 1);
            } else if (bound && seen.insert(bound).second) {
                // given whole: nothing of it is in the specs, and its own hidden parts are read with it
                parts.emplace_back(bound, d + 1);
            }
        }
        return 0;
    }

    //! Adds the declarations of the targets of the reference types in \a ti, at any depth, to \a p, and returns -1
    //! if the walk of add() would stop at its depth limit in \a ti or in such a target (qore#6948)
    /** For qore_type_for_each_declaration(), which must not take a walk that was cut short for one that finds every
        declaration; the caller holds the type lock.  The type arguments of a hashdecl are not walked, as its members
        are not: \a f of that function gets the hashdecl and reads what it needs of it.
    */
    DLLLOCAL static int addCheckedTargets(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreTypeInfo* ti,
            int depth, int targets) {
        if (!ti) {
            return 0;
        }
        if (depth > QORE_TYPE_WALK_MAX_DEPTH) {
            return -1;
        }
        const QoreTypeInfo* target = QoreTypeInfo::getReferenceTarget(ti);
        if (target) {
            // a reference of a reference of ...: bounded like the walk
            if (targets > QORE_TYPE_WALK_MAX_DEPTH || addCheckedTargets(p, target, 0, targets + 1)) {
                return -1;
            }
            add(p, target, 0);
        }
        // also what the specs of a wildcard or union type do not lead to
        std::vector<std::pair<const QoreTypeInfo*, int>> parts;
        if (addHiddenParts(parts, ti, target, depth)) {
            return -1;
        }
        for (const auto& i : parts) {
            if (addCheckedTargets(p, i.first, i.second, targets)) {
                return -1;
            }
            add(p, i.first, 0);
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    if (addCheckedTargets(p, arg, depth + 1, targets)) {
                        return -1;
                    }
                }
            } else if (spec.getHashDecl() || spec.getClass() || spec.getEnum()) {
                continue;
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                if (addCheckedTargets(p, wti->getBound(), depth + 1, targets)) {
                    return -1;
                }
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                if (addCheckedTargets(p, elem, depth + 1, targets)) {
                    return -1;
                }
            }
        }
        if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            if (addCheckedTargets(p, cti->getReturnType(), depth + 1, targets)) {
                return -1;
            }
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                if (addCheckedTargets(p, param, depth + 1, targets)) {
                    return -1;
                }
            }
        }
        return 0;
    }

    //! References the mortal declarations that \a ti and the types in it name, also through the target of a reference
    //! type; the caller holds the type lock (qore#7540)
    /** A mortal declaration is one that the declaration lifetime system decides (QoreTypeOwner::isTypeOwnerSystem() is
        false): the builtin declarations of a static namespace or of a module are not referenced.
    */
    DLLLOCAL static void addMortal(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreTypeInfo* ti,
            int depth) {
        if (!ti || depth > QORE_TYPE_WALK_MAX_DEPTH) {
            return;
        }
        if (QoreTypeInfo::isMortal(ti)) {
            // also below the root: the type arguments of a hashdecl are not in a base set of its own type
            addBaseSet(p, ti);
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const TypedHashDecl* hd = spec.getHashDecl()) {
                const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
                if (!hp->type_owner.isTypeOwnerSystem()) {
                    get(p).addHashDecl(hd);
                }
                // the type arguments of an instance of a generic hashdecl, which an immortal instance made before
                // they became mortal does not keep
                for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                    addMortal(p, arg, depth + 1);
                }
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                addMortalClass(p, pti->getBaseClass());
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    addMortal(p, arg, depth + 1);
                }
            } else if (const QoreClass* qc = spec.getClass()) {
                addMortalClass(p, qc);
            } else if (const QoreEnumDecl* ed = spec.getEnum()) {
                if (!qore_enum_decl_private::get(*ed)->type_owner.isTypeOwnerSystem()) {
                    get(p).addEnum(ed);
                }
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                addMortal(p, wti->getBound(), depth + 1);
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                addMortal(p, elem, depth + 1);
            }
        }
        if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            addMortal(p, cti->getReturnType(), depth + 1);
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                addMortal(p, param, depth + 1);
            }
        }
        if (const QoreTypeInfo* target = QoreTypeInfo::getReferenceTarget(ti)) {
            if (target != ti) {
                addMortal(p, target, depth + 1);
            }
        }
    }

    //! Appends the own types of the declarations that \a ti names that are not mortal, as addMortal() walks it; the
    //! caller holds the type lock (qore#7608)
    DLLLOCAL static void getUnmarked(type_vec_t& out, const QoreTypeInfo* ti, int depth) {
        if (!ti || depth > QORE_TYPE_WALK_MAX_DEPTH) {
            return;
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const TypedHashDecl* hd = spec.getHashDecl()) {
                const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
                if (hp->type_owner.isTypeOwnerSystem()) {
                    out.push_back(hp->getTypeInfo(false));
                }
                for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                    getUnmarked(out, arg, depth + 1);
                }
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                getUnmarkedClass(out, pti->getBaseClass());
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    getUnmarked(out, arg, depth + 1);
                }
            } else if (const QoreClass* qc = spec.getClass()) {
                getUnmarkedClass(out, qc);
            } else if (const QoreEnumDecl* ed = spec.getEnum()) {
                const qore_enum_decl_private* ep = qore_enum_decl_private::get(*ed);
                if (ep->type_owner.isTypeOwnerSystem()) {
                    out.push_back(ep->getTypeInfo(false));
                }
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                getUnmarked(out, wti->getBound(), depth + 1);
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                getUnmarked(out, elem, depth + 1);
            }
        }
        if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            getUnmarked(out, cti->getReturnType(), depth + 1);
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                getUnmarked(out, param, depth + 1);
            }
        }
        if (const QoreTypeInfo* target = QoreTypeInfo::getReferenceTarget(ti)) {
            if (target != ti) {
                getUnmarked(out, target, depth + 1);
            }
        }
    }

    //! References the given declarations, which are distinct; the caller holds the type lock (qore#7607)
    DLLLOCAL void addDistinct(const std::vector<const QoreClass*>& n_classes,
            const std::vector<const TypedHashDecl*>& n_hashdecls, const std::vector<const QoreEnumDecl*>& n_enums) {
        // reserved first, so that nothing can throw once the references are taken
        classes.reserve(classes.size() + n_classes.size());
        hashdecls.reserve(hashdecls.size() + n_hashdecls.size());
        enums.reserve(enums.size() + n_enums.size());
        for (const QoreClass* qc : n_classes) {
            QoreClass* c = const_cast<QoreClass*>(qc);
            classes.push_back(c);
            qore_class_private::refClass(*c);
        }
        for (const TypedHashDecl* hd : n_hashdecls) {
            hashdecls.push_back(hd);
            hd->ref();
        }
        for (const QoreEnumDecl* ed : n_enums) {
            enums.push_back(ed);
            qore_enum_decl_private::get(*ed)->ref();
        }
    }

    DLLLOCAL ~qore_type_decl_refs_private() {
        for (QoreClass* c : classes) {
            qore_class_private::derefClass(*c, false, false, false);
        }
        for (const TypedHashDecl* hd : hashdecls) {
            hd->deref();
        }
        for (const QoreEnumDecl* ed : enums) {
            const_cast<qore_enum_decl_private*>(qore_enum_decl_private::get(*ed))->deref();
        }
    }

private:
    //! The walk of add() (\a Probe false) and probe() (\a Probe true: no reference is taken, no mark is read or set)
    template <bool Probe>
    DLLLOCAL static bool walk(std::unique_ptr<qore_type_decl_refs_private>* p, const QoreTypeInfo* ti, int depth) {
        if (!ti || depth > QORE_TYPE_WALK_MAX_DEPTH) {
            return false;
        }
        if (!Probe && ti->namesNoDeclarations()) {
#ifdef DEBUG
            // a wrong mark would drop references that the type needs: a debug build checks every mark it relies on
            assert(!probe(ti));
#endif
            return false;
        }
        bool found = false;
        if (!depth && QoreTypeInfo::isMortal(ti)) {
            // never marked, also if the specs lead to no declaration
            found = true;
            if (!Probe) {
                addBaseSet(*p, ti);
            }
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const TypedHashDecl* hd = spec.getHashDecl()) {
                if (!Probe) {
                    get(*p).addHashDecl(hd);
                }
                found = true;
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                if (!Probe) {
                    get(*p).addClass(pti->getBaseClass());
                }
                found = true;
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    walk<Probe>(p, arg, depth + 1);
                }
            } else if (const QoreClass* qc = spec.getClass()) {
                if (!Probe) {
                    get(*p).addClass(qc);
                }
                found = true;
            } else if (const QoreEnumDecl* ed = spec.getEnum()) {
                if (!Probe) {
                    get(*p).addEnum(ed);
                }
                found = true;
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                found |= walk<Probe>(p, wti->getBound(), depth + 1);
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                found |= walk<Probe>(p, elem, depth + 1);
            } else if (const QoreTypeInfo* target = spec.getComplexReference()) {
                found |= walk<Probe>(p, target, depth + 1);
            }
        }
        if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            found |= walk<Probe>(p, cti->getReturnType(), depth + 1);
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                found |= walk<Probe>(p, param, depth + 1);
            }
        }
        // the walk of a type that finds no declaration never finds one (an orphaned pointer is repointed to a
        // tombstone of the same kind only), so later references of it need neither the type lock nor this walk; only
        // the root of the walk is marked, also when the walk stopped at the depth limit (a later walk from the root
        // stops at the same types, so it finds none, as before): a type nested in it is walked with less depth left,
        // so its walk can have been cut short where a later walk from it would not be
        if (!Probe && !found && !depth) {
            ti->setNamesNoDeclarations();
        }
        return found;
    }

    DLLLOCAL static qore_type_decl_refs_private& get(std::unique_ptr<qore_type_decl_refs_private>& p) {
        if (!p) {
            p.reset(new qore_type_decl_refs_private);
        }
        return *p;
    }

    DLLLOCAL void addHashDecl(const TypedHashDecl* hd) {
        if (std::find(hashdecls.begin(), hashdecls.end(), hd) == hashdecls.end()) {
            hashdecls.push_back(hd);
            hd->ref();
        }
    }

    DLLLOCAL void addClass(const QoreClass* qc) {
        if (!qc) {
            return;
        }
        QoreClass* c = const_cast<QoreClass*>(qc);
        if (std::find(classes.begin(), classes.end(), c) == classes.end()) {
            // as an object holds its class (see QoreObject)
            classes.push_back(c);
            qore_class_private::refClass(*c);
        }
    }

    DLLLOCAL void addEnum(const QoreEnumDecl* ed) {
        if (std::find(enums.begin(), enums.end(), ed) == enums.end()) {
            enums.push_back(ed);
            qore_enum_decl_private::get(*ed)->ref();
        }
    }

    //! References every declaration of the base set of a mortal type; the caller holds the type lock
    /** The specs of a type do not lead to all that it is built on: those of "? super X" are the specs of any type, and
        those of "? extends X" and of a union are copies, without the signature of a code type.  The base set has every
        mortal declaration that the type is built on, at any depth, and those that the type names itself, but not one
        that is not mortal and is nested more deeply: only the specs can lead to that one.  A mortal type is freed only
        when one of its bases has no reference left but that of its retirement (type_owner_derived_group_ready()), so a
        holder that references all of them keeps the type as well.
        The declaration is taken from the owner, as the type of a pending class can name the class that it was bound to.
    */
    DLLLOCAL static void addBaseSet(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreTypeInfo* ti) {
        for (const QoreTypeOwner* o : *ti->getBaseOwners()) {
            if (auto c = dynamic_cast<const QoreTypeOwnerOf<qore_class_private>*>(o)) {
                get(p).addClass(c->getOwner()->cls);
            } else if (auto h = dynamic_cast<const QoreTypeOwnerOf<typed_hash_decl_private>*>(o)) {
                get(p).addHashDecl(h->getOwner()->getHashDecl());
            } else {
                auto e = dynamic_cast<const QoreTypeOwnerOf<qore_enum_decl_private>*>(o);
                assert(e);
                get(p).addEnum(e->getOwner()->getEnumDecl());
            }
        }
    }

    //! Appends the type of a class for getUnmarked() if it is not mortal
    DLLLOCAL static void getUnmarkedClass(type_vec_t& out, const QoreClass* qc) {
        if (qc && qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner.isTypeOwnerSystem()) {
            out.push_back(qc->getTypeInfo());
        }
    }

    //! References a class for addMortal() if it is mortal
    DLLLOCAL static void addMortalClass(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreClass* qc) {
        if (isMortalClass(qc)) {
            get(p).addClass(qc);
        }
    }

    DLLLOCAL static bool isMortalClass(const QoreClass* qc) {
        return qc && !qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner.isTypeOwnerSystem();
    }

    DLLLOCAL static bool isMortalHashDecl(const TypedHashDecl* hd) {
        return hd && !typed_hash_decl_private::get(*hd)->type_owner.isTypeOwnerSystem();
    }

public:
    //! Calls \a f for each root in \a roots and for each type that they are built on, at any depth, until \a f
    //! returns true
    /** The declarations are not entered.  Each part is visited once across all roots, however often it occurs, so the
        walk ends for every type; it only reads the types and makes none.  A small stack buffer avoids heap allocations
        for small type graphs, spilling all visited and pending types to a hash set and vector if it fills.

        @return true if \a f returned true
    */
    template <typename F>
    DLLLOCAL static bool forEachPart(const QoreTypeInfo* const* roots, size_t root_count, F f) {
        constexpr size_t SMALL_CAP = 16;
        const QoreTypeInfo* small_visited[SMALL_CAP];
        size_t visited_count = 0;
        const QoreTypeInfo* small_pending[SMALL_CAP];
        size_t pending_count = 0;
        std::optional<std::unordered_set<const QoreTypeInfo*>> seen;
        type_vec_t heap_pending;

        auto enqueue = [&](const QoreTypeInfo* part) {
            if (!part) {
                return;
            }
            if (!seen.has_value()) {
                for (size_t i = 0; i < visited_count; ++i) {
                    if (small_visited[i] == part) {
                        return;
                    }
                }
                if (visited_count < SMALL_CAP) {
                    small_visited[visited_count++] = part;
                    small_pending[pending_count++] = part;
                    return;
                }
                // the small buffer remembers every type visited so far; move all of them to the set before spilling
                seen.emplace();
                seen->reserve(SMALL_CAP * 2);
                for (size_t i = 0; i < visited_count; ++i) {
                    seen->insert(small_visited[i]);
                }
                heap_pending.assign(small_pending, small_pending + pending_count);
                pending_count = 0;
            }
            if (seen->insert(part).second) {
                heap_pending.push_back(part);
            }
        };

        for (size_t i = 0; i < root_count; ++i) {
            enqueue(roots[i]);
        }

        while (true) {
            const QoreTypeInfo* cur;
            if (!seen.has_value()) {
                if (!pending_count) {
                    return false;
                }
                cur = small_pending[--pending_count];
            } else {
                if (heap_pending.empty()) {
                    return false;
                }
                cur = heap_pending.back();
                heap_pending.pop_back();
            }
            if (f(cur)) {
                return true;
            }
            getParts(cur, enqueue);
        }
    }

    //! Calls \a f for \a ti and for each type that it is built on, at any depth, until \a f returns true
    template <typename F>
    DLLLOCAL static bool forEachPart(const QoreTypeInfo* ti, F f) {
        if (!ti) {
            return false;
        }
        return forEachPart(&ti, 1, f);
    }

    //! References the mortal declarations that \a ti names itself, not those of its parts; the caller holds the type
    //! lock
    DLLLOCAL static void addOwnMortal(std::unique_ptr<qore_type_decl_refs_private>& p, const QoreTypeInfo* ti) {
        // at its depth limit, the walk does not enter the parts of the type
        addMortal(p, ti, QORE_TYPE_WALK_MAX_DEPTH);
        // the declaration of a type parameter, which gives its bound
        if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti)) {
            addMortalClass(p, tpi->getOwnerClass());
            const TypedHashDecl* hd = tpi->getOwnerHashDecl();
            if (isMortalHashDecl(hd)) {
                get(p).addHashDecl(hd);
            }
        }
    }

    //! Returns true if \a ti is a mortal derived type or names a mortal declaration itself; takes no reference
    DLLLOCAL static bool isOrNamesMortal(const QoreTypeInfo* ti) {
        if (QoreTypeInfo::isMortal(ti)) {
            return true;
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const TypedHashDecl* hd = spec.getHashDecl()) {
                if (isMortalHashDecl(hd)) {
                    return true;
                }
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                if (isMortalClass(pti->getBaseClass())) {
                    return true;
                }
            } else if (const QoreClass* qc = spec.getClass()) {
                if (isMortalClass(qc)) {
                    return true;
                }
            } else if (const QoreEnumDecl* ed = spec.getEnum()) {
                if (!qore_enum_decl_private::get(*ed)->type_owner.isTypeOwnerSystem()) {
                    return true;
                }
            }
        }
        return false;
    }

private:
    //! Calls \a add for each type that \a ti is directly built on
    template <typename A>
    DLLLOCAL static void getParts(const QoreTypeInfo* ti, A add) {
        // getUnionType() gives no union if the first member takes any value (ex: union<any, code<X()>>)
        if (ti->isUnion()) {
            for (const QoreTypeInfo* member : static_cast<const QoreUnionTypeInfo*>(ti)->getMemberTypes()) {
                add(member);
            }
        }
        if (const QoreWildcardTypeInfo* wti = QoreTypeInfo::getWildcardType(ti)) {
            add(wti->getBound());
        }
        if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            add(cti->getReturnType());
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                add(param);
            }
        }
        for (const QoreReturnSpec& rs : ti->return_vec) {
            const QoreTypeSpec& spec = rs.spec;
            if (const TypedHashDecl* hd = spec.getHashDecl()) {
                for (const QoreTypeInfo* arg : typed_hash_decl_private::get(*hd)->getTypeArgs()) {
                    add(arg);
                }
            } else if (const QoreParameterizedClassTypeInfo* pti = spec.getParameterizedClassTypeInfo()) {
                for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
                    add(arg);
                }
            } else if (const QoreWildcardTypeInfo* wti = spec.getWildcardTypeInfo()) {
                add(wti->getBound());
            } else if (const QoreTypeInfo* elem = spec.getElementType()) {
                add(elem);
            } else if (const QoreTypeInfo* target = spec.getComplexReference()) {
                add(target);
            }
        }
    }
};

//! Returns true if \a ti is null or marked as naming no declaration (QoreTypeInfo::namesNoDeclarations())
/** A debug build checks the mark with a walk of the type under the type lock, so that a wrong mark fails a debug run
    (issue #6126)
*/
static bool qore_type_names_no_declarations(const QoreTypeInfo* ti) {
    if (!ti) {
        return true;
    }
    if (!ti->namesNoDeclarations()) {
        return false;
    }
#ifdef DEBUG
    AutoLocker al(ctl);
    assert(!qore_type_decl_refs_private::probe(ti));
#endif
    return true;
}

QoreExternalTypeDeclRefs::QoreExternalTypeDeclRefs(const QoreTypeInfo* ti) {
    // a type known to name no declaration (ex: *int) has nothing to reference, so neither the lock nor the walk of
    // the type is needed (issue #6126)
    if (qore_type_names_no_declarations(ti)) {
        return;
    }
    // nothing is allocated for a type without declarations, such as a builtin type
    std::unique_ptr<qore_type_decl_refs_private> p;
    // these references are taken under the type lock: a declaration reached through a type can be a member of a group
    // of declarations of a deleted Program, whose collection and sweeps read the references of its members under the
    // lock (issue #5790)
    AutoLocker al(ctl);
    qore_type_decl_refs_private::add(p, ti, 0);
    priv = p.release();
}

QoreExternalTypeDeclRefs::~QoreExternalTypeDeclRefs() {
    delete priv;
}

int qore_type_for_each_declaration(const QoreTypeInfo* ti,
        const std::function<int(const QoreClass*, const TypedHashDecl*)>& f) {
    if (!ti) {
        return 0;
    }
    // the declarations are referenced under the type lock, as for QoreExternalTypeDeclRefs, and \a f is called with
    // the references held and without the lock (qore#6948); a type nested more deeply than the walk goes is refused,
    // as the walk would miss the declarations below its limit; each target of a reference is walked with a limit of
    // its own
    std::unique_ptr<qore_type_decl_refs_private> p;
    {
        AutoLocker al(ctl);
        if (qore_type_decl_refs_private::addCheckedTargets(p, ti, 0, 0)) {
            return -1;
        }
        qore_type_decl_refs_private::add(p, ti, 0);
    }
    if (!p) {
        return 0;
    }
    for (const TypedHashDecl* hd : p->hashdecls) {
        if (f(nullptr, hd)) {
            return -1;
        }
    }
    for (const QoreClass* qc : p->classes) {
        if (f(qc, nullptr)) {
            return -1;
        }
    }
    return 0;
}

QoreTypeDeclRefs::~QoreTypeDeclRefs() {
    delete priv;
}

void QoreTypeDeclRefs::clear() {
    qore_type_decl_refs_private* p = priv;
    priv = nullptr;
    delete p;
}

std::atomic<qore_type_decl_refs_private*> qore_deferred_type_decl_refs{nullptr};

void QoreTypeDeclRefs::defer() noexcept {
    if (!priv) {
        return;
    }
    // the list is only added to here and only taken as a whole, so it needs no lock
    qore_type_decl_refs_private* head = qore_deferred_type_decl_refs.load(std::memory_order_relaxed);
    do {
        priv->next_deferred = head;
    } while (!qore_deferred_type_decl_refs.compare_exchange_weak(head, priv, std::memory_order_release,
        std::memory_order_relaxed));
    priv = nullptr;
}

void qore_release_deferred_type_decl_refs() {
    qore_type_decl_refs_private* p = qore_deferred_type_decl_refs.exchange(nullptr, std::memory_order_acquire);
    while (p) {
        qore_type_decl_refs_private* next = p->next_deferred;
        delete p;
        p = next;
    }
}

void QoreTypeDeclRefs::add(const type_vec_t& types) {
    // the type arguments of generic code are mostly types that name no declaration (ex: int): then neither the lock
    // nor a walk of the types is needed (issue #6126)
    bool names = false;
    for (const QoreTypeInfo* ti : types) {
        if (!qore_type_names_no_declarations(ti)) {
            names = true;
            break;
        }
    }
    if (!names) {
        return;
    }
    std::unique_ptr<qore_type_decl_refs_private> p(priv);
    priv = nullptr;
    {
        // under the type lock, as for QoreExternalTypeDeclRefs
        AutoLocker al(ctl);
        for (const QoreTypeInfo* ti : types) {
            qore_type_decl_refs_private::add(p, ti, 0);
        }
    }
    priv = p.release();
}

void QoreTypeDeclRefs::addMortal(const QoreTypeInfo* ti) {
    if (!ti) {
        return;
    }
    std::unique_ptr<qore_type_decl_refs_private> p(priv);
    priv = nullptr;
    try {
        // under the type lock, as for add()
        AutoLocker al(ctl);
        qore_type_decl_refs_private::addMortal(p, ti, 0);
    } catch (...) {
        // the references already taken are kept: the variant still reads the declarations that they keep
        priv = p.release();
        throw;
    }
    priv = p.release();
}

void QoreTypeDeclRefs::addMortalParts(const QoreTypeInfo* ti) {
    if (!ti) {
        return;
    }
    addMortalParts(&ti, 1);
}

void QoreTypeDeclRefs::addMortalParts(const QoreTypeInfo* const* types, size_t count) {
    if (!count) {
        return;
    }
    std::unique_ptr<qore_type_decl_refs_private> p(priv);
    priv = nullptr;
    try {
        // under the type lock, as for add()
        AutoLocker al(ctl);
        qore_type_decl_refs_private::forEachPart(types, count, [&p] (const QoreTypeInfo* part) {
            qore_type_decl_refs_private::addOwnMortal(p, part);
            return false;
        });
    } catch (...) {
        // the references already taken are kept until the object is destroyed, as they are not released under the lock
        priv = p.release();
        throw;
    }
    priv = p.release();
}

bool QoreTypeDeclRefs::namesMortal(const QoreTypeInfo* ti) {
    return qore_type_decl_refs_private::forEachPart(ti, [] (const QoreTypeInfo* part) {
        return qore_type_decl_refs_private::isOrNamesMortal(part);
    });
}

void QoreTypeDeclRefs::getUnmarkedDeclTypes(const QoreTypeInfo* ti, type_vec_t& types) {
    if (!ti) {
        return;
    }
    // under the type lock, as addMortal() walks the type
    AutoLocker al(ctl);
    qore_type_decl_refs_private::getUnmarked(types, ti, 0);
}

bool QoreTypeDeclRefs::getMortalDeclName(const QoreTypeInfo* ti, std::string& name) {
    if (!ti) {
        return false;
    }
    // the references are released when the walk is done
    QoreTypeDeclRefs refs;
    refs.addMortal(ti);
    if (refs.empty()) {
        return false;
    }
    if (!refs.priv->classes.empty()) {
        name = refs.priv->classes[0]->getName();
    } else if (!refs.priv->hashdecls.empty()) {
        name = refs.priv->hashdecls[0]->getName();
    } else {
        assert(!refs.priv->enums.empty());
        name = refs.priv->enums[0]->getName();
    }
    return true;
}

void QoreTypeDeclRefs::addMortalDecls(const std::vector<const QoreClass*>& classes,
        const std::vector<const TypedHashDecl*>& hashdecls, const std::vector<const QoreEnumDecl*>& enums) {
    assert(!priv);
    if (classes.empty() && hashdecls.empty() && enums.empty()) {
        return;
    }
#ifdef DEBUG
    for (const QoreClass* qc : classes) {
        assert(!qore_class_private::get(*const_cast<QoreClass*>(qc))->type_owner.isTypeOwnerSystem());
    }
    for (const TypedHashDecl* hd : hashdecls) {
        assert(!typed_hash_decl_private::get(*hd)->type_owner.isTypeOwnerSystem());
    }
    for (const QoreEnumDecl* ed : enums) {
        assert(!qore_enum_decl_private::get(*ed)->type_owner.isTypeOwnerSystem());
    }
#endif
    std::unique_ptr<qore_type_decl_refs_private> p(new qore_type_decl_refs_private);
    {
        // under the type lock, as for add()
        AutoLocker al(ctl);
        p->addDistinct(classes, hashdecls, enums);
    }
    priv = p.release();
}

void QoreTypeDeclRefs::getDecls(std::vector<const QoreClass*>& classes,
        std::vector<const TypedHashDecl*>& hashdecls, std::vector<const QoreEnumDecl*>& enums) const {
    if (!priv) {
        return;
    }
    classes.insert(classes.end(), priv->classes.begin(), priv->classes.end());
    hashdecls.insert(hashdecls.end(), priv->hashdecls.begin(), priv->hashdecls.end());
    enums.insert(enums.end(), priv->enums.begin(), priv->enums.end());
}

void QoreTypeDeclRefs::add(const QoreTypeInfo* ti) {
    if (qore_type_names_no_declarations(ti)) {
        return;
    }
    std::unique_ptr<qore_type_decl_refs_private> p(priv);
    priv = nullptr;
    {
        AutoLocker al(ctl);
        qore_type_decl_refs_private::add(p, ti, 0);
    }
    priv = p.release();
}

const QoreTypeInfo* qore_substitute_type_params_if_needed(const QoreTypeInfo* ti) {
    return qore_type_contains_type_parameter(ti)
        ? qore_substitute_type_params(ti, qore_get_current_receiver_type_info())
        : ti;
}

const TypedHashDecl* qore_substitute_hashdecl_type_params(const TypedHashDecl* hd) {
    assert(hd);
    const QoreTypeInfo* ti = qore_substitute_type_params_if_needed(hd->getTypeInfo());
    const TypedHashDecl* rv = QoreTypeInfo::getUniqueReturnHashDecl(ti);
    // see TypedHashDecl::getTypeInfo()
    return QoreTypeInfo::isRefused(ti) ? nullptr : (rv ? rv : hd);
}

bool qore_resolve_explicit_type_param_instantiation(const QoreTypeParamInstantiation& inst,
        QoreTypeParamInstantiation& resolved) {
    bool changed = false;
    for (const QoreTypeInfo* type_arg : inst.type_args) {
        if (qore_type_contains_type_parameter(type_arg)) {
            changed = true;
            break;
        }
    }
    if (!changed) {
        return false;
    }
    resolved.owner = inst.owner;
    resolved.type_args.clear();
    resolved.type_args.reserve(inst.type_args.size());
    for (const QoreTypeInfo* type_arg : inst.type_args) {
        resolved.type_args.push_back(qore_substitute_type_params_if_needed(type_arg));
    }
    return true;
}

const QoreTypeInfo* qore_substitute_type_params_if_needed(const QoreTypeInfo* ti,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    return qore_type_contains_type_parameter(ti)
        ? qore_substitute_type_params(ti, receiver_type_info, type_param_inst)
        : ti;
}

static qore_type_result_e qore_wildcard_accepts(const QoreWildcardTypeInfo* target_wc,
        const QoreTypeInfo* source_arg, bool& may_not_match, bool& may_need_filter) {
    assert(target_wc);
    if (target_wc->getKind() == QoreWildcardKind::Unbounded) {
        may_not_match = true;
        return QTI_AMBIGUOUS;
    }

    const QoreTypeInfo* bound = target_wc->getBound();
    assert(bound);
    if (target_wc->getKind() == QoreWildcardKind::Extends) {
        qore_type_result_e max_result = QTI_NOT_EQUAL;
        qore_type_result_e rv = QoreTypeInfo::parseAccepts(bound, source_arg, may_not_match, may_need_filter,
            max_result);
        return rv == QTI_NOT_EQUAL ? rv : QTI_AMBIGUOUS;
    }

    qore_type_result_e max_result = QTI_NOT_EQUAL;
    qore_type_result_e rv = QoreTypeInfo::parseAccepts(source_arg, bound, may_not_match, may_need_filter,
        max_result);
    return rv == QTI_NOT_EQUAL ? rv : QTI_AMBIGUOUS;
}

qore_type_result_e qore_generic_type_arg_accepts(const QoreTypeInfo* target_arg,
        const QoreTypeInfo* source_arg, bool& may_not_match, bool& may_need_filter) {
    // the same type stands for all type arguments that are refused
    if (QoreTypeInfo::isRefused(target_arg)) {
        return QTI_NOT_EQUAL;
    }
    if (QoreTypeInfo::equal(target_arg, source_arg)) {
        return QTI_IDENT;
    }

    const QoreWildcardTypeInfo* target_wc = QoreTypeInfo::getWildcardType(target_arg);
    if (!target_wc) {
        // it is not known if a type argument that was refused is the same type
        qore_note_refused_type(source_arg);
        return QTI_NOT_EQUAL;
    }

    const QoreWildcardTypeInfo* source_wc = QoreTypeInfo::getWildcardType(source_arg);
    if (!source_wc) {
        qore_type_result_e rv = qore_wildcard_accepts(target_wc, source_arg, may_not_match, may_need_filter);
        if (rv == QTI_NOT_EQUAL) {
            // as above
            qore_note_refused_type(source_arg);
        }
        return rv;
    }

    if (target_wc->getKind() == QoreWildcardKind::Unbounded) {
        may_not_match = true;
        return QTI_AMBIGUOUS;
    }

    if (target_wc->getKind() == source_wc->getKind() && source_wc->getBound()) {
        return qore_wildcard_accepts(target_wc, source_wc->getBound(), may_not_match, may_need_filter);
    }

    return QTI_NOT_EQUAL;
}

qore_type_result_e qore_parameterized_class_accepts(const QoreParameterizedClassTypeInfo* target_pti,
        const QoreTypeInfo* source_type, bool& may_not_match, bool& may_need_filter) {
    assert(target_pti);
    const QoreParameterizedClassTypeInfo* source_pti = QoreTypeInfo::getParameterizedClassType(source_type);
    if (!source_pti) {
        return QTI_NOT_EQUAL;
    }

    const QoreTypeInfo* mapped_type = qore_class_private::get(*source_pti->getBaseClass())
        ->getParameterizedBaseTypeInfo(source_pti, target_pti->getBaseClass(), true);
    const QoreParameterizedClassTypeInfo* mapped_pti = QoreTypeInfo::getParameterizedClassType(mapped_type);
    if (!mapped_pti || mapped_pti->getArgCount() != target_pti->getArgCount()) {
        return QTI_NOT_EQUAL;
    }

    qore_type_result_e rv = QTI_IDENT;
    const type_vec_t& target_args = target_pti->getTypeArgs();
    const type_vec_t& source_args = mapped_pti->getTypeArgs();
    for (size_t i = 0, e = target_args.size(); i < e; ++i) {
        qore_type_result_e arg_rv = qore_generic_type_arg_accepts(target_args[i], source_args[i], may_not_match,
            may_need_filter);
        if (arg_rv == QTI_NOT_EQUAL) {
            return QTI_NOT_EQUAL;
        }
        if (arg_rv < rv) {
            rv = arg_rv;
        }
    }
    return rv;
}

static const TypedHashDecl* qore_get_hashdecl_base(const TypedHashDecl* hd) {
    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
    return hp->isParameterizedHashDecl() ? hp->getParameterizedBase() : hd;
}

static const TypedHashDecl* qore_get_hashdecl_mapped_to_base(const TypedHashDecl* source_hd,
        const TypedHashDecl* target_base) {
    const TypedHashDecl* current = source_hd;
    while (current) {
        const TypedHashDecl* current_base = qore_get_hashdecl_base(current);
        if (typed_hash_decl_private::get(*current_base)->equal(*typed_hash_decl_private::get(*target_base))) {
            return current;
        }
        current = typed_hash_decl_private::get(*current)->getParentHashDecl();
    }
    return nullptr;
}

qore_type_result_e qore_parameterized_hashdecl_accepts(const TypedHashDecl* target_hd,
        const TypedHashDecl* source_hd, bool& may_not_match, bool& may_need_filter) {
    assert(target_hd);
    assert(source_hd);

    const typed_hash_decl_private* target_hp = typed_hash_decl_private::get(*target_hd);
    const typed_hash_decl_private* source_hp = typed_hash_decl_private::get(*source_hd);
    if (source_hp->equal(*target_hp)) {
        return QTI_IDENT;
    }

    const TypedHashDecl* target_base = qore_get_hashdecl_base(target_hd);
    const TypedHashDecl* mapped_source = qore_get_hashdecl_mapped_to_base(source_hd, target_base);
    if (!mapped_source) {
        return QTI_NOT_EQUAL;
    }

    const typed_hash_decl_private* mapped_hp = typed_hash_decl_private::get(*mapped_source);
    if (!target_hp->isParameterizedHashDecl() || !mapped_hp->isParameterizedHashDecl()) {
        return source_hp->isDescendantOf(*target_hp) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
    }

    const type_vec_t& target_args = target_hp->getTypeArgs();
    const type_vec_t& source_args = mapped_hp->getTypeArgs();
    if (target_args.size() != source_args.size()) {
        return QTI_NOT_EQUAL;
    }

    qore_type_result_e rv = source_hd == mapped_source ? QTI_IDENT : QTI_AMBIGUOUS;
    for (size_t i = 0, e = target_args.size(); i < e; ++i) {
        qore_type_result_e arg_rv = qore_generic_type_arg_accepts(target_args[i], source_args[i], may_not_match,
            may_need_filter);
        if (arg_rv == QTI_NOT_EQUAL) {
            return QTI_NOT_EQUAL;
        }
        if (arg_rv < rv) {
            rv = arg_rv;
        }
    }
    return rv == QTI_IDENT && source_hd != mapped_source ? QTI_AMBIGUOUS : rv;
}

// Helper function to create a normalized key for union type caching
// Preserve declaration order so union resolution honors the first matching type.
static type_vec_t normalize_union_key(const type_vec_t& member_types) {
    type_vec_t key;
    key.reserve(member_types.size());
    std::unordered_set<const QoreTypeInfo*> seen;
    for (const QoreTypeInfo* ti : member_types) {
        ti = qore_limit_type_arg(ti);
        if (seen.insert(ti).second) {
            key.push_back(ti);
        }
    }
    return key;
}

// Helper function to build the union type name, or its path (with the paths of the members, qore#7331)
static QoreString build_union_name(const type_vec_t& member_types, bool or_nothing, bool path = false) {
    QoreString name;
    if (or_nothing) {
        name.concat('*');
    }
    name.concat("union<");
    for (size_t i = 0; i < member_types.size() && name.size() <= QORE_MAX_TYPE_NAME_LEN; ++i) {
        if (i > 0) {
            name.concat(", ");
        }
        name.concat(path ? QoreTypeInfo::getPath(member_types[i]) : QoreTypeInfo::getName(member_types[i]));
    }
    name.concat('>');
    qore_limit_type_name(name);
    return name;
}

//! makes a union type of the members given (see qore_get_union_type())
static QoreUnionTypeInfo* qore_make_union_type(const type_vec_t& key, bool or_nothing, bool has_nothing,
        const type_vec_t& value_types) {
    // Build accept and return vectors from all member types
    q_accept_vec_t accept_vec;
    q_return_vec_t return_vec;

    // a return type is exact only if the union returns no other value (qore#5857): with an exact member return
    // type, QoreTypeInfo::parseReturns() reports the union as returning only that type (QTI_IDENT), and code
    // specialized for it took a union<int, float> member value as an int; as with the builtin multi-type types (ex:
    // int|float), the member return types of a union with more than one value type are not exact; the same value
    // type returned by several members (ex: union<int, *int>) counts once
    std::vector<const QoreTypeSpec*> value_specs;
    for (const QoreTypeInfo* ti : key) {
        for (const auto& r : ti->return_vec) {
            if (r.spec.isRuntimeBaseType(NT_NOTHING)) {
                continue;
            }
            if (std::none_of(value_specs.begin(), value_specs.end(),
                    [&r](const QoreTypeSpec* s) { return *s == r.spec; })) {
                value_specs.push_back(&r.spec);
            }
        }
    }
    size_t value_returns = value_specs.size();
    for (const QoreTypeInfo* ti : key) {
        // Both date validators and soft conversions have an NT_DATE spec with a map. Keep the subtype on
        // the validator so a mismatched date can try the next member (qore#9739). Nested unions copy it.
        int subtype = QoreTypeInfo::getDateSubtype(ti);
        for (const auto& a : ti->getAcceptSpecs()) {
            accept_vec.push_back(a);
            if (subtype && a.spec.isRuntimeBaseType(NT_DATE)) {
                accept_vec.back().union_date_subtype = subtype;
            }
        }
        // Add return types from this member
        for (const auto& r : ti->return_vec) {
            if (value_returns > 1 && r.exact) {
                QoreReturnSpec inexact = r;
                inexact.exact = false;
                return_vec.push_back(inexact);
            } else {
                return_vec.push_back(r);
            }
        }
    }

    // If or_nothing and no member accepts NOTHING, add it
    if (or_nothing && !has_nothing) {
        accept_vec.push_back({NT_NOTHING, nullptr});
        accept_vec.push_back({NT_NULL, [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); }});
        return_vec.push_back({NT_NOTHING});
    }

    // Build the name; snapshot location generation BEFORE building path from members so a concurrent namespace
    // attachment between build_union_name() and QoreUnionTypeInfo construction forces a refresh on next getPath()
    // (qore#8847)
    // the name is built from the members without duplicates, as an AOT image writes and reads the type (qore#5858)
    uint64_t path_gen = qore_decl_location_generation.load(std::memory_order_acquire);
    QoreString name = build_union_name(key, or_nothing && !has_nothing);
    QoreString path = build_union_name(key, or_nothing && !has_nothing, true);

    // Create the union type
    std::unique_ptr<QoreUnionTypeInfo> ti(new QoreUnionTypeInfo(std::move(accept_vec), std::move(return_vec), name,
        path, key, or_nothing || has_nothing, path_gen));
    ti->initExactMembers(value_types);
    qore_check_type_limits(ti.get(), key);
    // the union copies the specs of its members: the copies of the specs of a pending class's types are bound with it
    // (qore#7703); the registration registers all of them or none
    qore_pending_class_track_copied_specs(ti.get());
    // the value types of the members can have more bases than the members (see qore_set_derived_type_base_owners());
    // linked last: a linked mortal type belongs to the scans that free it (issue #6419)
    try {
        qore_set_derived_type_base_owners(ti.get(), nullptr, nullptr, &key);
    } catch (...) {
        // qore_set_derived_type_base_owners() left nothing linked
        qore_unregister_unpublished_type(ti.get());
        throw;
    }
    return ti.release();
}

const QoreTypeInfo* qore_get_union_type(const type_vec_t& member_types, bool or_nothing) {
    // Handle edge cases
    if (member_types.empty()) {
        return autoTypeInfo;  // empty union accepts anything
    }

    // Normalize the key for consistent cache lookup
    type_vec_t key = normalize_union_key(member_types);

    // a union of one type, also after its duplicates are removed (ex: union<int, int>), is that type, as an AOT image
    // that writes the union without the duplicates reads it back (qore#5858)
    if (key.size() == 1) {
        const QoreTypeInfo* ti = key[0];
        if (or_nothing) {
            const QoreTypeInfo* orn = qore_get_or_nothing_type(ti);
            return orn ? orn : ti;
        }
        return ti;
    }

    // Check if any member already accepts NOTHING, if so, or_nothing is already covered
    bool has_nothing = false;
    for (const QoreTypeInfo* ti : key) {
        // A symbolic T might specialize to a type that accepts NOTHING. Only a definite NOTHING
        // alternative makes the outer * redundant; otherwise the two declarations need distinct cache entries.
        if (QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)
                && (!qore_type_contains_type_parameter(ti)
                    || std::any_of(ti->return_vec.begin(), ti->return_vec.end(),
                        [](const QoreReturnSpec& rt) { return rt.spec.isRuntimeBaseType(NT_NOTHING); }))) {
            has_nothing = true;
            break;
        }
    }

    // Use appropriate cache
    union_map_t& cache = (or_nothing && !has_nothing) ? union_on_map : union_map;

    // the value types of the members, which a value of the union is accepted as (qore#6407), are taken outside the
    // lock, as get_value_type() takes it to make a type, and only for a union that is not made yet (a generic call
    // looks the union up for each call); the union is then looked up again, as another thread can have made it
    type_vec_t value_types;
    while (true) {
        {
            AutoLocker al(ctl);
            union_map_t::iterator i = cache.find(key);
            if (i != cache.end()) {
                return qore_touch_derived(i->second);
            }
            if (!value_types.empty()) {
                // the keys and the cache entry are made first: nothing can fail once the union is made, as a linked
                // mortal union belongs to the scans that free it (issue #6419); qore_make_union_type() undoes its
                // registrations with the pending classes (qore#7703) if it fails
                noteDerivedTypeKeys(nullptr, key);
                union_map_t::iterator ci = cache.emplace(key, nullptr).first;
                try {
                    ci->second = qore_make_union_type(key, or_nothing, has_nothing, value_types);
                } catch (...) {
                    cache.erase(ci);
                    throw;
                }
                return ci->second;
            }
        }
        value_types.reserve(key.size());
        for (const QoreTypeInfo* ti : key) {
            // a union member (also an or-nothing union, whose value type is not a union) gives its exact members
            // Optional date subtypes have no entry in the or-nothing map. Keep their validator as well.
            value_types.push_back(ti->isUnion() || QoreTypeInfo::getDateSubtype(ti) ? ti : get_value_type(ti));
        }
#ifdef DEBUG
        qore_type_dbg_retirement_hold(QTRH_UNION_VALUE_TYPES);
#endif
    }
}

const QoreTypeInfo* qore_get_union_or_nothing_type(const type_vec_t& member_types) {
    return qore_get_union_type(member_types, true);
}

static void qore_trim_type_component(std::string& str);

// Helper function to parse a type string into a QoreParseTypeInfo with proper subtypes
QoreParseTypeInfo* qore_parse_type_string_to_pti(const char* type_str, bool nested) {
    // Trim whitespace
    while (*type_str && qore_isspace(*type_str)) ++type_str;
    if (!*type_str) return nullptr;

    // checked before the text is read
    if (QoreParseTypeInfo* rv = qore_check_type_text(type_str, nested)) {
        return rv;
    }

    std::string str(type_str);
    while (!str.empty() && qore_isspace(str.back())) str.pop_back();
    if (str.empty()) return nullptr;

    if (str == "?") {
        return new QoreParseTypeInfo(QoreWildcardKind::Unbounded);
    }

    const char* extends_kw = "? extends ";
    const char* super_kw = "? super ";
    if (!strncmp(str.c_str(), extends_kw, strlen(extends_kw))
            || !strncmp(str.c_str(), super_kw, strlen(super_kw))) {
        QoreWildcardKind kind = str[2] == 'e' ? QoreWildcardKind::Extends : QoreWildcardKind::Super;
        const char* bound_str = str.c_str() + (kind == QoreWildcardKind::Extends
            ? strlen(extends_kw) : strlen(super_kw));
        while (*bound_str && qore_isspace(*bound_str)) {
            ++bound_str;
        }
        QoreParseTypeInfo* bound = qore_parse_type_string_to_pti(bound_str, true);
        return new QoreParseTypeInfo(kind, bound ? bound : new QoreParseTypeInfo(strdup("auto")));
    }

    // Check for or-nothing prefix
    bool or_nothing = false;
    if (str[0] == '*') {
        or_nothing = true;
        str.erase(0, 1);
    }

    // Check if this is a complex type (has angle brackets)
    size_t angle_pos = str.find('<');
    if (angle_pos == std::string::npos) {
        // Simple type
        return new QoreParseTypeInfo(strdup(str.c_str()), or_nothing);
    }

    // Check if this is a callable signature like "ReturnType(Params...)" where Params
    // may themselves contain '<' (e.g. "nothing(hash<auto>)"). If '(' occurs before the
    // first '<', the whole string is a callable signature, not a complex type — keep it
    // as a single opaque name so the outer code<> handler can re-parse it.
    size_t paren_pos = str.find('(');
    if (paren_pos != std::string::npos && paren_pos < angle_pos) {
        return new QoreParseTypeInfo(strdup(str.c_str()), or_nothing);
    }

    // Complex type - find matching '>'
    int depth = 1;
    size_t close_pos = angle_pos + 1;
    while (close_pos < str.size() && depth > 0) {
        if (str[close_pos] == '<') ++depth;
        else if (str[close_pos] == '>') --depth;
        ++close_pos;
    }
    if (depth != 0) {
        // Unbalanced brackets - return as-is
        return new QoreParseTypeInfo(strdup(str.c_str()), or_nothing);
    }
    --close_pos;  // Point to the closing '>'

    // a complex type followed by a parameter list is the callable signature of a nested code<> type whose return type
    // is complex (ex: "hash<auto>()" in "code<hash<auto>()>"): it is kept as a single opaque name, as above, so that
    // the outer code<> handler parses the return type and the parameters; parsing it as the complex type would drop
    // the parameter list (#6022)
    {
        size_t next = close_pos + 1;
        while (next < str.size() && qore_isspace(str[next])) {
            ++next;
        }
        if (next < str.size() && str[next] == '(') {
            return new QoreParseTypeInfo(strdup(str.c_str()), or_nothing);
        }
    }

    // Extract base type and subtype content
    std::string base_type = str.substr(0, angle_pos);
    std::string subtype_content = str.substr(angle_pos + 1, close_pos - angle_pos - 1);

    // Parse subtypes (split on commas, respecting nested brackets and the parameter lists of callable signatures,
    // ex: the commas in "code<int(string, bool)>")
    parse_type_vec_t subtypes;
    std::string current;
    int angle_depth = 0;
    int paren_depth = 0;
    for (size_t i = 0; i <= subtype_content.size(); ++i) {
        char c = i < subtype_content.size() ? subtype_content[i] : '\0';
        if (c == '<') {
            ++angle_depth;
            current += c;
        } else if (c == '>') {
            --angle_depth;
            current += c;
        } else if (c == '(') {
            ++paren_depth;
            current += c;
        } else if (c == ')') {
            --paren_depth;
            current += c;
        } else if ((c == ',' && angle_depth == 0 && paren_depth == 0) || c == '\0') {
            // the last subtype is kept also if its brackets are unbalanced, so that its resolution reports it
            // Trim whitespace
            qore_trim_type_component(current);
            if (!current.empty()) {
                // Recursively parse this subtype
                QoreParseTypeInfo* sub_pti = qore_parse_type_string_to_pti(current.c_str(), true);
                if (sub_pti) {
                    subtypes.push_back(sub_pti);
                }
            }
            current.clear();
        } else {
            current += c;
        }
    }

    return new QoreParseTypeInfo(strdup(base_type.c_str()), or_nothing, std::move(subtypes));
}

// Returns any trailing text after a complete type in a code<> signature type string (ex: a parameter name)
/** Parameter names are not supported in code<> callable signatures; the signature declares types only (see
    design/named-arguments.md: carrying names in the callable type is deferred v2 work, and the syntax space
    must not be consumed accidentally).  Complex-type parsing stops at the '>' matching the first '<', so
    without this check a trailing name after a complex type (ex: "hash<auto> query") would be silently
    discarded, while the same name after a simple type (ex: "int x") fails with a confusing "reference to
    undefined type 'int x'" error.  Detecting the trailing text makes both cases fail consistently.

    @param str the trimmed type string to check
    @param trailing set to the trailing text if any is found

    @return true if trailing text was found, meaning that the type string is invalid
*/
static bool code_sig_type_trailing_text(const std::string& str, std::string& trailing) {
    const char* ws = " \t\n\r\f\v";
    // wildcard type arguments ("? extends X", "? super X") legitimately contain whitespace
    if (str.empty() || str[0] == '?') {
        return false;
    }
    size_t end;
    size_t angle_pos = str.find('<');
    if (angle_pos == std::string::npos) {
        // simple type: the type name ends at the first whitespace character
        end = str.find_first_of(ws);
        if (end == std::string::npos) {
            return false;
        }
    } else {
        // complex type: the type ends at the '>' matching the first '<'
        int depth = 0;
        end = std::string::npos;
        for (size_t i = angle_pos, e = str.size(); i < e; ++i) {
            if (str[i] == '<') {
                ++depth;
            } else if (str[i] == '>' && !--depth) {
                end = i + 1;
                break;
            }
        }
        if (end == std::string::npos) {
            // unbalanced angle brackets; reported elsewhere
            return false;
        }
    }
    size_t tpos = str.find_first_not_of(ws, end);
    if (tpos == std::string::npos) {
        return false;
    }
    trailing = str.substr(tpos);
    return true;
}

// Helper function to parse a type string and resolve it (for use in code<> signature parsing)
// This handles complex types like "hash<string, int>" and "list<string>"
static const QoreTypeInfo* parse_and_resolve_type_string(const char* type_str, const QoreProgramLocation* loc, int& err) {
    // Trim whitespace
    while (*type_str && qore_isspace(*type_str)) ++type_str;
    if (!*type_str) return nullptr;

    std::string str(type_str);
    while (!str.empty() && qore_isspace(str.back())) str.pop_back();
    if (str.empty()) return nullptr;

    // reject parameter names and any other trailing text after the type
    {
        std::string trailing;
        if (code_sig_type_trailing_text(str, trailing)) {
            parseException(*loc, "PARSE-TYPE-ERROR", "invalid type '%s' in a 'code<...>' callable signature; " \
                "unexpected text '%s' after the type; callable signatures declare types only, parameter " \
                "names are not supported (ex: 'code<hash<auto>(hash<auto>)>')", str.c_str(), trailing.c_str());
            err = -1;
            return nullptr;
        }
    }

    // Check for or-nothing prefix
    bool or_nothing = false;
    const char* check_str = str.c_str();
    if (str[0] == '*') {
        or_nothing = true;
        check_str++;
    }

    // Check for "nothing" type
    if (!strcmp(check_str, "nothing")) {
        return nothingTypeInfo;
    }

    // Check for "auto" type
    if (!strcmp(check_str, "auto")) {
        return autoTypeInfo;
    }

    // Check if this is a simple type (no angle brackets)
    if (!strchr(str.c_str(), '<')) {
        // Simple type - try to resolve as builtin first
        const QoreTypeInfo* rv = or_nothing
            ? getBuiltinUserOrNothingTypeInfo(check_str)
            : getBuiltinUserTypeInfo(check_str);
        if (rv) return rv;
    }

    // Parse the type string into a QoreParseTypeInfo with proper structure
    QoreParseTypeInfo* pti = qore_parse_type_string_to_pti(type_str);
    // it is still set if an exception leaves the resolution
    ON_BLOCK_EXIT([&pti] { delete pti; });
    return QoreParseTypeInfo::resolveAndDelete(pti, loc, err);
}

// trims leading and trailing whitespace
static void qore_trim_type_component(std::string& str) {
    while (!str.empty() && qore_isspace(str.back())) {
        str.pop_back();
    }
    size_t i = 0;
    while (i < str.size() && qore_isspace(str[i])) {
        ++i;
    }
    str.erase(0, i);
}

//! Splits the callable signature "ReturnType(ParamTypes...)" of a code<> type (#6022)
/** The parameter list is the first one outside angle brackets, as the return type can be a callable type with a
    parameter list of its own (ex: "code<*hash<auto>()>()"), and ends at its matching parenthesis, after which only
    whitespace is allowed; the parameters are split at the commas outside angle brackets and parentheses, so that a
    nested callable's parameters stay with it; a "..." at the end of the last parameter (alone or after its type) makes
    the callable variadic, so that the "..." of a nested callable does not.  Empty parameters are skipped.

    @param sig the signature
    @param return_type the return type string (trimmed; empty if none)
    @param params the parameter type strings (trimmed)
    @param varargs set to true if the callable is variadic
    @param error the error message if the signature is malformed

    @return true if the signature is well formed, false (with @a error set) if not
*/
static bool qore_split_code_signature(const char* sig, std::string& return_type, std::vector<std::string>& params,
        bool& varargs, std::string& error) {
    params.clear();
    varargs = false;

    const char* open = nullptr;
    int angle_depth = 0;
    for (const char* p = sig; *p; ++p) {
        if (*p == '<') {
            ++angle_depth;
        } else if (*p == '>') {
            --angle_depth;
        } else if (*p == '(' && !angle_depth) {
            open = p;
            break;
        }
    }
    if (!open) {
        error = "expected format 'ReturnType(ParamTypes...)' with parentheses";
        return false;
    }

    // the matching closing parenthesis
    const char* close = nullptr;
    int paren_depth = 0;
    angle_depth = 0;
    for (const char* p = open; *p; ++p) {
        if (*p == '<') {
            ++angle_depth;
        } else if (*p == '>') {
            --angle_depth;
        } else if (*p == '(') {
            ++paren_depth;
        } else if (*p == ')' && !--paren_depth) {
            close = p;
            break;
        }
    }
    if (!close) {
        error = "missing closing parenthesis";
        return false;
    }
    if (angle_depth) {
        error = "unbalanced angle brackets in the parameter list";
        return false;
    }
    for (const char* p = close + 1; *p; ++p) {
        if (!qore_isspace(*p)) {
            error = std::string("unexpected text '") + p + "' after the parameter list";
            return false;
        }
    }

    return_type.assign(sig, open - sig);
    qore_trim_type_component(return_type);

    std::string current;
    angle_depth = 0;
    paren_depth = 0;
    for (const char* p = open + 1; p <= close; ++p) {
        char c = (p == close) ? '\0' : *p;
        if (c == '<') {
            ++angle_depth;
        } else if (c == '>') {
            --angle_depth;
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')') {
            --paren_depth;
        }
        if (angle_depth < 0 || paren_depth < 0) {
            error = "unbalanced angle brackets or parentheses in the parameter list";
            return false;
        }
        if ((c == ',' || !c) && !angle_depth && !paren_depth) {
            qore_trim_type_component(current);
            if (!current.empty()) {
                params.push_back(current);
            }
            current.clear();
        } else {
            current += c;
        }
    }

    // a "..." at the end of the last parameter makes the callable variadic
    if (!params.empty()) {
        std::string& last = params.back();
        if (last.size() >= 3 && !last.compare(last.size() - 3, 3, "...")) {
            varargs = true;
            last.erase(last.size() - 3);
            qore_trim_type_component(last);
            if (last.empty()) {
                params.pop_back();
            }
        }
    }
    return true;
}

// Helper function to build the typed callable type name
static QoreString build_complex_code_name(const QoreTypeInfo* returnType, const type_vec_t& paramTypes,
        bool varargs, bool or_nothing) {
    QoreString name;
    if (or_nothing) {
        name.concat('*');
    }
    name.concat("code<");
    // Return type
    if (returnType) {
        name.concat(QoreTypeInfo::getName(returnType));
    } else {
        name.concat("nothing");
    }
    name.concat('(');
    // Parameter types
    for (size_t i = 0; i < paramTypes.size() && name.size() <= QORE_MAX_TYPE_NAME_LEN; ++i) {
        if (i > 0) {
            name.concat(", ");
        }
        name.concat(QoreTypeInfo::getName(paramTypes[i]));
    }
    if (varargs) {
        if (!paramTypes.empty()) {
            name.concat(", ");
        }
        name.concat("...");
    }
    name.concat(")>");
    qore_limit_type_name(name);
    return name;
}

// Helper function to build the path name for typed callable
static QoreString build_complex_code_path(const QoreTypeInfo* returnType, const type_vec_t& paramTypes,
        bool varargs, bool or_nothing) {
    QoreString name;
    if (or_nothing) {
        name.concat('*');
    }
    name.concat("code<");
    // Return type
    if (returnType) {
        name.concat(QoreTypeInfo::getPath(returnType));
    } else {
        name.concat("nothing");
    }
    name.concat('(');
    // Parameter types
    for (size_t i = 0; i < paramTypes.size() && name.size() <= QORE_MAX_TYPE_NAME_LEN; ++i) {
        if (i > 0) {
            name.concat(", ");
        }
        name.concat(QoreTypeInfo::getPath(paramTypes[i]));
    }
    if (varargs) {
        if (!paramTypes.empty()) {
            name.concat(", ");
        }
        name.concat("...");
    }
    name.concat(")>");
    qore_limit_type_name(name);
    return name;
}

// raises a RUNTIME-TYPE-ERROR if the closure or call reference \a n does not have a signature that the typed
// callable type \a ti accepts (qore#6660)
static void qore_complex_code_check_callable(const QoreComplexCodeTypeInfo* ti, QoreValue& n, ExceptionSink* xsink) {
    if (xsink && !ti->acceptsCallable(n)) {
        const QoreTypeInfo* vti = n.getTypeInfo();
        xsink->raiseException("RUNTIME-TYPE-ERROR", "type '%s' expects a callable with a compatible signature, but "
            "got type '%s'", QoreTypeInfo::getName(ti), QoreTypeInfo::getName(vti));
    }
}

// Helper to build accept_vec for typed callable; the specs check the signature of the callable with their map, so
// that the types of other values do not pay for the check (qore#6660)
static q_accept_vec_t build_complex_code_accept_vec(const QoreComplexCodeTypeInfo* ti, bool or_nothing) {
    q_accept_vec_t avec;
    avec.push_back({NT_RUNTIME_CLOSURE, [ti] (QoreValue& n, ExceptionSink* xsink) {
        qore_complex_code_check_callable(ti, n, xsink);
    }});
    avec.push_back({NT_FUNCREF, [ti] (QoreValue& n, ExceptionSink* xsink) {
        qore_complex_code_check_callable(ti, n, xsink);
    }});
    if (or_nothing) {
        avec.push_back({NT_NOTHING, nullptr});
        avec.push_back({NT_NULL, [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); }});
    }
    return avec;
}

// Helper to build return_vec for typed callable
static q_return_vec_t build_complex_code_return_vec(bool or_nothing) {
    q_return_vec_t rvec;
    rvec.push_back({NT_RUNTIME_CLOSURE});
    rvec.push_back({NT_FUNCREF});
    if (or_nothing) {
        rvec.push_back({NT_NOTHING});
    }
    return rvec;
}

//! returns the return type of a typed callable signature, or nullptr for a callable that returns nothing, whose
//! return type is nullptr in a declared type and the nothing type in the type of a closure (qore#6660)
static const QoreTypeInfo* qore_code_return_type(const QoreTypeInfo* ret) {
    return ret == nothingTypeInfo ? nullptr : ret;
}

QoreComplexCodeTypeInfo::QoreComplexCodeTypeInfo(const QoreTypeInfo* ret_type, type_vec_t&& param_types,
        bool varargs_arg, bool or_nothing_arg)
        : QoreTypeInfo(build_complex_code_accept_vec(this, or_nothing_arg),
            build_complex_code_return_vec(or_nothing_arg),
            build_complex_code_name(ret_type, param_types, varargs_arg, or_nothing_arg)),
          returnType(ret_type), paramTypes(qore_orphanable_vec(param_types)),
          varargs(varargs_arg), orNothing(or_nothing_arg) {
    complex_code = true;
    // Set path name
    pname = build_complex_code_path(ret_type, param_types, varargs, orNothing);
}

bool QoreComplexCodeTypeInfo::acceptsCallable(const QoreValue& n) const {
    qore_type_t t = n.getType();
    if (t != NT_RUNTIME_CLOSURE && t != NT_FUNCREF) {
        return true;
    }
    // a closure is always a resolved call reference
    const ResolvedCallReferenceNode* cr = t == NT_RUNTIME_CLOSURE
        ? static_cast<const ResolvedCallReferenceNode*>(n.getInternalNode())
        : dynamic_cast<const ResolvedCallReferenceNode*>(n.getInternalNode());
    const QoreFunction* f = cr ? cr->getFunction() : nullptr;
    if (!f) {
        return true;
    }
    // A closure has one signature. Its captured type arguments apply both to exact matches and to the
    // variance check, which also needs the original signature for default arguments (qore#10190).
    if (t == NT_RUNTIME_CLOSURE) {
        const auto* cb = static_cast<const QoreClosureBase*>(cr);
        if (cb->getTypeContext()) {
            const QoreComplexCodeTypeInfo* bound = QoreTypeInfo::getComplexCodeType(cb->getCallTypeInfo());
            return bound && (bound == this || isSignatureCompatible(f->getUniqueSignature(), bound));
        }
    }
    // a call reference to a function with more than one variant calls the variant that its arguments select: it is
    // accepted if a call can select a variant with a compatible signature; the variants of a method include those that
    // it inherits, and have the type arguments of the object (qore#10210)
    const auto* cri = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(cr);
    return f->callAcceptsCodeType(this, cri ? cri->getCallClassContext() : nullptr,
        cri ? cri->getCallReceiverTypeInfo() : nullptr, cri ? cri->getExplicitTypeParamInstantiation() : nullptr);
}

const QoreTypeInfo* AbstractFunctionSignature::getRuntimeCodeTypeInfo() const {
    uintptr_t v = runtime_code_type_cache.load(std::memory_order_acquire);
    if (v) {
        return reinterpret_cast<const QoreTypeInfo*>(v & ~static_cast<uintptr_t>(1));
    }
    const QoreTypeInfo* ti = qore_get_complex_code_type_from_signature(this);
    // a reference is taken before the type is published; the loser of a race releases its own (issue #6419)
    bool counted = QoreTypeInfo::isMortal(ti);
    if (counted) {
        ti->refDerived();
    }
    uintptr_t nv = reinterpret_cast<uintptr_t>(ti) | (counted ? 1 : 0);
    uintptr_t expected = 0;
    if (!runtime_code_type_cache.compare_exchange_strong(expected, nv, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        if (counted) {
            qore_deref_derived_type(ti);
        }
        return reinterpret_cast<const QoreTypeInfo*>(expected & ~static_cast<uintptr_t>(1));
    }
    return ti;
}

AbstractFunctionSignature::~AbstractFunctionSignature() {
    // delete all default argument expressions
    for (arg_vec_t::iterator i = defaultArgList.begin(), e = defaultArgList.end(); i != e; ++i) {
        (*i).discard(nullptr);
    }
    uintptr_t v = runtime_code_type_cache.load(std::memory_order_acquire);
    if (v & 1) {
        qore_deref_derived_type(reinterpret_cast<const QoreTypeInfo*>(v & ~static_cast<uintptr_t>(1)));
    }
}

bool QoreTypeInfo::complexCodeAcceptsCallable(const QoreValue& n) const {
    return !complex_code || static_cast<const QoreComplexCodeTypeInfo*>(this)->acceptsCallable(n);
}

bool QoreTypeInfo::codeAcceptsTypedCallablesUnchecked(const QoreTypeInfo* target, const QoreTypeInfo* source) {
    if ((target != codeTypeInfo && target != codeOrNothingTypeInfo) || !source || !source->complex_code) {
        return false;
    }
    return target == codeOrNothingTypeInfo || !static_cast<const QoreComplexCodeTypeInfo*>(source)->isOrNothing();
}

bool QoreTypeInfo::complexCodeTypesEqual(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    assert(a->complex_code || b->complex_code);
    if (!a->complex_code || !b->complex_code) {
        return false;
    }
    const QoreComplexCodeTypeInfo* ca = static_cast<const QoreComplexCodeTypeInfo*>(a);
    const QoreComplexCodeTypeInfo* cb = static_cast<const QoreComplexCodeTypeInfo*>(b);
    if (ca->hasVarArgs() != cb->hasVarArgs() || ca->isOrNothing() != cb->isOrNothing()
            || !equal(qore_code_return_type(ca->getReturnType()), qore_code_return_type(cb->getReturnType()))) {
        return false;
    }
    const type_vec_t& pa = ca->getParamTypes();
    const type_vec_t& pb = cb->getParamTypes();
    if (pa.size() != pb.size()) {
        return false;
    }
    for (size_t i = 0, e = pa.size(); i < e; ++i) {
        if (!equal(pa[i], pb[i])) {
            return false;
        }
    }
    return true;
}

//! returns true if the typed callable type \a first is a superset of the type \a second, of which at least one is
//! a typed callable type (qore#6660)
/** A typed callable type is a superset only of the typed callable types with the same signature (and of their
    non-NOTHING types, for an or-nothing type): a type does not record which parameters of a callable have default
    arguments, so the variance check of checkComplexCodeCompatibility() cannot tell whether every value of another
    signature is accepted, and a superset decides that values are kept unchecked and is the common type of folded
    values; the type \c code (and \c *code) is a superset of every typed callable type, which its specs give
*/
static __attribute__((noinline)) bool qore_complex_code_super_set_of(const QoreTypeInfo* first,
        const QoreTypeInfo* second) {
    if (!first->isComplexCode() || !second->isComplexCode()) {
        return false;
    }
    const QoreComplexCodeTypeInfo* cf = static_cast<const QoreComplexCodeTypeInfo*>(first);
    const QoreComplexCodeTypeInfo* cs = static_cast<const QoreComplexCodeTypeInfo*>(second);
    if (!cf->isOrNothing() && cs->isOrNothing()) {
        return false;
    }
    if (cf->isOrNothing() != cs->isOrNothing()) {
        // compare the signatures of *code<sig> and code<sig>
        return QoreTypeInfo::equal(qore_get_complex_code_type(cf->getReturnType(), cf->getParamTypes(),
            cf->hasVarArgs(), false), second);
    }
    return QoreTypeInfo::complexCodeTypesEqual(first, second);
}

bool QoreComplexCodeTypeInfo::isSignatureCompatible(const AbstractFunctionSignature* sig,
        const QoreComplexCodeTypeInfo* bound, bool extra_args) const {
    if (!sig) {
        return false;
    }

    // Check return type compatibility (covariant)
    // The callable's return type must be assignable to our return type
    const QoreTypeInfo* sigReturnType = bound ? bound->getReturnType() : sig->getReturnTypeInfo();
    if (qore_code_return_type(returnType)) {
        // We expect a specific return type - check if the callable's return type is compatible
        // Covariant: the callable can return a more specific type
        if (!QoreTypeInfo::parseAccepts(returnType, sigReturnType)) {
            return false;
        }
    }
    // If returnType is nullptr (nothing), any return type is accepted

    // If we accept varargs, any parameter count is OK
    if (varargs) {
        return true;
    }

    // Check parameter count
    unsigned sigNumParams = sig->numParams();
    size_t ourParamCount = paramTypes.size();

    // Compute minimum required params for the signature (params without defaults); a parameter that takes NOTHING
    // (*int) need not be given either
    unsigned sigMinParams = 0;
    for (unsigned i = 0; i < sigNumParams; ++i) {
        if (!sig->hasDefaultArg(i)) {
            const QoreTypeInfo* pt = bound ? bound->getParamTypes()[i] : sig->getParamTypeInfo(i);
            if (QoreTypeInfo::hasType(pt) && !QoreTypeInfo::parseAcceptsReturns(pt, NT_NOTHING)) {
                sigMinParams = i + 1;
            }
        }
    }

    // The callable must be able to accept our parameter count
    // - We need at least sigMinParams
    // - We can have at most sigNumParams unless the callable has varargs
    if (ourParamCount < sigMinParams) {
        return false;
    }
    if (ourParamCount > sigNumParams && !extra_args && !sig->hasVarargs()) {
        return false;
    }

    // Check each parameter type (contravariant)
    // Our param types must be assignable to the callable's param types
    for (size_t i = 0; i < ourParamCount && i < sigNumParams; ++i) {
        const QoreTypeInfo* sigParamType = bound ? bound->getParamTypes()[i] : sig->getParamTypeInfo(i);
        const QoreTypeInfo* ourParamType = paramTypes[i];

        if (ourParamType) {
            // We specify a param type - check contravariance
            // The callable's param type must accept our param type
            if (!QoreTypeInfo::parseAccepts(sigParamType, ourParamType)) {
                return false;
            }
        }
        // If ourParamType is nullptr, any param type is accepted
    }

    return true;
}

const QoreTypeInfo* qore_get_complex_code_type(const QoreTypeInfo* return_type,
        const type_vec_t& param_types, bool varargs, bool or_nothing) {
    // Create cache key
    ComplexCodeCacheKey key{qore_limit_type_arg(return_type), param_types, varargs, or_nothing};
    for (const QoreTypeInfo*& param : key.paramTypes) {
        param = qore_limit_type_arg(param);
    }

    AutoLocker al(ctl);

    complex_code_map_t::iterator i = complex_code_map.find(key);
    if (i != complex_code_map.end()) {
        return qore_touch_derived(i->second);
    }

    // Create copy of param_types for the constructor
    type_vec_t params_copy(key.paramTypes);

    // Create the typed callable type
    std::unique_ptr<QoreComplexCodeTypeInfo> new_ti(new QoreComplexCodeTypeInfo(key.returnType,
        std::move(params_copy), varargs, or_nothing));
    qore_check_type_limits(new_ti.get(), key.paramTypes, key.returnType);
    qore_set_derived_type_base_owners(new_ti.get(), nullptr, key.returnType, &key.paramTypes);
    QoreComplexCodeTypeInfo* ti = new_ti.release();
    noteDerivedTypeKeys(key.returnType, key.paramTypes);
    complex_code_map[key] = ti;
    return ti;
}

const QoreTypeInfo* qore_get_complex_code_or_nothing_type(const QoreTypeInfo* return_type,
        const type_vec_t& param_types, bool varargs) {
    return qore_get_complex_code_type(return_type, param_types, varargs, true);
}

static const QoreTypeInfo* get_substituted_or_nothing_arg(const QoreTypeInfo* arg) {
    if (const QoreTypeParameterTypeInfo* arg_tpi = qore_get_type_parameter_type_info(arg)) {
        if (arg_tpi->isOrNothing()) {
            return arg;
        }
        if (const QoreClass* oc = arg_tpi->getOwnerClass()) {
            return qore_get_type_parameter_type(oc, arg_tpi->getIndex(), arg_tpi->getParameterName().c_str(), true);
        }
        if (const TypedHashDecl* oh = arg_tpi->getOwnerHashDecl()) {
            return oh->getTypeParameterType(arg_tpi->getIndex(), arg_tpi->getParameterName().c_str(), true);
        }
        if (const UserSignature* os = arg_tpi->getOwnerSignature()) {
            return os->getTypeParameterType(arg_tpi->getIndex(), true);
        }
        return arg;
    }
    // A reference can match NOTHING through its target, but *T makes the reference itself optional
    // (qore#10004). An already optional reference has a second return spec and falls through.
    if (const QoreTypeInfo* target = QoreTypeInfo::getUniqueReturnComplexReference(arg)) {
        return qore_get_complex_reference_or_nothing_type(target);
    }
    return get_or_nothing_type_check(arg);
}

static const QoreTypeInfo* get_substituted_type_param_arg(const QoreTypeParameterTypeInfo* tpi,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    // the declaration of the type parameter was destroyed: no receiver or instantiation can be of it (issue #6419)
    if (tpi->isOrphaned()) {
        return nullptr;
    }
    if (const UserSignature* owner_signature = tpi->getOwnerSignature()) {
        if (!type_param_inst || type_param_inst->owner != owner_signature
                || tpi->getIndex() >= type_param_inst->type_args.size()) {
            return nullptr;
        }

        const QoreTypeInfo* arg = type_param_inst->type_args[tpi->getIndex()];
        return tpi->isOrNothing() ? get_substituted_or_nothing_arg(arg) : arg;
    }

    if (const TypedHashDecl* owner_hashdecl = tpi->getOwnerHashDecl()) {
        const TypedHashDecl* receiver_hashdecl = QoreTypeInfo::getTypedHash(receiver_type_info);
        if (!receiver_hashdecl) {
            return nullptr;
        }

        const typed_hash_decl_private* receiver_hp = typed_hash_decl_private::get(*receiver_hashdecl);
        const TypedHashDecl* base_hashdecl = receiver_hp->getParameterizedBase();
        if (!base_hashdecl || !base_hashdecl->equal(owner_hashdecl)) {
            return nullptr;
        }

        const std::vector<const QoreTypeInfo*>& args = receiver_hp->getTypeArgs();
        if (tpi->getIndex() >= args.size()) {
            return nullptr;
        }

        const QoreTypeInfo* arg = args[tpi->getIndex()];
        return tpi->isOrNothing() ? get_substituted_or_nothing_arg(arg) : arg;
    }

    const QoreParameterizedClassTypeInfo* receiver_pti = QoreTypeInfo::getParameterizedClassType(receiver_type_info);
    if (!receiver_pti) {
        const QoreClass* receiver_class = QoreTypeInfo::getUniqueReturnClass(receiver_type_info);
        if (receiver_class) {
            const QoreTypeInfo* owner_type = qore_class_private::get(*receiver_class)
                ->getConcreteParameterizedBaseTypeInfo(tpi->getOwnerClass());
            const QoreParameterizedClassTypeInfo* owner_pti = QoreTypeInfo::getParameterizedClassType(owner_type);
            if (owner_pti && tpi->getIndex() < owner_pti->getArgCount()) {
                const QoreTypeInfo* arg = owner_pti->getTypeArgs()[tpi->getIndex()];
                return tpi->isOrNothing() ? get_substituted_or_nothing_arg(arg) : arg;
            }
        }
        const qore_class_private* owner = qore_class_private::get(*tpi->getOwnerClass());
        if (receiver_class && owner->rawConstructionDefaultsToAuto()
                && qore_class_private::runtimeCheckCompatibleClass(*tpi->getOwnerClass(), *receiver_class)
                    != QTI_NOT_EQUAL) {
            return tpi->isOrNothing() ? get_or_nothing_type_check(autoTypeInfo) : autoTypeInfo;
        }
        return nullptr;
    }

    const QoreTypeInfo* owner_type = qore_class_private::get(*receiver_pti->getBaseClass())
        ->getParameterizedBaseTypeInfo(receiver_pti, tpi->getOwnerClass());
    const QoreParameterizedClassTypeInfo* owner_pti = QoreTypeInfo::getParameterizedClassType(owner_type);
    if (!owner_pti || tpi->getIndex() >= owner_pti->getArgCount()) {
        return nullptr;
    }

    const QoreTypeInfo* arg = owner_pti->getTypeArgs()[tpi->getIndex()];
    return tpi->isOrNothing() ? get_substituted_or_nothing_arg(arg) : arg;
}

const QoreTypeInfo* qore_get_object_receiver_type_info(const QoreObject* self) {
    if (!self) {
        return nullptr;
    }
    const QoreTypeInfo* ti = self->getInstantiatedTypeInfo();
    return ti ? ti : self->getClass()->getTypeInfo();
}

const QoreParameterizedClassTypeInfo* qore_get_object_base_type(const QoreObject* self, const QoreClass* base) {
    assert(self);
    assert(base);
    const QoreTypeInfo* ti;
    if (const QoreParameterizedClassTypeInfo* self_type
            = QoreTypeInfo::getParameterizedClassType(self->getInstantiatedTypeInfo())) {
        const QoreClass* cls = self_type->getBaseClass();
        if (cls == base) {
            return self_type;
        }
        ti = qore_class_private::get(*cls)->getParameterizedBaseTypeInfo(self_type, base);
    } else {
        const QoreClass* cls = self->getClass();
        if (cls == base) {
            return nullptr;
        }
        ti = qore_class_private::get(*cls)->getConcreteParameterizedBaseTypeInfo(base);
    }
    // type arguments that are not known (unbound type parameters of the code that created the object) are no arguments
    return qore_type_contains_type_parameter(ti) ? nullptr : QoreTypeInfo::getParameterizedClassType(ti);
}

const QoreTypeInfo* qore_get_object_base_type_arg(const QoreObject* self, const QoreClass* base) {
    const QoreParameterizedClassTypeInfo* base_type = qore_get_object_base_type(self, base);
    return base_type && base_type->getArgCount() ? base_type->getTypeArgs()[0] : autoTypeInfo;
}

const QoreTypeInfo* qore_get_current_receiver_type_info() {
    const QoreTypeInfo* ti = runtime_get_receiver_type_info();
    return ti ? ti : qore_get_object_receiver_type_info(runtime_get_stack_object());
}

const QoreTypeInfo* qore_substitute_type_params(const QoreTypeInfo* ti, const QoreTypeInfo* receiver_type_info) {
    return qore_substitute_type_params(ti, receiver_type_info, runtime_get_type_param_instantiation());
}

static const QoreTypeInfo* qore_substitute_type_params_intern(const QoreTypeInfo* ti,
        const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_inst) {
    if (!ti || (!receiver_type_info && (!type_param_inst || type_param_inst->empty()))) {
        return ti;
    }

    // Return specs describe values after filtering. Substitute the declared union members so their
    // conversions, signatures and priority survive specialization.
    if (const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(ti)) {
        type_vec_t members = uti->getMemberTypes();
        bool changed = false;
        bool nullable = uti->isOrNothing();
        for (const QoreTypeInfo*& member : members) {
            // A bare T can accept and return NOTHING before binding. Preserve that property
            // when specializing, regardless of T's position among the declared alternatives.
            if (!nullable && member->isTypeParameter()) {
                nullable = QoreTypeInfo::parseAcceptsReturns(member, NT_NOTHING);
            }
            const QoreTypeInfo* subst = qore_substitute_type_params_intern(member, receiver_type_info, type_param_inst);
            if (subst != member) {
                member = subst;
                changed = true;
            }
        }
        return changed ? qore_get_union_type(members, nullable) : ti;
    }

    if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti)) {
        const QoreTypeInfo* subst = get_substituted_type_param_arg(tpi, receiver_type_info, type_param_inst);
        return subst ? subst : ti;
    }

    // An extends wildcard exposes its bound's return specs. Specialize the bound before interpreting those
    // specs as the declaration itself, so a parameterized bound keeps its wildcard variance.
    if (const auto* wildcard = QoreTypeInfo::getWildcardType(ti); wildcard == ti) {
        const QoreTypeInfo* bound = wildcard->getBound();
        const QoreTypeInfo* subst = qore_substitute_type_params_intern(bound, receiver_type_info, type_param_inst);
        return subst == bound ? ti : qore_get_wildcard_type_intern(wildcard->getKind(), subst);
    }

    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        type_vec_t args;
        args.reserve(pti->getArgCount());
        bool changed = false;
        for (const QoreTypeInfo* arg : pti->getTypeArgs()) {
            const QoreTypeInfo* subst = qore_substitute_type_params_intern(arg, receiver_type_info,
                type_param_inst);
            args.push_back(subst);
            if (subst != arg) {
                changed = true;
            }
        }
        // The class spec is the mandatory value type even for *C<T>. Read nullability from the full declaration.
        return changed ? qore_get_parameterized_class_type(pti->getBaseClass(), args,
            is_nullable_parameterized_class(ti)) : ti;
    }

    if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(ti)) {
        const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
        if (hp->isParameterizedHashDecl()) {
            type_vec_t args;
            args.reserve(hp->getTypeArgs().size());
            bool changed = false;
            for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                const QoreTypeInfo* subst = qore_substitute_type_params_intern(arg, receiver_type_info,
                    type_param_inst);
                args.push_back(subst);
                if (subst != arg) {
                    changed = true;
                }
            }
            if (changed) {
                const typed_hash_decl_private* base = typed_hash_decl_private::get(*hp->getParameterizedBase());
                return base->getParameterizedTypeInfo(args, QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING));
            }
        }
    }

    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
        const QoreTypeInfo* ret = qore_substitute_type_params_intern(cti->getReturnType(), receiver_type_info,
            type_param_inst);
        type_vec_t params;
        params.reserve(cti->getParamTypes().size());
        bool changed = ret != cti->getReturnType();
        for (const QoreTypeInfo* param : cti->getParamTypes()) {
            const QoreTypeInfo* subst = qore_substitute_type_params_intern(param, receiver_type_info, type_param_inst);
            params.push_back(subst);
            if (subst != param) {
                changed = true;
            }
        }
        return changed ? qore_get_complex_code_type(ret, params, cti->hasVarArgs(), cti->isOrNothing()) : ti;
    }

    // a container of a type parameter, also an or-nothing one (qore#5849)
    const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexHashOrNothing(ti);
    if (subtype) {
        const QoreTypeInfo* subst = qore_substitute_type_params_intern(subtype, receiver_type_info, type_param_inst);
        if (subst != subtype) {
            return QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)
                ? qore_get_complex_hash_or_nothing_type(subst)
                : qore_get_complex_hash_type(subst);
        }
    }

    subtype = QoreTypeInfo::getReturnComplexListOrNothing(ti);
    if (subtype) {
        const QoreTypeInfo* subst = qore_substitute_type_params_intern(subtype, receiver_type_info, type_param_inst);
        if (subst != subtype) {
            // a softlist is told by its spec, not by comparing its name (issue #6126)
            bool is_soft = QoreTypeInfo::getReturnComplexSoftListOrNothing(ti) != nullptr;
            if (QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)) {
                return is_soft ? qore_get_complex_softlist_or_nothing_type(subst)
                    : qore_get_complex_list_or_nothing_type(subst);
            }
            return is_soft ? qore_get_complex_softlist_type(subst) : qore_get_complex_list_type(subst);
        }
    }

    subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(ti);
    if (subtype) {
        const QoreTypeInfo* subst = qore_substitute_type_params_intern(subtype, receiver_type_info, type_param_inst);
        if (subst != subtype) {
            return QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING)
                ? qore_get_complex_reference_or_nothing_type(subst)
                : qore_get_complex_reference_type(subst);
        }
    }

    return ti;
}

const QoreTypeInfo* qore_substitute_type_params(const QoreTypeInfo* ti, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_inst) {
    const QoreTypeInfo* rv = qore_substitute_type_params_intern(ti, receiver_type_info, type_param_inst);
    if (QoreTypeInfo::isRefused(rv)) [[unlikely]] {
        qore_count_type_refusal(qore_is_type_refused_for_stack(rv));
    }
    return rv;
}

const QoreTypeInfo* qore_get_complex_code_type_from_signature(const AbstractFunctionSignature* sig,
        bool or_nothing) {
    if (!sig) {
        return or_nothing ? codeOrNothingTypeInfo : codeTypeInfo;
    }

    // Extract return type
    const QoreTypeInfo* return_type = sig->getReturnTypeInfo();

    // Extract parameter types
    type_vec_t param_types;
    unsigned num_params = sig->numParams();
    for (unsigned i = 0; i < num_params; ++i) {
        param_types.push_back(sig->getParamTypeInfo(i));
    }

    // Check for varargs
    bool varargs = sig->hasVarargs();

    return qore_get_complex_code_type(return_type, param_types, varargs, or_nothing);
}

const QoreComplexCodeTypeInfo* QoreTypeInfo::getComplexCodeType(const QoreTypeInfo* ti) {
    if (!ti || !hasType(ti)) {
        return nullptr;
    }
    return ti->isComplexCode() ? static_cast<const QoreComplexCodeTypeInfo*>(ti) : nullptr;
}

bool QoreTypeInfo::unionAcceptsExactlyImpl(const QoreValue& n) const {
    // only a union sets the mask
    return static_cast<const QoreUnionTypeInfo*>(this)->hasExactMember(n);
}

//! returns true if a member type keeps a value of the scalar base type \a t as it is (qore#6407)
/** The plain type (ex: int), a soft type of the base type (ex: softint) and a type of the base type that converts
    other values (ex: timeout) accept a value of the base type without converting it; a date type with a subtype does
    not keep a date of the other subtype
*/
static bool qore_union_member_keeps_scalar(const QoreTypeInfo* vt, qore_type_t t) {
    switch (t) {
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_STRING:
        case NT_BOOLEAN:
        case NT_BINARY:
            break;
        case NT_DATE:
            if (QoreTypeInfo::getDateSubtype(vt)) {
                return false;
            }
            break;
        default:
            return false;
    }
    for (const QoreAcceptSpec& a : vt->getAcceptSpecs()) {
        if (!a.map && a.spec.isRuntimeBaseType(t)) {
            return true;
        }
    }
    return false;
}

//! returns true if \a spec is the plain type of a base type other than a container or NOTHING, or a class: the value
//! types of a union member that keep a value of their base type, or an object of the class or of a subclass, as it is
//! (qore#7782); \a t is set to the base type
static bool qore_union_member_plain_spec_type(const QoreTypeSpec& spec, qore_type_t& t) {
    q_typespec_t ts = spec.getTypeSpec();
    if (ts != QTS_TYPE && ts != QTS_CLASS) {
        return false;
    }
    t = spec.getType();
    return t >= 0 && t < 64 && t != NT_NOTHING && t != NT_LIST && t != NT_HASH;
}

//! returns true if the value type \a spec of a union member keeps the value \a n, of the base type \a vt, which is not
//! a list or a hash, as it is: a plain type of its base type, or a class of which it is an object (qore#7782)
static bool qore_union_member_spec_keeps_plain_value(const QoreTypeSpec& spec, const QoreValue& n, qore_type_t vt) {
    qore_type_t t;
    if (!qore_union_member_plain_spec_type(spec, t) || t != vt) {
        return false;
    }
    return spec.getTypeSpec() == QTS_TYPE
        || (vt == NT_OBJECT && n.get<const QoreObject>()->validInstanceOf(*spec.getClass()));
}

void QoreUnionTypeInfo::initExactMembers(const type_vec_t& value_types) {
    for (const QoreTypeInfo* vt : value_types) {
        if (!hasType(vt) || vt == autoTypeInfo || vt == autoNoNarrowTypeInfo || vt == anyTypeInfo) {
            continue;
        }
        // a member that is a union (ex: a typedef of a union) gives its own exact members, so that the result does
        // not depend on where the nested union is in the union
        if (const QoreUnionTypeInfo* nested = dynamic_cast<const QoreUnionTypeInfo*>(vt)) {
            exact_members.insert(exact_members.end(), nested->exact_members.begin(), nested->exact_members.end());
            union_exact_mask |= nested->union_exact_mask;
            union_scalar_mask |= nested->union_scalar_mask;
            continue;
        }
        if (vt->return_vec.size() != 1) {
            // a member with several value types (an or-nothing type such as *object, code, data) keeps a value of
            // each of its plain base types and classes as it is (qore#7782); its containers are not looked at here
            bool added = false;
            for (const auto& r : vt->return_vec) {
                qore_type_t t;
                if (!qore_union_member_plain_spec_type(r.spec, t)) {
                    continue;
                }
                if (!added) {
                    exact_members.push_back(vt);
                    added = true;
                }
                union_exact_mask |= (1ull << t);
                if (qore_union_member_keeps_scalar(vt, t)) {
                    union_scalar_mask |= (1ull << t);
                }
            }
            continue;
        }
        // an enum value is kept by an enum type with qore_type_info_has_enum_spec_for() (qore#6277)
        if (vt->return_vec[0].spec.getEnum()) {
            continue;
        }
        qore_type_t t = vt->return_vec[0].spec.getType();
        if (t < 0 || t >= 64) {
            continue;
        }
        exact_members.push_back(vt);
        union_exact_mask |= (1ull << t);
        if (qore_union_member_keeps_scalar(vt, t)) {
            union_scalar_mask |= (1ull << t);
        }
    }
}

// Both date subtypes have the base type NT_DATE. Check the actual date only for a union validator.
static bool qore_union_date_mismatch(const QoreAcceptSpec& a, const QoreValue& n) {
    return a.union_date_subtype && n.getType() == NT_DATE
        && a.union_date_subtype != QoreTypeInfo::getDateSubtype(QoreTypeInfo::getKnownValueType(n));
}

bool QoreUnionTypeInfo::hasExactMember(const QoreValue& n) const {
    // an enum value is kept by an enum type of the union with qore_type_info_has_enum_spec_for() (qore#6277)
    if (n.isEnum()) {
        return false;
    }
    // An unrestricted date member already matched the scalar mask. The return specs alone cannot tell
    // date<absolute> and date<relative> apart, so check the member before the plain value comparison.
    if (n.getType() == NT_DATE) {
        int subtype = getDateSubtype(getKnownValueType(n));
        for (const QoreTypeInfo* m : orphanable_type_vec_view_t(exact_members)) {
            if (getDateSubtype(m) == subtype) {
                return true;
            }
        }
        return false;
    }
    const QoreTypeInfo* vt = n.getFullTypeInfo();
    for (const QoreTypeInfo* m : orphanable_type_vec_view_t(exact_members)) {
        // a list or hash member with no element type keeps any list or hash as it is
        if (m == vt || ((m == autoHashTypeInfo || m == hashTypeInfo) && n.getType() == NT_HASH)
                || ((m == autoListTypeInfo || m == listTypeInfo) && n.getType() == NT_LIST)) {
            return true;
        }
        // an object for a plain object member or for a class member of its class or of a parent class, and a value of
        // a member with several value types (such as a closure or a call reference for code; qore#7782)
        qore_type_t t = n.getType();
        if (t != NT_LIST && t != NT_HASH) {
            // a typed callable member (code<...>) keeps only a closure or a call reference of a compatible signature;
            // it refuses the others, as its own check does when it is assigned (qore#6660)
            if (m->isComplexCode() && !static_cast<const QoreComplexCodeTypeInfo*>(m)->acceptsCallable(n)) {
                continue;
            }
            for (const auto& r : m->return_vec) {
                if (qore_union_member_spec_keeps_plain_value(r.spec, n, t)) {
                    return true;
                }
            }
        }
    }
    return false;
}

const QoreUnionTypeInfo* QoreTypeInfo::getUnionType(const QoreTypeInfo* ti) {
    if (!ti || !hasType(ti)) {
        return nullptr;
    }
    // classified with the type's flag, not a dynamic_cast (issue #6126)
    return ti->isUnion() ? static_cast<const QoreUnionTypeInfo*>(ti) : nullptr;
}

bool QoreTypeInfo::checkComplexCodeCompatibility(const QoreTypeInfo* target, const QoreTypeInfo* source) {
    // Get complex code types
    const QoreComplexCodeTypeInfo* target_code = getComplexCodeType(target);
    const QoreComplexCodeTypeInfo* source_code = getComplexCodeType(source);

    // If target is not a typed callable, no additional checking needed
    if (!target_code) {
        return true;
    }

    // If source is not a typed callable but target is, it's compatible
    // (the basic parseAccepts already checked that source is a code type)
    if (!source_code) {
        // Source is generic code type - compatible at parse time, runtime check needed
        return true;
    }

    // Both are typed callables - compare signatures
    // Check return type compatibility (covariant)
    // Source's return type must be assignable to target's return type
    const QoreTypeInfo* target_ret = qore_code_return_type(target_code->getReturnType());
    const QoreTypeInfo* source_ret = source_code->getReturnType();

    if (target_ret) {
        // Target expects a specific return type
        if (!parseAccepts(target_ret, source_ret)) {
            return false;
        }
    }

    // If target accepts varargs, skip param count checking
    if (target_code->hasVarArgs()) {
        return true;
    }

    // Check parameter count
    const type_vec_t& target_params = target_code->getParamTypes();
    const type_vec_t& source_params = source_code->getParamTypes();

    // Source must accept at least as many params as target specifies
    // (contravariance means source can have fewer required params)
    if (source_params.size() < target_params.size() && !source_code->hasVarArgs()) {
        // Source doesn't have varargs and has fewer params than target
        return false;
    }

    // Check each parameter type (contravariant)
    // Source's param types must accept target's param types
    size_t check_count = std::min(target_params.size(), source_params.size());
    for (size_t i = 0; i < check_count; ++i) {
        const QoreTypeInfo* target_param = target_params[i];
        const QoreTypeInfo* source_param = source_params[i];

        if (target_param) {
            // Target specifies a param type - check contravariance
            // Source's param type must accept target's param type
            if (!parseAccepts(source_param, target_param)) {
                return false;
            }
        }
    }

    return true;
}

static const QoreTypeInfo* getExternalTypeInfoForType(qore_type_t t) {
    QoreAutoRWReadLocker al(extern_type_info_map_lock);
    type_typeinfo_map_t::iterator i = extern_type_info_map.find(t);
    return (i == extern_type_info_map.end() ? nullptr : i->second);
}

const QoreTypeInfo* getTypeInfoForType(qore_type_t t) {
    type_typeinfo_map_t::iterator i = type_typeinfo_map.find(t);
    return i != type_typeinfo_map.end() ? i->second : getExternalTypeInfoForType(t);
}

const QoreTypeInfo* getTypeInfoForValue(const AbstractQoreNode* n) {
    qore_type_t t = get_node_type(n);
    switch (t) {
        case NT_OBJECT: {
            const QoreObject* obj = static_cast<const QoreObject*>(n);
            return obj->getInstantiatedTypeInfo() ? obj->getInstantiatedTypeInfo() : obj->getClass()->getTypeInfo();
        }
        case NT_WEAKREF: {
            const QoreObject* obj = static_cast<const WeakReferenceNode*>(n)->get();
            return obj->getInstantiatedTypeInfo() ? obj->getInstantiatedTypeInfo() : obj->getClass()->getTypeInfo();
        }
        case NT_HASH:
            return static_cast<const QoreHashNode*>(n)->getTypeInfo();
        case NT_WEAKREF_HASH:
            return static_cast<const WeakHashReferenceNode*>(n)->getTypeInfo();
        case NT_LIST:
            return static_cast<const QoreListNode*>(n)->getTypeInfo();
        case NT_WEAKREF_LIST:
            return static_cast<const WeakListReferenceNode*>(n)->getTypeInfo();
        case NT_BUFFER:
            return static_cast<const QoreBufferNode*>(n)->getTypeInfo();
        case NT_PLUGIN_VALUE:
            return qore_plugin_get_value_type_info(n);
        case NT_REFERENCE:
            return static_cast<const ReferenceNode*>(n)->getTypeInfo();
        case NT_RUNTIME_CLOSURE: {
            const QoreClosureBase* cb = dynamic_cast<const QoreClosureBase*>(n);
            if (cb) {
                const QoreTypeInfo* ti = cb->getCallTypeInfo();
                if (ti) {
                    return ti;
                }
            }
            break;
        }
        case NT_FUNCREF: {
            // Call references have getFunction() that returns the underlying function;
            // if it has a unique signature, return the typed code type
            const ResolvedCallReferenceNode* cr =
                dynamic_cast<const ResolvedCallReferenceNode*>(n);
            if (cr) {
                QoreFunction* f = cr->getFunction();
                if (f && f->hasSingleCallVariant()) {
                    if (f->getUniqueSignature()) {
                        const QoreTypeInfo* ti = QoreSignatureTypeAccess(*f, *f->first()).getCodeType();
                        if (qore_type_contains_type_parameter(ti)) {
                            if (const auto* cri = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(cr)) {
                                if (const QoreTypeInfo* receiver = cri->getCallReceiverTypeInfo()) {
                                    return qore_substitute_type_params_if_needed(ti, receiver, nullptr);
                                }
                            }
                        }
                        return ti;
                    }
                }
            }
            break;
        }
        default:
            break;
    }
    return getTypeInfoForType(t);
}

const QoreTypeInfo* getBuiltinUserTypeInfo(const char* str) {
    if (!strcmp(str, "char") && (parse_get_parse_options() & QoreParseOptions::NO_CHAR_TYPE)) {
        return nullptr;
    }

    str_typeinfo_map_t::iterator i = str_typeinfo_map.find(str);
    if (i == str_typeinfo_map.end())
        return nullptr;

    const QoreTypeInfo* rv = i->second;
    // return type "any" for reference types if PO_BROKEN_REFERENCES is set
    if (rv == referenceTypeInfo && (parse_get_parse_options() & PO_BROKEN_REFERENCES))
        rv = anyTypeInfo;
    return rv;
}

const QoreTypeInfo* getBuiltinUserOrNothingTypeInfo(const char* str) {
    if (!strcmp(str, "char") && (parse_get_parse_options() & QoreParseOptions::NO_CHAR_TYPE)) {
        return nullptr;
    }

    str_typeinfo_map_t::iterator i = str_ornothingtypeinfo_map.find(str);
    if (i == str_ornothingtypeinfo_map.end())
        return nullptr;

    const QoreTypeInfo* rv = i->second;
    // return type "any" for reference types if PO_BROKEN_REFERENCES is set
    if (rv == referenceOrNothingTypeInfo && (parse_get_parse_options() & PO_BROKEN_REFERENCES))
        rv = anyTypeInfo;

    return rv;
}

const char* getBuiltinTypeName(qore_type_t type) {
    type_str_map_t::iterator i = type_str_map.find(type);
    if (i != type_str_map.end())
        return i->second;

    const QoreTypeInfo* typeInfo = getExternalTypeInfoForType(type);
    if (typeInfo)
        return QoreTypeInfo::getName(typeInfo);
    return "<unknown type>";
}

// decides whether the fold path can convert one container element into another; defined below
static bool qore_container_value_may_convert_to(const QoreTypeInfo* target_ti, const QoreTypeInfo* source_ti);

// only called for complex hashes and lists
qore_type_result_e match_type(const QoreTypeInfo* this_type, const QoreTypeInfo* that_type,
        bool& may_not_match, bool& may_need_filter) {
    //printd(5, "match_type() '%s' <- '%s'\n", QoreTypeInfo::getName(this_type), QoreTypeInfo::getName(that_type));
    qore_type_result_e res = QoreTypeInfo::parseAccepts(this_type, that_type, may_not_match, may_need_filter);

    // even if types are 100% compatible, if they are not equal, then we perform type folding
    // however if we interpret "may not match" as "no match" here, then we introduce an incompatibility with
    // non-complex types
    // even if types are 100% compatible, if they are not equal, then we perform type folding
    if (res == QTI_IDENT && !may_need_filter && !QoreTypeInfo::equal(this_type, that_type)) {
        may_need_filter = true;
        res = QTI_AMBIGUOUS;
    }
    return res;
}

// Compares the element types of a source container against those of a target container the fold loops in
// QoreTypeSpec::acceptInputComplexHash()/acceptInputComplexList() will convert element by element.
//
// An element type that the target does not accept may still be converted by those loops.  The conversion runs
// for every container assignment, so rejecting the container here would make the parser refuse a value the
// runtime goes on to accept: the same literal was a parse error where its type was known and folded silently
// where it arrived through an 'auto' expression.  Such a pair is reported as a match that needs a runtime
// filter and may fail, so the verdict is reached once, by the conversion, against the key or index that
// actually failed.
//
// This is asked only where the source really is a container whose elements are folded one at a time.  A
// softlist that wraps a single value into a one-element list matches that value against the element type
// through match_type() instead: nothing folds it, so admitting it here would accept at parse time what
// assignment then refuses.  See design/container-element-folding.md.
qore_type_result_e match_container_element_type(const QoreTypeInfo* this_type, const QoreTypeInfo* that_type,
        bool& may_not_match, bool& may_need_filter) {
    qore_type_result_e res = match_type(this_type, that_type, may_not_match, may_need_filter);
    if (res == QTI_NOT_EQUAL && qore_container_value_may_convert_to(this_type, that_type)) {
        may_not_match = true;
        may_need_filter = true;
        res = QTI_AMBIGUOUS;
    }
    return res;
}

const char* QoreTypeSpec::getName() const {
    return QoreTypeInfo::getName(getTypeInfo());
}

const QoreClass* QoreTypeSpec::getClass() const {
    if (typespec == QTS_CLASS) {
        return uQc();
    }
    if (typespec == QTS_PARAMCLASS) {
        return getParameterizedClassTypeInfo()->getBaseClass();
    }
    return nullptr;
}

const QoreParameterizedClassTypeInfo* QoreTypeSpec::getParameterizedClassTypeInfo() const {
    return typespec == QTS_PARAMCLASS ? static_cast<const QoreParameterizedClassTypeInfo*>(uTi()) : nullptr;
}

const char* QoreTypeSpec::getTypeName() const {
    switch (typespec) {
        case QTS_CLASS:
            return uQc()->getName();

        default:
            return QoreTypeInfo::getName(getTypeInfo());
    }
    assert(false);
    return nullptr;
}

const char* QoreTypeSpec::getSimpleTypeName() const {
    switch (typespec) {
        case QTS_CLASS:
            return uQc()->getName();

        default:
            return QoreTypeInfo::getSimpleName(getTypeInfo());
    }
    assert(false);
    return nullptr;
}

//! returns the error of the validation of the type spec match registry, or nullptr if the registry is valid
/** The error is computed once and never destroyed: code run by static destructors and atexit handlers can still use it
    (qore#8424).  A pointer, null when the registry is valid, as every QoreTypeSpec::match() reads it: the test costs no
    more than that of the empty string at a fixed address before qore#8424
*/
static const std::string* getQoreTypeSpecMatchRegistryValidationError() {
    static const std::string* const error = []() -> const std::string* {
        std::string validation_error;
        if (!qore_type_spec_validate_match_registry(validation_error)) {
            return new std::string(std::move(validation_error));
        }
        return nullptr;
    }();
    return error;
}

qore_type_result_e QoreTypeSpec::match(const QoreTypeSpec& t, bool& may_not_match, bool& may_need_filter,
        qore_type_result_e& max_result, bool known_initial_assignment) const {
    //printd(5, "QoreTypeSpec::match() typespec: %d t.typespec: %d\n", (int)typespec, (int)t.typespec);
    const std::string* registry_error = getQoreTypeSpecMatchRegistryValidationError();
    assert(!registry_error);
    if (registry_error) {
        max_result = QTI_NOT_EQUAL;
        return QTI_NOT_EQUAL;
    }

    const QoreTypeSpecMatchHandlerInfo* info = getQoreTypeSpecMatchHandler(typespec);
    if (info && info->handler) {
        QoreTypeSpecMatchCtx ctx{t, may_not_match, may_need_filter, max_result, known_initial_assignment};
        return info->handler(*this, ctx);
    }
    return QTI_NOT_EQUAL;
}

#ifdef DEBUG
std::atomic<int> qore_dbg_place_union_types{0};

void* QoreUnionTypeInfo::operator new(size_t size) {
#ifndef _Q_WINDOWS
    int n = qore_dbg_place_union_types.load(std::memory_order_relaxed);
    while (n > 0) {
        if (qore_dbg_place_union_types.compare_exchange_weak(n, n - 1, std::memory_order_relaxed)) {
            void* p = nullptr;
            if (posix_memalign(&p, 65536, size)) {
                throw std::bad_alloc();
            }
            return p;
        }
    }
#endif
    void* p = malloc(size);
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}

void QoreUnionTypeInfo::operator delete(void* p) {
    free(p);
}
#endif

qore_type_result_e QoreTypeSpec::checkMatchType(const QoreTypeSpec& t, bool& may_not_match,
        qore_type_result_e& max_result) const {
    qore_type_t ot = t.getType();
    // a spec with a pointer has no type code: only a type that can be anything can match it here
    const bool has_code = holdsTypeCode();
    if (has_code && uT() == NT_ALL) {
        // issue #3887 if both sides are "ALL" then the match is "NEAR" and not "WILDCARD"
        qore_type_result_e rv = ot == NT_ALL ? QTI_NEAR : QTI_WILDCARD;
        max_result = rv;
        return rv;
    }
    if (ot == NT_ALL) {
        may_not_match = true;
        max_result = QTI_IDENT;
        return QTI_AMBIGUOUS;
    }
    if (has_code && uT() == ot) {
        // check special cases
        if ((ot == NT_LIST || ot == NT_HASH || ot == NT_BUFFER) && !t.holdsTypeCode()) {
            max_result = QTI_NEAR;
            return QTI_NEAR;
        }
        max_result = QTI_IDENT;
        return QTI_IDENT;
    }
    max_result = QTI_NOT_EQUAL;
    return QTI_NOT_EQUAL;
}

qore_type_result_e QoreTypeSpec::tryMatchReferenceType(const QoreTypeSpec& t, bool& may_not_match) const {
    // an expression whose type is a reference (a call returning a reference) gives a reference at run time, and a
    // reference is not accepted for a target that is not a reference (a parameter, an lvalue), whose type is this
    // one; reading a variable of a reference type gives the referenced value, whose type is the referenced type.
    // So a match is possible at most, never guaranteed: a variant whose parameter is matched so is not committed at
    // parse time (see QoreFunction::parseFindVariant()), and the call is resolved at run time (issue #5686)
    switch (t.typespec) {
        case QTS_TYPE: {
            if (t.uT() == NT_REFERENCE) {
                may_not_match = true;
                return QTI_AMBIGUOUS;
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_COMPLEXREF: {
            may_not_match = true;
            // check if types match
            if (!t.uTi() || t.uTi()->return_vec.empty()) {
                return QTI_AMBIGUOUS;
            }
            qore_type_result_e rv = QTI_NOT_EQUAL;
            for (auto& rt : t.uTi()->return_vec) {
                qore_type_result_e max_result = QTI_NOT_EQUAL;
                qore_type_result_e res = checkMatchType(rt.spec, may_not_match, max_result);
                if (res == QTI_NOT_EQUAL && !may_not_match) {
                    may_not_match = true;
                }
                if (res > rv) {
                    rv = res;
                }
            }
            if (rv > QTI_AMBIGUOUS) {
                return QTI_AMBIGUOUS;
            }
            return rv;
        }

        default:
            break;
    }
    return QTI_NOT_EQUAL;
}

// returns true if a specification in the list is a reference to the given type
template <typename T>
static bool has_reference_spec(const T& specs, const QoreTypeInfo* target) {
    return std::any_of(specs.begin(), specs.end(), [target](const auto& i) {
        return i.spec.getTypeSpec() == QTS_COMPLEXREF && i.spec.getComplexReference() == target;
    });
}

// returns true if the target type of a reference type accepts and returns the type, as parseAcceptsReturns() does
/** A reference type (or a union with one) accepts and returns what the reference's own target type does, so each
    target type is asked once here for both, and only if the other types do not decide the result.
*/
static bool reference_target_matches(const QoreTypeInfo* ti, qore_type_t t) {
    const q_accept_vec_t& accept = ti->getAcceptSpecs();
    const q_return_vec_t& ret = ti->return_vec;
    bool accepts = std::any_of(accept.begin(), accept.end(), [t](const auto& i) {
        return i.spec.getTypeSpec() != QTS_COMPLEXREF && i.spec.matchType(t) != QTI_NOT_EQUAL;
    });
    bool returns = std::any_of(ret.begin(), ret.end(), [t](const auto& i) {
        return i.spec.getTypeSpec() != QTS_COMPLEXREF && i.spec.matchReturnType(t) != QTI_NOT_EQUAL;
    });
    for (const auto& i : accept) {
        if (accepts && returns) {
            return true;
        }
        if (i.spec.getTypeSpec() != QTS_COMPLEXREF) {
            continue;
        }
        bool returned = has_reference_spec(ret, i.spec.getComplexReference());
        // a type that is only accepted cannot change the result any more if another one is accepted
        if ((!accepts || returned) && i.spec.matchType(t) != QTI_NOT_EQUAL) {
            accepts = true;
            returns = returns || returned;
        }
    }
    if (!accepts || returns) {
        return accepts;
    }
    // the references that are returned but not accepted
    return std::any_of(ret.begin(), ret.end(), [t, &accept](const auto& i) {
        return i.spec.getTypeSpec() == QTS_COMPLEXREF && !has_reference_spec(accept, i.spec.getComplexReference())
            && i.spec.matchReturnType(t) != QTI_NOT_EQUAL;
    });
}

qore_type_result_e QoreTypeSpec::matchType(qore_type_t t) const {
    if (typespec == QTS_TYPEPARAM) {
        return QTI_AMBIGUOUS;
    } else if (typespec == QTS_WILDCARD) {
        return QTI_NOT_EQUAL;
    } else if (typespec == QTS_CLASS || typespec == QTS_PARAMCLASS) {
        return t == NT_OBJECT ? QTI_IDENT : QTI_NOT_EQUAL;
    } else if (typespec == QTS_HASHDECL || typespec == QTS_COMPLEXHASH) {
        return t == NT_HASH ? QTI_IDENT : QTI_NOT_EQUAL;
    } else if (typespec == QTS_COMPLEXLIST) {
        return t == NT_LIST ? QTI_IDENT : QTI_NOT_EQUAL;
    } else if (typespec == QTS_COMPLEXBUFFER) {
        return t == NT_BUFFER ? QTI_IDENT : QTI_NOT_EQUAL;
    } else if (typespec == QTS_COMPLEXSOFTLIST) {
        if (t == NT_LIST) {
            return QTI_IDENT;
        }
        // any value accepted by the element type is converted to a single-element list
        return QoreTypeInfo::parseAcceptsBaseType(uTi(), t) ? QTI_NEAR : QTI_NOT_EQUAL;
    } else if (typespec == QTS_COMPLEXHARDREF || typespec == QTS_HARDREF) {
        return t == NT_REFERENCE ? QTI_IDENT : QTI_NOT_EQUAL;
    } else if (typespec == QTS_COMPLEXREF) {
        if (t == NT_REFERENCE) {
            return QTI_NEAR;
        }
        if (QoreTypeInfo::hasType(uTi())) {
            return reference_target_matches(uTi(), t) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
        }
        return QTI_WILDCARD;
    } else if (typespec == QTS_ENUM) {
        // Enum types match their underlying base type at runtime
        qore_type_t bt = QoreTypeInfo::getBaseType(uEd()->getBaseTypeInfo());
        return t == bt ? QTI_IDENT : QTI_NOT_EQUAL;
    }
    if (!holdsTypeCode()) {
        // the conversion of an initializer (QTS_INITIALIZER_FILTER) is no type of a value
        return QTI_NOT_EQUAL;
    }
    if (uT() == NT_ALL || uT() == NT_REFERENCE) {
        return QTI_WILDCARD;
    }
    return uT() == t ? QTI_IDENT : QTI_NOT_EQUAL;
}

qore_type_result_e QoreTypeSpec::matchReturnType(qore_type_t t) const {
    if (typespec == QTS_COMPLEXSOFTLIST) {
        return t == NT_LIST ? QTI_IDENT : QTI_NOT_EQUAL;
    }
    return matchType(t);
}

static QORE_INTERN_ALWAYS_INLINE bool type_spec_accept_object(const QoreClass& type_class, const QoreClass& object_class, bool& priv_error) {
    assert(!priv_error);

    bool priv;
    if (!object_class.getClass(type_class, priv)) {
        return false;
    }
    if (!priv) {
        return true;
    }
    // check access
    if (qore_class_private::runtimeCheckPrivateClassAccess(type_class)) {
        return true;
    }
    priv_error = true;
    return false;
}

// Decides whether a container element type that the target element type does not already accept may
// still be converted into it, one element at a time, by the fold loops in the two callers below.
//
// The fold path exists so that generically-typed data -- a parsed JSON document, a hash literal, the
// result of a map expression -- can be adopted into a declared structure; plain lvalue assignment
// does no such conversion, so this is deliberately more permissive than QoreTypeInfo::parseAccepts().
// Eligibility is therefore a question of *shape*: a hash-shaped source element may be folded into a
// hash-shaped target element, and a list-shaped one into a list-shaped target.  The source's value
// type is intentionally not consulted, because it is the per-element conversion in the callers that
// decides whether the values actually fit; a field that does not still fails there, with an error
// naming the offending key.
//
// Requiring the source value type to be exactly auto/auto!, as this once did, made acceptance depend
// on whether a literal's values happened to be homogeneous.  {"value": 1, "format": "a"} infers
// hash<auto> and was folded, while the equally valid {"value": "x", "format": "a"} infers
// hash<string, string> and was rejected outright -- before any field was examined -- purely because
// both of its values were strings.
//
// Hashdecl sources are not eligible and are left to parseAccepts() and the descendant/parameterized
// rules: reinterpreting one declared structure as another is not the adoption of generic data, and
// lvalue assignment rejects it too.  getComplexHashValueType() returns nullptr for QTS_HASHDECL, so
// they do not reach the hash branch here.
static bool qore_container_value_may_convert_to(const QoreTypeInfo* target_ti,
        const QoreTypeInfo* source_ti) {
    if (!QoreTypeInfo::hasType(target_ti) || !QoreTypeInfo::hasType(source_ti)) {
        return false;
    }

    if (QoreTypeInfo::getComplexHashValueType(source_ti)
            && QoreTypeInfo::parseAcceptsBaseType(target_ti, NT_HASH)) {
        return true;
    }

    return QoreTypeInfo::getComplexListValueType(source_ti)
        && QoreTypeInfo::parseAcceptsBaseType(target_ti, NT_LIST);
}

bool QoreTypeInfo::mayFoldContainerValueTo(const QoreTypeInfo* target_ti, const QoreTypeInfo* source_ti) {
    // both sides must be containers of the same shape; it is their element types that the fold loops
    // convert, so the eligibility question is asked about those
    const QoreTypeInfo* target_elem = QoreTypeInfo::getComplexListValueType(target_ti);
    const QoreTypeInfo* source_elem = QoreTypeInfo::getComplexListValueType(source_ti);
    if (target_elem && source_elem) {
        return qore_container_value_may_convert_to(target_elem, source_elem);
    }

    target_elem = QoreTypeInfo::getComplexHashValueType(target_ti);
    source_elem = QoreTypeInfo::getComplexHashValueType(source_ti);
    return target_elem && source_elem && qore_container_value_may_convert_to(target_elem, source_elem);
}

namespace {
//! The matches of the lists and hashes that are in a value more than once, for one match of a value with a type
/** A match has no exception sink, so no limit can stop it: a container that is in the value more than once is matched
    once with each type, so that the match takes a time of the size of the value.

    The outermost match of the elements of a container makes it, and the matches in it use it.  Most values are small, so
    nothing is remembered for the first containers: there is then only the count.
*/
class QoreElementMatches {
public:
    //! nothing is remembered before this number of entries was matched
    static constexpr size_t MinEntries = 10000;

    //! Matches the elements of a container with a type
    /** @param node the list or hash
        @param size its number of entries
        @param elem_ti the type of the elements
        @param kind what else decides the result: the function and its policy
        @param quality it is lowered to the lowest quality of an element
        @param match <tt>bool (int& quality)</tt>: matches the elements

        @return true if all elements match
    */
    template <typename F>
    static bool match(const AbstractQoreNode* node, size_t size, const QoreTypeInfo* elem_ti, unsigned kind,
            int& quality, F match) {
        QoreElementMatches* m = current;
        if (!m) {
            QoreElementMatches first;
            return match(quality);
        }
        if (m->entries < MinEntries) {
            m->entries += size + 1;
            return match(quality);
        }
        // a container with one reference is in the value once
        if (node->is_unique()) {
            return match(quality);
        }
        const Key key{node, elem_ti, kind};
        auto i = m->results.find(key);
        if (i == m->results.end()) {
            Result r{true, INT_MAX};
            r.ok = match(r.quality);
            i = m->results.emplace(key, r).first;
            // its address stands for it as long as it is remembered; the list or hash of a weak reference can be freed
            node->ref();
        }
        quality = std::min(quality, i->second.quality);
        return i->second.ok;
    }

    //! releases the copy of a container whose elements were matched (qore#9670)
    /** The copy can hold the last reference to a value that was removed from the container meanwhile: the destructors
        that run then have matches of their own, as they can change the containers that were matched
    */
    template <class T>
    QORE_INTERN_NOINLINE __attribute__((cold)) static void releaseCopy(T* copy) {
        QoreElementMatches* m = current;
        current = nullptr;
        qore_weak_release_copy(copy, nullptr);
        current = m;
    }

private:
    struct Key {
        const AbstractQoreNode* node;
        const QoreTypeInfo* elem_ti;
        unsigned kind;

        bool operator==(const Key& other) const = default;
    };

    struct KeyHash {
        size_t operator()(const Key& k) const {
            return std::hash<const void*>()(k.node) * 31 + std::hash<const void*>()(k.elem_ti) * 7 + k.kind;
        }
    };

    struct Result {
        bool ok;
        int quality;
    };

    static thread_local constinit QoreElementMatches* current;

    size_t entries = 0;
    std::unordered_map<Key, Result, KeyHash> results;

    QoreElementMatches() {
        current = this;
    }

    ~QoreElementMatches() {
        // the destructors that a last reference runs have matches of their own
        current = nullptr;
        if (!results.empty()) {
            release();
        }
    }

    QORE_INTERN_NOINLINE void release() {
        ExceptionSink xsink;
        for (auto& i : results) {
            const_cast<AbstractQoreNode*>(i.first.node)->deref(&xsink);
        }
    }

    QoreElementMatches(const QoreElementMatches&) = delete;
    QoreElementMatches& operator=(const QoreElementMatches&) = delete;
};

thread_local constinit QoreElementMatches* QoreElementMatches::current = nullptr;

//! QoreWeakReadSnapshot for a container whose elements are matched with QoreElementMatches (qore#9670)
template <class T, class P>
class QoreMatchSnapshot {
public:
    QORE_INTERN_ALWAYS_INLINE explicit QoreMatchSnapshot(const T* node)
            : node(node), copy(P::get(*node)->copyIfDesignated()) {
        if (copy) [[unlikely]] {
            this->node = copy;
        }
    }

    QORE_INTERN_ALWAYS_INLINE ~QoreMatchSnapshot() {
        if (copy) [[unlikely]] {
            QoreElementMatches::releaseCopy(copy);
        }
    }

    const T* operator*() const {
        return node;
    }

    QoreMatchSnapshot(const QoreMatchSnapshot&) = delete;
    QoreMatchSnapshot& operator=(const QoreMatchSnapshot&) = delete;

private:
    const T* node;
    T* const copy;
};

//! What decides a match in addition to the value and the type, for QoreElementMatches
template <typename Policy>
unsigned qore_match_policy_kind(const Policy& policy) {
    unsigned rv = Policy::call_argument ? 2 : 0;
    if constexpr (Policy::may_accept_broken_soft_null) {
        rv |= policy.policy.brokenSoftTypes() ? 4 : 0;
    }
    return rv;
}

// Default internal entries have canonical semantics, including when entered from a legacy native callback.
// Explicit lexical entries carry their value through recursive checks without changing a shared type.
struct DefaultTypeMatchPolicy {
    //! true if SQL NULL can be accepted by a type that does not accept it (see QoreTypeInfo::acceptsBrokenSoftNull())
    static constexpr bool may_accept_broken_soft_null = false;
    //! true for the match of a call argument
    static constexpr bool call_argument = false;

    qore_type_result_e value(const QoreTypeInfo* ti, const QoreValue& n, bool fold) const {
        return fold ? QoreTypeInfo::runtimeAcceptsValueOrFold(ti, n) : QoreTypeInfo::runtimeAcceptsValue(ti, n);
    }

    qore_type_result_e spec(const QoreTypeSpec& spec, const QoreValue& n, bool exact, bool fold) const {
        return spec.runtimeAcceptsValue(n, exact, fold);
    }

    bool acceptsBrokenSoftNull(const QoreTypeInfo*) const {
        return false;
    }
};

struct LexicalTypeMatchPolicy {
    static constexpr bool may_accept_broken_soft_null = true;
    static constexpr bool call_argument = false;

    LexicalSemanticPolicy policy;

    qore_type_result_e value(const QoreTypeInfo* ti, const QoreValue& n, bool fold) const {
        return QoreTypeInfo::runtimeAcceptsValue(ti, n, policy, fold);
    }

    qore_type_result_e spec(const QoreTypeSpec& spec, const QoreValue& n, bool exact, bool fold) const {
        return spec.runtimeAcceptsValue(n, exact, fold, policy);
    }

    bool acceptsBrokenSoftNull(const QoreTypeInfo* ti) const {
        return policy.brokenSoftTypes()
            && QoreTypeInfo::runtimeAcceptsValue(ti, QoreValue(&Null), policy, false) != QTI_NOT_EQUAL;
    }
};

//! the run-time score of a plain value \a n, of base type \a vt, for a union whose first spec \a t that accepts it
//! converts it (score \a rv): the score of the spec of the member that keeps it as it is, if any (see
//! qore_union_kept_value_score())
template <typename Policy>
static qore_type_result_e qore_union_kept_plain_value_score(const QoreTypeInfo* ti, const QoreAcceptSpec& t,
        const QoreValue& n, qore_type_t vt, qore_type_result_e rv, bool fold, const Policy& policy) {
    if (!ti->unionAcceptsExactly(n, vt)) {
        return rv;
    }
    // the first later spec of a member that keeps the value as it is: a plain type of the value's base type, or a
    // class of which the value is an object (see QoreUnionTypeInfo::hasExactMember())
    const auto& specs = ti->getAcceptSpecs();
    for (const QoreAcceptSpec* u = &t + 1, *e = specs.data() + specs.size(); u != e; ++u) {
        // A date validator keeps a matching date even though the spec has a map.
        if ((u->map && !u->union_date_subtype) || qore_union_date_mismatch(*u, n)
                || !qore_union_member_spec_keeps_plain_value(u->spec, n, vt)) {
            continue;
        }
        qore_type_result_e urv = u->spec.runtimeAcceptsValueImpl(n, u->exact, fold, policy);
        if (urv != QTI_NOT_EQUAL) {
            return urv;
        }
    }
    return rv;
}

//! the run-time score of a value that is not a list or a hash for a union whose first spec \a t that accepts it
//! converts it (score \a rv): if the union keeps the value as it is, the value has the score of the member that keeps
//! it, as at parse time (qore#9141)
/** The member is the one that the binding of the value keeps it with (QoreTypeSpec::acceptInputImpl()): an enum type
    of the value's enum for an enum value (qore#6277), and otherwise a member whose type is the value's own type
    (qore#6407, qore#7782); without an enum type of its enum, an enum value is converted to its base value, which a
    member of the base value's type keeps.  A member that accepts the value without having its type, such as \c any,
    does not keep it, and its score is not the value's, whatever the order of the members.

    A list or a hash keeps the score of the first spec, as the parse-time ranking of containers stops at the first
    spec too (see the container call-argument ranking above qore_adjust_runtime_container_call_match()).
*/
template <typename Policy>
static QORE_INTERN_NOINLINE qore_type_result_e qore_union_kept_value_score(const QoreTypeInfo* ti,
        const QoreAcceptSpec& t, const QoreValue& n, qore_type_result_e rv, bool fold, const Policy& policy) {
    qore_type_t vt = n.getType();
    if (vt == NT_LIST || vt == NT_HASH || vt == NT_WEAKREF_LIST || vt == NT_WEAKREF_HASH) {
        return rv;
    }
    if (n.isEnum()) {
        // an enum type of the value's enum keeps it as an enum value, wherever it is in the union
        const QoreEnumMember* em = n.getEnumMember();
        const QoreEnumDecl* ed = em->getEnumDecl();
        const auto& specs = ti->getAcceptSpecs();
        for (const QoreAcceptSpec* u = &t + 1, *e = specs.data() + specs.size(); u != e; ++u) {
            if (u->spec.getTypeSpec() == QTS_ENUM && u->spec.acceptsEnumDecl(ed)) {
                qore_type_result_e urv = u->spec.runtimeAcceptsValueImpl(n, u->exact, fold, policy);
                return urv != QTI_NOT_EQUAL ? urv : rv;
            }
        }
        // a union without one converts it to its base value (an int, a string, a float or a number)
        QoreValue base_val = em->getValue();
        return qore_union_kept_plain_value_score(ti, t, base_val, base_val.getType(), rv, fold, policy);
    }
    return qore_union_kept_plain_value_score(ti, t, n, vt, rv, fold, policy);
}

//! the match of a call argument in the run-time selection of a variant: a deleted object, or a list or hash freed under
//! a weak reference, is matched as no value, as the argument is accepted (qore#7760)
template <typename BasePolicy>
struct CallArgTypeMatchPolicy : BasePolicy {
    static constexpr bool call_argument = true;

    qore_type_result_e value(const QoreTypeInfo* ti, const QoreValue& n, bool fold) const {
        if (!QoreTypeInfo::hasType(ti)) {
            return QTI_WILDCARD;
        }
        for (auto& t : ti->getAcceptSpecs()) {
            if (qore_union_date_mismatch(t, n)) {
                continue;
            }
            qore_type_result_e rv = t.spec.runtimeAcceptsValueImpl(n, t.exact, fold, *this);
            if (rv != QTI_NOT_EQUAL) {
                // a union keeps a value of a member's own type as it is, whatever the order of its members
                // (qore#6407), so the value has the score of that member, not that of an earlier member that would
                // convert it, as at parse time (qore#9141); only a union has such members, and the inline check
                // keeps the helper's call out of the calls of the other types that convert a value
                if (t.map && rv != QTI_IDENT && ti->isUnion()) [[unlikely]] {
                    rv = qore_union_kept_value_score(ti, t, n, rv, fold, *this);
                }
                // a typed callable selects only the callables of compatible signatures (qore#6660)
                return ti->complexCodeAcceptsCallable(n) ? rv : QTI_NOT_EQUAL;
            }
        }
        // SQL NULL, which no class type accepts, is matched as by the base policy
        if constexpr (BasePolicy::may_accept_broken_soft_null) {
            if (n.getType() == NT_NULL) {
                return BasePolicy::value(ti, n, fold);
            }
        }
        return QTI_NOT_EQUAL;
    }

    qore_type_result_e spec(const QoreTypeSpec& spec, const QoreValue& n, bool exact, bool fold) const {
        return spec.runtimeAcceptsValueImpl(n, exact, fold, *this);
    }
};


//! Raises MEMORY-ALLOCATION-ERROR for a conversion to a soft type that could not allocate the new value (qore#10028)
/** Called while the std::bad_alloc is handled.  A conversion that fails leaves the value that it converts, or no value
    if a list that was to hold it has released it, so that the callers (an assignment, a parameter, a return value)
    release what they hold as for any other error of a conversion.  Without a sink, the std::bad_alloc goes on to the
    caller.
*/
static __attribute__((noinline, cold)) void qore_conversion_allocation_failure(ExceptionSink* xsink) {
    if (!xsink) {
        throw;
    }
    qore_raise_allocation_failure(xsink, "a type conversion");
}

struct DefaultTypeFilterPolicy : DefaultTypeMatchPolicy {
    QoreHashNode* hash(const TypedHashDecl* hd, const QoreHashNode* value, ExceptionSink* xsink) const {
        return typed_hash_decl_private::get(*hd)->newHashFromType(value, xsink);
    }

    int push(QoreListNode& list, QoreValue value, ExceptionSink* xsink) const {
        return qore_list_private::pushCanonical(list, value, xsink);
    }

    bool retype(QoreValue& value, const QoreTypeInfo* ti, ExceptionSink* xsink) const {
        return QoreTypeInfo::retypeValue(value, ti, xsink);
    }

    void assignment(const QoreTypeInfo* ti, const char* desc, QoreValue& value, ExceptionSink* xsink) const {
        QoreTypeInfo::acceptAssignment(ti, desc, value, xsink);
    }

    int assign(LValueHelper& lvh, QoreValue value, const char* desc) const {
        return lvh.assign(value, desc);
    }

    void input(const QoreTypeInfo& ti, ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
            const char* param_name, QoreValue& n, LValueHelper* lvhelper) const {
        ti.acceptInputIntern(xsink, arg_type, obj, param_num, param_name, n, lvhelper);
    }

    bool brokenSoftTypes() const {
        return false;
    }

    void map(const QoreAcceptSpec& accept, QoreValue& n, ExceptionSink* xsink) const {
        accept.map(n, xsink);
    }

    //! returns true if the empty list that an optional soft list type gives for a value that it takes as no value
    //! (qore#7760; QoreTypeInfo::acceptDeadValue()) is refused, with an exception raised
    bool refuseDeadValueList(const QoreTypeInfo* target, ExceptionSink* xsink) const {
        return false;
    }

    //! returns true if the iterator \a n is not materialized to a new list, with an exception raised
    bool refuseIteratorList(const QoreValue& n, ExceptionSink* xsink) const {
        return false;
    }
};

struct LexicalTypeFilterPolicy : LexicalTypeMatchPolicy {
    QoreHashNode* hash(const TypedHashDecl* hd, const QoreHashNode* value, ExceptionSink* xsink) const {
        return typed_hash_decl_private::get(*hd)->newHashFromType(value, xsink, policy);
    }

    int push(QoreListNode& list, QoreValue value, ExceptionSink* xsink) const {
        return qore_list_private::get(list)->push(value, xsink, policy);
    }

    bool retype(QoreValue& value, const QoreTypeInfo* ti, ExceptionSink* xsink) const {
        return QoreTypeInfo::retypeValue(value, ti, xsink, policy);
    }

    void assignment(const QoreTypeInfo* ti, const char* desc, QoreValue& value, ExceptionSink* xsink) const {
        QoreTypeInfo::acceptAssignment(ti, desc, value, xsink, policy);
    }

    int assign(LValueHelper& lvh, QoreValue value, const char* desc) const {
        return lvh.assign(value, desc, policy);
    }

    explicit LexicalTypeFilterPolicy(LexicalSemanticPolicy value) : LexicalTypeMatchPolicy{value} {
    }

    void input(const QoreTypeInfo& ti, ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
            const char* param_name, QoreValue& n, LValueHelper* lvhelper) const {
        ti.acceptInputIntern(xsink, arg_type, obj, param_num, param_name, n, policy, lvhelper);
    }

    bool brokenSoftTypes() const {
        return policy.brokenSoftTypes();
    }

    void map(const QoreAcceptSpec& accept, QoreValue& n, ExceptionSink* xsink) const {
        if (accept.lexical_map) {
            accept.lexical_map(n, xsink, policy);
        } else {
            accept.map(n, xsink);
        }
    }

    //! returns true if the empty list that an optional soft list type gives for a value that it takes as no value
    //! (qore#7760; QoreTypeInfo::acceptDeadValue()) is refused, with an exception raised
    bool refuseDeadValueList(const QoreTypeInfo* target, ExceptionSink* xsink) const {
        return false;
    }

    //! returns true if the iterator \a n is not materialized to a new list, with an exception raised
    bool refuseIteratorList(const QoreValue& n, ExceptionSink* xsink) const {
        return false;
    }
};

//! The filter policy of the lvalue of a weak (:=) or opaque (@=) assignment (qore#7619)
/** As \a Base, except that a conversion that gives a new list that the reference would designate instead of the
    value assigned is refused: a softlist type that wraps a value that is not a list in a new list, or converts no
    value (NOTHING or NULL) to a new empty list, and a list type that materializes an iterator to a new list (see
    refuseIteratorList()).  Only the conversion of the lvalue's own type is checked: the conversions of the elements of
    a container use \a Base (see input()), as a container converted to a copy is refused by
    qore_weak_assignment_conversion().  A value that needs no conversion takes the same path as with \a Base.
*/
template <typename Base>
struct WeakStoreFilterPolicy : Base {
    //! the type of the lvalue
    const QoreTypeInfo* target;
    //! true for a weak assignment, false for an opaque one
    bool weak;

    WeakStoreFilterPolicy(Base base, const QoreTypeInfo* target, bool weak) : Base(base), target(target), weak(weak) {
    }

    void map(const QoreAcceptSpec& accept, QoreValue& n, ExceptionSink* xsink) const {
        qore_type_t t = n.getType();
        if (!qore_weak_value_may_wrap(t)) {
            Base::map(accept, n, xsink);
            return;
        }
        // the type of the value is read before the conversion, which can release the value (ex: a softlist<softint>
        // type converts a string to the element of its list)
        const QoreTypeInfo* vti = n.getTypeInfo();
        Base::map(accept, n, xsink);
        // the conversion that ran made a new list of a value that is not a list: it is the conversion of a softlist
        // type, also as the member of a union, which no other conversion does
        if (n.getType() == NT_LIST && !(xsink && *xsink)) {
            assert(xsink);
            // the caller adds the context of the conversion to the error (QoreTypeSpec::acceptInputImpl()); the list
            // is empty if no value was converted to it, and holds the value otherwise, also NULL for a softlist<T>
            // whose element type takes it
            xsink->raiseException("RUNTIME-TYPE-ERROR", qore_weak_store_wrap_desc(weak, QoreTypeInfo::getName(vti),
                QoreTypeInfo::getName(target), n.get<const QoreListNode>()->empty()
                    ? QoreWeakWrapKind::NoValue
                    : QoreWeakWrapKind::Value));
        }
    }

    //! the empty list that an optional soft list type gives for a deleted object or a freed container, which is no
    //! value (qore#7760), is a new list, which the reference would designate: refused as for no value
    bool refuseDeadValueList(const QoreTypeInfo*, ExceptionSink* xsink) const {
        assert(xsink);
        xsink->raiseException("RUNTIME-TYPE-ERROR", qore_weak_store_wrap_desc(weak,
            QoreTypeInfo::getName(nothingTypeInfo), QoreTypeInfo::getName(target), QoreWeakWrapKind::NoValue));
        return true;
    }

    //! an iterator that a list type would materialize to a new list is refused before it is iterated
    bool refuseIteratorList(const QoreValue& n, ExceptionSink* xsink) const {
        assert(xsink);
        xsink->raiseException("RUNTIME-TYPE-ERROR", qore_weak_store_iterator_desc(weak,
            QoreTypeInfo::getName(n.getTypeInfo()), QoreTypeInfo::getName(target)));
        return true;
    }
};
}

void QoreTypeInfo::acceptInputInternWeak(ExceptionSink* xsink, const char* text, QoreValue& n, bool weak,
        q_lvalue_vts_e vts) const {
    acceptInputInternImpl(xsink, "lvalue", false, -1, text, n, nullptr, vts,
        WeakStoreFilterPolicy<DefaultTypeFilterPolicy>(DefaultTypeFilterPolicy{}, this, weak));
}

void QoreTypeInfo::acceptInputInternWeak(ExceptionSink* xsink, const char* text, QoreValue& n, bool weak,
        LexicalSemanticPolicy policy, q_lvalue_vts_e vts) const {
    acceptInputInternImpl(xsink, "lvalue", false, -1, text, n, nullptr, vts,
        WeakStoreFilterPolicy<LexicalTypeFilterPolicy>(LexicalTypeFilterPolicy{policy}, this, weak));
}

void qore_lexical_soft_bool_filter(QoreValue& value, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    discard(value.assign(policy.getAsBool(value)), xsink);
}

bool QoreTypeSpec::acceptInputComplexHash(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const char* arg_type,
        bool obj, int param_num, const char* param_name, QoreValue& n, LValueHelper* lvhelper, QoreHashNode* h,
        bool& err) const {
    return acceptInputComplexHashImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper,
        h, err, DefaultTypeFilterPolicy{});
}

thread_local constinit bool qore_unchecked_conversion = false;

//! Checks the stack and the limits of the sandbox when a container is converted; returns -1 if an exception was raised
/** A container that is in the value more than once can be converted once for each path to it, so the containers are
    counted as in other walks over a value (see q_check_stack()).

    Not without a sink, in a thread that Qore does not know, or for a caller that drops the error
*/
static int qore_check_conversion_stack(ExceptionSink* xsink) {
    return xsink && !qore_unchecked_conversion && is_valid_qore_thread() ? q_check_stack(xsink) : 0;
}

template <typename FilterPolicy>
bool QoreTypeSpec::acceptInputComplexHashImpl(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const char* arg_type,
        bool obj, int param_num, const char* param_name, QoreValue& n, LValueHelper* lvhelper, QoreHashNode* h,
        bool& err, FilterPolicy policy) const try {
    assert(!err);
    const QoreTypeInfo* ti = h->getValueTypeInfo();
    // a container whose value type is accepted without a check is taken as it is; a value type with the same
    // signature that the target still validates (date for date<absolute> or date<relative>) is folded and checked
    // (issue #5782)
    if (QoreTypeInfo::acceptsInputUnchecked(uTi(), ti)) {
        return true;
    }
    if (ti && QoreTypeInfo::hasType(ti) && !QoreTypeInfo::parseAccepts(uTi(), ti)
            && !qore_container_value_may_convert_to(uTi(), ti)) {
        return false;
    }
    // a hash with a hashdecl type is not a hash with a specific value type, as for the selection of a variant
    // (runtimeAcceptsValue()): its member values are not folded into the value type (folding the values of a hash
    // with no other reference would break the member types of its hashdecl) (issue #5916)
    if (h->getHashDecl()) {
        return false;
    }

    // called for each level of containers in the value that is converted; checked before the value is changed
    if (qore_check_conversion_stack(xsink)) {
        err = true;
        return true;
    }

    // try to fold values into our type; value types are not identical;
    // we have to get a new hash
    // The resulting hash carries the selected member type, including when the declaration is a union.
    const QoreTypeInfo* complex_type = qore_get_complex_hash_type(uTi());
    // the weak references are tested before the count: a holder of one can make a reference from it at any time and
    // release it then, and a container that no weak reference designates any more has that reference in its count;
    // each is read once, as a reader in another thread can release its reference at any time
    const bool designated = qore_hash_private::weakShared(*h);
    const bool unique = h->is_unique();
    if (unique && designated) [[unlikely]] {
        // the weak references can change it while it is converted (see qore_list_private::takeConverted())
        if (lvhelper) {
            lvhelper->reserveTemp();
        }
        ValueHolder converted(h->copy(), xsink);
        bool rc = acceptInputComplexHashImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, *converted,
            lvhelper, converted->get<QoreHashNode>(), err, policy);
        assert(converted->getType() == NT_HASH);
        if (rc && !err) {
            qore_hash_private::takeConverted(*h, *converted->get<QoreHashNode>());
        }
        if (lvhelper) {
            lvhelper->saveTemp(converted.release());
        }
        return rc;
    }
    if (!unique) {
        // room for the save first: the copy replaces the value before it is saved (qore#8081)
        if (lvhelper) {
            lvhelper->reserveTemp();
        }
        AbstractQoreNode* p = n.assign(h = qore_hash_private::get(*h)->copy(complex_type));
        if (lvhelper) {
            lvhelper->saveTemp(p);
        } else {
            discard(p, xsink);
            if (xsink && *xsink) {
                err = true;
                return true;
            }
        }
    } else {
        qore_hash_private* hp = qore_hash_private::get(*h);
        hp->complexTypeInfo = complex_type;
        // the hash converted to another type is a new hash, as the copy above is, which can be changed also when the
        // hash it was converted from was freed under a weak reference (qore#7199)
        hp->valid = true;
    }

    // now we have to fold the value types into our type
    QorePlainElementCopies copies(uTi());
    HashIterator i(h);
    while (i.next()) {
        hash_assignment_priv ha(*qore_hash_private::get(*h), qhi_priv::get(i)->i);
        QoreValue hn(ha.swap(QoreValue()));
        ConversionElementOwner hn_owner(hn, [&ha] (QoreValue& v) { ha.swap(v); });
        if (copies.convert(hn, xsink)) {
            hn_owner.putBack();
            err = true;
            return true;
        }

        if (policy.value(uTi(), hn, true) == QTI_NOT_EQUAL
                && !policy.retype(hn, uTi(), xsink)) {
            hn_owner.putBack();
            err = true;
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while folding values into type 'hash<%s>')",
                    QoreTypeInfo::getName(uTi()));
            }
            return true;
        }
        policy.input(*uTi(), xsink, arg_type, obj, param_num, param_name, hn, lvhelper);
        hn_owner.putBack();
        if (xsink && *xsink) {
            err = true;
            // enrich exception so that it's not confusing
            xsink->appendLastDescription(" (while folding values into type 'hash<%s>')", QoreTypeInfo::getName(uTi()));
            return true;
        }
    }

    return true;
} catch (const std::bad_alloc&) {
    // a conversion of a container that cannot allocate the memory that it needs raises MEMORY-ALLOCATION-ERROR, as for
    // any other error of the conversion, so that the callers (an assignment, a cast, a parameter, a return value, the
    // runtime helpers of compiled code) release the value as they do for that error: it has one owner then, as each
    // element taken out of the container is back in it (ConversionElementOwner); a std::bad_alloc that left the
    // conversion was not expected by the callers, which leaked the value or released it twice; without a sink, the
    // std::bad_alloc goes on to the caller (qore#8117).  The conversions of the other values are handled where they
    // are called (qore_conversion_allocation_failure())
    if (!xsink) {
        throw;
    }
    qore_raise_allocation_failure(xsink, "a type conversion");
    err = true;
    return true;
}

bool QoreTypeSpec::acceptInputComplexList(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const char* arg_type,
        bool obj, int param_num, const char* param_name, QoreValue& n, LValueHelper* lvhelper, QoreListNode* l,
        bool& err) const {
    return acceptInputComplexListImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper,
        l, err, DefaultTypeFilterPolicy{});
}

template <typename FilterPolicy>
bool QoreTypeSpec::acceptInputComplexListImpl(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const char* arg_type,
        bool obj, int param_num, const char* param_name, QoreValue& n, LValueHelper* lvhelper, QoreListNode* l,
        bool& err, FilterPolicy policy) const try {
    const QoreTypeInfo* ti = l->getValueTypeInfo();
    // a container whose value type is accepted without a check is taken as it is; a value type with the same
    // signature that the target still validates (date for date<absolute> or date<relative>) is folded and checked
    // (issue #5782)
    if (QoreTypeInfo::acceptsInputUnchecked(uTi(), ti)) {
        return true;
    }
    if (ti && QoreTypeInfo::hasType(ti) && !QoreTypeInfo::parseAccepts(uTi(), ti)
            && !qore_container_value_may_convert_to(uTi(), ti)
            && !(typespec == QTS_COMPLEXSOFTLIST
                && (ti == nullTypeInfo || ti == nullOrNothingTypeInfo)
                && policy.acceptsBrokenSoftNull(uTi()))) {
        return false;
    }

    // called for each level of containers in the value that is converted; checked before the value is changed
    if (qore_check_conversion_stack(xsink)) {
        err = true;
        return true;
    }

    // try to fold values into our type; value types are not identical;
    // we have to get a new list
    qore_list_private* lp;
    // the weak references are tested before the count: a holder of one can make a reference from it at any time and
    // release it then, and a container that no weak reference designates any more has that reference in its count;
    // each is read once, as a reader in another thread can release its reference at any time
    const bool designated = qore_list_private::weakShared(*l);
    const bool unique = l->is_unique();
    if (unique && designated) [[unlikely]] {
        // the weak references can change it while it is converted (see qore_list_private::takeConverted())
        if (lvhelper) {
            lvhelper->reserveTemp();
        }
        ValueHolder converted(l->copy(), xsink);
        bool rc = acceptInputComplexListImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, *converted,
            lvhelper, converted->get<QoreListNode>(), err, policy);
        assert(converted->getType() == NT_LIST);
        if (rc && !err) {
            qore_list_private::takeConverted(*l, *converted->get<QoreListNode>());
        }
        if (lvhelper) {
            lvhelper->saveTemp(converted.release());
        }
        return rc;
    }
    if (!unique) {
        // the copy is a list value, so it gets the list type even when the target type is a soft list
        // room for the save first: the copy replaces the value before it is saved (qore#8081)
        if (lvhelper) {
            lvhelper->reserveTemp();
        }
        AbstractQoreNode* p = n.assign(l = qore_list_private::get(*l)->copy(qore_get_complex_list_type(uTi())));
        if (lvhelper) {
            lvhelper->saveTemp(p);
        } else {
            discard(p, xsink);
            if (xsink && *xsink) {
                err = true;
                return true;
            }
        }
        lp = qore_list_private::get(*l);
    } else {
        lp = qore_list_private::get(*l);
        // Use the base complex type, not the optional field type
        const QoreTypeInfo* complex_type = qore_get_complex_list_type(uTi());
        lp->complexTypeInfo = complex_type;
        // the list converted to another type is a new list, as the copy above is, which can be changed also when the
        // list it was converted from was freed under a weak reference (qore#7199)
        lp->valid = true;
    }

    // now we have to fold the value types into our type
    QorePlainElementCopies copies(uTi());
    for (size_t i = 0; i < l->size(); ++i) {
        QoreValue ln(lp->takeExists(i));
        ConversionElementOwner ln_owner(ln, [lp, i] (QoreValue& v) { lp->swap(i, v); });
        if (copies.convert(ln, xsink)) {
            ln_owner.putBack();
            err = true;
            return true;
        }
        if (policy.value(uTi(), ln, true) == QTI_NOT_EQUAL
                && !policy.retype(ln, uTi(), xsink)) {
            ln_owner.putBack();
            err = true;
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while folding values into type 'list<%s>')",
                    QoreTypeInfo::getName(uTi()));
            }
            return true;
        }
        policy.input(*uTi(), xsink, arg_type, obj, param_num, param_name, ln, lvhelper);
        ln_owner.putBack();
        if (xsink && *xsink) {
            err = true;
            // enrich exception so that it's not confusing
            xsink->appendLastDescription(" (while folding values into type 'list<%s>')", QoreTypeInfo::getName(uTi()));
            return true;
        }
    }

    return true;
} catch (const std::bad_alloc&) {
    // a conversion of a container that cannot allocate the memory that it needs raises MEMORY-ALLOCATION-ERROR, as for
    // any other error of the conversion, so that the callers (an assignment, a cast, a parameter, a return value, the
    // runtime helpers of compiled code) release the value as they do for that error: it has one owner then, as each
    // element taken out of the container is back in it (ConversionElementOwner); a std::bad_alloc that left the
    // conversion was not expected by the callers, which leaked the value or released it twice; without a sink, the
    // std::bad_alloc goes on to the caller (qore#8117).  The conversions of the other values are handled where they
    // are called (qore_conversion_allocation_failure())
    if (!xsink) {
        throw;
    }
    qore_raise_allocation_failure(xsink, "a type conversion");
    err = true;
    return true;
}

template <typename FilterPolicy>
static bool qore_type_materialize_iterator_to_list(ExceptionSink* xsink, QoreValue& n, LValueHelper* lvhelper,
        const QoreTypeInfo* value_type, bool& err, FilterPolicy policy) {
    if (n.getType() != NT_OBJECT) {
        return false;
    }

    QoreObject* iterator_obj = n.get<QoreObject>();
    // no code runs with the lock of the changes through weak references held, and no lock of an object is taken with
    // it, as the helper below does: a store makes the conversion without it (qore#9670), also one that holds the lock
    // of an lvalue (qore#9672)
    if (qore_conversion_code_refused()) [[unlikely]] {
        bool priv;
        if (!iterator_obj->getClass()->getClass(*QC_ABSTRACTITERATOR, priv)) {
            return false;
        }
        if (!policy.refuseIteratorList(n, xsink)) {
            qore_refuse_conversion_code(xsink);
        }
        err = true;
        return true;
    }
    AbstractIteratorHelper iterator(xsink, "hard-list iterator materialization", iterator_obj);
    if (xsink && *xsink) {
        err = true;
        return true;
    }
    if (!iterator) {
        return false;
    }
    // a weak or opaque assignment would store a reference to the new list (qore#7619)
    if (policy.refuseIteratorList(n, xsink)) {
        err = true;
        return true;
    }

    if (qore_conversion_probe) [[unlikely]] {
        qore_conversion_probe->noteIteratorRead();
    }

    // the methods of the iterator are code of their own
    auto next = [&iterator, xsink] () -> bool {
        QoreConversionCodeScope code_scope;
        QoreUncheckedConversionHelper checked(false);
        return iterator.next(xsink);
    };
    auto get_value = [&iterator, xsink] () -> QoreValue {
        QoreConversionCodeScope code_scope;
        QoreUncheckedConversionHelper checked(false);
        return iterator.getValue(xsink);
    };

    ReferenceHolder<QoreListNode> list(new QoreListNode(value_type), xsink);
    size_t i = 0;
    while (next()) {
        if (xsink && *xsink) {
            err = true;
            return true;
        }
        if (i && !(i % 100) && qore_check_cancel(xsink, "hard-list iterator materialization")) {
            err = true;
            return true;
        }

        QoreValue value = get_value();
        if (xsink && *xsink) {
            err = true;
            return true;
        }
        if (policy.push(**list, value, xsink)) {
            err = true;
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while materializing iterator element %lu into type 'list<%s>')",
                    i, QoreTypeInfo::getName(value_type));
            }
            return true;
        }
        ++i;
    }
    if (xsink && *xsink) {
        err = true;
        return true;
    }

    // room for the save first: the list replaces the value before it is saved (qore#8081)
    if (lvhelper) {
        lvhelper->reserveTemp();
    }
    AbstractQoreNode* old = n.assign(list.release());
    if (lvhelper) {
        lvhelper->saveTemp(old);
    } else {
        discard(old, xsink);
        if (xsink && *xsink) {
            err = true;
            return true;
        }
    }
    return true;
}

static bool qore_complex_buffer_accepts_runtime(const QoreTypeInfo* target_ti, const QoreBufferNode& source,
        bool& needs_nullable_copy) {
    needs_nullable_copy = false;
    const QoreComplexBufferTypeInfo* target = QoreTypeInfo::getComplexBufferType(target_ti);
    if (!target || target->getBufferElementType() != source.getElementType()) {
        return false;
    }
    if (target->hasNullableElements() == source.hasNullableElements()) {
        return true;
    }
    if (target->hasNullableElements() && !source.hasNullableElements()) {
        needs_nullable_copy = true;
        return true;
    }
    return false;
}

//! Returns true if a type's conversion left a value as it was: the same node, or the same type and bits
/** A value compared with itself: a float NaN is unchanged, although it is not equal to itself
*/
static bool qore_value_unchanged_by_conversion(const QoreValue& orig, const QoreValue& conv) {
    if (orig.hasNode() || conv.hasNode()) {
        return orig.getInternalNode() == conv.getInternalNode();
    }
    if (orig.getType() != conv.getType()) {
        return false;
    }
    if (orig.getType() == NT_FLOAT) {
        double a = orig.getAsFloat();
        double b = conv.getAsFloat();
        return !memcmp(&a, &b, sizeof(double));
    }
    return orig.isEqualHard(conv);
}

bool QoreTypeSpec::acceptInput(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const QoreAcceptSpec& accept,
        const char* arg_type, bool obj, int param_num, const char* param_name, QoreValue& n,
        LValueHelper* lvhelper) const {
    return acceptInputImpl(xsink, typeInfo, accept, arg_type, obj, param_num, param_name, n, lvhelper,
        DefaultTypeFilterPolicy{});
}

namespace {
//! Carries only a declaration's initializer coercion; the expression and storage retain their original metadata.
class QoreInitializerFilterTypeInfo : public QoreTypeInfo {
public:
    QoreInitializerFilterTypeInfo(const QoreTypeInfo* declared_type, LexicalSemanticPolicy policy,
            bool instance_member)
            : QoreTypeInfo(QoreTypeInfo::getName(declared_type),
                q_accept_vec_t{{QoreInitializerFilterTypeSpec(this), nullptr}}, q_return_vec_t{{NT_ALL}}),
              declared_type(declared_type), policy(policy), instance_member(instance_member) {
        // Generic substitution belongs to the lexical conversion entry below. The ordinary initialization
        // sequence still substitutes its one type pointer, as before, without detecting a descriptor first.
        setContainsTypeParameterCache(false);
    }

    void filter(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num, const char* param_name,
            QoreValue& value, LValueHelper* lvhelper) const {
        // Instance initialization already installs the object's constructor context. Hashdecl specialization
        // rebinds the descriptor to its substituted member type before any default is evaluated.
        const QoreTypeInfo* target = declared_type;
        if (instance_member) {
            const QoreObject* object = runtime_get_stack_object();
            assert(object);
            // The caller's receiver remains active until the constructor's call frame is installed. Use the
            // object being initialized explicitly, just as the canonical initMember() entry does.
            // (an object of a class without type arguments gives those of the generic classes that it inherits:
            // qore#6027)
            const qore_object_private* opriv = qore_object_private::get(*object);
            target = qore_substitute_type_params_if_needed(declared_type,
                opriv->instantiated_type ? opriv->instantiated_type.get() : opriv->theclass->getTypeInfo());
        }
        if (QoreTypeInfo::hasType(target)) {
            target->acceptInputIntern(xsink, arg_type, obj, param_num, param_name, value, policy, lvhelper);
        } else if (target != autoTypeInfo) {
            QoreTypeInfo::stripTypeInfo(value, xsink, lvhelper);
        }
    }

private:
    const QoreTypeInfo* declared_type;
    const LexicalSemanticPolicy policy;
    const bool instance_member;

    bool canConvertToScalarImpl() const override {
        return false;
    }
};
}

std::shared_ptr<const QoreTypeInfo> qore_make_initializer_filter(const QoreTypeInfo* type_info,
        LexicalSemanticPolicy policy, bool instance_member) {
    if (!policy.needsFilter() || !QoreTypeInfo::hasType(type_info)) {
        return {};
    }
    return std::make_shared<QoreInitializerFilterTypeInfo>(type_info, policy, instance_member);
}

bool QoreTypeSpec::acceptsEnumDecl(const QoreEnumDecl* ed) const {
    assert(typespec == QTS_ENUM);
    return ed == uEd() || qore_enum_decl_private::get(*ed)->parseEqual(*qore_enum_decl_private::get(*uEd()));
}

//! returns true if the type has an enum type that accepts the enum value \a n (qore#6277)
static bool qore_type_info_has_enum_spec_for(const QoreTypeInfo& typeInfo, const QoreValue& n) {
    assert(n.isEnum());
    const QoreEnumDecl* ed = n.getEnumMember()->getEnumDecl();
    for (auto& t : typeInfo.getAcceptSpecs()) {
        if (t.spec.getTypeSpec() == QTS_ENUM && t.spec.acceptsEnumDecl(ed)) {
            return true;
        }
    }
    return false;
}

bool QoreTypeInfo::unionHasEnumTypeFor(const QoreTypeInfo* ti, const QoreValue& n) {
    return n.isEnum() && getUnionType(ti) && qore_type_info_has_enum_spec_for(*ti, n);
}

//! returns true if \a n, of base type \a t, is a value that a type takes as no value (see QoreTypeInfo::isDeadValue())
/** inline, as it is part of the type check of every object, list and hash that a type checks at run time: a deleted
    object and a list or hash freed under a weak reference (or a copy of one) are no value (qore#7760)
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_value_is_dead(const QoreValue& n, qore_type_t t) {
    // the node is read directly: the value of an object, a list or a hash is always a node (an enum value has the
    // type of its base type, which is int, string, float or number)
    if (t == NT_OBJECT) {
        return !qore_object_private::isValidInline(static_cast<const QoreObject*>(n.getPtr()));
    }
    // a list or hash freed under a weak reference, or a copy of one, cannot be changed (qore#7198)
    return (t == NT_LIST || t == NT_HASH) && qore_container_is_freed(n.getPtr(), t);
}

bool QoreTypeInfo::isDeadValue(const QoreValue& n) {
    return qore_value_is_dead(n, n.getType());
}

bool QoreTypeInfo::isDeadValue(const QoreValue& n, qore_type_t t) {
    return qore_value_is_dead(n, t);
}

//! checks the target of a weak reference that an lvalue holds for the binding of a reference to it (qore#7433)
/** The weak reference has the type of its target: the target is checked as the assignment of the reference's type
    checks it, and the lvalue keeps the weak reference.  A destroyed object is its target, as when a weak reference is
    read, and as for an lvalue that holds a destroyed object.  A target that the type would convert to another value
    (ex: a hash<string, int> for a reference<hash>) is refused, as the weak reference would not designate the converted
    value.

    @param weak the weak reference
    @param target set to the target, with a reference of its own; the caller releases it (with no lvalue lock held,
    qore#7391: the release of the last reference to the target runs its destructors)
    @param conv set to the target converted by the type, with a reference of its own; released as \a target

    @return 0 if the target is accepted as it is, -1 if an exception was raised
*/
template <typename FilterPolicy>
static __attribute__((noinline)) int qore_reference_bind_weak_check(const QoreTypeInfo* target_ti,
        const QoreValue& weak, FilterPolicy policy, ValueHolder& target, ValueHolder& conv, ExceptionSink* xsink) {
    switch (weak.getType()) {
        case NT_WEAKREF:
            // the object, also if it has been destroyed
            if (QoreObject* obj = weak.get<const WeakReferenceNode>()->get()) {
                target = QoreValue(obj).refSelf();
            }
            break;
        case NT_WEAKREF_HASH:
            // a hash freed under the weak reference is an empty one
            target = QoreValue(weak.get<const WeakHashReferenceNode>()->lock());
            break;
        default:
            assert(weak.getType() == NT_WEAKREF_LIST);
            // a list freed under the weak reference is an empty one
            target = QoreValue(weak.get<const WeakListReferenceNode>()->lock());
            break;
    }
    conv = target->refSelf();
    policy.assignment(target_ti, "<reference>", *conv, xsink);
    if (*xsink) {
        return -1;
    }
    if (!qore_value_unchanged_by_conversion(*target, *conv)) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "<reference> expects type '%s', but got a weak reference to type "
            "'%s', which the type would convert to another value that the weak reference does not designate",
            QoreTypeInfo::getName(target_ti), target->getFullTypeName());
        return -1;
    }
    return 0;
}

#ifdef DEBUG
std::atomic<qore_dbg_reference_bind_hook_t> qore_dbg_reference_bind_hook{nullptr};
std::atomic<bool> qore_dbg_reference_bind_strict{false};
#endif

//! Binds the reference \a r to the reference type of \a target_ti with no lvalue lock held (qore#7391)
/** The value of the referenced lvalue is checked or converted to \a target_ti and written back if the conversion
    changed it.  A store of the write-back that records references of its own (its lvalue's type can bind references)
    is made again after they have been bound, as any other store.
*/
template <typename FilterPolicy>
static void qore_reference_bind_unlocked(ReferenceNode* r, const QoreTypeInfo* target_ti, ExceptionSink* xsink,
        FilterPolicy policy) {
    // a reference that an outer bind of this thread is binding to the same type is left to it: a cycle of references
    // ends here
    if (QoreReferenceBindFrame::active(r, target_ti)) {
        return;
    }
#ifdef DEBUG
    // a test checks that no lvalue lock is held here and makes threads bind at the same time
    // (dbg_reference_bind_rendezvous())
    if (qore_dbg_reference_bind_hook_t hook = qore_dbg_reference_bind_hook.load()) [[unlikely]] {
        // the bind is not made under the locks held: it could deadlock
        if (hook(qore_lvalue_write_locks_held)) {
            if (xsink) {
                xsink->raiseException("DBG-REFERENCE-BIND-HELD", "a reference element was bound while the thread held "
                    "%d lvalue write lock(s)", qore_lvalue_write_locks_held);
            }
            return;
        }
    }
    // a store path that binds under an lvalue lock is a bug: a test that arms dbg_reference_bind_strict() gets an
    // exception for it, any other bind fails the assertion
    if (qore_lvalue_write_locks_held && qore_dbg_reference_bind_strict.load(std::memory_order_relaxed)) {
        if (xsink) {
            xsink->raiseException("DBG-REFERENCE-BIND-HELD", "a reference element was bound while the thread held %d "
                "lvalue write lock(s)", qore_lvalue_write_locks_held);
        }
        return;
    }
    assert(!qore_lvalue_write_locks_held);
#endif
    QoreReferenceBindFrame frame(r, target_ti);
    // a check that runs with a probe installed binds no reference itself
    QoreReferenceBindProbeSuspend suspend;

    // issue #2891: do not create a value in the source reference if none already exists
    // do not process if there is no type restriction
    // the value read from the lvalue is assigned back to the same lvalue in order to apply the
    // reference's type restriction (which can fold container value types); remember the node so
    // that the recursive-reference scan can be skipped when nothing changed.  Every path that
    // replaces the value hands the old one to LValueHelper::saveTemp(), which defers the
    // dereference to the helper's destructor, so this pointer is still backed by a live reference
    // at the comparison below and its address cannot have been reused
    // returns the result of the assignment: -1 if the value was not stored, because of an exception or because the
    // store is made again (see QoreBindRetry)
    QoreBindRetry retry;
    // the value read by the round whose value was converted with no lock held (qore#9670)
    ValueHolder converted_from(xsink);
    // true if the lvalue has another value than the one that was converted: the bind starts again with that value
    bool changed = false;
    auto assign_back = [target_ti, policy, xsink, &retry, &converted_from, &changed](LValueHelper& lvh) -> int {
        QoreValue val = lvh.getReferencedValue();
        if (retry.hasConversion()) [[unlikely]] {
            bool same = val.rawBits() == converted_from->rawBits();
            if (same) {
                // the same list or hash can have been changed in place through a weak reference meanwhile
                same = qore_weak_read_value_unchanged(val, retry.getOperand(), xsink);
                if (*xsink) {
                    lvh.saveTemp(val);
                    return -1;
                }
            }
            if (!same) {
                lvh.saveTemp(val);
                changed = true;
                return -1;
            }
            const AbstractQoreNode* orig = val.getInternalNode();
            lvh.saveTemp(val);
            lvh.setTypeInfo(target_ti);
            const int rc = policy.assign(lvh, retry.hasValue() ? retry.takeValue()
                : retry.getConverted().refSelf(), "<reference>");
            if (!rc && lvh.getInternalNode() == orig) {
                lvh.suppressObjectScan();
            }
            return rc;
        }
        if (val.isNothing()) {
            return 0;
        }
        const AbstractQoreNode* orig = val.getInternalNode();
        lvh.setTypeInfo(target_ti);
        int rc = policy.assign(lvh, val, "<reference>");
        if (!rc && orig && lvh.getInternalNode() == orig) {
            // the identical node is still in place, so the set of objects reachable from the
            // lvalue cannot have changed; skip the cycle scan, which would otherwise walk the
            // entire reachable object graph on every reference argument binding
            lvh.suppressObjectScan();
        }
        if (rc && retry.isConversionPending()) [[unlikely]] {
            // nothing was stored: the lvalue, whose lock is held, still has the value
            converted_from = lvh.getReferencedValue();
        }
        return rc;
    };
    unsigned restarts = 0;
    // called with no lvalue lock held; returns true if the store is made again
    auto again = [&]() -> bool {
        if (!changed) [[likely]] {
            return retry.again();
        }
        changed = false;
        retry.restart();
        converted_from = QoreValue();
        if (++restarts > QoreBindRetry::MaxRounds) {
            xsink->raiseException("REFERENCE-BIND-ERROR", "the value of the referenced lvalue changed each time it was "
                "converted for the type of the reference");
            return false;
        }
        return true;
    };

    // the write-back is a store: one whose check records references of the value of the referenced lvalue is made
    // again after they have been bound; the lvalue is resolved again for each round, as for any use of the reference
    do {
        // the variable is resolved for reading first: one that the reference cannot write, such as a
        // read-only import, is left as it is when its value already has the reference's type
        // (qore#5664)
        std::optional<LValueHelper> lvh;
        lvh.emplace(*r, xsink, LValueHelper::ReadAccess(), true);
        if (*lvh) {
            qore_type_t vt = lvh->getType();
            if (vt == NT_WEAKREF || vt == NT_WEAKREF_HASH || vt == NT_WEAKREF_LIST) [[unlikely]] {
                // the variable keeps a weak reference whose target is accepted (qore#7433): nothing is written, and
                // the target is checked after the variable's lock has been released, as the check can bind the
                // references of the target and the release of the references taken for it can run destructors
                ValueHolder val(lvh->getReferencedValue(), xsink);
                lvh.reset();
                ValueHolder target(xsink);
                ValueHolder conv(xsink);
                qore_reference_bind_weak_check(target_ti, *val, policy, target, conv, xsink);
                break;
            }
        }
        if (*lvh && lvh->isWriteProtected()) {
            bool needs_write = false;
            {
                ValueHolder val(lvh->getReferencedValue(), xsink);
                // the variable's lock is released before the value is converted, as for an assignment
                lvh.reset();
                if (!val->isNothing()) {
                    // the value is converted as the assignment below would convert it: a value that the
                    // type rejects raises the same error as for a variable that can be written, and only
                    // a value that the conversion changes has to be written back
                    ValueHolder conv(val->refSelf(), xsink);
                    policy.assignment(target_ti, "<reference>", *conv, xsink);
                    if (!*xsink) {
                        needs_write = !qore_value_unchanged_by_conversion(*val, *conv);
                    }
                }
            }
            if (needs_write && !*xsink) {
                // the value has to be changed: resolving the variable for writing raises the exception
                // that says why it cannot be, unless it has become writable in the meantime
                lvh.emplace(*r, xsink, true);
                if (*lvh) {
                    lvh->setBindRetry(retry);
                    if (assign_back(*lvh)) {
                        continue;
                    }
                }
            }
        } else if (*lvh) {
            lvh->setBindRetry(retry);
            if (assign_back(*lvh)) {
                continue;
            }
        }
        break;
    } while (again());
}

//! Records the reference \a r found by the check of a store that holds an lvalue lock (qore#7391)
/** A probe that verifies (the probe of a container operation whose values were checked before it) refuses a reference
    that needs a bind: the check raises REFERENCE-BIND-ERROR then, and the operation does not store the value
*/
template <typename FilterPolicy>
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_reference_bind_record(QoreReferenceBindProbe& probe,
        ReferenceNode* r, const QoreTypeInfo* target_ti, FilterPolicy policy, ExceptionSink* xsink) {
    bool ok;
    if constexpr (std::is_base_of<LexicalTypeFilterPolicy, FilterPolicy>::value) {
        ok = probe.record(r, target_ti, policy.policy, true);
    } else {
        static_assert(std::is_base_of<DefaultTypeFilterPolicy, FilterPolicy>::value, "a filter policy of a check");
        ok = probe.record(r, target_ti, LexicalSemanticPolicy(), false);
    }
    if (!ok && xsink) {
        xsink->raiseException("REFERENCE-BIND-ERROR", "a reference element of a value stored into a locked container "
            "needs a bind to type '%s' that the check made before the container was changed did not find",
            QoreTypeInfo::getName(target_ti));
    }
}

//! Binds or records the reference \a r accepted by the check of a reference type (qore#7391)
/** Out of line, so that the check of a value of any other type in QoreTypeSpec::acceptInputImpl() executes no
    instruction of the bind and keeps the register and stack use that it has without it: the check of a store that
    holds an lvalue lock records the reference, which the store binds after it has released the lock, and any other
    check binds it here
*/
template <typename FilterPolicy>
static QORE_INTERN_NOINLINE void qore_reference_bind_accepted(ReferenceNode* r, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink, FilterPolicy policy) {
    if (QoreReferenceBindProbe* probe = qore_reference_bind_probe) [[unlikely]] {
        const size_t recorded = probe->pairs.size();
        qore_reference_bind_record(*probe, r, target_ti, policy, xsink);
        if (!probe->bindsNow() || probe->pairs.size() == recorded) {
            return;
        }
        // the conversion of the operand of a store, made with no lock held (qore#9670): bound in the order of the
        // elements, and recorded, so that the store does not bind it again
        QoreReferenceBindProbeSuspend suspend;
        qore_reference_bind_unlocked(r, target_ti, xsink, policy);
        return;
    }
    qore_reference_bind_unlocked(r, target_ti, xsink, policy);
}

void qore_reference_bind_pair(const QoreReferenceBindPair& pair, ExceptionSink* xsink) {
    if (pair.lexical) {
        qore_reference_bind_unlocked(pair.ref, pair.type, xsink, LexicalTypeFilterPolicy{pair.policy});
    } else {
        qore_reference_bind_unlocked(pair.ref, pair.type, xsink, DefaultTypeFilterPolicy{});
    }
}

//! returns true if the type has a list type that is no softlist: an iterator is read to make such a list
static bool type_has_list(const QoreTypeInfo* ti) {
    for (const auto& a : ti->getAcceptSpecs()) {
        if (a.spec.getTypeSpec() == QTS_COMPLEXLIST) {
            return true;
        }
    }
    return false;
}

bool QoreTypeInfo::storeCheckWalk(const QoreTypeInfo* ti, std::vector<const void*>& seen, bool& nested) {
    // looks at a type that ti stores values with; returns true if the walk is over: a type that can bind a reference
    auto look = [&](const QoreTypeInfo* element) -> bool {
        if (!hasType(element)) {
            return false;
        }
        const signed char c = getStoreCheck(element);
        if (c >= 0) {
            if (c == StoreCheckIterator || c == StoreCheckNestedIterator) {
                nested = true;
            }
            return c == StoreCheckBind;
        }
        // also for the type that the walk started from, which a hashdecl that refers to itself reaches again: its
        // values are stored inside a value of the type then
        if (!nested && type_has_list(element)) {
            nested = true;
        }
        if (std::find(seen.begin(), seen.end(), element) != seen.end()) {
            return false;
        }
        seen.push_back(element);
        return storeCheckWalk(element, seen, nested);
    };
    for (const auto& a : ti->getAcceptSpecs()) {
        const QoreTypeSpec& spec = a.spec;
        switch (spec.getTypeSpec()) {
            case QTS_COMPLEXREF:
            case QTS_COMPLEXHARDREF:
                return true;

            case QTS_COMPLEXLIST:
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXSOFTLIST:
                if (look(spec.getElementType())) {
                    return true;
                }
                break;

            case QTS_HASHDECL: {
                const TypedHashDecl* hd = spec.getHashDecl();
                if (std::find(seen.begin(), seen.end(), hd) != seen.end()) {
                    break;
                }
                seen.push_back(hd);
                // the inherited members are members, too
                for (const TypedHashDecl* d = hd; d; d = typed_hash_decl_private::get(*d)->getParentHashDecl()) {
                    for (const auto& m : typed_hash_decl_private::get(*d)->getMembers().member_list) {
                        if (look(m.second->getTypeInfo())) {
                            return true;
                        }
                    }
                }
                break;
            }

            // the type argument of a type parameter or a wildcard, and the type of an initializer's conversion
            // descriptor, are not known here: their check is assumed to bind
            case QTS_TYPEPARAM:
            case QTS_WILDCARD:
            case QTS_INITIALIZER_FILTER:
                return true;

            default:
                break;
        }
    }
    return false;
}

signed char QoreTypeInfo::getStoreCheckIntern(const QoreTypeInfo* ti) {
    signed char c = getStoreCheck(ti);
    if (c >= 0) {
        return c;
    }
    c = StoreCheckPlain;
    if (hasType(ti)) {
        // the result is what the types that can be reached hold, whatever the order in which they are reached; only
        // the type that the walk started from is cached
        std::vector<const void*> seen {ti};
        bool nested = false;
        if (storeCheckWalk(ti, seen, nested)) {
            c = StoreCheckBind;
        } else if (nested) {
            c = StoreCheckNestedIterator;
        } else if (type_has_list(ti)) {
            // see qore_type_materialize_iterator_to_list()
            c = StoreCheckIterator;
        }
    }
    if (!typed_hash_decl_private::initInProgress()) {
        ti->store_check_cache.store(c, std::memory_order_relaxed);
    }
    return c;
}

bool QoreTypeInfo::storeNeedsProbeIntern(const QoreTypeInfo* ti, const QoreTypeInfo* cti, const QoreValue& operand,
        bool merge, bool no_value) {
    signed char c = getStoreCheck(ti);
    if (c < 0) {
        c = getStoreCheckIntern(ti);
    }
    if (c == StoreCheckPlain || c == StoreCheckBind) {
        return c == StoreCheckBind;
    }
    // with StoreCheckIterator only a value that is an iterator itself is read
    if (!merge) {
        return (c == StoreCheckNestedIterator ? storeMayReadIterator(ti, operand) : operand.getType() == NT_OBJECT)
            && storeReadsIterator(ti, operand);
    }
    // a list takes a hash as an element, not its members
    const bool element = ti != cti && c == StoreCheckNestedIterator;
    if (no_value && operand.getType() == NT_HASH) {
        // an lvalue with no value whose type is a list (ti is its type then, not that of the elements): the operation
        // makes the list and adds the hash as an element
        const QoreTypeInfo* eti = getReturnComplexListOrNothing(cti);
        if (eti && eti != ti && storeMayReadIterator(eti, operand) && storeReadsIterator(eti, operand)) [[unlikely]] {
            return true;
        }
    }
    if (!storeMayReadIterator(cti, operand)) {
        // the usual operand: a container without an object
        return element && storeMayReadIterator(ti, operand) && operand.getType() == NT_HASH
            && storeReadsIterator(ti, operand);
    }
    switch (operand.getType()) {
        case NT_OBJECT:
            // an element, or an object whose members are merged into a hash
            return true;
        case NT_LIST:
            return storeReadsIterator(cti, operand);
        case NT_HASH:
            return storeReadsIterator(cti, operand) || (element && storeReadsIterator(ti, operand));
        default:
            return false;
    }
}

//! returns true if weak references designate a container, given its weak_holders word
/** Another thread can change such a container in place while it is read (see QoreWeakReadGuard), so the functions that
    only tell if storeReadsIterator() has to be called do not look into it: they return what makes the store call it,
    and it takes the lock of these changes (qore#9670)
*/
static QORE_INTERN_ALWAYS_INLINE bool store_container_is_designated(const std::atomic<unsigned>& holders) {
    return holders.load(std::memory_order_seq_cst);
}

//! returns true if an entry of a container is an object: an ordinary value is looked at in place, any other by its tag
static inline bool store_entry_is_object(const QoreValue& v) {
    return v.isPlainPointer() ? v.getPtr()->getType() == NT_OBJECT : v.isOpaqueObject();
}

//! valueMayHoldIterator() for an entry of a container; the usual entries need no call
static QORE_INTERN_ALWAYS_INLINE bool store_entry_may_hold_iterator(const QoreValue& v, unsigned& entries) {
    if (v.isPlainPointer()) [[likely]] {
        switch (v.getPtr()->getType()) {
            case NT_OBJECT:
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH:
                return true;
            case NT_LIST:
            case NT_HASH:
                return QoreTypeInfo::valueMayHoldIterator(v, entries);
            default:
                return false;
        }
    }
    return v.isOpaque();
}

bool QoreTypeInfo::valueMayHoldIterator(const QoreValue& n, unsigned& entries) {
    if (!n.isPlainPointer()) {
        // opaque references are rare: not looked at
        return n.isOpaque();
    }
    const AbstractQoreNode* node = n.getPtr();
    switch (node->getType()) {
        case NT_OBJECT:
        // a container that a weak reference designates is not looked at, see storeReadsIterator()
        case NT_WEAKREF_LIST:
        case NT_WEAKREF_HASH:
            return true;
        case NT_LIST: {
            const qore_list_private* lp = qore_list_private::get(*reinterpret_cast<const QoreListNode*>(node));
            if (store_container_is_designated(lp->weak_holders) || lp->length > entries) {
                return true;
            }
            entries -= lp->length;
            for (const QoreValue* v = lp->entry, * end = v + lp->length; v != end; ++v) {
                if (store_entry_may_hold_iterator(*v, entries)) {
                    return true;
                }
            }
            return false;
        }
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*reinterpret_cast<const QoreHashNode*>(node));
            if (store_container_is_designated(hp->weak_holders)) {
                return true;
            }
            for (const HashMember* m : hp->member_list) {
                if (!entries || store_entry_may_hold_iterator(m->val, --entries)) {
                    return true;
                }
            }
            return false;
        }
        default:
            return false;
    }
}

bool QoreTypeInfo::storeMayReadIterator(const QoreTypeInfo* ti, const QoreValue& n) {
    // the usual types: one look at each entry, in a function that calls no other one
    if (n.isPlainPointer()) [[likely]] {
        const AbstractQoreNode* node = n.getPtr();
        const unsigned char entries = ti->store_entries_cache.load(std::memory_order_relaxed);
        if (node->getType() == NT_HASH) {
            const qore_hash_private* hp = qore_hash_private::get(*reinterpret_cast<const QoreHashNode*>(node));
            if (store_container_is_designated(hp->weak_holders)) [[unlikely]] {
                return true;
            }
            // a value of the type itself is not converted, however many entries it has
            if (hp->complexTypeInfo == ti) {
                return false;
            }
            if (entries & StoreEntriesHash) {
                if (!hp->obj_count) [[likely]] {
                    // no member holds an object strongly, as the collector counts each one: only an opaque reference
                    // can give one
                    for (const HashMember* m : hp->member_list) {
                        assert(m->val.isOpaque() || m->val.getType() != NT_OBJECT);
                        if (m->val.isOpaqueObject()) [[unlikely]] {
                            return true;
                        }
                    }
                    return false;
                }
                // the tests are separate branches in both loops, which is faster than one joined value
                for (const HashMember* m : hp->member_list) {
                    if (m->val.isPlainPointer()) [[likely]] {
                        if (m->val.getPtr()->getType() == NT_OBJECT) {
                            return true;
                        }
                        continue;
                    }
                    if (m->val.isOpaqueObject()) {
                        return true;
                    }
                }
                return false;
            }
        } else if (node->getType() == NT_LIST) {
            const qore_list_private* lp = qore_list_private::get(*reinterpret_cast<const QoreListNode*>(node));
            if (store_container_is_designated(lp->weak_holders)) [[unlikely]] {
                return true;
            }
            if (lp->complexTypeInfo.get() == ti) {
                return false;
            }
            if (entries & StoreEntriesList) {
                if (!lp->obj_count) [[likely]] {
                    // as for a hash
                    for (const QoreValue* v = lp->entry, * end = v + lp->length; v != end; ++v) {
                        assert(v->isOpaque() || v->getType() != NT_OBJECT);
                        if (v->isOpaqueObject()) [[unlikely]] {
                            return true;
                        }
                    }
                    return false;
                }
                for (const QoreValue* v = lp->entry, * end = v + lp->length; v != end; ++v) {
                    if (v->isPlainPointer()) [[likely]] {
                        if (v->getPtr()->getType() == NT_OBJECT) {
                            return true;
                        }
                        continue;
                    }
                    if (v->isOpaqueObject()) {
                        return true;
                    }
                }
                return false;
            }
        }
    }
    size_t entries = StoreNestedEntriesMax;
    return storeMayReadIteratorIntern(ti, n, 4, entries);
}

//! returns true if a member's value is no container, or a small one without an object: no type has to be looked up
/** Such a value holds at most StoreEntriesPlain entries itself, and at most sixteen in the containers in it
*/
static QORE_INTERN_ALWAYS_INLINE bool store_member_is_plain(const QoreValue& v) {
    if (!v.isPlainPointer()) {
        return !v.isOpaque();
    }
    constexpr size_t max = QoreTypeInfo::StoreEntriesPlain;
    unsigned entries = 16;
    auto entry_is_plain = [&entries](const QoreValue& e) -> bool {
        return !store_entry_may_hold_iterator(e, entries);
    };
    const AbstractQoreNode* node = v.getPtr();
    switch (node->getType()) {
        case NT_OBJECT:
        case NT_WEAKREF_LIST:
        case NT_WEAKREF_HASH:
            return false;
        case NT_LIST: {
            const qore_list_private* lp = qore_list_private::get(*reinterpret_cast<const QoreListNode*>(node));
            return !store_container_is_designated(lp->weak_holders) && lp->length <= max
                && std::all_of(lp->entry, lp->entry + lp->length, entry_is_plain);
        }
        case NT_HASH: {
            const qore_hash_private* hp = qore_hash_private::get(*reinterpret_cast<const QoreHashNode*>(node));
            return !store_container_is_designated(hp->weak_holders) && hp->size() <= max
                && std::all_of(hp->member_list.begin(), hp->member_list.end(),
                [&](const HashMember* m) { return entry_is_plain(m->val); });
        }
        default:
            return true;
    }
}

bool QoreTypeInfo::storeValueIsPlain(const QoreValue& n) {
    return store_member_is_plain(n);
}

bool QoreTypeInfo::storeValuesArePlain(const QoreHashNode& h) {
    if (store_container_is_designated(qore_hash_private::get(h)->weak_holders)) {
        return false;
    }
    for (const HashMember* m : qore_hash_private::get(h)->member_list) {
        if (!store_member_is_plain(m->val)) {
            return false;
        }
    }
    return true;
}

const TypedHashDecl* QoreTypeInfo::storeHashDecl(const QoreTypeInfo* ti) {
    if (const TypedHashDecl* hd = getUniqueReturnHashDecl(ti)) {
        return hd;
    }
    // an or-nothing type returns the hashdecl and NOTHING; found without get_or_nothing_base_type(), which looks for
    // the types in maps
    if (ti && ti->return_vec.size() == 2 && parseAcceptsReturns(ti, NT_NOTHING)) {
        for (const auto& r : ti->return_vec) {
            if (const TypedHashDecl* hd = r.spec.getHashDecl()) {
                return hd;
            }
        }
    }
    return nullptr;
}

bool QoreTypeInfo::storeMayReadIteratorHashDecl(const TypedHashDecl* hd, const QoreHashNode& h, unsigned depth,
        size_t& nested) {
    const typed_hash_decl_private* hdp = typed_hash_decl_private::get(*hd);
    for (const HashMember* m : qore_hash_private::get(h)->member_list) {
        if (store_member_is_plain(m->val)) {
            continue;
        }
        // a key that the hashdecl does not declare is refused
        const HashDeclMemberInfo* mi = hdp->findMember(m->key.c_str());
        if (!mi) {
            continue;
        }
        const signed char c = getStoreCheck(mi->getTypeInfo());
        if (c == StoreCheckIterator) {
            // only an iterator itself is read
            if (store_entry_is_object(m->val)) {
                return true;
            }
            continue;
        }
        // a hash is not converted to the hashdecl of a member's type (see storeReadsIterator())
        if (c != StoreCheckPlain && !(m->val.getType() == NT_HASH && storeHashDecl(mi->getTypeInfo()))
                && (c < 0 || !depth || storeMayReadIteratorNested(mi->getTypeInfo(), m->val, depth - 1, nested))) {
            return true;
        }
    }
    return false;
}

bool QoreTypeInfo::storeMayReadIteratorNested(const QoreTypeInfo* ti, const QoreValue& n, unsigned depth,
        size_t& nested) {
    const qore_type_t nt = n.getType();
    // before the size is read: another thread can change a container that weak references designate (qore#9670)
    if ((nt == NT_LIST && store_container_is_designated(
                qore_list_private::get(*n.get<const QoreListNode>())->weak_holders))
        || (nt == NT_HASH && store_container_is_designated(
                qore_hash_private::get(*n.get<const QoreHashNode>())->weak_holders))) {
        return true;
    }
    const size_t size = nt == NT_LIST ? n.get<const QoreListNode>()->size()
        : (nt == NT_HASH ? n.get<const QoreHashNode>()->size() : 0);
    // an empty container counts, too
    if (size >= nested) {
        return true;
    }
    nested -= size + 1;
    return storeMayReadIteratorIntern(ti, n, depth, nested);
}

bool QoreTypeInfo::storeMayReadIteratorIntern(const QoreTypeInfo* ti, const QoreValue& n, unsigned depth,
        size_t& nested) {
    const qore_type_t nt = n.getType();
    if (nt != NT_HASH && nt != NT_LIST) {
        return nt == NT_OBJECT || nt == NT_WEAKREF_LIST || nt == NT_WEAKREF_HASH;
    }
    if (store_container_is_designated(nt == NT_LIST
            ? qore_list_private::get(*n.get<const QoreListNode>())->weak_holders
            : qore_hash_private::get(*n.get<const QoreHashNode>())->weak_holders)) {
        return true;
    }
    // a value of the type itself is not converted
    const QoreTypeInfo* vt = nt == NT_LIST
        ? n.get<const QoreListNode>()->getTypeInfo()
        : n.get<const QoreHashNode>()->getTypeInfo();
    if (vt == ti) {
        return false;
    }
    // a small hash of small values without an object needs no look at the types of its members; an untyped one is looked
    // at before the types that ti accepts.  The first hash is always looked at with the types: the look that it finds
    // for the type (StoreEntriesHash) costs less than this one
    bool small_hash = nt == NT_HASH && n.get<const QoreHashNode>()->size() <= StoreEntriesPlain
        && (ti->store_entries_cache.load(std::memory_order_relaxed) & StoreEntriesHashKnown);
    if (small_hash && (!vt || vt == hashTypeInfo || vt == autoHashTypeInfo)) {
        if (storeValuesArePlain(*n.get<const QoreHashNode>())) {
            return false;
        }
        small_hash = false;
    }
    // the type of the elements or members, or the hashdecl, if only one of the types that ti accepts converts the value
    const QoreTypeInfo* eti = nullptr;
    const TypedHashDecl* hd = nullptr;
    // true if there are more, or one that stores the values with other types: only the value is looked at then
    bool any = false;
    for (const auto& a : ti->getAcceptSpecs()) {
        switch (a.spec.getTypeSpec()) {
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXHASH:
                if ((a.spec.getTypeSpec() == QTS_COMPLEXLIST) == (nt == NT_LIST)) {
                    any = any || eti || hd;
                    eti = a.spec.getElementType();
                }
                break;

            case QTS_HASHDECL:
                if (nt == NT_HASH) {
                    any = any || eti || hd;
                    hd = a.spec.getHashDecl();
                }
                break;

            case QTS_COMPLEXSOFTLIST:
                any = true;
                break;

            default:
                break;
        }
    }
    if (any) {
        unsigned entries = StoreEntriesMax;
        return valueMayHoldIterator(n, entries);
    }
    // nor is a value of the only type for it, as the one of an or-nothing type: the same hashdecl or type of the entries
    if (hd && n.get<const QoreHashNode>()->getHashDecl() == hd) {
        return false;
    }
    if (eti && eti == (nt == NT_LIST ? getUniqueReturnComplexList(vt) : getUniqueReturnComplexHash(vt))) {
        return false;
    }
    // the values of a small typed hash of another type
    if (small_hash && storeValuesArePlain(*n.get<const QoreHashNode>())) {
        return false;
    }
    // returns true if the result for the entries is the same for every value of the type, and is not known: an
    // or-nothing type has two types whose values are not converted, so nothing but that is known of it
    auto entries_unknown = [ti](unsigned char bit) -> bool {
        if (ti->store_entries_cache.load(std::memory_order_relaxed) & (bit | StoreEntriesOrNothing)) {
            return false;
        }
        if (get_or_nothing_base_type(ti) == ti) {
            return true;
        }
        ti->store_entries_cache.fetch_or(StoreEntriesOrNothing, std::memory_order_relaxed);
        return false;
    };
    // the answers that depend on the members of a hashdecl are not kept while one is being initialized
    auto note_entries = [ti](unsigned char bits) {
        if (!typed_hash_decl_private::initInProgress()) {
            ti->store_entries_cache.fetch_or(bits, std::memory_order_relaxed);
        }
    };
    auto note_hash_known = [ti, nt, &note_entries]() {
        if (nt == NT_HASH && !(ti->store_entries_cache.load(std::memory_order_relaxed) & StoreEntriesHashKnown)) {
            note_entries(StoreEntriesHashKnown);
        }
    };
    if (hd) {
        if (entries_unknown(StoreEntriesMembersKnown)) {
            // as below for a list or hash: the same for every value of the type
            unsigned char bits = StoreEntriesMembersKnown | StoreEntriesHash;
            for (const TypedHashDecl* d = hd; d; d = typed_hash_decl_private::get(*d)->getParentHashDecl()) {
                for (const auto& m : typed_hash_decl_private::get(*d)->getMembers().member_list) {
                    const signed char mc = getStoreCheckIntern(m.second->getTypeInfo());
                    if (mc != StoreCheckPlain && mc != StoreCheckIterator) {
                        bits = StoreEntriesMembersKnown;
                    }
                }
            }
            note_entries(bits);
        }
        note_hash_known();
        return storeMayReadIteratorHashDecl(hd, *n.get<const QoreHashNode>(), depth, nested);
    }
    const signed char c = getStoreCheck(eti);
    if (c == StoreCheckPlain) {
        return false;
    }
    if (c < 0) {
        return true;
    }
    if (c == StoreCheckIterator) {
        // storeMayReadIterator() looks at the next value of the type
        const unsigned char bit = nt == NT_LIST ? StoreEntriesList : StoreEntriesHash;
        if (entries_unknown(bit)) {
            note_entries(bit);
        }
    }
    note_hash_known();
    // a hash that is converted to a hashdecl is looked at with the types of the members, as most need no look
    const bool to_hashdecl = c == StoreCheckNestedIterator && storeHashDecl(eti);
    auto look = [eti, c, depth, to_hashdecl, &nested](const QoreValue& v) -> bool {
        if (!v.hasNode()) {
            return false;
        }
        if (store_entry_is_object(v)) {
            return true;
        }
        if (c == StoreCheckIterator) {
            return false;
        }
        const AbstractQoreNode* node = v.getInternalNode();
        const qore_type_t et = node->getType();
        if (et != NT_LIST && et != NT_HASH) {
            return et == NT_WEAKREF_LIST || et == NT_WEAKREF_HASH;
        }
        // a small value is looked at faster without the types
        unsigned entries = StoreEntriesMax;
        return (to_hashdecl || valueMayHoldIterator(v, entries))
            && (!depth || storeMayReadIteratorNested(eti, v, depth - 1, nested));
    };
    if (nt == NT_LIST) {
        const qore_list_private* lp = qore_list_private::get(*n.get<const QoreListNode>());
        for (size_t i = 0; i < lp->length; ++i) {
            if (look(lp->entry[i])) {
                return true;
            }
        }
        return false;
    }
    for (const HashMember* m : qore_hash_private::get(*n.get<const QoreHashNode>())->member_list) {
        if (look(m->val)) {
            return true;
        }
    }
    return false;
}

//! returns true if the type accepts every value, or every value of the given type
/** The only place here that reads the type of a specification, so that the compiler goes on inlining
    QoreTypeSpec::getType() into the functions that match types
*/
static QORE_INTERN_NOINLINE bool type_takes_all_of(const QoreTypeInfo* ti, qore_type_t type) {
    for (const auto& a : ti->getAcceptSpecs()) {
        if (a.spec.getTypeSpec() == QTS_TYPE) {
            const qore_type_t t = a.spec.getType();
            if (t == NT_ALL || t == type) {
                return true;
            }
        }
    }
    return false;
}

//! returns true if the type takes every hash that has no hashdecl, so that no such hash is converted to a hashdecl
static bool type_takes_any_hash(const QoreTypeInfo* ti) {
    if (type_takes_all_of(ti, NT_HASH)) {
        return true;
    }
    for (const auto& a : ti->getAcceptSpecs()) {
        if (a.spec.getTypeSpec() == QTS_COMPLEXHASH && type_takes_all_of(a.spec.getElementType(), NT_ALL)) {
            return true;
        }
    }
    return false;
}

void QoreStoreContainers::lockChangesIntern() {
    qore_weak_read_lock();
}

void QoreStoreContainers::unlockChangesIntern() noexcept {
    qore_weak_read_unlock();
}

bool QoreTypeInfo::storeReadsIterator(const QoreTypeInfo* ti, const QoreValue& n) {
    QoreStoreContainers found;
    return storeReadsIterator(ti, n, found);
}

bool QoreTypeInfo::storeReadsIterator(const QoreTypeInfo* ti, const QoreValue& n, QoreStoreContainers& found) {
    typedef QoreStoreContainers::Kind Kind;
    // a value left to look at with the type that its check has
    struct StoredValue {
        const QoreTypeInfo* ti;
        QoreValue value;
        // whether a hash without a hashdecl is converted to the hashdecl that the type has: the check of a value does
        // that for the elements of a list and the members of a hash, and refuses such a hash as a member of a hashdecl
        Kind kind;
    };
    // not recursive, as a value of a hashdecl that refers to itself can be nested at any depth.  Only the parts of a
    // value whose types can read an iterator are looked at, and only those that the check of the value converts
    std::vector<StoredValue> todo;
    // the changes that other threads make through weak references are kept out from the first container that one
    // designates, as the values left to look at, and those found before, are only borrowed from their containers
    // (qore#9670)
    auto lock_changes = [&found](const std::atomic<unsigned>& holders) {
        if (store_container_is_designated(holders)) [[unlikely]] {
            found.lockChanges();
        }
    };
    // returns true for an iterator
    auto look = [&](const QoreTypeInfo* vti, const QoreValue& v, Kind kind) -> bool {
        signed char c = getStoreCheck(vti);
        if (c < 0) {
            c = getStoreCheckIntern(vti);
        }
        if (c == StoreCheckPlain) {
            return false;
        }
        const QoreTypeInfo* t;
        size_t size;
        switch (v.getType()) {
            case NT_OBJECT: {
                bool priv;
                return v.get<const QoreObject>()->getClass()->getClass(*QC_ABSTRACTITERATOR, priv);
            }
            case NT_LIST:
                lock_changes(qore_list_private::get(*v.get<const QoreListNode>())->weak_holders);
                t = v.get<const QoreListNode>()->getTypeInfo();
                size = v.get<const QoreListNode>()->size();
                break;
            case NT_HASH:
                lock_changes(qore_hash_private::get(*v.get<const QoreHashNode>())->weak_holders);
                t = v.get<const QoreHashNode>()->getTypeInfo();
                size = v.get<const QoreHashNode>()->size();
                break;
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH:
                // its values are converted like those of a list or hash; not looked at, as another thread can free the
                // container, and its last reference must not be released here
                return c != StoreCheckIterator;
            default:
                return false;
        }
        // a value of the type itself is not converted
        if (c != StoreCheckIterator && t != vti && t != get_or_nothing_base_type(vti)
                && found.add(v.getInternalNode(), size, vti, kind)) {
            todo.push_back(StoredValue{vti, v, kind});
        }
        return false;
    };
    // += adds the members of n to a hashdecl one by one
    if (look(ti, n, Kind::Top)) {
        return true;
    }
    while (!todo.empty()) {
        const auto [vti, v, kind] = todo.back();
        todo.pop_back();
        const bool list = v.getType() == NT_LIST;
        for (const auto& a : vti->getAcceptSpecs()) {
            const QoreTypeSpec& spec = a.spec;
            switch (spec.getTypeSpec()) {
                case QTS_COMPLEXSOFTLIST:
                    if (!list) {
                        // the hash becomes the element of a list
                        if (look(spec.getElementType(), v, Kind::Element)) {
                            return true;
                        }
                        break;
                    }
                    [[fallthrough]];
                case QTS_COMPLEXLIST:
                    if (list && getStoreCheckIntern(spec.getElementType()) != StoreCheckPlain) {
                        ConstListIterator i(v.get<const QoreListNode>());
                        while (i.next()) {
                            if (look(spec.getElementType(), i.getValue(), Kind::Element)) {
                                return true;
                            }
                        }
                    }
                    break;

                case QTS_COMPLEXHASH:
                    if (!list && getStoreCheckIntern(spec.getElementType()) != StoreCheckPlain) {
                        ConstHashIterator i(v.get<const QoreHashNode>());
                        while (i.next()) {
                            if (look(spec.getElementType(), i.get(), Kind::Element)) {
                                return true;
                            }
                        }
                    }
                    break;

                case QTS_HASHDECL:
                    // a hash without the hashdecl is converted member by member, unless the type keeps it as it is
                    if (!list && (kind == Kind::Top || (kind == Kind::Element && !type_takes_any_hash(vti)))) {
                        const typed_hash_decl_private* hd = typed_hash_decl_private::get(*spec.getHashDecl());
                        ConstHashIterator i(v.get<const QoreHashNode>());
                        while (i.next()) {
                            // a key that the hashdecl does not declare is refused
                            const HashDeclMemberInfo* m = hd->findMember(i.getKey());
                            if (m && look(m->getTypeInfo(), i.get(), Kind::Member)) {
                                return true;
                            }
                        }
                    }
                    break;

                default:
                    break;
            }
        }
    }
    return false;
}

signed char QoreTypeInfo::convertMayRunCodeWalk(const QoreTypeInfo* ti, std::vector<const void*>& seen) {
    if (!hasType(ti)) {
        return 0;
    }
    const signed char c = ti->convert_runs_code_cache.load(std::memory_order_relaxed);
    if (c >= 0) {
        return c;
    }
    // as in storeCheckWalk()
    if (std::find(seen.begin(), seen.end(), ti) != seen.end()) {
        return 0;
    }
    seen.push_back(ti);
    signed char rv = 0;
    for (const auto& a : ti->getAcceptSpecs()) {
        const QoreTypeSpec& spec = a.spec;
        switch (spec.getTypeSpec()) {
            case QTS_COMPLEXLIST:
                rv |= ConvertReadsIterator;
                [[fallthrough]];
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXSOFTLIST:
                rv |= convertMayRunCodeWalk(spec.getElementType(), seen);
                break;

            case QTS_HASHDECL:
                // the members of a parent are initialized with those of the hashdecl
                for (const TypedHashDecl* hd = spec.getHashDecl(); hd; hd = hd->getParentHashDecl()) {
                    if (std::find(seen.begin(), seen.end(), hd) != seen.end()) {
                        break;
                    }
                    seen.push_back(hd);
                    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
                    if (hp->hasCodeInit()) {
                        rv |= ConvertRunsInitializer;
                    }
                    for (const auto& m : hp->getMembers().member_list) {
                        rv |= convertMayRunCodeWalk(m.second->getTypeInfo(), seen);
                    }
                }
                break;

            // not known here, as in storeCheckWalk()
            case QTS_TYPEPARAM:
            case QTS_WILDCARD:
            case QTS_INITIALIZER_FILTER:
                return ConvertRunsInitializer | ConvertReadsIterator;

            default:
                break;
        }
    }
    return rv;
}

signed char QoreTypeInfo::convertMayRunCodeIntern(const QoreTypeInfo* ti) {
    std::vector<const void*> seen;
    const signed char rv = convertMayRunCodeWalk(ti, seen);
    if (!typed_hash_decl_private::initInProgress()) {
        ti->convert_runs_code_cache.store(rv, std::memory_order_relaxed);
    }
    return rv;
}

template <typename FilterPolicy>
bool QoreTypeSpec::acceptInputImpl(ExceptionSink* xsink, const QoreTypeInfo& typeInfo, const QoreAcceptSpec& accept,
        const char* arg_type, bool obj, int param_num, const char* param_name, QoreValue& n,
        LValueHelper* lvhelper, FilterPolicy policy) const {
    bool priv_error = false;
    bool ok = false;

    //printd(5, "QoreTypeInfo::acceptInput() typeInfo: %s spec: %s arg_type: %s val: %s: OK\n", QoreTypeInfo::getName(&typeInfo), getName(), arg_type, n.getFullTypeName());

    qore_type_t t = n.getType();
    // a deleted object, or a list or hash freed under a weak reference, is no value for the type, which accepts it as
    // such (qore#7760; dead_value below): checked by each spec that can take an object, a list or a hash, so that the
    // plain type check of a scalar value costs what it did
    switch (typespec) {
        case QTS_INITIALIZER_FILTER:
            // Delegate before the ordinary mapping-filter annotation: diagnostics describe the actual target,
            // at the existing initializer filter point, with its existing holder and exception sink still alive.
            static_cast<const QoreInitializerFilterTypeInfo*>(uTi())->filter(xsink, arg_type, obj, param_num,
                param_name, n, lvhelper);
            return true;

        case QTS_CLASS: {
            // a deleted object is no value for a class type too (qore#7779): checked where the object is read, with
            // one load of its state
            const QoreObject* obj = nullptr;
            if (t == NT_OBJECT) {
                obj = static_cast<const QoreObject*>(n.getPtr());
            } else if (t == NT_WEAKREF) {
                obj = n.get<const WeakReferenceNode>()->get();
            } else if ((t == NT_LIST || t == NT_HASH) && qore_container_is_freed(n.getPtr(), t)) [[unlikely]] {
                goto dead_value;
            }
            if (obj) {
                if (!qore_object_private::isValidInline(obj)) [[unlikely]] {
                    goto dead_value;
                }
                const qore_class_private* target = qore_class_private::get(*uQc());
                if (!obj->getInstantiatedTypeInfo() || !target->hasTypeParams()
                        || target->rawAcceptsParameterized()) {
                    ok = type_spec_accept_object(*uQc(), *obj->getClass(), priv_error);
                }
            }
            break;
        }
        case QTS_PARAMCLASS: {
            // a deleted object is no value (see QTS_CLASS above; qore#7779)
            const QoreObject* obj = nullptr;
            if (t == NT_OBJECT) {
                obj = static_cast<const QoreObject*>(n.getPtr());
            } else if (t == NT_WEAKREF) {
                obj = n.get<const WeakReferenceNode>()->get();
            } else if ((t == NT_LIST || t == NT_HASH) && qore_container_is_freed(n.getPtr(), t)) [[unlikely]] {
                goto dead_value;
            }
            if (obj && !qore_object_private::isValidInline(obj)) [[unlikely]] {
                goto dead_value;
            }
            if (obj && obj->getInstantiatedTypeInfo() == uTi()) {
                ok = true;
            } else if (obj && obj->getInstantiatedTypeInfo()) {
                const QoreParameterizedClassTypeInfo* target_pti = getParameterizedClassTypeInfo();
                if (target_pti) {
                    bool type_may_not_match = false;
                    bool type_may_need_filter = false;
                    ok = qore_parameterized_class_accepts(target_pti, obj->getInstantiatedTypeInfo(),
                        type_may_not_match, type_may_need_filter) != QTI_NOT_EQUAL;
                }
            } else if (obj) {
                const QoreParameterizedClassTypeInfo* target_pti = getParameterizedClassTypeInfo();
                if (target_pti) {
                    const QoreTypeInfo* mapped_type = qore_class_private::get(*obj->getClass())
                        ->getConcreteParameterizedBaseTypeInfo(target_pti->getBaseClass(), /*allow_raw_self=*/true,
                            /*match_class_type=*/true);
                    bool type_may_not_match = false;
                    bool type_may_need_filter = false;
                    if (QoreTypeInfo::equal(mapped_type, uTi())
                            || qore_parameterized_class_accepts(target_pti, mapped_type, type_may_not_match,
                                type_may_need_filter) != QTI_NOT_EQUAL) {
                        ok = true;
                    }
                }
            }
            break;
        }
        case QTS_HASHDECL: {
            const TypedHashDecl* hd = nullptr;
            if (t == NT_HASH) {
                // a hash freed under a weak reference is no value (qore#7760): checked where the hash is read
                if (qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
                    goto dead_value;
                }
                hd = n.get<const QoreHashNode>()->getHashDecl();
            } else if ((t == NT_OBJECT || t == NT_LIST) && qore_value_is_dead(n, t)) [[unlikely]] {
                goto dead_value;
            } else if (t == NT_WEAKREF_HASH) {
                // a hash keeps its hashdecl when it is freed
                hd = n.get<const WeakHashReferenceNode>()->borrow()->getHashDecl();
            }
            if (hd) {
                const typed_hash_decl_private* target = typed_hash_decl_private::get(*uHd());
                const typed_hash_decl_private* source = typed_hash_decl_private::get(*hd);
                bool type_may_not_match = false;
                bool type_may_need_filter = false;
                // Accept if same hashdecl or source is a descendant of target
                if (source->equal(*target)
                        || qore_parameterized_hashdecl_accepts(uHd(), hd, type_may_not_match, type_may_need_filter)
                            != QTI_NOT_EQUAL
                        || (!target->isParameterizedHashDecl() && source->isDescendantOf(*target))) {
                    ok = true;
                }
            }
            break;
        }
        case QTS_COMPLEXHASH: {
            if (t == NT_HASH) {
                // a hash freed under a weak reference is no value (qore#7760)
                if (qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
                    goto dead_value;
                }
                if (is_auto_vti(uTi())) {
                    ok = true;
                    break;
                }
                // a union with a member of the hash's own type keeps it as it is (qore#6407)
                if (typeInfo.unionAcceptsExactly(n, NT_HASH)) {
                    return true;
                }
                QoreHashNode* h = n.get<QoreHashNode>();
                bool err = false;
                ok = acceptInputComplexHashImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper, h,
                    err, policy);
                if (err) {
                    return true;
                }
            } else if ((t == NT_OBJECT || t == NT_LIST) && qore_value_is_dead(n, t)) [[unlikely]] {
                goto dead_value;
            } else if (t == NT_WEAKREF_HASH) {
                if (is_auto_vti(uTi())) {
                    ok = true;
                    break;
                }
                // checked with a reference of its own, or as a new empty hash if it was freed (qore#7198)
                ReferenceHolder<QoreHashNode> h(n.get<WeakHashReferenceNode>()->lock(), xsink);
                bool err = false;
                ok = acceptInputComplexHashImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper, *h,
                    err, policy);
                if (err) {
                    return true;
                }
            }
            break;
        }
        case QTS_COMPLEXSOFTLIST:
        case QTS_COMPLEXLIST: {
            if (t == NT_LIST) {
                // a list freed under a weak reference is no value (qore#7760)
                if (qore_container_is_freed(n.getPtr(), NT_LIST)) [[unlikely]] {
                    goto dead_value;
                }
                if (is_auto_vti(uTi())) {
                    ok = true;
                    break;
                }
                // a union with a member of the list's own type keeps it as it is (qore#6407)
                if (typeInfo.unionAcceptsExactly(n, NT_LIST)) {
                    return true;
                }
                QoreListNode* l = n.get<QoreListNode>();
                bool err = false;
                ok = acceptInputComplexListImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper, l,
                    err, policy);
                if (err) {
                    return true;
                }
            } else if ((t == NT_OBJECT || t == NT_HASH) && qore_value_is_dead(n, t)) [[unlikely]] {
                goto dead_value;
            } else if (t == NT_WEAKREF_LIST) {
                // a weak reference to a list is accepted like the list it refers to, as for a weak reference to a
                // hash above
                if (is_auto_vti(uTi())) {
                    ok = true;
                    break;
                }
                // checked with a reference of its own, or as a new empty list if it was freed (qore#7198)
                ReferenceHolder<QoreListNode> l(n.get<WeakListReferenceNode>()->lock(), xsink);
                bool err = false;
                ok = acceptInputComplexListImpl(xsink, typeInfo, arg_type, obj, param_num, param_name, n, lvhelper, *l,
                    err, policy);
                if (err) {
                    return true;
                }
            } else if (typespec == QTS_COMPLEXLIST) {
                bool err = false;
                ok = qore_type_materialize_iterator_to_list(xsink, n, lvhelper, uTi(), err, policy);
                if (err) {
                    return true;
                }
            } else if (typespec == QTS_COMPLEXSOFTLIST) {
                // an enum value is left to an enum type of the union, which keeps it as an enum value, and not
                // wrapped in a list (qore#6277)
                if (n.isEnum() && typeInfo.getAcceptSpecs().size() > 1
                        && qore_type_info_has_enum_spec_for(typeInfo, n)) {
                    break;
                }
                // a union with a member of the value's own type keeps it as it is, which a soft list would wrap in a
                // list (qore#6407)
                if (typeInfo.unionAcceptsExactly(n, n.getType())) {
                    return true;
                }
                // see if value matches
                if (policy.value(uTi(), n, true) > 0) {
                    ok = true;
                }
            }
            break;
        }
        case QTS_COMPLEXBUFFER: {
            if (n.getType() == NT_BUFFER) {
                QoreBufferNode* b = n.get<QoreBufferNode>();
                bool needs_nullable_copy = false;
                ok = qore_complex_buffer_accepts_runtime(uTi(), *b, needs_nullable_copy);
                if (needs_nullable_copy) {
                    // room for the save first, before the copy is made: the copy replaces the value before it is
                    // saved (qore#8081)
                    if (lvhelper) {
                        lvhelper->reserveTemp();
                    }
                    QoreBufferNode* copy = qore_buffer_node_private(b).copy(true, xsink);
                    if (!copy) {
                        return true;
                    }
                    AbstractQoreNode* old = n.assign(copy);
                    if (lvhelper) {
                        lvhelper->saveTemp(old);
                    } else {
                        discard(old, xsink);
                        if (xsink && *xsink) {
                            return true;
                        }
                    }
                }
            }
            break;
        }
        case QTS_HARDREF: {
            if (n.getType() == NT_REFERENCE) {
                ok = true;
            }
            break;
        }
        case QTS_COMPLEXHARDREF:
        case QTS_COMPLEXREF: {
            if (n.getType() == NT_REFERENCE) {
                // issue #2889 cannot assign a reference while assigning an lvalue and holding a write lock
                assert(!lvhelper);
                ReferenceNode* r = n.get<ReferenceNode>();
                const QoreTypeInfo* ti = r->getLValueTypeInfo();
                //printd(5, "cr: %p '%s' == %p '%s': %d\n", uTi(), QoreTypeInfo::getName(uTi()), ti, QoreTypeInfo::getName(ti), QoreTypeInfo::outputSuperSetOf(ti, uTi()));
                // first check types before instantiating reference
                if (QoreTypeInfo::outputSuperSetOf(ti, uTi())) {
                    // a reference argument whose class context applies only in its class's own code is checked as a
                    // use outside it: the check runs before the callee's code (qore#8736)
                    QoreReferenceParamBindHelper param_bind(param_num >= 0 && lvalue_ref::get(r)->cls_own_use_only);
                    // a variable of the reference's type whose value the assignment below would leave as it is is
                    // not read and assigned (qore#7264); -1: the exception that resolving the reference raises, as
                    // for the error described below
                    if (qore_reference_binding_keeps_value(r, uTi(), xsink)) {
                        ok = true;
                        break;
                    }
                    // the check of a store that holds an lvalue lock records the reference, which the store binds
                    // after it has released the lock, and any other check binds it here; out of line (qore#7391)
                    qore_reference_bind_accepted(r, uTi(), xsink, policy);
                    // the type of the reference has been accepted at this point, so this is never a type mismatch:
                    // an exception raised above, including one raised while resolving the lvalue, such as
                    // STACK-LIMIT-EXCEEDED in a long chain of references, is the error to report, and reporting a
                    // type error as well would name two identical types as a mismatch; otherwise, issue #2891: the
                    // lvalue may not exist, but we can still perform the assignment
                    ok = true;
                }
            }
            break;
        }
        case QTS_TYPE: {
            qore_type_t t = n.getType();
            if (n.isEnum()) {
                // a union with an enum type of the value's enum keeps the value as an enum value: a base type, or a
                // type that converts any value (softlist), does not accept it, and the enum type does (union<int, E>
                // takes an E value as an E value, wherever E is in the union, also in an optional type, and for
                // hash keys and members too; qore#6277); checked only for an enum value, so that the acceptance of
                // other values does not change
                if ((uT() != NT_ALL || accept.map) && typeInfo.getAcceptSpecs().size() > 1
                        && qore_type_info_has_enum_spec_for(typeInfo, n)) {
                    break;
                }
                // an enum value accepted by a plain type (e.g. "string s = EnumVal") is converted to its base value,
                // whatever stores it: a variable, a parameter, a member, or a hash key or list element of a container
                // whose value type is the plain type, as an assignment to the container's element converts it; only
                // an enum type or auto keeps the enum value (qore#6274)
                if (uT() != NT_ALL) {
                    QoreValue base_val = n.getEnumMember()->getValue();
                    base_val.ref();
                    n.discard(xsink);
                    n = base_val;
                }
            }
            // a value of the spec's type is checked for its state only if it can be one that a type takes as no
            // value (qore#7760); any other one is checked before it is refused, as it is taken as no value
            if (uT() == t) {
                // the value's type is known here: one load of its state
                if (t >= NT_LIST) [[unlikely]] {
                    if (t == NT_LIST) {
                        if (qore_container_is_freed(n.getPtr(), NT_LIST)) [[unlikely]] {
                            goto dead_value;
                        }
                    } else if (t == NT_HASH) {
                        if (qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
                            goto dead_value;
                        }
                    } else if (t == NT_OBJECT
                            && !qore_object_private::isValidInline(static_cast<const QoreObject*>(n.getPtr())))
                            [[unlikely]] {
                        goto dead_value;
                    }
                }
                ok = true;
            } else if (QoreTypeInfo::mayBeDeadType(t) && qore_value_is_dead(n, t)) [[unlikely]] {
                goto dead_value;
            } else if (uT() == NT_ALL) {
                ok = true;
            }
            break;
        }

        case QTS_EMPTYLIST:
        case QTS_EMPTYHASH:
            if (QoreTypeInfo::mayBeDeadType(t) && qore_value_is_dead(n, t)) [[unlikely]] {
                goto dead_value;
            }
            if (uT() == NT_ALL || uT() == t) {
                ok = true;
            }
            break;

        case QTS_ENUM: {
            // Accept TAG_ENUM values from same enum declaration
            if (n.isEnum() && acceptsEnumDecl(n.getEnumMember()->getEnumDecl())) {
                ok = true;
            }
            break;
        }

        case QTS_TYPEPARAM:
        case QTS_WILDCARD:
            // a type parameter or a wildcard is replaced by its type argument before a value is accepted at runtime,
            // so its own spec accepts no value
            break;
    }

    if (ok) {
        assert(!priv_error);
        if (accept.map) {
            // a union with a member of the value's own type keeps the value as it is (qore#6407)
            if (typeInfo.unionAcceptsExactly(n, typespec == QTS_TYPE && uT() != NT_ALL ? uT() : n.getType())) {
                return true;
            }
            // A matching date member would have kept the value above. A validator for the other
            // subtype must not raise before a later member has had the chance to convert it.
            if (accept.union_date_subtype) {
                return false;
            }
            try {
                policy.map(accept, n, xsink);
            } catch (const std::bad_alloc&) {
                qore_conversion_allocation_failure(xsink);
            }
            if (xsink && *xsink) {
                xsink->appendLastDescription(" (while converting types for type '%s')",
                    QoreTypeInfo::getName(&typeInfo));
            }
        }
        return true;
    }

    if (priv_error) {
        typeInfo.doAcceptError(true, arg_type, obj, param_num, param_name, n, xsink);
        return true;
    }
    return false;

dead_value:
    typeInfo.acceptDeadValue(xsink, arg_type, obj, param_num, param_name, n, lvhelper, policy);
    return true;
}

// A parameterized class type is built once for each class and type arguments, so that the copy of a generic class in
// another Program (an imported class) has types of its own: they are the same type if the classes are the same class
// and the type arguments are the same types (qore#6575)
static __attribute__((noinline)) bool qore_parameterized_class_types_equal(const QoreParameterizedClassTypeInfo* a,
        const QoreParameterizedClassTypeInfo* b) {
    if (a->isOrNothing() != b->isOrNothing() || a->getArgCount() != b->getArgCount()) {
        return false;
    }
    if (!qore_class_private::get(*a->getBaseClass())->equal(*qore_class_private::get(*b->getBaseClass()))) {
        return false;
    }
    const std::vector<const QoreTypeInfo*>& aargs = a->getTypeArgs();
    const std::vector<const QoreTypeInfo*>& bargs = b->getTypeArgs();
    for (size_t i = 0, e = aargs.size(); i < e; ++i) {
        if (!QoreTypeInfo::equal(aargs[i], bargs[i])) {
            return false;
        }
    }
    return true;
}

static thread_local unsigned qore_enum_copy_identity_depth = 0;

QoreEnumCopyIdentityHelper::QoreEnumCopyIdentityHelper() {
    ++qore_enum_copy_identity_depth;
}

QoreEnumCopyIdentityHelper::~QoreEnumCopyIdentityHelper() {
    assert(qore_enum_copy_identity_depth);
    --qore_enum_copy_identity_depth;
}

bool QoreTypeSpec::operator==(const QoreTypeSpec& other) const {
    if (typespec != other.typespec)
        return false;
    switch (typespec) {
        case QTS_TYPE:
        case QTS_EMPTYLIST:
        case QTS_EMPTYHASH:
            return uT() == other.uT();
        case QTS_CLASS:
            return qore_class_private::get(*uQc())->equal(*qore_class_private::get(*other.uQc()));
        case QTS_HASHDECL:
            return typed_hash_decl_private::get(*uHd())->equal(*typed_hash_decl_private::get(*other.uHd()));
        case QTS_COMPLEXHASH:
        case QTS_COMPLEXLIST:
        case QTS_COMPLEXSOFTLIST:
        case QTS_COMPLEXHARDREF:
        case QTS_COMPLEXREF:
            return QoreTypeInfo::equal(uTi(), other.uTi());
        case QTS_COMPLEXBUFFER:
            return uTi() == other.uTi();
        case QTS_PARAMCLASS:
            return u.ti == other.u.ti || qore_parameterized_class_types_equal(
                static_cast<const QoreParameterizedClassTypeInfo*>(u.ti),
                static_cast<const QoreParameterizedClassTypeInfo*>(other.u.ti));
        case QTS_TYPEPARAM:
        case QTS_WILDCARD:
        case QTS_INITIALIZER_FILTER:
            return uTi() == other.uTi();
        case QTS_HARDREF:
             return true;
        case QTS_ENUM:
            // copies of the same original declaration are the same enum only under QoreEnumCopyIdentityHelper
            return uEd() == other.uEd() || (qore_enum_copy_identity_depth
                && qore_enum_decl_private::get(*uEd())->getDeclSeq()
                    == qore_enum_decl_private::get(*other.uEd())->getDeclSeq());
    }
    return false;
}

bool QoreTypeSpec::operator!=(const QoreTypeSpec& other) const {
   return !(*this == other);
}


//! a reference to the list or hash of a weak reference that the type match reads, released when it is taken only
//! (qore#7375): the match of any other value costs no exception sink
template <typename T>
struct qore_weak_target_ref {
    T* target = nullptr;

    DLLLOCAL qore_weak_target_ref() = default;
    qore_weak_target_ref(const qore_weak_target_ref&) = delete;
    qore_weak_target_ref& operator=(const qore_weak_target_ref&) = delete;

    DLLLOCAL ~qore_weak_target_ref() {
        if (target) [[unlikely]] {
            // the release of a last reference raises its destructors' exceptions here, as
            // WeakListReferenceNode::getAsBoolImpl() does
            ExceptionSink xsink;
            target->deref(&xsink);
        }
    }
};

template <typename MatchPolicy>
static bool qore_runtime_list_elements_accepted(const QoreTypeInfo* elem_ti, const QoreListNode* l,
        MatchPolicy policy);

template <typename MatchPolicy>
static bool qore_runtime_element_accepted(const QoreTypeInfo* elem_ti, const QoreValue& v, MatchPolicy policy);

//! Checks whether every value of a hash is accepted by the element type \a elem_ti
template <typename MatchPolicy>
static bool qore_runtime_hash_elements_accepted(const QoreTypeInfo* elem_ti, const QoreHashNode* h,
        MatchPolicy policy) {
    int quality = QTI_IDENT;
    return QoreElementMatches::match(h, h->size(), elem_ti, qore_match_policy_kind(policy), quality,
            [&](int&) -> bool {
        QoreMatchSnapshot<QoreHashNode, qore_hash_private> snapshot(h);
        ConstHashIterator hi(*snapshot);
        while (hi.next()) {
            if (!qore_runtime_element_accepted(elem_ti, hi.get(), policy)) {
                return false;
            }
        }
        return true;
    });
}

//! Checks whether a single non-list value \a v is accepted by a softlist's element type \a inner without
//! container-element folding (no untyped-hash folding, no plain-hash-to-hashdecl folding, no iterator
//! materialization), peeling nested softlist layers and inspecting typed complex-hash values recursively.
template <typename MatchPolicy>
static bool qore_runtime_softlist_single_value_accepted(const QoreTypeInfo* inner, const QoreValue& v,
        MatchPolicy policy) {
    if (!QoreTypeInfo::hasType(inner) || is_auto_vti(inner)) {
        return true;
    }
    qore_type_t vt = v.getType();
    for (const QoreAcceptSpec& ispec : inner->getAcceptSpecs()) {
        q_typespec_t ts = ispec.spec.getTypeSpec();
        if (ts == QTS_COMPLEXSOFTLIST) {
            if ((vt == NT_OBJECT || vt == NT_HASH) && qore_value_is_dead(v, vt)) [[unlikely]] {
                if (policy.spec(ispec.spec, QoreValue(), ispec.exact, false) != QTI_NOT_EQUAL) {
                    return true;
                }
                continue;
            }
            if (qore_runtime_softlist_single_value_accepted(ispec.spec.getComplexList(), v, policy)) {
                return true;
            }
            continue;
        }
        if (ts == QTS_COMPLEXHASH) {
            const QoreHashNode* nh = nullptr;
            qore_weak_target_ref<QoreHashNode> weak_h;
            if (vt == NT_HASH) {
                if (qore_container_is_freed(v.getPtr(), NT_HASH)) [[unlikely]] {
                    continue;
                }
                nh = v.get<const QoreHashNode>();
            } else if (vt == NT_WEAKREF_HASH) [[unlikely]] {
                weak_h.target = v.get<const WeakHashReferenceNode>()->lock();
                nh = weak_h.target;
            }
            if (!nh) {
                continue;
            }
            const QoreTypeInfo* inner_h = ispec.spec.getComplexHash();
            if (is_auto_vti(inner_h)) {
                return true;
            }
            if (nh->getHashDecl()) {
                continue;
            }
            const QoreTypeInfo* nti = nh->getValueTypeInfo();
            if (!nti || !QoreTypeInfo::hasType(nti)) {
                // Single-value wrapping does not fold non-empty untyped hashes; empty untyped hashes are accepted (#2647)
                if (nh->empty()) {
                    return true;
                }
                continue;
            }
            if (QoreTypeInfo::acceptsInputUnchecked(inner_h, nti)) {
                return true;
            }
            if (!QoreTypeInfo::parseAccepts(inner_h, nti) && !qore_container_value_may_convert_to(inner_h, nti)) {
                continue;
            }
            if (qore_runtime_hash_elements_accepted(inner_h, nh, policy)) {
                return true;
            }
            continue;
        }
        if (policy.spec(ispec.spec, v, ispec.exact, false) != QTI_NOT_EQUAL
                && inner->complexCodeAcceptsCallable(v)) {
            return true;
        }
    }
    return vt == NT_NULL && policy.acceptsBrokenSoftNull(inner);
}

//! Checks whether one element value \a v is accepted by a container's element type \a elem_ti, inspecting all
//! accept specs (including union members) and recursing into untyped, may_not_match, and foldable nested containers
//! with fold=false so nested bad elements are never accepted by shape alone.
template <typename MatchPolicy>
static bool qore_runtime_element_accepted(const QoreTypeInfo* elem_ti, const QoreValue& v, MatchPolicy policy) {
    if (!QoreTypeInfo::hasType(elem_ti) || is_auto_vti(elem_ti)) {
        return true;
    }
    qore_type_t vt = v.getType();
    for (const QoreAcceptSpec& spec : elem_ti->getAcceptSpecs()) {
        q_typespec_t ts = spec.spec.getTypeSpec();
        if (ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST) {
            const QoreListNode* nl = nullptr;
            qore_weak_target_ref<QoreListNode> weak_l;
            if (vt == NT_LIST) {
                if (qore_container_is_freed(v.getPtr(), NT_LIST)) [[unlikely]] {
                    if (policy.spec(spec.spec, QoreValue(), spec.exact, false) != QTI_NOT_EQUAL) {
                        return true;
                    }
                    continue;
                }
                nl = v.get<const QoreListNode>();
            } else if (vt == NT_WEAKREF_LIST) [[unlikely]] {
                weak_l.target = v.get<const WeakListReferenceNode>()->lock();
                nl = weak_l.target;
            }
            if (nl) {
                const QoreTypeInfo* inner = spec.spec.getComplexList();
                if (is_auto_vti(inner)) {
                    return true;
                }
                const QoreTypeInfo* nti = nl->getValueTypeInfo();
                if (nti && QoreTypeInfo::hasType(nti)) {
                    if (QoreTypeInfo::acceptsInputUnchecked(inner, nti)) {
                        return true;
                    }
                    if (QoreTypeInfo::parseAccepts(inner, nti) || qore_container_value_may_convert_to(inner, nti)) {
                        if (qore_runtime_list_elements_accepted(inner, nl, policy)) {
                            return true;
                        }
                        continue;
                    }
                    if (ts == QTS_COMPLEXSOFTLIST && policy.acceptsBrokenSoftNull(inner)) {
                        if (nti == nullTypeInfo
                                || (nti == nullOrNothingTypeInfo
                                    && qore_runtime_list_elements_accepted(inner, nl, policy))) {
                            return true;
                        }
                    }
                    continue;
                }
                // Untyped list (empty or non-empty)
                if (qore_runtime_list_elements_accepted(inner, nl, policy)) {
                    return true;
                }
                continue;
            }
            if (ts == QTS_COMPLEXLIST) {
                // Only hard list<T> materializes a live AbstractIterator object (acceptInputImpl)
                if (vt == NT_OBJECT) {
                    const QoreObject* obj = static_cast<const QoreObject*>(v.getPtr());
                    bool priv_error = false;
                    if (qore_object_private::isValidInline(obj) && QC_ABSTRACTITERATOR
                            && type_spec_accept_object(*QC_ABSTRACTITERATOR, *obj->getClass(), priv_error)) {
                        return true;
                    }
                }
                continue;
            }
            // QTS_COMPLEXSOFTLIST with a non-list value: dead object/hash is no value, otherwise check against inner T
            if ((vt == NT_OBJECT || vt == NT_HASH) && qore_value_is_dead(v, vt)) [[unlikely]] {
                if (policy.spec(spec.spec, QoreValue(), spec.exact, false) != QTI_NOT_EQUAL) {
                    return true;
                }
                continue;
            }
            if (qore_runtime_softlist_single_value_accepted(spec.spec.getComplexList(), v, policy)) {
                return true;
            }
            continue;
        }
        if (ts == QTS_COMPLEXHASH) {
            const QoreHashNode* nh = nullptr;
            qore_weak_target_ref<QoreHashNode> weak_h;
            if (vt == NT_HASH) {
                if (qore_container_is_freed(v.getPtr(), NT_HASH)) [[unlikely]] {
                    continue;
                }
                nh = v.get<const QoreHashNode>();
            } else if (vt == NT_WEAKREF_HASH) [[unlikely]] {
                weak_h.target = v.get<const WeakHashReferenceNode>()->lock();
                nh = weak_h.target;
            }
            if (!nh) {
                continue;
            }
            const QoreTypeInfo* inner = spec.spec.getComplexHash();
            if (is_auto_vti(inner)) {
                return true;
            }
            if (nh->getHashDecl()) {
                continue;
            }
            const QoreTypeInfo* nti = nh->getValueTypeInfo();
            if (nti && QoreTypeInfo::hasType(nti)) {
                if (QoreTypeInfo::acceptsInputUnchecked(inner, nti)) {
                    return true;
                }
                if (!QoreTypeInfo::parseAccepts(inner, nti) && !qore_container_value_may_convert_to(inner, nti)) {
                    continue;
                }
            }
            if (qore_runtime_hash_elements_accepted(inner, nh, policy)) {
                return true;
            }
            continue;
        }
        if (ts == QTS_HASHDECL) {
            if (policy.spec(spec.spec, v, spec.exact, false) != QTI_NOT_EQUAL) {
                return true;
            }
            const QoreHashNode* nh = nullptr;
            qore_weak_target_ref<QoreHashNode> weak_h;
            if (vt == NT_HASH) {
                if (!qore_container_is_freed(v.getPtr(), NT_HASH)) {
                    nh = v.get<const QoreHashNode>();
                }
            } else if (vt == NT_WEAKREF_HASH) [[unlikely]] {
                weak_h.target = v.get<const WeakHashReferenceNode>()->lock();
                nh = weak_h.target;
            }
            if (!nh) {
                continue;
            }
            // Generic hashes defer member validation to binding. A different declaration on an element
            // of an untyped list can also be retyped (qore#9140). Check the supplied keys and value types
            // without constructing the target, evaluating defaults or descending into recursive declarations.
            if (!nh->getHashDecl()) {
                return true;
            }
            const auto* target = typed_hash_decl_private::get(*spec.spec.getHashDecl());
            QoreMatchSnapshot<QoreHashNode, qore_hash_private> snapshot(nh);
            ConstHashIterator hi(*snapshot);
            bool compatible = true;
            while (hi.next()) {
                const auto* member = target->findMember(hi.getKey());
                if (!member) {
                    compatible = false;
                    break;
                }
                const QoreTypeInfo* mt = member->getTypeInfo();
                const QoreTypeInfo* vt_info = hi.get().getFullTypeInfo();
                if (!QoreTypeInfo::parseAccepts(mt, vt_info)
                        && !QoreTypeInfo::mayFoldContainerValueTo(mt, vt_info)
                        && !(hi.get().getType() == NT_NULL && policy.acceptsBrokenSoftNull(mt))) {
                    compatible = false;
                    break;
                }
            }
            if (compatible) {
                return true;
            }
            continue;
        }
        if (policy.spec(spec.spec, v, spec.exact, false) != QTI_NOT_EQUAL
                && elem_ti->complexCodeAcceptsCallable(v)) {
            return true;
        }
    }
    return vt == NT_NULL && policy.acceptsBrokenSoftNull(elem_ti);
}

template <typename MatchPolicy>
static bool qore_runtime_list_elements_accepted(const QoreTypeInfo* elem_ti, const QoreListNode* l,
        MatchPolicy policy) {
    int quality = QTI_IDENT;
    return QoreElementMatches::match(l, l->size(), elem_ti, qore_match_policy_kind(policy), quality,
            [&](int&) -> bool {
        QoreMatchSnapshot<QoreListNode, qore_list_private> snapshot(l);
        l = *snapshot;
        for (size_t i = 0, e = l->size(); i < e; ++i) {
            if (!qore_runtime_element_accepted(elem_ti, l->retrieveEntry(i), policy)) {
                return false;
            }
        }
        return true;
    });
}

qore_type_result_e QoreTypeSpec::runtimeAcceptsValue(const QoreValue& n, bool exact, bool fold) const {
    return runtimeAcceptsValueImpl(n, exact, fold, DefaultTypeMatchPolicy{});
}

qore_type_result_e QoreTypeSpec::runtimeAcceptsValue(const QoreValue& n, bool exact, bool fold,
        LexicalSemanticPolicy policy) const {
    return runtimeAcceptsValueImpl(n, exact, fold, LexicalTypeMatchPolicy{policy});
}

template <typename MatchPolicy>
qore_type_result_e QoreTypeSpec::runtimeAcceptsValueImpl(const QoreValue& n, bool exact, bool fold,
        MatchPolicy policy) const {
    qore_type_t ot = n.getType();
    // a value that a type takes as no value (qore#7760; see QoreTypeInfo::isDeadValue()) is matched as no value, as it
    // is accepted: each spec that can match such a value checks it where it reads the value (goto dead_value), so that
    // the other values pay nothing for it; a class spec does not match a deleted object (issue #3272), also to select a
    // variant (qore#7779)
    // issue #2928 we must ensure that each typespec only access its own data in the union
    switch (typespec) {
        case QTS_CLASS: {
            const QoreObject* obj = nullptr;
            if (ot == NT_OBJECT) {
                obj = n.get<const QoreObject>();
            } else if (ot == NT_WEAKREF) {
                obj = n.get<const WeakReferenceNode>()->get();
            }
            if (obj) {
                const qore_class_private* target = qore_class_private::get(*uQc());
                if (obj->getInstantiatedTypeInfo() && target->hasTypeParams()
                        && !target->rawAcceptsParameterized()) {
                    return QTI_NOT_EQUAL;
                }
                qore_type_result_e rv = qore_class_private::runtimeCheckCompatibleClass(*uQc(), *obj->getClass());
                if (rv == QTI_NOT_EQUAL) {
                    return rv;
                }
                // issue #3272: a deleted object does not match, also to select a variant (qore#7779)
                if (!qore_object_private::isValidInline(obj)) [[unlikely]] {
                    return QTI_NOT_EQUAL;
                }
                return (rv == QTI_IDENT && exact) ? QTI_IDENT : QTI_AMBIGUOUS;
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_PARAMCLASS: {
            const QoreObject* obj = nullptr;
            if (ot == NT_OBJECT) {
                obj = n.get<const QoreObject>();
            } else if (ot == NT_WEAKREF) {
                obj = n.get<const WeakReferenceNode>()->get();
            }
            if (!obj) {
                return QTI_NOT_EQUAL;
            }
            // issue #3272: a deleted object does not match (see QTS_CLASS above)
            if (!qore_object_private::isValidInline(obj)) [[unlikely]] {
                return QTI_NOT_EQUAL;
            }
            if (obj->getInstantiatedTypeInfo() == uTi()) {
                return exact ? QTI_IDENT : QTI_AMBIGUOUS;
            }
            if (obj->getInstantiatedTypeInfo()) {
                const QoreParameterizedClassTypeInfo* target_pti = getParameterizedClassTypeInfo();
                if (target_pti) {
                    bool type_may_not_match = false;
                    bool type_may_need_filter = false;
                    qore_type_result_e rv = qore_parameterized_class_accepts(target_pti, obj->getInstantiatedTypeInfo(),
                        type_may_not_match, type_may_need_filter);
                    if (rv != QTI_NOT_EQUAL) {
                        return exact && rv == QTI_IDENT ? QTI_IDENT : QTI_AMBIGUOUS;
                    }
                }
            } else {
                const QoreParameterizedClassTypeInfo* target_pti = getParameterizedClassTypeInfo();
                if (target_pti) {
                    const QoreTypeInfo* mapped_type = qore_class_private::get(*obj->getClass())
                        ->getConcreteParameterizedBaseTypeInfo(target_pti->getBaseClass(), /*allow_raw_self=*/true,
                            /*match_class_type=*/true);
                    bool type_may_not_match = false;
                    bool type_may_need_filter = false;
                    if (QoreTypeInfo::equal(mapped_type, uTi())
                            || qore_parameterized_class_accepts(target_pti, mapped_type, type_may_not_match,
                                type_may_need_filter) != QTI_NOT_EQUAL) {
                        return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                    }
                }
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_HASHDECL: {
            const TypedHashDecl* hd = nullptr;
            if (ot == NT_HASH) {
                if (qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
                    goto dead_value;
                }
                hd = n.get<const QoreHashNode>()->getHashDecl();
            } else if (ot == NT_WEAKREF_HASH) {
                // a hash keeps its hashdecl when it is freed
                hd = n.get<const WeakHashReferenceNode>()->borrow()->getHashDecl();
            }
            if (hd) {
                const typed_hash_decl_private* target = typed_hash_decl_private::get(*uHd());
                const typed_hash_decl_private* source = typed_hash_decl_private::get(*hd);
                if (source->equal(*target)) {
                    return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                }
                bool type_may_not_match = false;
                bool type_may_need_filter = false;
                qore_type_result_e rv = qore_parameterized_hashdecl_accepts(uHd(), hd, type_may_not_match,
                    type_may_need_filter);
                if (rv != QTI_NOT_EQUAL) {
                    return exact && rv == QTI_IDENT ? QTI_IDENT : QTI_AMBIGUOUS;
                }
                if (target->isParameterizedHashDecl()) {
                    return QTI_NOT_EQUAL;
                }
                // Accept if source is a descendant of target (derived → base)
                if (source->isDescendantOf(*target)) {
                    return QTI_AMBIGUOUS;
                }
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_COMPLEXHASH: {
            const QoreTypeInfo* ti = nullptr;
            const QoreHashNode* h = nullptr;
            // the hash of a weak reference is read with a reference of its own, as another thread can free it
            // meanwhile (qore#7375)
            qore_weak_target_ref<QoreHashNode> weak_target;
            if (ot == NT_HASH) {
                if (qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
                    goto dead_value;
                }
                h = n.get<const QoreHashNode>();
                ti = h->getValueTypeInfo();
            } else if (ot == NT_WEAKREF_HASH) [[unlikely]] {
                // its type and its size, which reads as empty once it is freed (see WeakHashReferenceNode::lock())
                weak_target.target = n.get<const WeakHashReferenceNode>()->lock();
                h = weak_target.target;
                ti = h->getValueTypeInfo();
            }
            if (!h) {
                return QTI_NOT_EQUAL;
            }
            if (is_auto_vti(uTi())) {
                return QTI_NEAR;
            }
            // CRITICAL: A hasddecl-typed hash (with a specific structure) cannot match a complex hash type
            // with a SPECIFIC value type (a flexible map with string keys). They are mutually exclusive types.
            // This prevents incorrect variant selection when a hasddecl is passed where a complex hash
            // with specific value type is expected. However, hash<auto> should accept any hash including hasddecls.
            if (h->getHashDecl() && uTi() != autoTypeInfo) {
                return QTI_NOT_EQUAL;
            }
            if (ti && QoreTypeInfo::hasType(ti) && QoreTypeInfo::parseAccepts(uTi(), ti)) {
                return exact ? QTI_IDENT : QTI_AMBIGUOUS;
            }
            // acceptInputComplexHash() folds a value whose element type the fold path can convert, so a value this
            // returned no match for would still be accepted once it was bound; when asked for that verdict, report
            // it as an inexact match, so that variant selection and binding cannot disagree; the value does not have
            // this type, though, so it does not match otherwise (instanceof, and code that skips the conversion of a
            // value that has a slot's type)
            if (fold && ti && QoreTypeInfo::hasType(ti) && qore_container_value_may_convert_to(uTi(), ti)) {
                return QTI_AMBIGUOUS;
            }
            // issue #2647: allow an empty hash with no specific type to be passed to any complex hash type
            // it will get folded at runtime into the desired type in any case
            // NOTE: if the hash has a specific type (ti with hasType), it must be compatible - checked above
            if (h->empty() && !h->getHashDecl() && (!ti || !QoreTypeInfo::hasType(ti))) {
                return QTI_NEAR;
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_COMPLEXLIST:
        case QTS_COMPLEXSOFTLIST: {
            const QoreTypeInfo* ti = nullptr;
            const QoreListNode* l = nullptr;
            // the list of a weak reference is read with a reference of its own, as another thread can free it
            // meanwhile (qore#7375)
            qore_weak_target_ref<QoreListNode> weak_target;
            if (ot == NT_LIST) {
                if (qore_container_is_freed(n.getPtr(), NT_LIST)) [[unlikely]] {
                    goto dead_value;
                }
                l = n.get<const QoreListNode>();
                ti = l->getValueTypeInfo();
            } else if (ot == NT_WEAKREF_LIST) [[unlikely]] {
                // its type and its size, which reads as empty once it is freed (see WeakListReferenceNode::lock())
                weak_target.target = n.get<const WeakListReferenceNode>()->lock();
                l = weak_target.target;
                ti = l->getValueTypeInfo();
            }
            if (l) {
                if (is_auto_vti(uTi())) {
                    return QTI_NEAR;
                }
                if (ti && QoreTypeInfo::hasType(ti)) {
                    if (QoreTypeInfo::parseAccepts(uTi(), ti)) {
                        if (!fold && typespec == QTS_COMPLEXSOFTLIST
                                && !QoreTypeInfo::acceptsInputUnchecked(uTi(), ti)
                                && !qore_runtime_list_elements_accepted(uTi(), l, policy)) {
                            return QTI_NOT_EQUAL;
                        }
                        return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                    }
                    // as in the complex hash case above: acceptInputComplexList() folds a value whose element type
                    // the fold path can convert, so reporting no match here would reject a value that binding
                    // accepts
                    if (fold && qore_container_value_may_convert_to(uTi(), ti)) {
                        return QTI_AMBIGUOUS;
                    }
                    if constexpr (MatchPolicy::may_accept_broken_soft_null) {
                        if (typespec == QTS_COMPLEXSOFTLIST && policy.acceptsBrokenSoftNull(uTi())) {
                            if (ti == nullTypeInfo) {
                                return QTI_AMBIGUOUS;
                            }
                            if (ti == nullOrNothingTypeInfo) {
                                if (fold) {
                                    return QTI_AMBIGUOUS;
                                }
                                return qore_runtime_list_elements_accepted(uTi(), l, policy)
                                    ? QTI_AMBIGUOUS
                                    : QTI_NOT_EQUAL;
                            }
                        }
                    }
                    // a softlist also folds a typed list whose element type converts via container folding
                    // (ex: list<hash<string, int>> -> softlist<hash<Foo>>), so check its elements on
                    // instanceof / runtimeAcceptsValue (fold == false) as well (qore#9140)
                    if (typespec == QTS_COMPLEXSOFTLIST && qore_container_value_may_convert_to(uTi(), ti)) {
                        return qore_runtime_list_elements_accepted(uTi(), l, policy) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
                    }
                    // a typed list whose element type is incompatible is never wrapped as a single element of a
                    // softlist (qore#9140)
                    return QTI_NOT_EQUAL;
                }
                // issue #2647: allow an empty list with no specific type to be passed to any complex list type
                // it will get folded at runtime into the desired type in any case
                // NOTE: if the list has a specific type (ti with hasType), it must be compatible - checked above
                if (l->empty()) {
                    return QTI_NEAR;
                }
                // a non-empty untyped list is accepted by a softlist<T> when every element is accepted by T
                // (qore#9140), keeping instanceof / Type::isAssignableFrom(value) / cast<union<softlist<T>,...>>
                // aligned with assignment and overload resolution
                if (typespec == QTS_COMPLEXSOFTLIST) {
                    return qore_runtime_list_elements_accepted(uTi(), l, policy) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
                }
                // a list is matched by its elements, never wrapped as a single element of a softlist (qore#9140)
                return QTI_NOT_EQUAL;
            }
            if (typespec == QTS_COMPLEXSOFTLIST) {
                // a soft list type takes a deleted object or a freed hash as no value
                if ((ot == NT_OBJECT || ot == NT_HASH) && qore_value_is_dead(n, ot)) [[unlikely]] {
                    goto dead_value;
                }
                qore_type_result_e rv = policy.value(uTi(), n, fold);
                if (!fold && (ot == NT_HASH || ot == NT_WEAKREF_HASH)) {
                    if (!qore_runtime_softlist_single_value_accepted(uTi(), n, policy)) {
                        return QTI_NOT_EQUAL;
                    }
                    return rv > 0 ? (rv == QTI_IDENT ? QTI_NEAR : rv) : QTI_AMBIGUOUS;
                }
                if (rv > 0) {
                    // do not return an exact match if we have to convert to a list
                    if (rv == QTI_IDENT) {
                        rv = QTI_NEAR;
                    }
                    return rv;
                }
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_COMPLEXBUFFER: {
            if (ot != NT_BUFFER) {
                return QTI_NOT_EQUAL;
            }
            const QoreBufferNode* b = n.get<const QoreBufferNode>();
            bool needs_nullable_copy = false;
            if (!qore_complex_buffer_accepts_runtime(uTi(), *b, needs_nullable_copy)) {
                return QTI_NOT_EQUAL;
            }
            return needs_nullable_copy ? QTI_NEAR : (exact ? QTI_IDENT : QTI_AMBIGUOUS);
        }

        case QTS_COMPLEXREF:
            if (ot == NT_REFERENCE) {
                const QoreTypeInfo* ti = n.get<const ReferenceNode>()->getLValueTypeInfo();
                //printd(5, "QoreTypeSpec::runtimeAcceptsValue() cr ti: '%s' typeInfo: '%s' eq: %d ss: %d\n",
                //    QoreTypeInfo::getName(ti), QoreTypeInfo::getName(uTi()), QoreTypeInfo::equal(uTi(), ti),
                //    QoreTypeInfo::outputSuperSetOf(ti, uTi()));
                if (QoreTypeInfo::equal(uTi(), ti))
                    return QTI_IDENT;
                if (QoreTypeInfo::outputSuperSetOf(ti, uTi()))
                    return exact ? QTI_IDENT : QTI_AMBIGUOUS;
            }
            return QTI_NOT_EQUAL;

        case QTS_EMPTYLIST:
        case QTS_EMPTYHASH:
        case QTS_TYPE:
            // check special cases
            if (uT() == NT_HASH) {
                const qore_hash_private* h = nullptr;
                if (ot == NT_HASH) {
                    h = qore_hash_private::get(*n.get<const QoreHashNode>());
                } else if (ot == NT_WEAKREF_HASH) {
                    // its type, which does not change when it is freed
                    h = qore_hash_private::get(*n.get<const WeakHashReferenceNode>()->borrow());
                }
                if (h) {
                    if (ot == NT_HASH && !h->valid) [[unlikely]] {
                        goto dead_value;
                    }
                    if (h->hashdecl || h->complexTypeInfo) {
                        return QTI_NEAR;
                    }
                    return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                }
            }
            if (uT() == NT_LIST) {
                const qore_list_private* l = nullptr;
                if (ot == NT_LIST) {
                    l = qore_list_private::get(*n.get<const QoreListNode>());
                } else if (ot == NT_WEAKREF_LIST) {
                    // its type, which does not change when it is freed
                    l = qore_list_private::get(*n.get<const WeakListReferenceNode>()->borrow());
                }
                if (l) {
                    if (ot == NT_LIST && !l->valid) [[unlikely]] {
                        goto dead_value;
                    }
                    if (l->complexTypeInfo) {
                        return QTI_NEAR;
                    }
                    return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                }
            }
            if (uT() == NT_BUFFER && ot == NT_BUFFER) {
                return QTI_NEAR;
            }

            if (uT() == NT_ALL || uT() == ot) {
                // the object type does not match a deleted object, which is no value
                if (uT() == NT_OBJECT
                        && !qore_object_private::isValidInline(static_cast<const QoreObject*>(n.getPtr())))
                        [[unlikely]] {
                    goto dead_value;
                }
                return exact ? QTI_IDENT : QTI_AMBIGUOUS;
            }
            // the type of no value matches a value that a type takes as no value
            if (uT() == NT_NOTHING && QoreTypeInfo::mayBeDeadType(ot) && qore_value_is_dead(n, ot)) [[unlikely]] {
                goto dead_value;
            }
            break;

        case QTS_ENUM: {
            // Accept TAG_ENUM values from same enum declaration
            if (n.isEnum()) {
                const QoreEnumMember* member = n.getEnumMember();
                if (member->getEnumDecl() == uEd()
                    || qore_enum_decl_private::get(*member->getEnumDecl())->parseEqual(
                        *qore_enum_decl_private::get(*uEd()))) {
                    return exact ? QTI_IDENT : QTI_AMBIGUOUS;
                }
            }
            return QTI_NOT_EQUAL;
        }

        case QTS_TYPEPARAM:
            return QTI_NOT_EQUAL;

        default:
            assert(false);
    }

    return QTI_NOT_EQUAL;

dead_value:
    return runtimeAcceptsValueImpl(QoreValue(), exact, fold, policy);
}

qore_type_result_e QoreTypeInfo::runtimeAcceptsValue(const QoreValue& n) const {
    for (auto& t : accept_vec) {
        if (qore_union_date_mismatch(t, n)) {
            continue;
        }
        qore_type_result_e rv = t.spec.runtimeAcceptsValue(n, t.exact);
        if (rv != QTI_NOT_EQUAL)
            return complexCodeAcceptsCallable(n) ? rv : QTI_NOT_EQUAL;
    }
    return QTI_NOT_EQUAL;
}

qore_type_result_e QoreTypeInfo::runtimeAcceptsValueOrFold(const QoreValue& n) const {
    for (auto& t : accept_vec) {
        if (qore_union_date_mismatch(t, n)) {
            continue;
        }
        qore_type_result_e rv = t.spec.runtimeAcceptsValue(n, t.exact, true);
        if (rv != QTI_NOT_EQUAL) {
            return complexCodeAcceptsCallable(n) ? rv : QTI_NOT_EQUAL;
        }
    }
    return QTI_NOT_EQUAL;
}

qore_type_result_e QoreTypeInfo::runtimeAcceptsValue(const QoreTypeInfo* ti, const QoreValue& n,
        LexicalSemanticPolicy policy, bool fold) {
    if (!hasType(ti)) {
        return QTI_WILDCARD;
    }
    for (auto& t : ti->accept_vec) {
        if (qore_union_date_mismatch(t, n)) {
            continue;
        }
        qore_type_result_e rv = t.spec.runtimeAcceptsValue(n, t.exact, fold, policy);
        if (rv != QTI_NOT_EQUAL) {
            return ti->complexCodeAcceptsCallable(n) ? rv : QTI_NOT_EQUAL;
        }
    }
    return ti->acceptsBrokenSoftNull(n, policy) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
}

// returns the list or hash that a call argument is or refers to, if any, and whether its element type is untyped,
// as the element type of a container built at runtime without a declared element type is; a hashdecl hash is a
// declared structure, not generic data, and is left to the hashdecl rules
namespace {
//! holds the list or hash of a weak reference with a reference of its own while a call argument is checked (qore#7198)
/** The release, which can run destructors, is out of the path of the other values, as is the ExceptionSink that it
    needs.
*/
struct QoreCallArgWeakTarget {
    AbstractQoreNode* target = nullptr;

    ~QoreCallArgWeakTarget() {
        if (target) [[unlikely]] {
            release(target);
        }
    }

    static QORE_INTERN_NOINLINE void release(AbstractQoreNode* target) {
        ExceptionSink xsink;
        target->deref(&xsink);
    }
};
}

// the list or hash of a weak reference is held by \a weak_target with a reference of its own, or is a new empty one if
// it was freed (qore#7198); returns false for a value that is not a container (a list, a hash or a buffer), whose match
// is that of its value, so that the match of a scalar argument tests nothing more (qore#8993); \a ot is set to the
// type of the value
static QORE_INTERN_ALWAYS_INLINE bool qore_get_call_arg_container(const QoreValue& n, qore_type_t& ot,
        const QoreListNode*& l, const QoreHashNode*& h, bool& untyped, QoreCallArgWeakTarget& weak_target) {
    l = nullptr;
    h = nullptr;
    untyped = false;
    ot = n.getType();
    switch (ot) {
        case NT_LIST:
            l = n.get<const QoreListNode>();
            break;

        case NT_WEAKREF_LIST: {
            QoreListNode* target = n.get<const WeakListReferenceNode>()->lock();
            weak_target.target = target;
            l = target;
            break;
        }

        case NT_HASH:
            h = n.get<const QoreHashNode>();
            break;

        case NT_WEAKREF_HASH: {
            QoreHashNode* target = n.get<const WeakHashReferenceNode>()->lock();
            weak_target.target = target;
            h = target;
            break;
        }

        case NT_BUFFER:
            return true;

        default:
            return false;
    }
    if (h && h->getHashDecl()) {
        h = nullptr;
        return true;
    }
    untyped = !QoreTypeInfo::hasType(l ? l->getValueTypeInfo() : h->getValueTypeInfo());
    return true;
}

// checks every element of an untyped container against the element type of a typed container parameter type, as
// QoreTypeSpec::acceptInputComplexList()/acceptInputComplexHash() will when the argument is bound; returns false
// at the first element that is not accepted, otherwise lowers quality to the worst element match
template <typename MatchPolicy>
static bool qore_call_arg_elements_accepted(const QoreTypeInfo* elem_ti, const QoreListNode* l,
        const QoreHashNode* h, int& quality, bool& content_dependent, MatchPolicy policy) {
    // a hash element is converted to a hashdecl element type by QoreTypeInfo::retypeValue(), which checks its keys
    // as it builds the typed hash; as for a typed container whose elements may be converted, the match is decided by
    // the type here and the conversion reports a key that does not belong to the hashdecl
    bool elem_hashdecl = QoreTypeInfo::getTypedHash(elem_ti);
    // likewise, an object is materialized into a list<T> element type if it is an iterator, which binding finds out
    bool elem_list = QoreTypeInfo::getComplexListValueType(elem_ti);
    int* quality_ptr;
    auto check = [elem_ti, elem_hashdecl, elem_list, &quality_ptr, &content_dependent, policy] (const QoreValue& v)
            -> bool {
        int elem_quality;
        qore_type_result_e elem_rv = QoreTypeInfo::runtimeAcceptsCallArgImpl(elem_ti, v, elem_quality,
            content_dependent, policy);
        if (elem_rv == QTI_NOT_EQUAL) {
            if (!(elem_hashdecl && v.getType() == NT_HASH) && !(elem_list && v.getType() == NT_OBJECT)) {
                return false;
            }
            elem_rv = QTI_AMBIGUOUS;
            elem_quality = QTI_AMBIGUOUS;
        }
        // Preserve primary score dominance (and exact > widened for typed container elements, issue #5541) while
        // keeping scalar element quality in 1..4 (identical to base) so untyped container quality never inflates
        // relative to sibling parameters.
        qore_type_t vt = v.getType();
        int eff_quality;
        if (vt != NT_HASH && vt != NT_LIST && vt != NT_BUFFER && vt != NT_WEAKREF_HASH && vt != NT_WEAKREF_LIST) {
            eff_quality = elem_rv;
        } else if (elem_rv == QTI_IDENT) {
            eff_quality = (elem_quality >= QTI_IDENT) ? 5 : 4;
        } else if (elem_rv == QTI_AMBIGUOUS && elem_quality <= 5) {
            eff_quality = elem_quality;
        } else {
            eff_quality = elem_rv;
        }
        if (eff_quality < *quality_ptr) {
            *quality_ptr = eff_quality;
        }
        return true;
    };
    assert(l || h);
    return QoreElementMatches::match(l ? static_cast<const AbstractQoreNode*>(l) : h, l ? l->size() : h->size(),
        elem_ti, qore_match_policy_kind(policy) | 1, quality, [&](int& result) -> bool {
            quality_ptr = &result;
            if (l) {
                QoreMatchSnapshot<QoreListNode, qore_list_private> snapshot(l);
                l = *snapshot;
                for (size_t i = 0, e = l->size(); i < e; ++i) {
                    if (!check(l->retrieveEntry(i))) {
                        return false;
                    }
                }
                return true;
            }
            QoreMatchSnapshot<QoreHashNode, qore_hash_private> snapshot(h);
            // the members are read in place: a hash iterator would allocate its state for each argument checked
            for (const HashMember* m : qore_hash_private::get(**snapshot)->member_list) {
                if (!check(m->val)) {
                    return false;
                }
            }
            return true;
        });
}

// Adjusts runtime call-argument primary score and tie-break quality for a typed container argument given the exact
// QoreAcceptSpec \a t that matched \a n (qore#8993).
// Non-container and untyped-container arguments never reach this helper (handled on the fast path in
// runtimeAcceptsCallArgImpl()). Generic/plain container parameters keep their primary score QTI_NEAR (3) unchanged
// so multi-parameter and varargs overloads (such as HttpServerUtil::makeResponse()) keep their existing ranking,
// while optional typed containers (*hash<Foo>, *list<T>, *buffer<T>) and derived->base hashdecls also score QTI_NEAR
// and rank on the quality tier:
//   exact optional typed (6) > derived/nullable-widened required (5) > derived/widened optional (4)
//   > plain (3) > generic <auto> (2) > softlist wrapping non-list container (1).
// For QTI_IDENT matches on complex hash/list/softlist (where both required and optional return QTI_IDENT), quality
// ranks required exact (5) > optional exact (4) > required widened (2) > optional widened (1).
// Returns true if t is the catch-all NT_LIST accept spec that QoreComplexSoftListTypeInfo /
// QoreComplexSoftListOrNothingTypeInfo place immediately after their QTS_COMPLEXSOFTLIST spec.
// That spec converts lists to softlist<T> rather than acting as a plain untyped list parameter.
static QORE_INTERN_ALWAYS_INLINE bool qore_is_softlist_fallback_list_spec(const QoreTypeInfo* ti,
        const QoreAcceptSpec& t) {
    const auto& specs = ti->getAcceptSpecs();
    const QoreAcceptSpec* first = specs.data();
    return &t > first && (&t - 1)->spec.getTypeSpec() == QTS_COMPLEXSOFTLIST;
}

// Container call-argument ranking (qore#8993): the run-time rules here and the parse-time rules in
// QoreTypeInfo::parseAcceptsCallArg() must give the same score and quality for a value of the argument's type, so
// that a call resolved at parse time and one resolved at run time select the same variant; change both together.
//
// Quality ranks variants with the same score (the higher, the better):
//   6  the parameter's element type (or hashdecl) is the argument's own, and the container is converted only to
//      the parameter's container type (an optional or inexact spec), or a buffer that needs no nullable copy
//   5  required parameter: the argument's element type is the parameter's, or a base / parameterized hashdecl
//   4  optional parameter (*T) of the same kind as 5, or an element type that the parameter's element type accepts
//      with a conversion or as a subtype (inexact spec); *hash<string, T> is an exact spec, so for an argument of its
//      type its score (QTI_IDENT) is above that of a generic parameter, and the quality decides only for the others
//   3  plain container parameter (hash, list, buffer and their optional types)
//   2  generic container parameter (hash<auto>, list<auto>), or a required typed parameter whose element type
//      accepts the argument's but is not the same
//   1  softlist<T> wrapping a value that is not a list, or an optional typed parameter whose element type accepts
//      the argument's but is not the same
// otherwise the quality is the score.
//
// Run time                                           Parse time
//   qore_adjust_runtime_container_call_match()         the typed-container switch of parseAcceptsCallArg()
//   qore_runtime_elem_type_accepted() (QTI_NEAR)       the element-type parseAccepts() branches there (QTI_NEAR)
//   QoreTypeSpec::runtimeAcceptsValueImpl():           the softlist cap at the top of parseAcceptsCallArg() and
//     softlist<T> wrapping gives QTI_NEAR                qore_softlist_wrap_runtime_near()
//   the fold rule (QTI_AMBIGUOUS, quality = score)     may_not_match: the call is resolved at run time
//   the value of an optional or union argument         qore_container_max_runtime_score() (max_result)
//   runtimeFindVariantImpl(): score, then quality      parseFindVariant(): score, then the number of exact
//     with the number of exact matches above 16 bits     matches, then quality, then the fewest parameters
//     (qore_call_exact_match_bonus), then the fewest
//     parameters

// Ranks a typed container argument whose element type \a vti is not matched as an exact type by the typed container
// accept spec \a t with the element type \a elem_ti (rv is not QTI_IDENT): the parameter's element type accepts the
// argument's element type with a conversion or as a subtype; returns false if the match comes from the fold rule
// (qore#8993).  The spec's match (QoreTypeSpec::runtimeAcceptsValueImpl()) already tested parseAccepts(elem_ti, vti):
// a spec that matches such a type exactly returns QTI_IDENT, so QTI_AMBIGUOUS from an exact spec comes from the fold
// rule only, and parseAccepts() is called only for an inexact spec, to learn whether the element type may not match
static QORE_INTERN_ALWAYS_INLINE bool qore_runtime_elem_type_accepted(const QoreAcceptSpec& t,
        const QoreTypeInfo* elem_ti, const QoreTypeInfo* vti, qore_type_result_e& rv, int& quality) {
    if (t.exact || !vti || !QoreTypeInfo::hasType(vti)) {
        return false;
    }
    if (QoreTypeInfo::equal(elem_ti, vti)) {
        rv = QTI_NEAR;
        quality = 6;
        return true;
    }
    bool elem_mnm = false;
    if (QoreTypeInfo::parseAccepts(elem_ti, vti, elem_mnm) && !elem_mnm) {
        rv = QTI_NEAR;
        quality = 4;
        return true;
    }
    return false;
}

// the quality of a value that is not a list wrapped by softlist<T> (or a list wrapped as a single element), which
// scores QTI_NEAR: 1 if T takes the value as a value of its own type (ex: softlist<hash<Foo>> with a hash<Foo>), else
// 0 (ex: softlist<hash<auto>> with a hash<Foo>), so a softlist with the value's own element type ranks first, as at
// parse time (qore_softlist_wrap_quality_parse(); qore#8993)
static QORE_INTERN_NOINLINE int qore_softlist_wrap_quality_runtime(const QoreTypeInfo* elem_ti, const QoreValue& n) {
    return QoreTypeInfo::runtimeAcceptsValue(elem_ti, n) == QTI_IDENT ? 1 : 0;
}

static QORE_INTERN_ALWAYS_INLINE void qore_adjust_runtime_container_call_match(const QoreTypeInfo* ti,
        const QoreAcceptSpec& t, const QoreValue& n, qore_type_t ot, const QoreListNode* l, const QoreHashNode* h,
        qore_type_result_e& rv, int& quality) {
    if (rv <= QTI_WILDCARD) {
        quality = rv;
        return;
    }
    // whether the parameter is optional (*T) is read only where it ranks the match, and is cached on the type
    auto is_opt = [ti] () -> bool { return QoreTypeInfo::returnsNothing(ti); };
    auto ts = t.spec.getTypeSpec();

    if (ot == NT_HASH || ot == NT_WEAKREF_HASH) {
        if (ot == NT_HASH && qore_container_is_freed(n.getPtr(), NT_HASH)) [[unlikely]] {
            quality = rv;
            return;
        }
        // Hashdecl argument (qore_get_call_arg_container clears h for hashdecls)
        if (!h) {
            const TypedHashDecl* arg_hd = nullptr;
            if (ot == NT_HASH) {
                arg_hd = n.get<const QoreHashNode>()->getHashDecl();
            } else {
                // a hash keeps its hashdecl when it is freed (matches QoreTypeSpec::runtimeAcceptsValueImpl())
                arg_hd = n.get<const WeakHashReferenceNode>()->borrow()->getHashDecl();
            }
            if (!arg_hd) {
                quality = rv;
                return;
            }
            if (rv == QTI_IDENT) {
                quality = QTI_IDENT;
                return;
            }
            switch (ts) {
                case QTS_HASHDECL: {
                    const TypedHashDecl* param_hd = t.spec.getHashDecl();
                    const typed_hash_decl_private* source = typed_hash_decl_private::get(*arg_hd);
                    const typed_hash_decl_private* target = typed_hash_decl_private::get(*param_hd);
                    if (source->equal(*target)) {
                        rv = QTI_NEAR;
                        quality = 6;
                        return;
                    }
                    bool t_mnm = false;
                    bool t_mnf = false;
                    qore_type_result_e grv = qore_parameterized_hashdecl_accepts(param_hd, arg_hd, t_mnm, t_mnf);
                    if (grv != QTI_NOT_EQUAL) {
                        rv = QTI_NEAR;
                        quality = (grv == QTI_IDENT) ? 6 : (is_opt() ? 4 : 5);
                        return;
                    }
                    if (!target->isParameterizedHashDecl() && source->isDescendantOf(*target)) {
                        rv = QTI_NEAR;
                        quality = is_opt() ? 4 : 5;
                        return;
                    }
                    break;
                }
                case QTS_COMPLEXHASH:
                    if (is_auto_vti(t.spec.getComplexHash())) {
                        quality = 2;
                        return;
                    }
                    break;
                case QTS_TYPE:
                    if (t.spec.isRuntimeBaseType(NT_HASH)) {
                        quality = 3;
                        return;
                    }
                    break;
                case QTS_COMPLEXSOFTLIST:
                    quality = (rv == QTI_NEAR) ? qore_softlist_wrap_quality_runtime(t.spec.getComplexList(), n) : rv;
                    return;
                default:
                    break;
            }
            quality = rv;
            return;
        }
        // Typed complex hash argument: hash<string, V>
        const QoreTypeInfo* vti = h->getValueTypeInfo();
        switch (ts) {
            case QTS_COMPLEXHASH: {
                const QoreTypeInfo* elem_ti = t.spec.getComplexHash();
                if (is_auto_vti(elem_ti)) {
                    quality = 2;
                    return;
                }
                if (rv == QTI_IDENT) {
                    if (QoreTypeInfo::equal(elem_ti, vti)) {
                        quality = is_opt() ? 4 : 5;
                    } else {
                        quality = is_opt() ? 1 : 2;
                    }
                    return;
                }
                // a typed hash spec is exact (hash<string, T> and *hash<string, T>), so any other match of a typed
                // hash comes from the fold rule (see qore_runtime_elem_type_accepted())
                assert(t.exact);
                quality = rv;
                return;
            }
            case QTS_TYPE:
                if (t.spec.isRuntimeBaseType(NT_HASH)) {
                    quality = 3;
                    return;
                }
                break;
            case QTS_COMPLEXSOFTLIST:
                quality = (rv == QTI_NEAR) ? qore_softlist_wrap_quality_runtime(t.spec.getComplexList(), n) : rv;
                return;
            default:
                break;
        }
        quality = rv;
        return;
    }

    if (ot == NT_LIST || ot == NT_WEAKREF_LIST) {
        if (ot == NT_LIST && qore_container_is_freed(n.getPtr(), NT_LIST)) [[unlikely]] {
            quality = rv;
            return;
        }
        if (!l) {
            quality = rv;
            return;
        }
        const QoreTypeInfo* vti = l->getValueTypeInfo();
        if (ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST) {
            const QoreTypeInfo* elem_ti = t.spec.getComplexList();
            if (is_auto_vti(elem_ti)) {
                quality = 2;
                return;
            }
            if (rv == QTI_IDENT) {
                if (QoreTypeInfo::equal(elem_ti, vti)) {
                    quality = is_opt() ? 4 : 5;
                } else {
                    quality = is_opt() ? 1 : 2;
                }
                return;
            }
            if (qore_runtime_elem_type_accepted(t, elem_ti, vti, rv, quality)) {
                return;
            }
            // fold / may_not_match conversion keeps QTI_AMBIGUOUS; softlist wrapping the list as a single element
            // (e.g. softlist<list<int>> with list<int>) gets the quality of softlist wrapping hash/buffer
            quality = (ts == QTS_COMPLEXSOFTLIST && rv == QTI_NEAR)
                ? qore_softlist_wrap_quality_runtime(elem_ti, n)
                : rv;
            return;
        }
        if (ts == QTS_TYPE && t.spec.isRuntimeBaseType(NT_LIST)) {
            quality = qore_is_softlist_fallback_list_spec(ti, t) ? 1 : 3;
            return;
        }
        quality = rv;
        return;
    }

    // Typed buffer argument: buffer<V>
    assert(ot == NT_BUFFER);
    if (rv == QTI_IDENT) {
        quality = QTI_IDENT;
        return;
    }
    if (ts == QTS_COMPLEXBUFFER) {
        bool needs_nullable_copy = false;
        if (qore_complex_buffer_accepts_runtime(t.spec.getComplexBuffer(), *n.get<const QoreBufferNode>(),
                needs_nullable_copy)) {
            quality = needs_nullable_copy ? (is_opt() ? 4 : 5) : 6;
            rv = QTI_NEAR;
            return;
        }
    } else if (ts == QTS_TYPE && t.spec.isRuntimeBaseType(NT_BUFFER)) {
        quality = 3;
        return;
    } else if (ts == QTS_COMPLEXSOFTLIST) {
        quality = (rv == QTI_NEAR) ? qore_softlist_wrap_quality_runtime(t.spec.getComplexList(), n) : rv;
        return;
    }
    quality = rv;
}

qore_type_result_e QoreTypeInfo::runtimeAcceptsCallArg(const QoreTypeInfo* ti, const QoreValue& n, int& quality,
        bool& content_dependent) {
    return runtimeAcceptsCallArgImpl(ti, n, quality, content_dependent,
        CallArgTypeMatchPolicy<DefaultTypeMatchPolicy>{});
}

qore_type_result_e QoreTypeInfo::runtimeAcceptsCallArg(const QoreTypeInfo* ti, const QoreValue& n, int& quality,
        bool& content_dependent, LexicalSemanticPolicy policy) {
    return runtimeAcceptsCallArgImpl(ti, n, quality, content_dependent,
        CallArgTypeMatchPolicy<LexicalTypeMatchPolicy>{{policy}});
}

template <typename MatchPolicy>
qore_type_result_e QoreTypeInfo::runtimeAcceptsCallArgImpl(const QoreTypeInfo* ti, const QoreValue& n, int& quality,
        bool& content_dependent, MatchPolicy policy) {
    qore_type_t ot;
    const QoreListNode* l;
    const QoreHashNode* h;
    bool untyped;
    QoreCallArgWeakTarget weak_target;
    // a value that is not a container, and any value for a parameter without a type, has the match of its value
    // (the fast path of scalar arguments, which tests nothing else)
    if (!qore_get_call_arg_container(n, ot, l, h, untyped, weak_target) || !hasType(ti)) {
        // The overload cache keys both kinds of date as NT_DATE. A restricted union can score them
        // differently, even when the first member converts both, so do not reuse that choice (qore#9739).
        if (n.getType() == NT_DATE && ti && ti->isUnion() && ti->validatesInputImpl()) {
            content_dependent = true;
        }
        qore_type_result_e rv = policy.value(ti, n, true);
        quality = rv;
        return rv;
    }
    // empty untyped containers keep the rule of issue #2647, and empty typed containers have no elements to check;
    // a hashdecl hash and a buffer are ranked by the spec that matches them (qore#8993)
    if ((!l && !h) || (l ? l->empty() : h->empty())) {
        if (untyped) {
            qore_type_result_e rv = policy.value(ti, n, true);
            quality = rv;
            return rv;
        }
        for (auto& t : ti->accept_vec) {
            qore_type_result_e rv = policy.spec(t.spec, n, t.exact, true);
            if (rv != QTI_NOT_EQUAL) {
                if (!ti->complexCodeAcceptsCallable(n)) {
                    quality = QTI_NOT_EQUAL;
                    return QTI_NOT_EQUAL;
                }
                qore_adjust_runtime_container_call_match(ti, t, n, ot, l, h, rv, quality);
                return rv;
            }
        }
        quality = QTI_NOT_EQUAL;
        return QTI_NOT_EQUAL;
    }

    // the element type of each typed container in the type that matches the kind of the value
    auto get_elem_ti = [l] (const QoreAcceptSpec& t) -> const QoreTypeInfo* {
        const QoreTypeInfo* elem_ti = l ? t.spec.getComplexList() : t.spec.getComplexHash();
        return elem_ti && !is_auto_vti(elem_ti) ? elem_ti : nullptr;
    };

    // as in runtimeAcceptsValue(), the first type in the type that accepts the value gives the result
    for (auto& t : ti->accept_vec) {
        const QoreTypeInfo* elem_ti = get_elem_ti(t);
        if (untyped) {
            // every element of an untyped container is checked against a typed container type
            if (elem_ti) {
                content_dependent = true;
                int elem_quality = 5;
                if (qore_call_arg_elements_accepted(elem_ti, l, h, elem_quality, content_dependent, policy)) {
                    quality = elem_quality;
                    return QTI_AMBIGUOUS;
                }
                continue;
            }
            qore_type_result_e rv = policy.spec(t.spec, n, t.exact, true);
            if (rv != QTI_NOT_EQUAL) {
                quality = rv;
                return rv;
            }
            continue;
        }

        // a typed container: the type decides, except where the verdict depends on the elements, which are then
        // checked as binding will convert them; the result and its quality are those of the type, so a call that
        // binding accepts selects the variant it selected without the check
        qore_type_result_e rv = policy.spec(t.spec, n, t.exact, true);
        if (rv == QTI_NOT_EQUAL) {
            continue;
        }
        auto type_has_complex_code = [] (const auto& self_ref, const QoreTypeInfo* target) -> bool {
            if (!QoreTypeInfo::hasType(target)) {
                return false;
            }
            if (target->isComplexCode()) {
                return true;
            }
            for (const auto& sp : target->getAcceptSpecs()) {
                q_typespec_t ts = sp.spec.getTypeSpec();
                if ((ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST)
                        && self_ref(self_ref, sp.spec.getComplexList())) {
                    return true;
                }
                if (ts == QTS_COMPLEXHASH && self_ref(self_ref, sp.spec.getComplexHash())) {
                    return true;
                }
            }
            return false;
        };
        auto find_softlist_hash_elem_ti = [] (const auto& self_ref, const QoreTypeInfo* target,
                const QoreTypeInfo* src_vti) -> const QoreTypeInfo* {
            if (!QoreTypeInfo::hasType(target)) {
                return nullptr;
            }
            for (const auto& sp : target->getAcceptSpecs()) {
                q_typespec_t ts = sp.spec.getTypeSpec();
                if (ts == QTS_COMPLEXSOFTLIST) {
                    if (const QoreTypeInfo* found = self_ref(self_ref, sp.spec.getComplexList(), src_vti)) {
                        return found;
                    }
                } else if (ts == QTS_COMPLEXHASH) {
                    const QoreTypeInfo* inner_h = sp.spec.getComplexHash();
                    if (is_auto_vti(inner_h)) {
                        return nullptr;
                    }
                    if (QoreTypeInfo::parseAccepts(inner_h, src_vti)
                            || qore_container_value_may_convert_to(inner_h, src_vti)) {
                        return inner_h;
                    }
                }
            }
            return nullptr;
        };

        const QoreTypeInfo* check_elem_ti = nullptr;
        if (elem_ti) {
            // a value whose element type is the element type needs no check; another one does if the match comes
            // from the fold rule, which accepts nested containers by their shape, or if its element type may not
            // match (ex: list<list<auto>> for list<list<int>>, which the type accepts as an exact match), or if
            // the target element type validates callable signatures (code<...> given plain code)
            const QoreTypeInfo* vti = l ? l->getValueTypeInfo() : h->getValueTypeInfo();
            // an element type that the element type still validates (date for date<absolute>) needs the check
            // (issue #5782)
            if (vti != elem_ti && !QoreTypeInfo::acceptsInputUnchecked(elem_ti, vti)) {
                bool may_not_match = false;
                if (type_has_complex_code(type_has_complex_code, elem_ti)) {
                    check_elem_ti = elem_ti;
                } else if (rv == QTI_AMBIGUOUS) {
                    if (!QoreTypeInfo::parseAccepts(elem_ti, vti, may_not_match) || may_not_match
                            || policy.spec(t.spec, n, t.exact, false) == QTI_NOT_EQUAL) {
                        check_elem_ti = elem_ti;
                    }
                } else if (QoreTypeInfo::parseAccepts(elem_ti, vti, may_not_match) && may_not_match) {
                    check_elem_ti = elem_ti;
                }
            }
        } else if (h && t.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST) {
            // A single typed complex hash wrapped by softlist<hash<string, ...>> (or nested softlists) must
            // also check its values when the hash value type may not match or folds by shape (qore#9140)
            const QoreTypeInfo* vti = h->getValueTypeInfo();
            if (vti && QoreTypeInfo::hasType(vti)) {
                if (const QoreTypeInfo* inner_h = find_softlist_hash_elem_ti(find_softlist_hash_elem_ti,
                        t.spec.getComplexList(), vti)) {
                    if (vti != inner_h && !QoreTypeInfo::acceptsInputUnchecked(inner_h, vti)) {
                        bool may_not_match = false;
                        if (type_has_complex_code(type_has_complex_code, inner_h)
                                || !QoreTypeInfo::parseAccepts(inner_h, vti, may_not_match)
                                || may_not_match) {
                            check_elem_ti = inner_h;
                        }
                    }
                }
            }
        }
        if (check_elem_ti) {
            content_dependent = true;
            int elem_quality = QTI_IDENT;
            if (!qore_call_arg_elements_accepted(check_elem_ti, l, h, elem_quality, content_dependent, policy)) {
                continue;
            }
        }
        qore_adjust_runtime_container_call_match(ti, t, n, ot, l, h, rv, quality);
        return rv;
    }
    quality = QTI_NOT_EQUAL;
    return QTI_NOT_EQUAL;
}

bool QoreTypeInfo::acceptsBrokenSoftNull(const QoreValue& n, LexicalSemanticPolicy policy) const {
    return policy.brokenSoftTypes() && n.getType() == NT_NULL && brokenSoftNullImpl();
}

void QoreTypeInfo::concatNameConverted(QoreString& str) const {
    qore_string_private* p = qore_string_private::get(str);
    const qore_string_private* np = qore_string_private::get(tname);
    if (!np->len) {
        return;
    }
    // a name in ASCII is the same bytes in an encoding in which every ASCII character is itself
    bool ascii_identical = qore_encoding_private::get(*p->getEncoding())->isAsciiIdentical();
    if (ascii_identical && np->isDataAscii()) {
        p->concat_intern(np->effective_buf(), np->len);
        return;
    }
    ExceptionSink xsink;
    if (!p->concat(&tname, &xsink)) {
        return;
    }
    xsink.clear();
    if (!ascii_identical) {
        return;
    }
    // the name has a character that the encoding of the string does not have: its ASCII characters are appended,
    // with '?' in place of each other character
    bool utf8 = np->getEncoding() == QCS_UTF8;
    const char* b = np->effective_buf();
    for (size_t i = 0; i < np->len; ++i) {
        unsigned char c = (unsigned char)b[i];
        if (c < 0x80) {
            p->concat((char)c);
        } else if (!utf8 || (c & 0xc0) != 0x80) {
            // a UTF-8 continuation byte is part of the character whose lead byte was replaced
            p->concat('?');
        }
    }
}

void QoreTypeInfo::doNonNumericWarning(const QoreProgramLocation* loc, const char* preface) const {
    QoreStringNode* desc = new QoreStringNode(preface);
    getThisTypeImpl(*desc);
    desc->sprintf(", which does not evaluate to a numeric type, therefore will always evaluate to 0 at runtime");
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION", desc);
}

void QoreTypeInfo::doNonBooleanWarning(const QoreProgramLocation* loc, const char* preface) const {
    QoreStringNode* desc = new QoreStringNode(preface);
    getThisTypeImpl(*desc);
    desc->sprintf(", which does not evaluate to a numeric or boolean type, therefore will always evaluate to False at runtime");
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION", desc);
}

void QoreTypeInfo::doNonStringWarning(const QoreProgramLocation* loc, const char* preface) const {
    QoreStringNode* desc = new QoreStringNode(preface);
    getThisTypeImpl(*desc);
    desc->sprintf(", which cannot be converted to a string, therefore will always evaluate to an empty string at runtime");
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION", desc);
}

void QoreTypeInfo::doNonStringError(const QoreProgramLocation* loc, const char* preface) const {
    QoreStringNode* desc = new QoreStringNode(preface);
    getThisTypeImpl(*desc);
    desc->sprintf(", which cannot be converted to a string, therefore will always evaluate to an empty string at runtime");
    parseException(*loc, "INVALID-OPERATION", desc);
}


const QoreTypeInfo* QoreTypeInfo::getHardReference(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return ti;
    }
    if (!QoreTypeInfo::parseAcceptsReturns(ti, NT_REFERENCE)) {
        return ti;
    }
    if (ti == referenceTypeInfo) {
        return &staticHardReferenceTypeInfo.value;
    }
    if (ti == referenceOrNothingTypeInfo) {
        return &staticHardReferenceOrNothingTypeInfo.value;
    }
    {
        const QoreComplexReferenceTypeInfo* type = dynamic_cast<const QoreComplexReferenceTypeInfo*>(ti);
        if (type) {
            return type->getHardReference();
        }
    }
    const QoreComplexReferenceOrNothingTypeInfo* type = dynamic_cast<const QoreComplexReferenceOrNothingTypeInfo*>(ti);
    // ti is not itself a reference type, but its specs match any base type, including a reference (e.g. a
    // symbolic type parameter).  There is no hard-reference form to substitute for such a type, so return it
    // unchanged rather than dereferencing a null cast.
    if (!type) {
        return ti;
    }
    return type->getHardReference();
}

#if 0
const QoreTypeInfo* QoreTypeInfo::getRuntimeType(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return ti;
    }
    if (!QoreTypeInfo::parseAcceptsReturns(ti, NT_REFERENCE)) {
        return ti;
    }
    if (dynamic_cast<const QoreReferenceTypeInfo*>(ti) || dynamic_cast<const QoreReferenceOrNothingTypeInfo*>(ti)) {
        return autoTypeInfo;
    }
    {
        const QoreComplexReferenceTypeInfo* type = dynamic_cast<const QoreComplexReferenceTypeInfo*>(ti);
        if (type) {
            return getRuntimeType(type->getRuntimeType());
        }
    }
    const QoreComplexReferenceOrNothingTypeInfo* type = dynamic_cast<const QoreComplexReferenceOrNothingTypeInfo*>(ti);
    assert(type);
    return getRuntimeType(type->getRuntimeType());
}
#endif

template <typename T>
bool typespec_vec_compare(const T& a, const T& b) {
    if (a.size() != b.size())
        return false;
    for (unsigned i = 0; i < a.size(); ++i) {
        if (a[i].spec != b[i].spec)
            return false;
    }
    return true;
}

bool accept_vec_compare(const q_accept_vec_t& a, const q_accept_vec_t& b) {
    return typespec_vec_compare<q_accept_vec_t>(a, b);
}

bool return_vec_compare(const q_return_vec_t& a, const q_return_vec_t& b) {
    return typespec_vec_compare<q_return_vec_t>(a, b);
}

// returns true if a pair of specs names the same two different types as one of the first \a size pairs of the lists
/** A pair that names one type twice is not searched for: its comparison ends at once
*/
static bool qore_spec_pair_in(const QoreTypeSpec& a, const QoreTypeSpec& b, const q_accept_vec_t& va,
        const q_accept_vec_t& vb, size_t size) {
    const QoreTypeInfo* ta = a.getNamedType();
    if (!ta || a.getTypeSpec() != b.getTypeSpec() || ta == b.getNamedType()) {
        return false;
    }
    for (size_t i = 0; i < size; ++i) {
        if (a.namesSameType(va[i].spec) && b.namesSameType(vb[i].spec)) {
            return true;
        }
    }
    return false;
}

bool return_specs_compare(const q_return_vec_t& ra, const q_return_vec_t& rb, const q_accept_vec_t& aa,
        const q_accept_vec_t& ab) {
    if (ra.size() != rb.size()) {
        return false;
    }
    for (size_t i = 0; i < ra.size(); ++i) {
        if (!qore_spec_pair_in(ra[i].spec, rb[i].spec, aa, ab, aa.size()) && ra[i].spec != rb[i].spec) {
            return false;
        }
    }
    return true;
}

qore_type_result_e QoreSpecMatches::match(const QoreTypeSpec& target, const QoreTypeSpec& source,
        bool& may_not_match) {
    may_not_match = false;
    bool may_need_filter = false;
    const QoreTypeInfo* tt = target.getNamedType();
    const QoreTypeInfo* st = tt ? source.getNamedType() : nullptr;
    if (!st || st == tt) {
        return target.match(source, may_not_match, may_need_filter);
    }
    for (size_t i = 0, e = first_size + more.size(); i < e; ++i) {
        const SpecMatch& m = i < first_size ? first[i] : more[i - first_size];
        // a list and a soft list match a list or a soft list in the same way, but not any other type
        if (m.target->namesSameType(target) && m.source->namesSameType(source)
                && ((m.target->getTypeSpec() == target.getTypeSpec() && m.source->getTypeSpec() == source.getTypeSpec())
                    || (target.isListSpec() && source.isListSpec()))) {
            may_not_match = m.may_not_match;
            return m.result;
        }
    }
    SpecMatch m {&target, &source, target.match(source, may_not_match, may_need_filter), false};
    m.may_not_match = may_not_match;
    if (first_size < InlineSize) {
        first[first_size++] = m;
    } else {
        more.push_back(m);
    }
    return m.result;
}

static const char* qore_type_arg_plural(size_t count) {
    return count == 1 ? "" : "s";
}

static void qore_raise_type_arg_count_error(const QoreProgramLocation* loc, const char* resolved_name,
        const char* kind, const char* generic_name, size_t expected, size_t required, size_t actual,
        const char* missing_param, int& err) {
    if (expected == required) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; generic %s '%s' declares %d type "
            "parameter%s, but %d type argument%s %s provided", resolved_name, kind, generic_name, (int)expected,
            qore_type_arg_plural(expected), (int)actual, qore_type_arg_plural(actual),
            actual == 1 ? "was" : "were");
    } else if (actual < required && missing_param) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; generic %s '%s' declares %d type "
            "parameter%s (%d required, %d defaulted), but %d type argument%s %s provided; missing required type "
            "parameter '%s'", resolved_name, kind, generic_name, (int)expected, qore_type_arg_plural(expected),
            (int)required, (int)(expected - required), (int)actual, qore_type_arg_plural(actual),
            actual == 1 ? "was" : "were", missing_param);
    } else {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; generic %s '%s' declares %d type "
            "parameter%s (%d required, %d defaulted), but %d type argument%s %s provided", resolved_name, kind,
            generic_name, (int)expected, qore_type_arg_plural(expected), (int)required,
            (int)(expected - required), (int)actual, qore_type_arg_plural(actual),
            actual == 1 ? "was" : "were");
    }
    err = -1;
}

static const QoreTypeInfo* qore_resolve_parse_default_type_arg(const char* default_type,
        const QoreProgramLocation* loc, int& err) {
    std::unique_ptr<QoreParseTypeInfo> default_pti(qore_parse_type_string_to_pti(default_type));
    if (!default_pti) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve generic type parameter default '%s'",
            default_type ? default_type : "");
        err = -1;
        return autoTypeInfo;
    }
    const QoreTypeInfo* arg = QoreParseTypeInfo::resolveAny(default_pti.get(), loc, err);
    return arg ? arg : autoTypeInfo;
}

namespace {
//! A check of a bound of a type parameter in progress on the thread: the frames of the checks are an intrusive stack
/** A bound that names its own generic type (class Self<T: Self<int>>) is checked again while it is resolved; the
    check in progress decides it, so a nested check of the same bound is not made, which would never end (qore#5774).
    The stack has no thread-local object with a destructor: code run at exit by the static objects can check bounds
    after exit() destroyed the thread-local objects of its thread (qore#8448)
*/
class QoreBoundCheckScope {
public:
    //! pushes the check of \a bound on the stack whose top is \a top
    QoreBoundCheckScope(QoreBoundCheckScope*& top, const char* bound) : top(top), bound(bound), prev(top) {
        top = this;
    }

    ~QoreBoundCheckScope() {
        assert(top == this);
        top = prev;
    }

    QoreBoundCheckScope(const QoreBoundCheckScope&) = delete;
    QoreBoundCheckScope& operator=(const QoreBoundCheckScope&) = delete;

    //! returns true if a check of \a bound is in progress on the stack whose top is \a top
    static bool inCheck(const QoreBoundCheckScope* top, const char* bound) {
        for (; top; top = top->prev) {
            if (top->bound == bound) {
                return true;
            }
        }
        return false;
    }

private:
    QoreBoundCheckScope*& top;
    const char* bound;
    QoreBoundCheckScope* prev;
};

//! the bound checks of parsing in progress on the thread (qore_check_parse_type_arg_bound())
constinit thread_local QoreBoundCheckScope* parse_bounds_in_check = nullptr;
//! the bound checks at run time in progress on the thread (qore_runtime_type_arg_satisfies_bound())
constinit thread_local QoreBoundCheckScope* runtime_bounds_in_check = nullptr;
}

static const QoreTypeInfo* qore_resolve_runtime_default_type_arg(const char* default_type) {
    std::unique_ptr<QoreParseTypeInfo> default_pti(qore_parse_type_string_to_pti(default_type));
    return default_pti ? QoreParseTypeInfo::resolveRuntime(default_pti.get()) : nullptr;
}

static int qore_check_parse_type_arg_bound(const QoreProgramLocation* loc, const char* resolved_name,
        const char* kind, const char* generic_name, const char* param_name, const char* bound_type,
        const QoreTypeInfo* arg) {
    if (!bound_type || !*bound_type) {
        return 0;
    }

    // a bound that names its own generic type (class Self<T: Self<int>>) is checked again while it is resolved here;
    // the check in progress decides it with the bound resolved, so a nested check of the same bound is not made,
    // which would never end (qore#5774)
    if (QoreBoundCheckScope::inCheck(parse_bounds_in_check, bound_type)) {
        return 0;
    }
    QoreBoundCheckScope bound_check(parse_bounds_in_check, bound_type);

    int err = 0;
    std::unique_ptr<QoreParseTypeInfo> bound_pti(qore_parse_type_string_to_pti(bound_type));
    if (!bound_pti) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve bound type '%s' for type parameter '%s' of "
            "generic %s '%s'", bound_type, param_name, kind, generic_name);
        return -1;
    }

    const QoreTypeInfo* bound = QoreParseTypeInfo::resolveAny(bound_pti.get(), loc, err);
    if (err) {
        return -1;
    }

    bool may_not_match = false;
    qore_type_result_e res = QoreTypeInfo::parseAccepts(bound, arg, may_not_match);
    if (res == QTI_NOT_EQUAL || may_not_match) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; type argument '%s' for type parameter "
            "'%s' of generic %s '%s' does not satisfy bound '%s'", resolved_name,
            QoreTypeInfo::getName(arg), param_name, kind, generic_name, bound_type);
        return -1;
    }

    return 0;
}

static bool qore_runtime_type_arg_satisfies_bound(const char* bound_type, const QoreTypeInfo* arg) {
    if (!bound_type || !*bound_type) {
        return true;
    }

    // as in qore_check_parse_type_arg_bound(): a bound that names its own generic type is decided by the check in
    // progress, not checked again while it is resolved (qore#5774)
    if (QoreBoundCheckScope::inCheck(runtime_bounds_in_check, bound_type)) {
        return true;
    }
    QoreBoundCheckScope bound_check(runtime_bounds_in_check, bound_type);

    std::unique_ptr<QoreParseTypeInfo> bound_pti(qore_parse_type_string_to_pti(bound_type));
    if (!bound_pti) {
        return false;
    }

    const QoreTypeInfo* bound = QoreParseTypeInfo::resolveRuntime(bound_pti.get());
    if (!bound) {
        return false;
    }

    bool may_not_match = false;
    qore_type_result_e res = QoreTypeInfo::parseAccepts(bound, arg, may_not_match);
    return res != QTI_NOT_EQUAL && !may_not_match;
}

static const QoreTypeInfo* qore_resolve_parse_type_parameter(const NamedScope& cscope, bool or_nothing,
        const QoreProgramLocation* loc, int& err) {
    if (cscope.size() != 1) {
        return nullptr;
    }

    const char* name = cscope.getIdentifier();
    const typed_hash_decl_private* hd = parse_get_hashdecl_type_param_context();
    if (hd && hd->hasTypeParams()) {
        for (size_t i = 0, e = hd->getTypeParamCount(); i < e; ++i) {
            const char* param = hd->getTypeParamName(i);
            if (!strcmp(name, param)) {
                return qore_get_hashdecl_type_parameter_type(hd->getHashDecl(), i, param, or_nothing);
            }
        }
    }

    const UserSignature* sig = parse_get_signature_type_param_context();
    if (sig && sig->hasTypeParameters()) {
        for (size_t i = 0, e = sig->getTypeParameterCount(); i < e; ++i) {
            const char* param = sig->getTypeParameterName(i);
            if (!strcmp(name, param)) {
                return qore_get_signature_type_parameter_type(sig, i, param, or_nothing);
            }
        }
    }

    qore_class_private* qc = parse_get_class_priv();
    if (qc && qc->hasTypeParams()) {
        for (size_t i = 0, e = qc->getTypeParamCount(); i < e; ++i) {
            const char* param = qc->getTypeParamName(i);
            if (!strcmp(name, param)) {
                if (auto* decl = DeclarationTypeParamScopeHelper::getSharedDeclaration(qc->cls)) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "%s '%s::%s' is shared by all specializations and "
                        "cannot use class type parameter '%s'", decl->getKind(), qc->cls->getName(), decl->getName(),
                        param);
                    err = -1;
                    return autoTypeInfo;
                }
                return qore_get_type_parameter_type(qc->cls, i, param, or_nothing);
            }
        }
    }

    return nullptr;
}

static TypedHashDecl* qore_parse_try_find_hashdecl(const NamedScope& nscope) {
    return qore_root_ns_private::get(*getRootNS())->parseTryFindHashDecl(nscope);
}

static const TypedHashDecl* qore_resolve_parse_hashdecl_type(const QoreParseTypeInfo& pti,
        const QoreProgramLocation* loc, int& err) {
    const TypedHashDecl* hd = qore_parse_try_find_hashdecl(*pti.cscope);
    if (!hd) {
        return nullptr;
    }

    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
    if (!pti.hasExplicitSubtypeList()) {
        if (hp->hasTypeParams()) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; generic hashdecl '%s' declares %d "
                "type parameter%s and must be used with explicit type arguments", QoreParseTypeInfo::getName(&pti),
                pti.cscope->ostr, (int)hp->getTypeParamCount(), qore_type_arg_plural(hp->getTypeParamCount()));
            err = -1;
            return hd;
        }
        return hd;
    }

    if (!hp->hasTypeParams()) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; hashdecl '%s' does not declare type "
            "parameters, so it cannot be used with %d type argument%s", QoreParseTypeInfo::getName(&pti),
            pti.cscope->ostr, (int)pti.subtypes.size(), qore_type_arg_plural(pti.subtypes.size()));
        err = -1;
        return hd;
    }

    size_t expected = hp->getTypeParamCount();
    size_t required = hp->getTypeParamRequiredCount();
    size_t actual = pti.subtypes.size();
    if (actual < required || actual > expected) {
        const char* missing = actual < required ? hp->getTypeParamName(actual) : nullptr;
        qore_raise_type_arg_count_error(loc, QoreParseTypeInfo::getName(&pti), "hashdecl", pti.cscope->ostr,
            expected, required, actual, missing, err);
        return hd;
    }

    type_vec_t args;
    args.reserve(expected);
    for (const auto& st : pti.subtypes) {
        const QoreTypeInfo* arg = QoreParseTypeInfo::resolveAny(st, loc, err);
        if (err) {
            return hd;
        }
        args.push_back(arg);
    }
    for (size_t i = actual; i < expected; ++i) {
        const char* default_type = hp->getTypeParamDefaultType(i);
        assert(default_type);
        args.push_back(qore_resolve_parse_default_type_arg(default_type, loc, err));
        if (err) {
            return hd;
        }
    }

    for (size_t i = 0; i < expected; ++i) {
        if (qore_check_parse_type_arg_bound(loc, QoreParseTypeInfo::getName(&pti), "hashdecl", pti.cscope->ostr,
                hp->getTypeParamName(i), hp->getTypeParamBoundType(i), args[i])) {
            err = -1;
            return hd;
        }
    }

    const TypedHashDecl* parameterized_hd = hp->getParameterizedHashDecl(args);
    if (!parameterized_hd) {
        // the hashdecls that its members name could not be made within the stack of this thread
        qore_count_type_stack_refusal();
        parse_raise_stack_error(loc);
        err = -1;
        return hd;
    }
    return parameterized_hd;
}

static const QoreTypeInfo* qore_resolve_parse_parameterized_class_type(const QoreParseTypeInfo& pti,
        const QoreProgramLocation* loc, int& err, bool or_nothing) {
    const QoreClass* qc = qore_root_ns_private::parseFindScopedClass(loc, *pti.cscope, false);
    if (!qc) {
        return nullptr;
    }
    // a type that names a deprecated class (qore#95)
    qore_class_private::get(*qc)->parseCheckDeprecated(loc);

    if (!qc->hasTypeParameters()) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; class '%s' does not declare type "
            "parameters, so it cannot be used with %d type argument%s", QoreParseTypeInfo::getName(&pti),
            pti.cscope->ostr, (int)pti.subtypes.size(), qore_type_arg_plural(pti.subtypes.size()));
        err = -1;
        return autoTypeInfo;
    }

    size_t expected = qc->getTypeParameterCount();
    size_t required = qc->getTypeParameterRequiredCount();
    size_t actual = pti.subtypes.size();
    if (actual < required || actual > expected) {
        const char* missing = actual < required ? qc->getTypeParameterName(actual) : nullptr;
        qore_raise_type_arg_count_error(loc, QoreParseTypeInfo::getName(&pti), "class", pti.cscope->ostr,
            expected, required, actual, missing, err);
        return autoTypeInfo;
    }

    type_vec_t args;
    args.reserve(expected);
    for (const auto& st : pti.subtypes) {
        const QoreTypeInfo* arg = QoreParseTypeInfo::resolveAny(st, loc, err);
        if (err) {
            return autoTypeInfo;
        }
        args.push_back(arg);
    }
    for (size_t i = actual; i < expected; ++i) {
        // the default resolved where the class is declared, once it is initialized (qore#6285)
        if (const QoreTypeInfo* declared = qore_class_private::get(*qc)->getTypeParamDefaultTypeInfo(i)) {
            args.push_back(declared);
            continue;
        }
        const char* default_type = qc->getTypeParameterDefaultType(i);
        assert(default_type);
        args.push_back(qore_resolve_parse_default_type_arg(default_type, loc, err));
        if (err) {
            return autoTypeInfo;
        }
    }

    for (size_t i = 0; i < expected; ++i) {
        if (qore_check_parse_type_arg_bound(loc, QoreParseTypeInfo::getName(&pti), "class", pti.cscope->ostr,
                qc->getTypeParameterName(i), qc->getTypeParameterBoundType(i), args[i])) {
            err = -1;
            return autoTypeInfo;
        }
    }

    return qc->getTypeInfo(args, or_nothing);
}

static const QoreTypeInfo* qore_resolve_runtime_parameterized_class_type(const QoreParseTypeInfo& pti,
        bool or_nothing) {
    const QoreClass* qc = qore_root_ns_private::get(*getRootNS())->runtimeFindScopedClass(*pti.cscope);
    if (!qc || !qc->hasTypeParameters()) {
        return nullptr;
    }

    size_t expected = qc->getTypeParameterCount();
    size_t actual = pti.subtypes.size();
    if (actual < qc->getTypeParameterRequiredCount() || actual > expected) {
        return nullptr;
    }

    type_vec_t args;
    args.reserve(expected);
    for (const auto& st : pti.subtypes) {
        const QoreTypeInfo* arg = QoreParseTypeInfo::resolveRuntime(st);
        if (!arg) {
            return nullptr;
        }
        args.push_back(arg);
    }
    for (size_t i = actual; i < expected; ++i) {
        // the default resolved where the class is declared (qore#6285)
        const QoreTypeInfo* arg = qore_class_private::get(*qc)->getTypeParamDefaultTypeInfo(i);
        if (!arg) {
            arg = qore_resolve_runtime_default_type_arg(qc->getTypeParameterDefaultType(i));
        }
        if (!arg) {
            return nullptr;
        }
        args.push_back(arg);
    }

    for (size_t i = 0; i < expected; ++i) {
        if (!qore_runtime_type_arg_satisfies_bound(qc->getTypeParameterBoundType(i), args[i])) {
            return nullptr;
        }
    }

    return qc->getTypeInfo(args, or_nothing);
}

static const TypedHashDecl* qore_resolve_runtime_hashdecl_type(const QoreParseTypeInfo& pti) {
    const qore_ns_private* ns;
    const TypedHashDecl* hd = qore_root_ns_private::get(*getRootNS())->runtimeFindHashDeclIntern(*pti.cscope, ns);
    if (!hd) {
        return nullptr;
    }

    const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
    if (!pti.hasExplicitSubtypeList()) {
        return hp->hasTypeParams() ? nullptr : hd;
    }

    if (!hp->hasTypeParams()) {
        return nullptr;
    }

    size_t expected = hp->getTypeParamCount();
    size_t actual = pti.subtypes.size();
    if (actual < hp->getTypeParamRequiredCount() || actual > expected) {
        return nullptr;
    }

    type_vec_t args;
    args.reserve(expected);
    for (const auto& st : pti.subtypes) {
        const QoreTypeInfo* arg = QoreParseTypeInfo::resolveRuntime(st);
        if (!arg) {
            return nullptr;
        }
        args.push_back(arg);
    }
    for (size_t i = actual; i < expected; ++i) {
        const QoreTypeInfo* arg = qore_resolve_runtime_default_type_arg(hp->getTypeParamDefaultType(i));
        if (!arg) {
            return nullptr;
        }
        args.push_back(arg);
    }

    for (size_t i = 0; i < expected; ++i) {
        if (!qore_runtime_type_arg_satisfies_bound(hp->getTypeParamBoundType(i), args[i])) {
            return nullptr;
        }
    }

    const TypedHashDecl* rv = hp->getParameterizedHashDecl(args);
    if (!rv) {
        qore_count_type_stack_refusal();
        type_text_failure = QoreTypeTextState::NoStack;
    }
    return rv;
}

static const QoreTypeInfo* qore_resolve_parse_wildcard_type_arg(const QoreParseTypeInfo& pti,
        const QoreProgramLocation* loc, int& err) {
    if (!pti.isWildcardTypeArg()) {
        return nullptr;
    }
    if (pti.wildcard_kind == QoreWildcardKind::Unbounded) {
        return qore_get_wildcard_type();
    }

    const QoreTypeInfo* bound = QoreParseTypeInfo::resolveAny(pti.wildcard_bound, loc, err);
    if (err) {
        return autoTypeInfo;
    }
    if (QoreTypeInfo::getWildcardType(bound)) {
        parseException(*loc, "PARSE-TYPE-ERROR", "wildcard type argument '%s' cannot use another wildcard as its "
            "bound", QoreParseTypeInfo::getName(&pti));
        err = -1;
        return autoTypeInfo;
    }
    return pti.wildcard_kind == QoreWildcardKind::Extends
        ? qore_get_wildcard_extends_type(bound)
        : qore_get_wildcard_super_type(bound);
}

static const QoreTypeInfo* qore_resolve_runtime_wildcard_type_arg(const QoreParseTypeInfo& pti) {
    if (!pti.isWildcardTypeArg()) {
        return nullptr;
    }
    if (pti.wildcard_kind == QoreWildcardKind::Unbounded) {
        return qore_get_wildcard_type();
    }
    const QoreTypeInfo* bound = QoreParseTypeInfo::resolveRuntime(pti.wildcard_bound);
    if (!bound || QoreTypeInfo::getWildcardType(bound)) {
        return nullptr;
    }
    return pti.wildcard_kind == QoreWildcardKind::Extends
        ? qore_get_wildcard_extends_type(bound)
        : qore_get_wildcard_super_type(bound);
}

static constexpr const char* qore_buffer_supported_element_types =
    "int8, int16, int32, int64, float32, float64, bool, string, decimal128";

static const QoreTypeInfo* qore_resolve_runtime_buffer_type(const QoreParseTypeInfo& pti, bool or_nothing) {
    if (pti.subtypes.size() != 1 || pti.subtypes[0]->hasExplicitSubtypeList()) {
        return nullptr;
    }

    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (!qore_buffer_element_type_from_name(pti.subtypes[0]->cscope->ostr, element_type)) {
        return nullptr;
    }

    return or_nothing
        ? qore_get_complex_buffer_or_nothing_type(element_type, pti.subtypes[0]->or_nothing)
        : qore_get_complex_buffer_type(element_type, pti.subtypes[0]->or_nothing);
}

static const QoreTypeInfo* qore_resolve_parse_buffer_type(const QoreParseTypeInfo& pti,
        const QoreProgramLocation* loc, int& err) {
    if (pti.subtypes.size() != 1) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s' with %d type arguments; base type 'buffer' "
            "takes exactly one storage element type: %s. Use 'buffer<*T>' for nullable elements and '*buffer<T>' "
            "for an optional buffer value", QoreParseTypeInfo::getName(&pti), (int)pti.subtypes.size(),
            qore_buffer_supported_element_types);
        err = -1;
        return pti.or_nothing ? bufferOrNothingTypeInfo : bufferTypeInfo;
    }

    const QoreParseTypeInfo* element = pti.subtypes[0];
    if (element->hasExplicitSubtypeList()) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; buffer<T> element type cannot itself have "
            "type arguments; supported storage element types are: %s", QoreParseTypeInfo::getName(&pti),
            qore_buffer_supported_element_types);
        err = -1;
        return pti.or_nothing ? bufferOrNothingTypeInfo : bufferTypeInfo;
    }

    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (!qore_buffer_element_type_from_name(element->cscope->ostr, element_type)) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; invalid buffer element type '%s'. "
            "Supported storage element types are: %s. Use 'buffer<*T>' for nullable elements and '*buffer<T>' for "
            "an optional buffer value", QoreParseTypeInfo::getName(&pti), element->cscope->ostr,
            qore_buffer_supported_element_types);
        err = -1;
        return pti.or_nothing ? bufferOrNothingTypeInfo : bufferTypeInfo;
    }

    return pti.or_nothing
        ? qore_get_complex_buffer_or_nothing_type(element_type, element->or_nothing)
        : qore_get_complex_buffer_type(element_type, element->or_nothing);
}

const QoreTypeInfo* QoreParseTypeInfo::resolveRuntime() const {
    if (const QoreParseTypeInfo* refused = getRefusedText()) {
        type_text_failure = refused->text_state;
        return nullptr;
    }
    if (isWildcardTypeArg() || hasExplicitSubtypeList()) {
        const QoreTypeInfo* rv = isWildcardTypeArg()
            ? qore_resolve_runtime_wildcard_type_arg(*this)
            : resolveRuntimeSubtype();
        // a type that is beyond a limit of types cannot be used
        return QoreTypeInfo::isBeyondLimit(rv) ? nullptr : rv;
    }

    const QoreTypeInfo* rv = or_nothing ? getBuiltinUserOrNothingTypeInfo(cscope->ostr) : getBuiltinUserTypeInfo(cscope->ostr);
    return rv ? rv : resolveRuntimeClass(*cscope, or_nothing);
}

const QoreTypeInfo* QoreParseTypeInfo::resolveRuntimeSubtype() const {
    // called for each level of type arguments
    if (qore_type_stack_used()) {
        qore_count_type_stack_refusal();
        type_text_failure = QoreTypeTextState::NoStack;
        return nullptr;
    }
    if (!strcmp(cscope->ostr, "buffer")) {
        return qore_resolve_runtime_buffer_type(*this, or_nothing);
    }
    if (!strcmp(cscope->ostr, "hash")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? autoHashOrNothingTypeInfo : autoHashTypeInfo;
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? autoNoNarrowHashOrNothingTypeInfo : autoNoNarrowHashTypeInfo;
            // resolve hashdecl
            const TypedHashDecl* hd = qore_resolve_runtime_hashdecl_type(*subtypes[0]);
            if (!hd)
                return nullptr;
            return hd->getTypeInfo(or_nothing);
        }
        if (subtypes.size() == 2) {
            if (strcmp(subtypes[0]->cscope->ostr, "string")) {
                return nullptr;
            } else {
                if (!strcmp(subtypes[1]->cscope->ostr, "auto"))
                return or_nothing ? autoHashOrNothingTypeInfo : autoHashTypeInfo;
            if (!strcmp(subtypes[1]->cscope->ostr, "auto!"))
                return or_nothing ? autoNoNarrowHashOrNothingTypeInfo : autoNoNarrowHashTypeInfo;

                // resolve value type
                const QoreTypeInfo* valueType = subtypes[1]->resolveRuntime();
                if (!valueType)
                return nullptr;
                if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                    ? qore_get_complex_hash_type(valueType)
                    : qore_get_complex_hash_or_nothing_type(valueType);
                }
            }
        } else {
            return nullptr;
        }
        return or_nothing ? hashOrNothingTypeInfo : hashTypeInfo;
    }
    if (!strcmp(cscope->ostr, "list")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? autoListOrNothingTypeInfo : autoListTypeInfo;
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? autoNoNarrowListOrNothingTypeInfo : autoNoNarrowListTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = subtypes[0]->resolveRuntime();
            if (!valueType)
                return nullptr;
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                ? qore_get_complex_list_type(valueType)
                : qore_get_complex_list_or_nothing_type(valueType);
            }
        } else {
            return nullptr;
        }
        return or_nothing ? listOrNothingTypeInfo : listTypeInfo;
    }
    if (!strcmp(cscope->ostr, "softlist")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? softAutoListOrNothingTypeInfo : softAutoListTypeInfo;
            // softlist<auto!> - treated same as softlist<auto> since softlist already implies flexible typing
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? softAutoListOrNothingTypeInfo : softAutoListTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = subtypes[0]->resolveRuntime();
            if (!valueType)
                return nullptr;
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                    ? qore_get_complex_softlist_type(valueType)
                    : qore_get_complex_softlist_or_nothing_type(valueType);
            }
        } else {
            return nullptr;
        }
        return or_nothing ? softListOrNothingTypeInfo : softListTypeInfo;
    }
    if (!strcmp(cscope->ostr, "reference")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
            // reference<auto!> - treated same as reference<auto> since reference doesn't narrow
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = subtypes[0]->resolveRuntime();
            if (!valueType)
                return nullptr;
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                ? qore_get_complex_reference_type(valueType)
                : qore_get_complex_reference_or_nothing_type(valueType);
            }
        } else {
            return nullptr;
        }
        return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
    }
    if (!strcmp(cscope->ostr, "date")) {
        if (subtypes.size() != 1) {
            return nullptr;
        }

        if (!strcmp(subtypes[0]->cscope->ostr, "absolute")) {
            return or_nothing ? dateAbsoluteOrNothingTypeInfo : dateAbsoluteTypeInfo;
        }
        if (!strcmp(subtypes[0]->cscope->ostr, "relative")) {
            return or_nothing ? dateRelativeOrNothingTypeInfo : dateRelativeTypeInfo;
        }
        return nullptr;
    }

    if (!strcmp(cscope->ostr, "object")) {
        if (subtypes.size() != 1) {
            return nullptr;
        }

        if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
            return or_nothing ? objectOrNothingTypeInfo : objectTypeInfo;

        if (subtypes[0]->hasExplicitSubtypeList()) {
            return qore_resolve_runtime_parameterized_class_type(*subtypes[0], or_nothing);
        }

        // resolve class
        return resolveRuntimeClass(*subtypes[0]->cscope, or_nothing);
    }
    if (!strcmp(cscope->ostr, "enum")) {
        if (subtypes.size() != 1) {
            return nullptr;
        }

        // resolve enum
        const qore_ns_private* ns;
        const QoreEnumDecl* ed = qore_root_ns_private::get(*getRootNS())->runtimeFindEnumIntern(*subtypes[0]->cscope, ns);
        if (!ed) {
            return nullptr;
        }
        return ed->getTypeInfo(or_nothing);
    }
    if (!strcmp(cscope->ostr, "union")) {
        if (subtypes.empty() || subtypes.size() > QORE_MAX_UNION_MEMBERS) {
            return nullptr;
        }

        // Resolve all member types
        type_vec_t member_types;
        member_types.reserve(subtypes.size());

        for (const auto& st : subtypes) {
            if (!strcmp(st->cscope->ostr, "auto")) {
                return autoTypeInfo;  // union<auto> = auto
            }

            const QoreTypeInfo* member = st->resolveRuntime();
            if (!member) {
                return nullptr;
            }
            member_types.push_back(member);
        }

        return qore_get_union_type(member_types, or_nothing);
    }
    if (!strcmp(cscope->ostr, "code")) {
        // Parse typed callable: code<ReturnType(ParamType1, ParamType2, ...)>
        // Expected format: subtypes[0] contains "ReturnType(ParamType1, ParamType2, ...)"
        // NOTE: Similar parsing logic exists in resolveSubtype() for parse-time resolution with error messages
        if (subtypes.size() != 1) {
            return nullptr;
        }

        const char* sig_str = subtypes[0]->cscope->ostr;

        // split the signature into the return type and the parameter types (see qore_split_code_signature())
        std::string return_type_str;
        std::vector<std::string> param_strs;
        bool has_varargs;
        {
            std::string error;
            if (!qore_split_code_signature(sig_str, return_type_str, param_strs, has_varargs, error)) {
                return nullptr;
            }
        }
        // If the subtype was flagged as or-nothing (a leading `*` on the
        // callable's return type — e.g. `code<*Foo(string)>`), getSubTypes
        // consumed the `*` into subtypes[0]->or_nothing instead of leaving
        // it on the ostr string.  The `*` applies to the callable's return
        // type, not to the whole callable, so re-prepend it here before
        // resolving so the return type is resolved as or-nothing.
        if (subtypes[0]->or_nothing && !return_type_str.empty()
                && return_type_str != "nothing"
                && return_type_str[0] != '*') {
            return_type_str.insert(0, "*");
        }

        // Resolve return type
        const QoreTypeInfo* returnType = nullptr;
        if (!return_type_str.empty() && return_type_str != "nothing") {
            // reject parameter names and any other trailing text after the type; the parse-time path
            // (resolveSubtype()) raises a PARSE-TYPE-ERROR for the same input
            std::string trailing;
            if (code_sig_type_trailing_text(return_type_str, trailing)) {
                return nullptr;
            }
            returnType = qore_get_type_from_string_intern(return_type_str.c_str());
            if (!returnType) {
                return nullptr;
            }
        }
        // If empty or "nothing", returnType stays nullptr (means nothing return)

        // Resolve the parameter types
        type_vec_t param_types;
        for (const std::string& current_param : param_strs) {
            // reject parameter names and any other trailing text after the type; the parse-time path
            // (resolveSubtype()) raises a PARSE-TYPE-ERROR for the same input
            std::string trailing;
            if (code_sig_type_trailing_text(current_param, trailing)) {
                return nullptr;
            }
            const QoreTypeInfo* param_type = qore_get_type_from_string_intern(current_param.c_str());
            if (!param_type) {
                return nullptr;
            }
            param_types.push_back(param_type);
        }

        return qore_get_complex_code_type(returnType, param_types, has_varargs, or_nothing);
    }
    const QoreTypeInfo* rv = qore_resolve_runtime_parameterized_class_type(*this, or_nothing);
    if (rv) {
        return rv;
    }
    const TypedHashDecl* hd = qore_resolve_runtime_hashdecl_type(*this);
    if (hd) {
        return hd->getTypeInfo(or_nothing);
    }
    return nullptr;
}

const QoreTypeInfo* QoreParseTypeInfo::resolveRuntimeClass(const NamedScope& cscope, bool or_nothing) {
    // resolve class
    const QoreClass* qc = qore_root_ns_private::get(*getRootNS())->runtimeFindScopedClass(cscope);
    if (qc)
        return or_nothing ? qc->getOrNothingTypeInfo() : qc->getTypeInfo();

    // check for hashdecl (must be checked after class lookup)
    const qore_ns_private* ns;
    const TypedHashDecl* hd = qore_root_ns_private::get(*getRootNS())->runtimeFindHashDeclIntern(cscope, ns);
    if (hd) {
        if (typed_hash_decl_private::get(*hd)->hasTypeParams()) {
            return nullptr;
        }
        return hd->getTypeInfo(or_nothing);
    }

    return nullptr;
}

const QoreTypeInfo* QoreParseTypeInfo::resolveSubtype(const QoreProgramLocation* loc, int& err) const {
    // called for each level of type arguments
    if (parse_check_stack(loc)) {
        err = -1;
        return autoTypeInfo;
    }
    if (isWildcardTypeArg()) {
        return qore_resolve_parse_wildcard_type_arg(*this, loc, err);
    }
    if (!strcmp(cscope->ostr, "buffer")) {
        return qore_resolve_parse_buffer_type(*this, loc, err);
    }
    if (!strcmp(cscope->ostr, "hash")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? autoHashOrNothingTypeInfo : autoHashTypeInfo;
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? autoNoNarrowHashOrNothingTypeInfo : autoNoNarrowHashTypeInfo;
            // resolve hashdecl
            if (qore_aot_should_defer_source_symbol(loc, subtypes[0]->cscope->ostr,
                    QoreAOTSourceSymbolKind::HashDecl)) {
                return qore_get_aot_deferred_type_info(loc, subtypes[0]->cscope->ostr, or_nothing, true);
            }
            const TypedHashDecl* hd = qore_resolve_parse_hashdecl_type(*subtypes[0], loc, err);
            if (hd) {
                return hd->getTypeInfo(or_nothing);
            }
            if (qore_aot_source_parse_active()) {
                return qore_get_aot_deferred_type_info(loc, subtypes[0]->cscope->ostr, or_nothing, true);
            }
            // Unknown hashdecl - raise parse error with a near-match suggestion if available
            {
                QoreSuggestionList sl(subtypes[0]->cscope->ostr);
                qore_root_ns_private::addHashDeclSuggestions(sl);
                std::string shint = sl.getHint();
                if (!shint.empty()) {
                    parseException(*loc, "PARSE-EXCEPTION", "illegal access to unknown member in undefined "
                        "hashdecl '%s'; %s", subtypes[0]->cscope->ostr, shint.c_str());
                } else {
                    parseException(*loc, "PARSE-EXCEPTION", "illegal access to unknown member in undefined "
                        "hashdecl '%s'", subtypes[0]->cscope->ostr);
                }
            }
            err = -1;
            return hashTypeInfo;
        }
        if (subtypes.size() == 2) {
            if (strcmp(subtypes[0]->cscope->ostr, "string")) {
                parseException(*loc, "PARSE-TYPE-ERROR", "invalid complex hash type '%s'; hash key type must be " \
                    "'string'; cannot declare a hash with key type '%s'", getName(), subtypes[0]->cscope->ostr);
                err = -1;
            } else {
                if (!strcmp(subtypes[1]->cscope->ostr, "auto"))
                    return or_nothing ? autoHashOrNothingTypeInfo : autoHashTypeInfo;
                if (!strcmp(subtypes[1]->cscope->ostr, "auto!"))
                    return or_nothing ? autoNoNarrowHashOrNothingTypeInfo : autoNoNarrowHashTypeInfo;

                // resolve value type
                const QoreTypeInfo* valueType = QoreParseTypeInfo::resolveAny(subtypes[1], loc, err);
                if (QoreTypeInfo::hasType(valueType)) {
                    return !or_nothing
                        ? qore_get_complex_hash_type(valueType)
                        : qore_get_complex_hash_or_nothing_type(valueType);
                }
            }
        } else {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s' with %d type arguments; base type 'hash' " \
                "takes a single hashdecl name as a subtype argument or two type names giving the key and value types",
                getName(), (int)subtypes.size());
            err = -1;
        }
        return or_nothing ? hashOrNothingTypeInfo : hashTypeInfo;
    }
    if (!strcmp(cscope->ostr, "list")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? autoListOrNothingTypeInfo : autoListTypeInfo;
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? autoNoNarrowListOrNothingTypeInfo : autoNoNarrowListTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = QoreParseTypeInfo::resolveAny(subtypes[0], loc, err);
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                    ? qore_get_complex_list_type(valueType)
                    : qore_get_complex_list_or_nothing_type(valueType);
            }
        } else {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s' with %d type arguments; base type 'list' " \
                "takes a single type name giving list element value type", getName(), (int)subtypes.size());
            err = -1;
        }
        return or_nothing ? listOrNothingTypeInfo : listTypeInfo;
    }
    if (!strcmp(cscope->ostr, "softlist")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? softAutoListOrNothingTypeInfo : softAutoListTypeInfo;
            // softlist<auto!> - treated same as softlist<auto> since softlist already implies flexible typing
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? softAutoListOrNothingTypeInfo : softAutoListTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = QoreParseTypeInfo::resolveAny(subtypes[0], loc, err);
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                    ? qore_get_complex_softlist_type(valueType)
                    : qore_get_complex_softlist_or_nothing_type(valueType);
            }
        } else {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s' with %d type arguments; base type " \
                "'softlist' takes a single type name giving list element value type", getName(),
                (int)subtypes.size());
            err = -1;
        }
        return or_nothing ? softListOrNothingTypeInfo : softListTypeInfo;
    }
    if (!strcmp(cscope->ostr, "reference")) {
        if (subtypes.size() == 1) {
            if (!strcmp(subtypes[0]->cscope->ostr, "auto"))
                return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
            // reference<auto!> - treated same as reference<auto> since reference doesn't narrow
            if (!strcmp(subtypes[0]->cscope->ostr, "auto!"))
                return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
            // resolve value type
            const QoreTypeInfo* valueType = QoreParseTypeInfo::resolveAny(subtypes[0], loc, err);
            if (QoreTypeInfo::hasType(valueType)) {
                return !or_nothing
                    ? qore_get_complex_reference_type(valueType)
                    : qore_get_complex_reference_or_nothing_type(valueType);
            }
        } else {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s' with %d type arguments; base type " \
                "'reference' takes a single type name giving referenced lvalue type", getName(),
                (int)subtypes.size());
            err = -1;
        }
        return or_nothing ? referenceOrNothingTypeInfo : referenceTypeInfo;
    }
    if (!strcmp(cscope->ostr, "date")) {
        if (subtypes.size() != 1) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; base type 'date' takes a single subtype " \
                "argument of 'absolute' or 'relative'", getName());
            err = -1;
            return or_nothing ? dateOrNothingTypeInfo : dateTypeInfo;
        }

        if (!strcmp(subtypes[0]->cscope->ostr, "absolute")) {
            return or_nothing ? dateAbsoluteOrNothingTypeInfo : dateAbsoluteTypeInfo;
        }
        if (!strcmp(subtypes[0]->cscope->ostr, "relative")) {
            return or_nothing ? dateRelativeOrNothingTypeInfo : dateRelativeTypeInfo;
        }

        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; base type 'date' subtype must be " \
            "'absolute' or 'relative'", getName());
        err = -1;
        return or_nothing ? dateOrNothingTypeInfo : dateTypeInfo;
    }
    if (!strcmp(cscope->ostr, "object")) {
        if (subtypes.size() != 1) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; base type 'object' takes a single class " \
                "name as a subtype argument", getName());
            err = -1;
            return or_nothing ? objectOrNothingTypeInfo : objectTypeInfo;
        }

        if (!strcmp(subtypes[0]->cscope->ostr, "auto")) {
            return or_nothing ? objectOrNothingTypeInfo : objectTypeInfo;
        }

        if (subtypes[0]->hasExplicitSubtypeList()) {
            const QoreTypeInfo* rv = qore_resolve_parse_parameterized_class_type(*subtypes[0], loc, err,
                or_nothing);
            if (rv || err) {
                return rv ? rv : autoTypeInfo;
            }
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; object subtype '%s' must name a class",
                getName(), subtypes[0]->getName());
            err = -1;
            return or_nothing ? objectOrNothingTypeInfo : objectTypeInfo;
        }

        // resolve class
        return resolveClass(loc, *subtypes[0]->cscope, or_nothing, err);
    }
    if (!strcmp(cscope->ostr, "enum")) {
        if (subtypes.size() != 1) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; base type 'enum' takes a single enum " \
                "name as a subtype argument", getName());
            err = -1;
            return or_nothing ? bigIntOrNothingTypeInfo : bigIntTypeInfo;
        }

        // resolve enum
        const QoreEnumDecl* ed = qore_root_ns_private::get(*getRootNS())->parseFindEnum(loc, *subtypes[0]->cscope);
        if (!ed) {
            return or_nothing ? bigIntOrNothingTypeInfo : bigIntTypeInfo;
        }
        return ed->getTypeInfo(or_nothing);
    }
    if (!strcmp(cscope->ostr, "union")) {
        // Validate union constraints
        if (subtypes.empty()) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; union type requires at least one member " \
                "type", getName());
            err = -1;
            return autoTypeInfo;  // return auto on error
        }
        if (subtypes.size() > QORE_MAX_UNION_MEMBERS) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; union type has %d member types but " \
                "maximum allowed is %d", getName(), (int)subtypes.size(), (int)QORE_MAX_UNION_MEMBERS);
            err = -1;
            return autoTypeInfo;  // return auto on error
        }

        // Resolve all member types
        type_vec_t member_types;
        member_types.reserve(subtypes.size());

        // Track soft types for validation
        const QoreTypeInfo* soft_type = nullptr;
        std::set<qore_type_t> base_types;

        for (const auto& st : subtypes) {
            if (!strcmp(st->cscope->ostr, "auto")) {
                // union<auto> is equivalent to auto
                return autoTypeInfo;
            }

            const QoreTypeInfo* member = QoreParseTypeInfo::resolveAny(st, loc, err);
            if (err) {
                return autoTypeInfo;  // return auto on error
            }

            // Check for soft type constraints
            qore_type_t base_type = QoreTypeInfo::getBaseType(member);
            bool is_soft = QoreTypeInfo::getName(member)[0] == 's' &&
                           (strncmp(QoreTypeInfo::getName(member), "soft", 4) == 0);

            if (is_soft) {
                if (soft_type && soft_type != member) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; union type can have at most one " \
                        "soft type but found '%s' and '%s'", getName(), QoreTypeInfo::getName(soft_type),
                        QoreTypeInfo::getName(member));
                    err = -1;
                    return autoTypeInfo;  // return auto on error
                }
                soft_type = member;

                // Check for soft+non-soft of same base type
                if (base_types.find(base_type) != base_types.end()) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; union type cannot have both soft " \
                        "and non-soft versions of the same base type", getName());
                    err = -1;
                    return autoTypeInfo;  // return auto on error
                }
            } else {
                // Check if we already have a soft version of this base type
                if (soft_type && QoreTypeInfo::getBaseType(soft_type) == base_type) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; union type cannot have both soft " \
                        "and non-soft versions of the same base type", getName());
                    err = -1;
                    return autoTypeInfo;  // return auto on error
                }
                base_types.insert(base_type);
            }

            member_types.push_back(member);
        }

        return qore_get_union_type(member_types, or_nothing);
    }
    if (!strcmp(cscope->ostr, "code")) {
        // Parse typed callable: code<ReturnType(ParamType1, ParamType2, ...)>
        // Expected format: subtypes[0] contains "ReturnType(ParamType1, ParamType2, ...)"
        // NOTE: Similar parsing logic exists in resolveRuntimeSubtype() for runtime resolution without error messages
        if (subtypes.size() != 1) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; 'code' type takes a single callable " \
                "signature specification in the form 'ReturnType(ParamTypes...)'", getName());
            err = -1;
            return or_nothing ? codeOrNothingTypeInfo : codeTypeInfo;
        }

        // Use getName() to get the full type string including angle brackets and parentheses
        const char* sig_str = subtypes[0]->getName();

        // split the signature into the return type and the parameter types (see qore_split_code_signature(), as
        // resolveRuntimeSubtype() does): the return type can be a callable type with a parameter list of its own
        // (ex: code<*hash<auto>()> in code<code<*hash<auto>()>()>), and a nested callable's parameters and "..." stay
        // with it (#6022)
        std::string return_type_str;
        std::vector<std::string> param_strs;
        bool has_varargs;
        {
            std::string error;
            if (!qore_split_code_signature(sig_str, return_type_str, param_strs, has_varargs, error)) {
                parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; invalid callable signature '%s'; %s",
                    getName(), sig_str, error.c_str());
                err = -1;
                return or_nothing ? codeOrNothingTypeInfo : codeTypeInfo;
            }
        }

        // Resolve return type
        const QoreTypeInfo* returnType = nullptr;
        if (!return_type_str.empty() && return_type_str != "nothing") {
            // Use the helper to properly parse and resolve complex types
            returnType = parse_and_resolve_type_string(return_type_str.c_str(), loc, err);
            if (err) {
                return or_nothing ? codeOrNothingTypeInfo : codeTypeInfo;
            }
        }
        // If empty or "nothing", returnType stays nullptr (means nothing return)

        // Resolve the parameter types
        type_vec_t param_types;
        for (const std::string& current_param : param_strs) {
            // Use the helper to properly parse and resolve complex types
            const QoreTypeInfo* param_type = parse_and_resolve_type_string(current_param.c_str(), loc, err);
            if (err) {
                return or_nothing ? codeOrNothingTypeInfo : codeTypeInfo;
            }
            param_types.push_back(param_type);
        }

        return qore_get_complex_code_type(returnType, param_types, has_varargs, or_nothing);
    }

    const QoreTypeInfo* rv = qore_resolve_parse_parameterized_class_type(*this, loc, err, or_nothing);
    if (rv || err) {
        return rv ? rv : autoTypeInfo;
    }

    const TypedHashDecl* hd = qore_resolve_parse_hashdecl_type(*this, loc, err);
    if (hd || err) {
        return hd ? hd->getTypeInfo(or_nothing) : autoTypeInfo;
    }

    parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve '%s'; type '%s' does not take subtype declarations",
        getName(), cscope->getIdentifier());
    err = -1;
    return autoTypeInfo;
}

const QoreTypeInfo* QoreParseTypeInfo::resolve(const QoreProgramLocation* loc, int& err) const {
    if (const QoreParseTypeInfo* refused = getRefusedText()) {
        return qore_parse_type_limit_error(loc, refused->cscope->ostr, err, refused->text_state);
    }
    if (isWildcardTypeArg()) {
        return qore_parse_check_type_limits(loc, getName(), qore_resolve_parse_wildcard_type_arg(*this, loc, err), err);
    }
    if (hasExplicitSubtypeList()) {
        return qore_parse_check_type_limits(loc, getName(), resolveSubtype(loc, err), err);
    }

    return resolveClass(loc, *cscope, or_nothing, err);
}

const QoreTypeInfo* QoreParseTypeInfo::resolveAny(const QoreProgramLocation* loc, int& err) const {
    if (const QoreParseTypeInfo* refused = getRefusedText()) {
        return qore_parse_type_limit_error(loc, refused->cscope->ostr, err, refused->text_state);
    }
    if (isWildcardTypeArg()) {
        return qore_parse_check_type_limits(loc, getName(), qore_resolve_parse_wildcard_type_arg(*this, loc, err), err);
    }
    if (hasExplicitSubtypeList()) {
        return qore_parse_check_type_limits(loc, getName(), resolveSubtype(loc, err), err);
    }

    const QoreTypeInfo* type_param = qore_resolve_parse_type_parameter(*cscope, or_nothing, loc, err);
    if (type_param) {
        return type_param;
    }

    const QoreTypeInfo* rv = or_nothing
        ? getBuiltinUserOrNothingTypeInfo(cscope->ostr)
        : getBuiltinUserTypeInfo(cscope->ostr);
    return rv ? rv : resolveClass(loc, *cscope, or_nothing, err);
}

const QoreTypeInfo* QoreParseTypeInfo::resolveClass(const QoreProgramLocation* loc, const NamedScope& cscope,
        bool or_nothing, int& err) {
    const QoreTypeInfo* type_param = qore_resolve_parse_type_parameter(cscope, or_nothing, loc, err);
    if (type_param) {
        return type_param;
    }

    if (qore_aot_should_defer_source_symbol(loc, cscope.ostr, QoreAOTSourceSymbolKind::Class)) {
        return qore_get_aot_deferred_type_info(loc, cscope.ostr, or_nothing, false);
    }
    if (qore_aot_should_defer_source_symbol(loc, cscope.ostr, QoreAOTSourceSymbolKind::HashDecl)) {
        return qore_get_aot_deferred_type_info(loc, cscope.ostr, or_nothing, true);
    }

    // check for typedef first (both simple names and scoped names)
    TypedefEntry* td = qore_root_ns_private::parseFindTypedef(cscope);
    if (td) {
        // A typedef is expanded where it is used, so the code that uses it is compiled against the type it names:
        // unlike a class, which a type annotation names and the program resolves when it is loaded, a typedef cannot
        // be deferred, and a standalone compile of the consumer must preload the source that declares it.  It is
        // therefore a dependency of the consumer, as a folded constant is (narrowed to the provider's declaration
        // contract, which names the type of each typedef).
        // (A typedef imported from a module is covered by the dependency on the module.)
        if (!td->mod_imported) {
            qore_aot_note_referenced_decl(td->loc, loc);
        }
        // the typedef's underlying type, resolved in the namespace that declares the typedef
        const QoreTypeInfo* rv = td->parseResolve(cscope.ostr, err);

        // apply or_nothing if needed and the underlying type doesn't already accept NOTHING
        if (or_nothing && !QoreTypeInfo::parseAcceptsReturns(rv, NT_NOTHING)) {
            // need to get the or-nothing variant of this type
            const QoreTypeInfo* orn = qore_get_or_nothing_type(rv);
            if (orn) {
                return qore_parse_check_type_limits(loc, cscope.ostr, orn, err);
            }
            // if we can't get or-nothing variant, just return the base type
            // the caller should handle the or_nothing semantics
        }
        return rv;
    }

    // resolve class (don't raise error - we'll check for enum as fallback)
    const QoreClass* qc = qore_root_ns_private::parseFindScopedClass(loc, cscope, false);
    // a type that names a deprecated class (qore#95)
    if (qc) {
        qore_class_private::get(*qc)->parseCheckDeprecated(loc);
    }

    if (qc && or_nothing) {
        const QoreTypeInfo* rv = qc->getOrNothingTypeInfo();
        if (!rv) {
            parse_error(*loc, "class %s cannot be typed with '*' as the class's type handler has an input filter " \
                "and the filter does not accept NOTHING", qc->getName());
            err = -1;
            return objectOrNothingTypeInfo;
        }
        return rv;
    }

    if (qc) {
        return qc->getTypeInfo();
    }

    // if not a class, check for enum (use internal lookup to avoid parse error)
    const QoreEnumDecl* ed = qore_root_ns_private::get(*getRootNS())->parseTryFindEnum(cscope);
    if (ed) {
        return ed->getTypeInfo(or_nothing);
    }

    // check for hashdecl (must be checked after class/enum lookup)
    const TypedHashDecl* hd = qore_root_ns_private::get(*getRootNS())->parseTryFindHashDecl(cscope);
    if (hd) {
        if (typed_hash_decl_private::get(*hd)->hasTypeParams()) {
            parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve generic hashdecl '%s' without explicit type "
                "arguments", cscope.ostr);
            err = -1;
            return autoTypeInfo;
        }
        return hd->getTypeInfo(or_nothing);
    }

    if (qore_aot_source_parse_active()) {
        return qore_get_aot_deferred_type_info(loc, cscope.ostr, or_nothing, false);
    }

    // type not found - raise error with a near-match suggestion from known type names
    {
        QoreSuggestionList sl(cscope.ostr);
        qore_root_ns_private::addClassSuggestions(sl);
        qore_root_ns_private::addHashDeclSuggestions(sl);
        std::string hint = sl.getHint();
        if (!hint.empty()) {
            parse_error(*loc, "reference to undefined type '%s'; %s", cscope.ostr, hint.c_str());
        } else {
            parse_error(*loc, "reference to undefined type '%s'", cscope.ostr);
        }
    }
    err = -1;
    return objectTypeInfo;
}

QoreValue QoreHashDeclTypeInfo::getDefaultQoreValueImpl() const {
    assert(!typed_hash_decl_private::get(*getNamingSpec().getHashDecl())->isUnfinished());
    return qore_hash_private::newHashDecl(getNamingSpec().getHashDecl());
    //return new QoreHashNode(getNamingSpec().getHashDecl(), xsink);
}

QoreComplexBufferTypeInfo::QoreComplexBufferTypeInfo(QoreBufferElementType element_type, bool nullable_elements)
        : QoreTypeInfo(q_accept_vec_t {{QoreComplexBufferTypeSpec(this), nullptr, true}},
            q_return_vec_t {{QoreComplexBufferTypeSpec(this), true}},
            qore_make_complex_buffer_name(element_type, nullable_elements, false)),
        element_type(element_type),
        nullable_elements(nullable_elements) {
    assert(element_type != QoreBufferElementType::Invalid);
    pname = qore_make_complex_buffer_name(element_type, nullable_elements, false);
}

QoreComplexBufferTypeInfo::QoreComplexBufferTypeInfo(const q_accept_vec_t&& a_vec, const q_return_vec_t&& r_vec,
        const QoreString& tname, QoreBufferElementType element_type, bool nullable_elements)
        : QoreTypeInfo(std::move(a_vec), std::move(r_vec), tname), element_type(element_type),
        nullable_elements(nullable_elements) {
    assert(element_type != QoreBufferElementType::Invalid);
}

const QoreTypeInfo* QoreComplexBufferTypeInfo::getElementTypeInfo() const {
    return qore_buffer_element_scalar_type_info(element_type, nullable_elements);
}

void QoreComplexBufferTypeInfo::getThisTypeImpl(QoreString& str) const {
    concatName(str);
}

QoreValue QoreComplexBufferTypeInfo::getDefaultQoreValueImpl() const {
    return new QoreBufferNode(element_type, nullable_elements);
}

QoreComplexBufferOrNothingTypeInfo::QoreComplexBufferOrNothingTypeInfo(QoreBufferElementType element_type,
        bool nullable_elements, const QoreTypeInfo* value_type)
        : QoreComplexBufferTypeInfo(q_accept_vec_t {
            {QoreComplexBufferTypeSpec(value_type), nullptr},
            {NT_NOTHING, nullptr},
            {NT_NULL, [] (QoreValue& n, ExceptionSink* xsink) { n.assignNothing(); }},
        }, q_return_vec_t {{QoreComplexBufferTypeSpec(value_type)}, {NT_NOTHING}},
            qore_make_complex_buffer_name(element_type, nullable_elements, true), element_type, nullable_elements) {
    assert(value_type);
    pname = qore_make_complex_buffer_name(element_type, nullable_elements, true);
}

void QoreComplexBufferOrNothingTypeInfo::getThisTypeImpl(QoreString& str) const {
    concatName(getNamingSpec().getComplexBuffer(), str);
    str.concat(" or no value (NOTHING)");
}

// the conversions read the element type from the cell, which is orphaned with the specs (issue #6419)
QoreComplexSoftListTypeInfo::QoreComplexSoftListTypeInfo(qore_orphanable_type_cell_t cell)
        : QoreComplexListTypeInfo(q_accept_vec_t {
            {
                QoreComplexSoftListTypeSpec(cell->get()),
                [cell] (QoreValue& n, ExceptionSink* xsink) {
                    const QoreTypeInfo* vti = cell->get();
                    if (n.getType() != NT_LIST || n.get<const QoreListNode>()->getValueTypeInfo() != vti) {
                        QoreValue val{};
                        n.swap(val);
                        n.assign(qore_list_private::newComplexListFromValue(qore_get_complex_list_type(vti), val,
                            xsink));
                    }
                },
                true,
                [cell] (QoreValue& n, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
                    const QoreTypeInfo* vti = cell->get();
                    if (n.getType() != NT_LIST || n.get<const QoreListNode>()->getValueTypeInfo() != vti) {
                        QoreValue val{};
                        n.swap(val);
                        n.assign(qore_list_private::newComplexListFromValue(qore_get_complex_list_type(vti), val,
                            xsink, policy));
                    }
                }
            },
            {
                NT_NOTHING,
                [cell] (QoreValue& n, ExceptionSink* xsink) {
                    const QoreTypeInfo* vti = cell->get();
                    QoreListNode* l = new QoreListNode(vti);
                    n.assign(l);
                }
            },
        }, q_return_vec_t {
            { QoreComplexSoftListTypeSpec(cell->get()), true }
        }, QoreStringMaker("softlist<%s>", QoreTypeInfo::getName(cell->get()))), vti_cell(cell) {
    const QoreTypeInfo* vti = cell->get();
    assert(vti);
    pname = QoreStringMaker("softlist<%s>", QoreTypeInfo::getPath(vti));
}

QoreComplexSoftListOrNothingTypeInfo::QoreComplexSoftListOrNothingTypeInfo(qore_orphanable_type_cell_t cell)
    : QoreComplexListOrNothingTypeInfo(q_accept_vec_t {
            {
                QoreComplexSoftListTypeSpec(cell->get()),
                [cell] (QoreValue& n, ExceptionSink* xsink) {
                    const QoreTypeInfo* vti = cell->get();
                    switch (n.getType()) {
                        case NT_NOTHING:
                            break;
                        case NT_NULL: {
                            QoreValue val{};
                            n.swap(val);
                            n.assign(qore_list_private::newComplexListFromValue(qore_get_complex_list_type(vti), val,
                                xsink));
                            break;
                        }
                        default:
                           if (n.getType() != NT_LIST || n.get<const QoreListNode>()->getValueTypeInfo() != vti) {
                                QoreValue val{};
                                n.swap(val);
                                n.assign(qore_list_private::newComplexListFromValue(qore_get_complex_list_type(vti),
                                    val, xsink));
                            }
                            break;
                    }
                },
                true,
                [cell] (QoreValue& n, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
                    const QoreTypeInfo* vti = cell->get();
                    if (!n.isNothing()
                            && (n.getType() != NT_LIST || n.get<const QoreListNode>()->getValueTypeInfo() != vti)) {
                        QoreValue val{};
                        n.swap(val);
                        n.assign(qore_list_private::newComplexListFromValue(qore_get_complex_list_type(vti), val,
                            xsink, policy));
                    }
                }
            },
            {
                NT_NOTHING,
                nullptr
            },
            {
                NT_NULL,
                [] (QoreValue& n, ExceptionSink* xsink) {
                    n.assignNothing();
                }
            },
        }, q_return_vec_t {{QoreComplexSoftListTypeSpec(cell->get())}, {NT_NOTHING}
        }, QoreStringMaker("*softlist<%s>", QoreTypeInfo::getName(cell->get()))), vti_cell(cell) {
    const QoreTypeInfo* vti = cell->get();
    assert(vti);
    pname = QoreStringMaker("*softlist<%s>", QoreTypeInfo::getPath(vti));
}

void map_get_plain_hash_lvalue(QoreValue& n, ExceptionSink* xsink, LValueHelper* lvhelper) {
    // issue #2889 do not pass a QoreValue to LValueHelper::saveTemp() as it will remove the node from the QoreValue
    // instead pass an AbstractQoreNode*
    QoreHashNode* h = n.get<QoreHashNode>();
    // the copy is made first, and the value stays in n until the save has succeeded: a failure changes nothing
    // (qore#8081)
    ReferenceHolder<AbstractQoreNode> copy(copy_strip_complex_types(h), xsink);
    lvhelper->saveTempKept(h);
    n.assign(copy.release());
}

void map_get_plain_list_lvalue(QoreValue& n, ExceptionSink* xsink, LValueHelper* lvhelper) {
    // issue #2889 do not pass a QoreValue to LValueHelper::saveTemp() as it will remove the node from the QoreValue
    // instead pass an AbstractQoreNode*
    QoreListNode* l = n.get<QoreListNode>();
    // the copy is made first, and the value stays in n until the save has succeeded: a failure changes nothing
    // (qore#8081)
    ReferenceHolder<AbstractQoreNode> copy(copy_strip_complex_types(l), xsink);
    lvhelper->saveTempKept(l);
    n.assign(copy.release());
}

// the copy is made first and the value is released only once n holds the copy: a copy that fails (std::bad_alloc)
// leaves n with the value and its reference, which the caller releases with the other values of the call, as the
// functions above do (qore#8081); releasing it first left n with a node that had no reference of its own
void map_get_plain_hash(QoreValue& n, ExceptionSink* xsink) {
    QoreHashNode* h = n.get<QoreHashNode>();
    AbstractQoreNode* copy = copy_strip_complex_types(h);
    n.assign(copy);
    h->deref(xsink);
}

void map_get_plain_list(QoreValue& n, ExceptionSink* xsink) {
    QoreListNode* l = n.get<QoreListNode>();
    AbstractQoreNode* copy = copy_strip_complex_types(l);
    n.assign(copy);
    l->deref(xsink);
}

// Normalize a container stored under a no-narrow lvalue type: hash<auto!> and
// list<auto!> accept narrowed containers but must store them as plain auto
// containers so later heterogeneous key/element writes remain valid and the
// value's own hashdecl/complex type stops being enforced.  Retags in place
// when the container is unique, copies when it is shared.  Same semantics as
// the strip in LValueHelper::assign(), which keeps its own inline version
// because it runs under the lvalue lock and must defer derefs via saveTemp().
void q_apply_no_narrow_hash_type(QoreValue& val, ExceptionSink* xsink) {
    if (val.getType() != NT_HASH) {
        return;
    }
    QoreHashNode* h = val.get<QoreHashNode>();
    qore_hash_private* hp = qore_hash_private::get(*h);
    if (!hp->getHashDecl() && hp->complexTypeInfo == autoHashTypeInfo) {
        return;
    }
    // the weak references are tested before the count: a holder of one can make a reference from it at any time and
    // release it then, and a container that no weak reference designates any more has that reference in its count;
    // each is read once, as a reader in another thread can release its reference at any time
    const bool designated = qore_hash_private::weakShared(*h);
    const bool unique = h->is_unique();
    if (unique && designated) [[unlikely]] {
        // other threads can read the hash through its weak references (qore#9670); the old type is released without
        // the lock
        ReferenceHolder<QoreHashNode> old_type(new QoreHashNode(autoTypeInfo), xsink);
        qore_hash_private::get(**old_type)->complexTypeInfo = autoHashTypeInfo;
        QoreWeakReadGuard guard(true);
        hp->swapType(*qore_hash_private::get(**old_type));
    } else if (!unique) {
        QoreHashNode* copy = h->copy();
        qore_hash_private* cp = qore_hash_private::get(*copy);
        if (cp->getHashDecl()) {
            cp->setHashDecl(nullptr);
        }
        cp->complexTypeInfo = autoHashTypeInfo;
        AbstractQoreNode* old = val.assign(copy);
        discard(old, xsink);
    } else {
        if (hp->getHashDecl()) {
            hp->setHashDecl(nullptr);
        }
        hp->complexTypeInfo = autoHashTypeInfo;
    }
}

void q_apply_no_narrow_list_type(QoreValue& val, ExceptionSink* xsink) {
    if (val.getType() != NT_LIST) {
        return;
    }
    QoreListNode* l = val.get<QoreListNode>();
    qore_list_private* lp = qore_list_private::get(*l);
    if (lp->complexTypeInfo == autoListTypeInfo) {
        return;
    }
    // the weak references are tested before the count: a holder of one can make a reference from it at any time and
    // release it then, and a container that no weak reference designates any more has that reference in its count;
    // each is read once, as a reader in another thread can release its reference at any time
    const bool designated = qore_list_private::weakShared(*l);
    const bool unique = l->is_unique();
    if (unique && designated) [[unlikely]] {
        // as for a hash
        QoreTypeRefSlot type(autoListTypeInfo);
        QoreWeakReadGuard guard(true);
        lp->complexTypeInfo.swap(type);
    } else if (!unique) {
        QoreListNode* copy = l->copy();
        qore_list_private::get(*copy)->complexTypeInfo = autoListTypeInfo;
        AbstractQoreNode* old = val.assign(copy);
        discard(old, xsink);
    } else {
        lp->complexTypeInfo = autoListTypeInfo;
    }
}

const QoreTypeInfo* QoreTypeInfo::getHashPairType(const QoreTypeInfo* valueType) {
    // For auto/auto!/any value types, return autoHashTypeInfo as the element type
    if (!valueType || is_auto_vti(valueType) || valueType == anyTypeInfo || !hasType(valueType)
            || !hashdeclKeyValueInfo) {
        return autoHashTypeInfo;
    }

    type_vec_t typeArgs;
    typeArgs.push_back(valueType);
    return hashdeclKeyValueInfo->getTypeInfo(typeArgs);
}

static const QoreTypeInfo* get_known_iterator_element_type(const QoreClass* qc, const QoreTypeInfo* valueType) {
    if (!qc) {
        return nullptr;
    }

    const char* className = qc->getName();
    if (!strcmp(className, "HashPairIterator") || !strcmp(className, "HashPairReverseIterator")
            || !strcmp(className, "ObjectPairIterator") || !strcmp(className, "ObjectPairReverseIterator")) {
        return QoreTypeInfo::getHashPairType(valueType);
    }

    if (!strcmp(className, "HashKeyIterator") || !strcmp(className, "HashKeyReverseIterator")
            || !strcmp(className, "ObjectKeyIterator") || !strcmp(className, "ObjectKeyReverseIterator")) {
        return stringTypeInfo;
    }

    return nullptr;
}

//! Returns the variant of getValue() that an iteration calls, or nullptr if it is not known
/** The method is found as AbstractIteratorHelper finds it.  A class can override getValue(), inherit it from several
    parent classes, some of them privately, and add variants with parameters.  Code of the class and of its parent
    classes can call other methods than code outside of them: the variant is not known if an iteration there can call
    another one.
*/
static const MethodVariantBase* get_iterator_value_variant(const QoreClass* qc) {
    qore_class_private* cls = qore_class_private::get(*const_cast<QoreClass*>(qc));
    const QoreMethod* m;
    if (cls->committed) {
        ClassAccess access = Public;
        m = cls->runtimeFindCommittedMethod("getValue", access, nullptr);
        if (access > Public) {
            return nullptr;
        }
    } else {
        m = cls->parseFindNormalMethodIntern("getValue", nullptr);
    }
    if (!m) {
        return nullptr;
    }
    auto finds_another = [&](const qore_class_private* class_ctx) {
        ClassAccess access = Public;
        return m != (cls->committed ? cls->runtimeFindCommittedMethod("getValue", access, class_ctx)
            : cls->parseFindNormalMethodIntern("getValue", class_ctx));
    };
    if (finds_another(cls)) {
        return nullptr;
    }
    if (cls->scl) {
        for (const auto& i : cls->scl->sml.view()) {
            const qore_class_private* parent = qore_class_private::get(*i.first);
            // no iteration is compiled in a builtin class
            if (!parent->sys && finds_another(parent)) {
                return nullptr;
            }
        }
    }
    return static_cast<const MethodVariantBase*>(
        qore_method_private::get(*m)->getFunction()->findVariantWithoutParams(!cls->committed || cls->hasAbstract()));
}

//! Returns the element type of a class derived from HashPairIterator or HashPairReverseIterator, otherwise nullptr
/** HashPairIterator<V> is an AbstractIterator<auto>; its elements are hashes with a key and a value.  A class derived
    from it can override getValue() or inherit it from another class, also from another iterator: the element type is
    the one that the getValue() method called by the iteration returns, and <auto> if this is not known.

    @param qc the class of the iterator; the check of its base classes is cheap, the lookup of a type is not
    @param type the type of the iterator with its type arguments, or nullptr if there are none
    @param get_base returns the type of a base class as the iterator's class inherits it, or nullptr
*/
template <typename F>
static const QoreTypeInfo* get_derived_pair_iterator_element_type(const QoreClass* qc, const QoreTypeInfo* type,
        F get_base) {
    // the element types of the builtin iterators are known by their names, and none is derived from one of these
    if (qore_class_private::get(*qc)->sys) {
        return nullptr;
    }
    assert(QC_HASHPAIRITERATOR && QC_HASHPAIRREVERSEITERATOR);
    if (!qc->getClass(QC_HASHPAIRITERATOR->getID()) && !qc->getClass(QC_HASHPAIRREVERSEITERATOR->getID())) {
        return nullptr;
    }
    const MethodVariantBase* v = get_iterator_value_variant(qc);
    if (!v) {
        return autoTypeInfo;
    }
    // the class that declares the variant, also if the class of the iterator got it for an abstract method
    const QoreClass* owner = v->getClass();
    for (const QoreClass* base : {QC_HASHPAIRITERATOR, QC_HASHPAIRREVERSEITERATOR}) {
        if (qore_class_private::sameDeclaration(owner, base)) {
            const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(get_base(base));
            return pti && pti->getArgCount() ? QoreTypeInfo::getHashPairType(pti->getTypeArgs()[0]) : autoTypeInfo;
        }
    }
    if (!qore_class_private::get(*owner)->committed) {
        const_cast<MethodVariantBase*>(v)->parseResolveUserSignature();
    }
    const QoreTypeInfo* rt = v->getReturnTypeInfo();
    if (qore_type_contains_type_parameter(rt)) {
        const QoreTypeInfo* owner_type = owner == qc ? type : get_base(owner);
        rt = owner_type ? qore_substitute_type_params(rt, owner_type) : nullptr;
        if (qore_type_contains_type_parameter(rt)) {
            return autoTypeInfo;
        }
    }
    return QoreTypeInfo::hasType(rt) ? rt : autoTypeInfo;
}

const QoreTypeInfo* QoreTypeInfo::getIteratorElementType(const QoreClass* iteratorClass,
        const QoreTypeInfo* sourceTypeInfo) {
    if (!iteratorClass || !sourceTypeInfo) {
        return nullptr;
    }

    const char* className = iteratorClass->getName();

    // Handle object iterators. Object members do not have a single static value
    // type, but pair/key iterator element shapes are still known.
    if (!strcmp(className, "ObjectPairIterator") || !strcmp(className, "ObjectPairReverseIterator")) {
        return autoHashTypeInfo;
    }
    if (!strcmp(className, "ObjectKeyIterator") || !strcmp(className, "ObjectKeyReverseIterator")) {
        return stringTypeInfo;
    }
    if (!strcmp(className, "ObjectIterator") || !strcmp(className, "ObjectReverseIterator")) {
        return autoTypeInfo;
    }

    // Handle hash iterators
    const QoreTypeInfo* hashValueType = getUniqueReturnComplexHash(sourceTypeInfo);
    if (!hashValueType) {
        // Also try hash-or-nothing types
        hashValueType = getReturnComplexHashOrNothing(sourceTypeInfo);
    }
    if (!hashValueType && parseReturns(sourceTypeInfo, NT_HASH) != QTI_NOT_EQUAL) {
        hashValueType = autoTypeInfo;
    }

    if (hashValueType) {
        // HashPairIterator / HashPairReverseIterator: return hash with key: string, value: T
        if (!strcmp(className, "HashPairIterator") || !strcmp(className, "HashPairReverseIterator")) {
            return getHashPairType(hashValueType);
        }
        // HashKeyIterator / HashKeyReverseIterator: return string
        if (!strcmp(className, "HashKeyIterator") || !strcmp(className, "HashKeyReverseIterator")) {
            return stringTypeInfo;
        }
        // HashIterator / HashReverseIterator: return value type
        if (!strcmp(className, "HashIterator") || !strcmp(className, "HashReverseIterator")) {
            return hashValueType;
        }
        // HashListIterator / HashListReverseIterator: return row hashes
        if (!strcmp(className, "HashListIterator") || !strcmp(className, "HashListReverseIterator")) {
            return autoHashTypeInfo;
        }
        // AbstractIterator from `<hash>::iterator()` — the pseudo-method
        // declares AbstractIterator as its static return type but at
        // runtime creates a HashIterator (Pseudo_QC_Hash.qpp:303-305).
        // Surface the value type anyway so the common `map {...},
        // h.iterator()` pattern sees $1 typed correctly rather than
        // degrading through the abstract-base signature.
        if (!strcmp(className, "AbstractIterator")) {
            return hashValueType;
        }
    }

    // Handle list iterators
    const QoreTypeInfo* listElementType = getUniqueReturnComplexList(sourceTypeInfo);
    if (!listElementType) {
        // Also try list-or-nothing types
        listElementType = getReturnComplexListOrNothing(sourceTypeInfo);
    }

    if (listElementType) {
        // ListIterator / ListReverseIterator: return element type
        if (!strcmp(className, "ListIterator") || !strcmp(className, "ListReverseIterator")) {
            return listElementType;
        }
        // DEBUG: re-enable AbstractIterator-on-list to probe regression
        if (!strcmp(className, "AbstractIterator")) {
            return listElementType;
        }
    }

    return nullptr;
}

const QoreTypeInfo* QoreTypeInfo::getAbstractIteratorElementType(const QoreTypeInfo* iteratorTypeInfo) {
    if (!QC_ABSTRACTITERATOR || !iteratorTypeInfo || !hasType(iteratorTypeInfo)) {
        return nullptr;
    }

    const QoreTypeInfo* abstract_iterator_type = nullptr;

    const QoreParameterizedClassTypeInfo* pti = getParameterizedClassType(iteratorTypeInfo);
    if (pti) {
        const QoreTypeInfo* valueType = pti->getArgCount() ? pti->getTypeArgs()[0] : autoTypeInfo;
        const QoreTypeInfo* knownType = get_known_iterator_element_type(pti->getBaseClass(), valueType);
        if (knownType) {
            return knownType;
        }

        const qore_class_private* cls = qore_class_private::get(*pti->getBaseClass());
        abstract_iterator_type = cls->getParameterizedBaseTypeInfo(pti, QC_ABSTRACTITERATOR);
        if (abstract_iterator_type) {
            if (const QoreTypeInfo* pair_type = get_derived_pair_iterator_element_type(pti->getBaseClass(),
                    iteratorTypeInfo, [&](const QoreClass* base) {
                        return cls->getParameterizedBaseTypeInfo(pti, base);
                    })) {
                return pair_type;
            }
        }
    }

    if (!abstract_iterator_type) {
        const QoreClass* qc = getUniqueReturnClass(iteratorTypeInfo);
        if (qc) {
            const QoreTypeInfo* knownType = get_known_iterator_element_type(qc, autoTypeInfo);
            if (knownType) {
                return knownType;
            }

            const qore_class_private* cls = qore_class_private::get(*qc);
            abstract_iterator_type = cls->getConcreteParameterizedBaseTypeInfo(QC_ABSTRACTITERATOR);
            if (abstract_iterator_type) {
                if (const QoreTypeInfo* pair_type = get_derived_pair_iterator_element_type(qc, nullptr,
                        [&](const QoreClass* base) {
                            return cls->getConcreteParameterizedBaseTypeInfo(base);
                        })) {
                    return pair_type;
                }
            }
        }
    }

    const QoreParameterizedClassTypeInfo* abstract_pti = getParameterizedClassType(abstract_iterator_type);
    if (!abstract_pti || abstract_pti->getBaseClass() != QC_ABSTRACTITERATOR
            || abstract_pti->getTypeArgs().empty()) {
        return nullptr;
    }

    return abstract_pti->getTypeArgs()[0];
}

const QoreTypeInfo* QoreTypeInfo::getImplicitArgTypeForIterator(const QoreValue& iteratorExpr,
        const QoreTypeInfo* iteratorTypeInfo) {
    // First try list element type (existing behavior for list<T> sources)
    const QoreTypeInfo* implicitArgType = getUniqueReturnComplexList(iteratorTypeInfo);

    // For iterator-valued pseudo-method calls, prefer source-aware typing before
    // generic iterator base classes.  This preserves precise types for calls
    // like h.pairIterator() and avoids leaking unresolved legacy raw base type
    // parameters from iterators such as HashListIterator.
    if (!implicitArgType) {
        const QoreClass* qc = getUniqueReturnClass(iteratorTypeInfo);
        if (qc) {
            const QoreTypeInfo* sourceType = nullptr;
            if (iteratorExpr.getType() == NT_OPERATOR) {
                const QoreDotEvalOperatorNode* dotOp =
                    dynamic_cast<const QoreDotEvalOperatorNode*>(iteratorExpr.getInternalNode());
                if (dotOp) {
                    MethodCallNode* mcn = dotOp->getMethodCall();
                    if (mcn) {
                        sourceType = mcn->getSourceType();
                    }
                }
            }
            if (sourceType) {
                implicitArgType = getIteratorElementType(qc, sourceType);
            }
        }
    }

    if (!implicitArgType) {
        implicitArgType = getAbstractIteratorElementType(iteratorTypeInfo);
    }

    // If not a list or iterator, check if it's a hashdecl type (for "map expr, <Decl>{}")
    // When iterating over a hashdecl hash, $1 gets the hashdecl type
    if (!implicitArgType && iteratorTypeInfo) {
        if (parseReturns(iteratorTypeInfo, NT_LIST) == QTI_NOT_EQUAL) {
            const TypedHashDecl* thd = getUniqueReturnHashDecl(iteratorTypeInfo);
            if (thd) {
                implicitArgType = iteratorTypeInfo;
            }
        }
    }

    // If we still don't have an element type, but know the iterator is list-like or an iterator class,
    // return autoTypeInfo instead of null. This ensures $1 gets a definite type (auto) for hash literal
    // type inference, allowing "map {$1: $1}, untyped_list" to produce hash<auto> instead of plain hash.
    if (!implicitArgType && iteratorTypeInfo) {
        // Check if it's a list type (even without element type info)
        if (parseReturns(iteratorTypeInfo, NT_LIST) != QTI_NOT_EQUAL) {
            implicitArgType = autoTypeInfo;
        }
    }

    return implicitArgType;
}

const QoreTypeInfo* QoreTypeInfo::getReturnComplexHashOrNothing(const QoreTypeInfo* ti) {
    if (!ti || !hasType(ti)) {
        return nullptr;
    }
    if (ti->return_vec.size() > 1) {
        if (ti->return_vec.size() != 2 || (ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT))
            return nullptr;
    }
    return ti == autoHashTypeInfo || ti == autoHashOrNothingTypeInfo
        ? autoTypeInfo
        : ti->return_vec[0].spec.getComplexHash();
}

const QoreTypeInfo* QoreTypeInfo::getReturnComplexBufferOrNothing(const QoreTypeInfo* ti) {
    if (!ti || !hasType(ti)) {
        return nullptr;
    }
    if (ti->return_vec.size() > 1) {
        if (ti->return_vec.size() != 2 || (ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT)) {
            return nullptr;
        }
    }
    return ti->return_vec[0].spec.getComplexBuffer();
}

bool QoreTypeInfo::diagnosticNamesCollide(const QoreTypeInfo* left, const QoreTypeInfo* right) {
    if (!left || !right || left == right) {
        return false;
    }
    const QoreClass* left_class = getReturnClass(left);
    const QoreClass* right_class = getReturnClass(right);
    if (left_class && right_class && !strcmp(left_class->getName(), right_class->getName())
            && strcmp(left_class->getPath(), right_class->getPath())) {
        return true;
    }
    // Includes classes nested in containers and generic arguments.
    return !strcmp(getName(left), getName(right)) && strcmp(getPath(left), getPath(right));
}

std::string QoreTypeInfo::diagnosticTypePath(const QoreTypeInfo* ti) {
    const QoreClass* cls = getReturnClass(ti);
    if (cls && dynamic_cast<const QoreClassTypeInfo*>(ti)) {
        return std::string(ti->tname.c_str()[0] == '*' ? "*object<" : "object<")
            + qore_class_private::diagnosticPath(*cls) + ">";
    }
    return getPath(ti);
}

void QoreTypeInfo::describeTypeComparison(QoreString& str, const QoreTypeInfo* left, const char* separator,
        const QoreTypeInfo* right) {
    if (diagnosticNamesCollide(left, right)) {
        str.sprintf("%s%s%s", diagnosticTypePath(left).c_str(), separator, diagnosticTypePath(right).c_str());
    } else {
        getThisType(left, str);
        str.concat(separator);
        getThisType(right, str);
    }
}

void QoreTypeInfo::describeTypeMismatch(QoreString& str, const QoreValue& n) const {
    bool qualify = diagnosticNamesCollide(this, n.getFullTypeInfo());
    str.sprintf("expects type '%s', but got ", qualify ? diagnosticTypePath(this).c_str() : tname.c_str());
    qore_type_t nt = n.getType();
    if (nt == NT_NOTHING) {
        str.concat("no value");
        return;
    }
    if (nt != NT_OBJECT) {
        // a list or hash freed under a weak reference is no value for a type (qore#7760)
        if (mayBeDeadType(nt) && qore_value_is_dead(n, nt)) {
            str.sprintf("no value (%s freed under a weak reference)",
                qualify ? n.getFullTypeName(true) : n.getFullTypeName());
            return;
        }
        str.sprintf("type '%s'", qualify ? n.getFullTypeName(true) : n.getFullTypeName());
        return;
    }
    const QoreObject* obj = n.get<const QoreObject>();
    const char* name = qualify ? qore_class_private::diagnosticPath(*obj->getClass()) : obj->getClassName();
    if (!obj->isValid()) {
        str.sprintf("no value (deleted object of class '%s')", name);
        return;
    }
    str.sprintf("an object of class '%s'", name);
}

void QoreTypeInfo::ptext(QoreString& str, const char* arg_type, int param_num, const char* param_name) {
    // A key can itself start with '<', which otherwise marks a synthetic name.
    if (!param_num && param_name && arg_type && !strcmp(arg_type, "key")) {
        str.sprintf("key '%s' ", param_name);
        return;
    }
    if (!param_num && param_name && param_name[0] == '<') {
        str.concat(param_name);
        str.concat(' ');
        return;
    }
    if (param_name && param_name[0] == '<') {
        str.concat(param_name);
        str.concat(' ');
    }
    if (param_num) {
        str.sprintf("parameter %d ", param_num);
        if (param_name && param_name[0] != '<')
            str.sprintf("('%s') ", param_name);
    } else if (param_name)
        str.sprintf("%s '%s' ", arg_type, param_name);
    else {
        str.concat(arg_type);
        str.concat(' ');
    }
}

int QoreTypeInfo::doAcceptError(bool priv_error, const char* arg_type, bool obj, int param_num, const char* param_name,
        const QoreValue& n, ExceptionSink* xsink, q_lvalue_vts_e vts) const {
    if (xsink && isRefused(this)) {
        return qore_raise_type_limit_error(xsink, "accept a value for", param_name ? param_name : arg_type, this);
    }
    if (priv_error) {
        if (obj) {
            doObjectPrivateClassException(param_name, xsink);
        } else {
            doPrivateClassException(arg_type, param_num + 1, param_name, xsink);
        }
    } else {
        if (obj) {
            doObjectHashDeclTypeException(arg_type, param_name, n, xsink);
        } else {
            doTypeException(arg_type, param_num + 1, param_name, n, xsink, vts);
        }
    }
    return -1;
}

int QoreTypeInfo::doTypeException(const char* arg_type, int param_num, const char* param_name, const QoreValue& n,
        ExceptionSink* xsink, q_lvalue_vts_e vts) const {
    // xsink may be null in case parse exceptions have been disabled in the QoreProgram object
    // for example if there was a "requires" error
    if (!xsink)
        return -1;
    if (isRefused(this)) {
        return qore_raise_type_limit_error(xsink, "accept a value for", param_name ? param_name : arg_type, this);
    }

    SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);
    QoreTypeInfo::ptext(**desc, arg_type, param_num, param_name);
    describeTypeMismatch(**desc, n);
    desc->concat(" instead");
    appendPendingClassNote(**desc, n);
    // the structured diagnostic of the error, for tools and coding assistants; see QoreRuntimeDiagnostic.h
    const char* container = nullptr;
    // At runtime we can prove that the rejected target type came from a container, but not whether
    // that container was declared with an inferred or explicit element type.  Keep this message
    // accurate for both cases; the parse-time diagnostic provides auto! guidance when it has the
    // variable declaration and narrowing location needed to prove that recommendation applies.
    if (vts != QLVTS_None && isSimpleTypeNarrowed()) {
        switch (vts) {
            case QLVTS_Hash:
                container = "hash";
                break;
            case QLVTS_List:
                container = "list";
                break;
            case QLVTS_HashDecl:
            case QLVTS_None:
                break;
        }
        if (container) {
            desc->sprintf("; this type is the declared value type of the %s holding the target; "
                "review the container declaration and the value being assigned", container);
        }
    }
    ReferenceHolder<QoreHashNode> diag(makeRuntimeDiagnostic(n, container), nullptr);
    xsink->raiseExceptionArg("RUNTIME-TYPE-ERROR", diag.release(), desc.release());
    return -1;
}

void QoreTypeInfo::appendPendingClassNote(QoreString& desc, const QoreValue& n) const {
    // no object of the class of an unbound pending class can exist yet (qore#7703)
    qore_type_t t = n.getType();
    if (t != NT_OBJECT && t != NT_WEAKREF) {
        return;
    }
    if (const char* path = qore_type_unbound_pending_class_path(this)) {
        desc.sprintf("; class '%s' is not available yet", path);
    }
}

QoreHashNode* QoreTypeInfo::makeRuntimeDiagnostic(const QoreValue& n, const char* container) const {
    bool qualify = diagnosticNamesCollide(this, n.getFullTypeInfo());
    std::vector<std::pair<std::string, std::string>> facts = {
        {"expectedType", qualify ? diagnosticTypePath(this) : tname.c_str()}
    };
    if (n.isNothing()) {
        return qore_make_runtime_diagnostic(QORE_RTD_NO_VALUE_FOR_TYPE,
            "a value of this type is required, but there is no value (NOTHING), as for a variable that was declared "
            "but not assigned, a missing hash key, or the result of map over NOTHING", "pitfalls_declaration", facts,
            {"assign the variable before it is read, as in the declaration (int i = 0;)",
             "coalesce a value that can be missing, as in (h.count ?? 0) or ((map ..., l) ?? ())",
             "declare an optional type, such as *int, where no value is expected"});
    } else {
        QoreString actual;
        facts.push_back({"actualType", n.getFullTypeName(qualify, actual)});
        if (container) {
            facts.push_back({"container", container});
            return qore_make_runtime_diagnostic(QORE_RTD_CONTAINER_VALUE_TYPE,
                "the value type of the container holding the target does not accept this value; if the container "
                "was created from values of one type, as with a literal, its value type was narrowed to that type",
                "pitfalls_narrowing", facts,
                {"create a container that holds values of different types as hash<auto!> or list<auto!>",
                 "build a merged or widened result in a new hash<auto!> instead of writing it into the given one"});
        } else {
            return qore_make_runtime_diagnostic(QORE_RTD_INCOMPATIBLE_RUNTIME_TYPE,
                "the value does not have the type that the target requires", nullptr, facts,
                {"convert the value to the required type, or change the declared type of the target"});
        }
    }
}

int QoreTypeInfo::doObjectHashDeclTypeException(const char* arg_type, const char* param_name, const QoreValue& n,
        ExceptionSink* xsink) const {
    assert(xsink);
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);
    desc->sprintf("%s '%s' ", arg_type, param_name);
    describeTypeMismatch(**desc, n);
    desc->concat(" instead");
    appendPendingClassNote(**desc, n);
    ReferenceHolder<QoreHashNode> diag(makeRuntimeDiagnostic(n, nullptr), nullptr);
    xsink->raiseExceptionArg("RUNTIME-TYPE-ERROR", diag.release(), desc.release());
    return -1;
}

const QoreTypeInfo* QoreTypeInfo::getElementType(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return nullptr;
    }
    assert(!ti->return_vec.empty());
    if (ti == autoListTypeInfo
        || ti == autoListOrNothingTypeInfo
        || ti == softAutoListTypeInfo
        || ti == softAutoListOrNothingTypeInfo
        || ti == autoHashTypeInfo
        || ti == autoHashOrNothingTypeInfo) {
        return autoTypeInfo;
    }
    return ti->return_vec[0].spec.getElementType();
}

const TypedHashDecl* QoreTypeInfo::getTypedHash(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return nullptr;
    }
    assert(!ti->return_vec.empty());
    // CRITICAL FIX Phase 2: Don't extract hashdecl from optional complex hash types
    // For optional types like *hash<string, hash<DataProviderExpressionInfo>>,
    // return_vec has 2 specs: [actual_type, NOTHING].
    // Only reject if the base type is a complex hash (not a hashdecl itself)
    if (ti->return_vec.size() > 1) {
        // For optional types, check if base type is a complex hash by examining typespec
        if (ti->return_vec[0].spec.getTypeSpec() == QTS_COMPLEXHASH) {
            // It's an optional complex hash type - don't extract hashdecl from it
            // This prevents the inner hashdecl from being incorrectly applied to the outer hash
            return nullptr;
        }
        // It's an optional type but not a complex hash (e.g., *hashdecl)
        // Fall through to extract the hashdecl
    }
    return ti->return_vec[0].spec.getHashDecl();
}

const QoreTypeInfo* QoreTypeInfo::getComplexHashValueType(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return nullptr;
    }
    assert(!ti->return_vec.empty());
    if (ti == autoHashTypeInfo || ti == autoHashOrNothingTypeInfo) {
        return autoTypeInfo;
    }
    return ti->return_vec[0].spec.getComplexHash();
}

const QoreTypeInfo* QoreTypeInfo::getComplexListValueType(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return nullptr;
    }
    assert(!ti->return_vec.empty());
    if (ti == autoListTypeInfo || ti == autoListOrNothingTypeInfo) {
        return autoTypeInfo;
    }
    // Handle or_nothing types which have 2 return specs (actual type + NOTHING)
    // CRITICAL FIX: Validate structure for optional types
    if (ti->return_vec.size() > 1) {
        // Optional type must have exactly 2 specs: [actual_type, NOTHING]
        if (ti->return_vec.size() != 2 || (ti->return_vec[1].spec.match(NT_NOTHING) != QTI_IDENT)) {
            // Malformed optional type - reject it to prevent type corruption
            return nullptr;
        }
    }
    return ti->return_vec[0].spec.getComplexList();
}

const QoreComplexBufferTypeInfo* QoreTypeInfo::getComplexBufferType(const QoreTypeInfo* ti) {
    if (!hasType(ti)) {
        return nullptr;
    }
    assert(!ti->return_vec.empty());
    return dynamic_cast<const QoreComplexBufferTypeInfo*>(ti->return_vec[0].spec.getComplexBuffer());
}

const QoreTypeInfo* qore_get_complex_buffer_value_type(const QoreTypeInfo* ti) {
    const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(ti);
    return bti ? bti->getElementTypeInfo() : nullptr;
}

const QoreTypeInfo* QoreTypeInfo::getComplexBufferValueType(const QoreTypeInfo* ti) {
    return qore_get_complex_buffer_value_type(ti);
}

// Verifies that one container element satisfies the element type that retypeValue() is about to
// stamp on the container, converting it first where the element type allows it.
//
// QoreTypeInfo::retypeValue() only reshapes container metadata; for a leaf value (a scalar element
// type, an object, code, etc.) it has nothing to reshape and returns success without looking at the
// value at all.  Its callers then stamp the container with the target element type, so an element
// that does not satisfy that type would be silently mislabeled -- producing e.g. a
// hash<string, string> that holds a bool.  Such a value reads back unharmed under AST execution but
// makes the typed read emitted by the IR/JIT/AOT tiers throw RUNTIME-TYPE-ERROR far from the
// assignment that created it, and it defeats the fold check in acceptInputComplexHash(), which
// short-circuits as soon as the value type matches.
//
// The element type's own acceptance machinery is used here so that legal conversions (soft types,
// int -> float, ...) still take place; an element that cannot be accepted fails the retype, and the
// caller reports the type error.  An element that is accepted only through such a conversion is converted
// too: cast<list<list<softint>>>() of a list<list<string>> gave a list<list<softint>> holding strings.
template <typename FilterPolicy>
static bool qore_retype_element_accepted(QoreValue& v, const QoreTypeInfo* elem_ti, const char* key,
        ExceptionSink* xsink, FilterPolicy policy) {
    // auto and auto! element types accept any value without narrowing it
    if (!elem_ti || elem_ti == autoTypeInfo || elem_ti == autoNoNarrowTypeInfo) {
        return true;
    }
    switch (v.getType()) {
        // Not values yet, or not values at all: judging these here would reject a container that
        // is in fact well typed.
        //
        // A deferred constant reference stands in for a constant that has not been resolved -- the
        // AOT deserializer restores a sibling class constant declared later in the class as one and
        // resolves it afterwards, and the resolved value has its own type applied then.
        // qore_runtime_accepts_call_arg() in Function.cpp makes the same allowance for call
        // arguments.  Weak references are unwrapped by dedicated branches in QoreTypeSpec::acceptInput(); the runtime
        // match below does not see through them.
        case NT_RTCONSTREF:
        case NT_WEAKREF:
        case NT_WEAKREF_HASH:
        case NT_WEAKREF_LIST:
            return true;

        default:
            break;
    }
    // an element that is accepted only through a conversion (a soft type given a string, a float given an int, ...)
    // is converted as an assignment converts it; only an element that already has the type is left as it is, or
    // the container would be stamped with an element type that its element does not have; an enum value is
    // converted to its base value by an element type of its base type, although that type is a superset of the
    // enum's type (qore#6274)
    qore_type_result_e rv = policy.value(elem_ti, v, false);
    // an lvalue reference is checked as a top-level cast checks it, as it would label the container otherwise: a
    // reference type binds it, converting or checking the referenced value, and another type converts or refuses it.
    // A retype made by the check of a store that holds an lvalue lock runs under the store's probe, which records the
    // reference instead, and the store binds it after it has released the lock (qore#7377, qore#7391)
    if (v.getType() != NT_REFERENCE && !v.isEnum()
            && rv != QTI_NOT_EQUAL && QoreTypeInfo::storesListElementUnchecked(elem_ti, v.getTypeInfo(), v)) {
        return true;
    }
    if (key) {
        policy.input(*elem_ti, xsink, "key", false, -1, key, v, nullptr);
    } else {
        policy.assignment(elem_ti, "<list element>", v, xsink);
    }
    if (xsink && *xsink) {
        return false;
    }
    // with parse exceptions disabled there is no xsink to report through; the caller turns a false
    // return into a type error of its own
    return policy.value(elem_ti, v, false) != QTI_NOT_EQUAL;
}

bool QoreTypeInfo::retypeValue(QoreValue& v, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink) {
    return retypeValueImpl(v, target_ti, xsink, DefaultTypeFilterPolicy{});
}

bool QoreTypeInfo::retypeValue(QoreValue& v, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return retypeValueImpl(v, target_ti, xsink, LexicalTypeFilterPolicy{policy});
}

template <typename FilterPolicy>
bool QoreTypeInfo::retypeValueImpl(QoreValue& v, const QoreTypeInfo* target_ti,
        ExceptionSink* xsink, FilterPolicy policy) try {
    // retyping only mutates a value when the declared type can actually reshape the runtime value.  A soft
    // complex-auto container (hash<auto>/list<auto> and their "*..." or-nothing variants) accepts any element
    // type and preserves the runtime value type — it never mutates — so treat it like plain "auto" and return
    // early.  This is what distinguishes soft hash<auto> (which preserves e.g. a runtime hash<string, string>)
    // from hard hash<auto!> (a distinct hash<string, auto> type that widens the value type to auto).  Without
    // this, a "const hash<auto>" initializer would be widened to hash<auto> under AST execution while IR/JIT
    // (which re-evaluate the initializer) correctly preserved the narrow runtime type.
    if (!v.hasNode() || !target_ti || target_ti == autoTypeInfo
            || target_ti == autoHashTypeInfo || target_ti == autoHashOrNothingTypeInfo
            || target_ti == autoListTypeInfo || target_ti == autoListOrNothingTypeInfo) {
        return true;
    }

    if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(target_ti)) {
        if (v.getType() != NT_HASH) {
            return true;
        }
        const QoreHashNode* src = v.get<const QoreHashNode>();
        if (src->getHashDecl() == hd) {
            return true;
        }
        // the element type can be a hashdecl of another Program (a member type of a hashdecl from a deleted Program)
        QoreHashNode* coerced = policy.hash(hd, src, xsink);
        if (!coerced || (xsink && xsink->isException())) {
            if (coerced) {
                coerced->deref(xsink);
            }
            return false;
        }
        v.discard(nullptr);
        v = coerced;
        return true;
    }

    const QoreTypeInfo* inner_h_vt = QoreTypeInfo::getComplexHashValueType(target_ti);
    if (inner_h_vt) {
        if (v.getType() != NT_HASH) {
            return true;
        }
        // Soft hash<auto> (including inside a union such as union<hash<auto>, int>) preserves runtime hash types
        if (inner_h_vt == autoTypeInfo) {
            return true;
        }
        QoreHashNode* h = v.get<QoreHashNode>();
        if (h->getHashDecl() && (target_ti->isUnion() || inner_h_vt != autoNoNarrowTypeInfo)) {
            // A hashdecl hash is mutually exclusive with a complex hash of a specific value type (issue #5916)
            // and must not be stripped via return_vec[0] of a union (ex: union<hash<auto!>, hash<Foo>>, qore#6407);
            // leave v unchanged so the caller's type check rejects or preserves it cleanly without creating a hybrid.
            return true;
        }
        if (qore_check_conversion_stack(xsink)) {
            return false;
        }
        // the weak references are tested before the count: a holder of one can make a reference from it at any time and
        // release it then, and a container that no weak reference designates any more has that reference in its count;
        // each is read once, as a reader in another thread can release its reference at any time
        const bool designated = qore_hash_private::weakShared(*h);
        const bool unique = h->is_unique();
        if (unique && designated) [[unlikely]] {
            // the weak references can change it while it is converted (see qore_list_private::takeConverted())
            ValueHolder converted(h->copy(), xsink);
            if (!retypeValueImpl(*converted, target_ti, xsink, policy)) {
                return false;
            }
            assert(converted->getType() == NT_HASH);
            qore_hash_private::takeConverted(*h, *converted->get<QoreHashNode>());
            return true;
        }
        if (!unique) {
            QoreHashNode* copy = h->copy();
            v.discard(nullptr);
            v = copy;
            h = copy;
        }
        if (inner_h_vt != autoNoNarrowTypeInfo) {
            HashIterator hi(h);
            size_t i = 0;
            while (hi.next()) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "hash value retyping")) {
                    return false;
                }
                hash_assignment_priv ha(*qore_hash_private::get(*h), qhi_priv::get(hi)->i);
                QoreValue cur(ha.swap(QoreValue()));
                ConversionElementOwner cur_owner(cur, [&ha] (QoreValue& v) { ha.swap(v); });
                if (!policy.retype(cur, inner_h_vt, xsink)
                        || !qore_retype_element_accepted(cur, inner_h_vt, hi.getKey(), xsink, policy)) {
                    cur_owner.putBack();
                    return false;
                }
                cur_owner.putBack();
                ++i;
            }
        }
        qore_hash_private* hp = qore_hash_private::get(*h);
        // Clear any hashdecl binding (widening to hash<auto!>) so a hash never carries both
        // hashdecl and complexTypeInfo
        if (hp->hashdecl) {
            hp->setHashDecl(nullptr);
        }
        assert(!hp->hashdecl);
        hp->complexTypeInfo = inner_h_vt == autoNoNarrowTypeInfo
            ? autoHashTypeInfo
            : qore_get_complex_hash_type(inner_h_vt);
        return true;
    }

    const QoreTypeInfo* inner_l_vt = QoreTypeInfo::getComplexListValueType(target_ti);
    if (inner_l_vt) {
        if (v.getType() != NT_LIST) {
            return true;
        }
        QoreListNode* l = v.get<QoreListNode>();
        if (qore_check_conversion_stack(xsink)) {
            return false;
        }
        // the weak references are tested before the count: a holder of one can make a reference from it at any time and
        // release it then, and a container that no weak reference designates any more has that reference in its count;
        // each is read once, as a reader in another thread can release its reference at any time
        const bool designated = qore_list_private::weakShared(*l);
        const bool unique = l->is_unique();
        if (unique && designated) [[unlikely]] {
            // the weak references can change it while it is converted (see qore_list_private::takeConverted())
            ValueHolder converted(l->copy(), xsink);
            if (!retypeValueImpl(*converted, target_ti, xsink, policy)) {
                return false;
            }
            assert(converted->getType() == NT_LIST);
            qore_list_private::takeConverted(*l, *converted->get<QoreListNode>());
            return true;
        }
        if (!unique) {
            QoreListNode* copy = l->copy();
            v.discard(nullptr);
            v = copy;
            l = copy;
        }
        qore_list_private* lp = qore_list_private::get(*l);
        if (inner_l_vt != autoTypeInfo) {
            size_t n = l->size();
            for (size_t i = 0; i < n; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "list value retyping")) {
                    return false;
                }
                QoreValue cur = lp->swap(i, QoreValue());
                ConversionElementOwner cur_owner(cur, [lp, i] (QoreValue& v) { lp->swap(i, v); });
                if (!policy.retype(cur, inner_l_vt, xsink)
                        || !qore_retype_element_accepted(cur, inner_l_vt, nullptr, xsink, policy)) {
                    cur_owner.putBack();
                    return false;
                }
                cur_owner.putBack();
            }
        }
        lp->complexTypeInfo = qore_get_complex_list_type(inner_l_vt);
        return true;
    }

    return true;
} catch (const std::bad_alloc&) {
    // a retyping of a container that cannot allocate the memory that it needs raises MEMORY-ALLOCATION-ERROR, as the
    // conversions of containers do (see acceptInputComplexHashImpl()); each element taken out of the container is back
    // in it (ConversionElementOwner) (qore#8117)
    if (!xsink) {
        throw;
    }
    qore_raise_allocation_failure(xsink, "a type conversion");
    return false;
}

qore_type_result_e QoreTypeInfo::parseAccepts(const QoreTypeInfo* first, const QoreTypeInfo* second,
        bool& may_not_match, bool& may_need_filter, qore_type_result_e& max_result,
        bool known_initial_assignment) {
    /*
    if (first == second) {
        // issue
        max_result = QTI_IDENT;
        return QTI_IDENT;
    }
    */
    // a value of a type parameter (in generic code) has its bound, or any type if it has none (a may-match checked at
    // run time), unless the target is a type parameter, which matches it by identity (qore#5774)
    if (second && first && !first->return_vec.empty() && !first->return_vec[0].spec.getTypeParameterTypeInfo()) {
        if (const QoreTypeInfo* src = getTypeParameterSourceType(second)) {
            second = src;
        }
    }
    if (first == autoTypeInfo) {
        // If parameter is auto and argument is untyped (also auto),
        // require runtime matching so specific types can be preferred
        if (!hasType(second)) {
            may_not_match = true;
            max_result = QTI_AMBIGUOUS;
            return QTI_AMBIGUOUS;
        }
        // For union types, check all components against auto via instance method
        // This ensures proper scoring for union variant selection
        if (second && second->return_vec.size() > 1) {
            return first->parseAccepts(second, may_not_match, may_need_filter, max_result, known_initial_assignment);
        }
        max_result = QTI_WILDCARD;
        return QTI_WILDCARD;
    }
    bool aot_deferred_result = false;
    if (qore_type_info_aot_deferred_compare(first, second, aot_deferred_result) && aot_deferred_result) {
        may_not_match = false;
        may_need_filter = false;
        max_result = QTI_IDENT;
        return QTI_IDENT;
    }
    if (!hasType(first)) {
        if (!may_need_filter && isComplex(second))
            may_need_filter = true;
        max_result = QTI_WILDCARD;
        return QTI_WILDCARD;
    }
    if (!hasType(second)) {
        if (!may_need_filter) {
            // check if we could need a runtime filter
            for (auto& i : first->getAcceptSpecs()) {
                if (i.map) {
                    may_need_filter = true;
                    break;
                }
            }
        }
        max_result = QTI_IDENT;
        may_not_match = true;
        return QTI_AMBIGUOUS;
    }
    // date<absolute> and date<relative> have no value in common: both accept and return dates, so only their
    // subtypes tell them apart, and a value of one is never accepted by the other (issue #5722)
    if (isDateSubtypeMismatch(first, second)) {
        max_result = QTI_NOT_EQUAL;
        return QTI_NOT_EQUAL;
    }
    // a typed callable type accepts the typed callable types whose signatures are compatible with its own; the specs
    // do not hold the signature (qore#6660)
    if (__builtin_expect(first->complex_code && second->complex_code, 0)
            && !checkComplexCodeCompatibility(first, second)) {
        max_result = QTI_NOT_EQUAL;
        return QTI_NOT_EQUAL;
    }
    return first->parseAccepts(second, may_not_match, may_need_filter, max_result, known_initial_assignment);
}

#ifdef DEBUG
static thread_local constinit int64 type_matches = 0;

int64 qore_dbg_type_matches() {
    return type_matches;
}
#endif

bool QoreTypeInfo::matchesCallReferenceAsClosure() const {
    const q_accept_vec_t& specs = getAcceptSpecs();
    for (size_t i = 0, e = specs.size(); i < e; ++i) {
        const QoreAcceptSpec& at = specs[i];
        switch (at.spec.getTypeSpec()) {
            // matches its element type with the type "code" for both
            case QTS_COMPLEXSOFTLIST:
                break;
            // the match handlers of these kinds compare a plain type only with "auto", a reference and the base type
            // of their own values, or give one result for every plain type, so they give both the same result
            case QTS_CLASS:
            case QTS_HASHDECL:
            case QTS_HARDREF:
            case QTS_COMPLEXHASH:
            case QTS_COMPLEXLIST:
            case QTS_COMPLEXHARDREF:
            case QTS_COMPLEXREF:
            case QTS_ENUM:
            case QTS_PARAMCLASS:
            case QTS_TYPEPARAM:
            case QTS_WILDCARD:
            case QTS_COMPLEXBUFFER:
                break;
            case QTS_TYPE: {
                qore_type_t t = at.spec.getType();
                if (t == NT_FUNCREF) {
                    // without a spec for closures before it
                    return false;
                }
                if (t == NT_RUNTIME_CLOSURE) {
                    // the specs of a code type, which a union copies in the same order: together they take both
                    if (i + 1 == e) {
                        return false;
                    }
                    const QoreAcceptSpec& next = specs[i + 1];
                    if (!next.spec.isRuntimeBaseType(NT_FUNCREF) || next.exact != at.exact
                            || static_cast<bool>(next.map) != static_cast<bool>(at.map)) {
                        return false;
                    }
                    ++i;
                }
                break;
            }
            // a kind that is not known to give both the same result is matched with each of them
            default:
                return false;
        }
    }
    return true;
}

qore_type_result_e QoreTypeInfo::parseAccepts(const QoreTypeInfo* typeInfo, bool& may_not_match,
        bool& may_need_filter, qore_type_result_e& max_result, bool known_initial_assignment) const {
    //printd(5, "QoreTypeInfo::parseAccepts() '%s' <- '%s'\n", tname.c_str(), typeInfo->tname.c_str());
#ifdef DEBUG
    ++type_matches;
#endif
    // Restore develop's logic: iterate source return_vec components against target accept_vec.
    // For union types (return_vec.size() > 1), all components are checked; return QTI_AMBIGUOUS
    // when ok=true (not QTI_IDENT, which incorrectly signals exact identity for unions and
    // changes variant resolution behavior).
    // a type that matches nothing leaves the flag as the caller had it: a match handler passes its caller's flag to
    // the match of an element or a member type, and clearing it would forget a value that the caller's type refuses
    // (ex: softlist<int> for *hash<Foo>: the hash<Foo> it refuses sets the flag, which the match of NOTHING against
    // the element type int cleared), so parse time committed a call to a variant that run time refuses (qore#8993)
    const bool may_not_match_in = may_not_match;
    if (typeInfo->return_vec.size() > getAcceptSpecs().size()) {
        may_not_match = true;
    }

    bool ok = false;
    // the exits that return a match without a spec's own result set max_result to at least the result, like every
    // other match (parseAcceptsCallArg()'s callers rely on max_result >= the result)
    auto ambiguous_match = [&max_result] () -> qore_type_result_e {
        if (max_result == QTI_UNASSIGNED || max_result < QTI_AMBIGUOUS) {
            max_result = QTI_AMBIGUOUS;
        }
        return QTI_AMBIGUOUS;
    };
    // true if call references match as closures do, which a code type returns first
    bool call_ref_as_closure = false;
    for (auto& rt : typeInfo->return_vec) {
        if (rt.spec.getTypeSpec() == QTS_TYPE) {
            if (rt.spec.getType() == NT_RUNTIME_CLOSURE) {
                call_ref_as_closure = matchesCallReferenceAsClosure();
            } else if (call_ref_as_closure && rt.spec.getType() == NT_FUNCREF) {
                // the match for closures has set the same result and flags already: the return specs of a type for both
                // are not exact, so no match of either ends the loop with QTI_IDENT; the match of an exact spec could
                assert(!rt.exact);
                continue;
            }
        }
        bool t_no_match = true;
        for (auto& at : getAcceptSpecs()) {
            qore_type_result_e t_max_result = QTI_NOT_EQUAL;
            qore_type_result_e res = parseAcceptsIntern(at, rt, may_not_match, may_need_filter, t_no_match, ok,
                t_max_result, known_initial_assignment);
            if (res == QTI_IDENT) {
                max_result = t_max_result;
                return res;
            } else if (res == QTI_AMBIGUOUS || res == QTI_NEAR || res == QTI_WILDCARD) {
                max_result = t_max_result;
                assert(ok);
                if (may_not_match) {
                    return res;
                }
                break;
            }
        }
        if (t_no_match) {
            if (!may_not_match) {
                may_not_match = true;
                if (ok) {
                    return ambiguous_match();
                }
            }
        }
    }
    if (ok) {
        return ambiguous_match();
    }
    may_not_match = may_not_match_in;
    return QTI_NOT_EQUAL;
}

// Returns true if elem_ti is auto or nested softlist<...<auto>>, so QTS_COMPLEXSOFTLIST(elem_ti) wrapping a
// non-list value returns QTI_WILDCARD (1) at runtime via autoTypeInfo.
static bool qore_is_softlist_auto_elem(const QoreTypeInfo* elem_ti, int depth = 0) {
    if (depth > 8) {
        return false;
    }
    if (is_auto_vti(elem_ti)) {
        return true;
    }
    if (!QoreTypeInfo::hasType(elem_ti)) {
        return false;
    }
    for (const auto& at : elem_ti->getAcceptSpecs()) {
        if (at.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST) {
            return qore_is_softlist_auto_elem(at.spec.getComplexList(), depth + 1);
        }
        return false;
    }
    return false;
}

// Checks how parseAccepts(param, arg) achieved QTI_IDENT on a non-list return spec rspec:
//   1: the first matching accept spec in param is QTS_COMPLEXSOFTLIST (softlist wrapping, capped to QTI_NEAR at
//      runtime by QoreTypeSpec::runtimeAcceptsValueImpl).
//  -1: an earlier accept spec matched rspec with a non-IDENT score before a later QTS_COMPLEXSOFTLIST spec produced
//      QTI_IDENT (e.g. union<*hash<Foo>, softlist<hash<Foo>>> or union<number, softlist<int>>); first_rc receives
//      that first spec's runtime-equivalent score.
//   0: an exact non-softlist spec matched rspec, first or after other specs (a union keeps a value of a member's own
//      type, and run time scores it by that member: qore#9141), or no softlist spec was involved.
static int qore_check_nonlist_softlist_ident_match(const QoreTypeInfo* param, const QoreTypeSpec& rspec,
        qore_type_result_e& first_rc) {
    auto rts = rspec.getTypeSpec();
    if (rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST || rts == QTS_EMPTYLIST
            || (rts == QTS_TYPE && rspec.isRuntimeBaseType(NT_LIST))) {
        return 0;
    }
    const QoreAcceptSpec* first_at = nullptr;
    qore_type_result_e first_s = QTI_NOT_EQUAL;
    for (const auto& at : param->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        qore_type_result_e s = at.spec.match(rspec, mnm, mnf, mr, true);
        if (s == QTI_NOT_EQUAL) {
            continue;
        }
        if (!first_at) {
            if (at.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST) {
                if (s == QTI_IDENT && at.exact) {
                    return 1;
                }
                first_at = &at;
                first_s = s;
            } else if (s == QTI_IDENT && at.exact) {
                return 0;
            } else {
                first_at = &at;
                first_s = s;
            }
        } else if (s == QTI_IDENT && at.exact && at.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST) {
            if (first_at->spec.getTypeSpec() == QTS_COMPLEXSOFTLIST
                    && qore_is_softlist_auto_elem(first_at->spec.getComplexList())) {
                first_rc = QTI_WILDCARD;
            } else {
                first_rc = first_at->exact ? first_s : (first_s == QTI_IDENT ? QTI_AMBIGUOUS : first_s);
            }
            return -1;
        } else if (s == QTI_IDENT && at.exact) {
            return 0;
        }
    }
    return 0;
}

// the quality of a value of the return spec \a rspec, which is not a list, wrapped by softlist<T> with the element
// type \a elem_ti (or a list wrapped as a single element), as at run time (qore_softlist_wrap_quality_runtime()): 1 if
// the first accept spec of T that matches it takes it as a value of its own type, else 0 (qore#8993)
static int qore_softlist_wrap_quality_parse(const QoreTypeInfo* elem_ti, const QoreTypeSpec& rspec) {
    if (!QoreTypeInfo::hasType(elem_ti)) {
        return 0;
    }
    for (const auto& at : elem_ti->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        qore_type_result_e s = at.spec.match(rspec, mnm, mnf, mr, true);
        if (s == QTI_NOT_EQUAL) {
            continue;
        }
        // guards softlist<softlist<T>>: the inner softlist wraps the value again, which run time
        // (qore_softlist_wrap_quality_runtime()) does not score as an exact match, so parse time must not either
        return (at.exact && s == QTI_IDENT && !mnm && at.spec.getTypeSpec() != QTS_COMPLEXSOFTLIST) ? 1 : 0;
    }
    return 0;
}

// the element type of the first accept spec of \a param that matches \a rspec if it is a softlist<T> spec, else
// nullptr
static const QoreTypeInfo* qore_first_softlist_elem_type(const QoreTypeInfo* param, const QoreTypeSpec& rspec) {
    for (const auto& at : param->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        if (at.spec.match(rspec, mnm, mnf, mr, true) == QTI_NOT_EQUAL) {
            continue;
        }
        return at.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST ? at.spec.getComplexList() : nullptr;
    }
    return nullptr;
}

// true if the first accept spec of \a param that matches the list return spec \a rspec is softlist<T>'s catch-all
// list spec, which checks each element at run time and refuses a list with an element that T does not take
static bool qore_softlist_catch_all_takes(const QoreTypeInfo* param, const QoreTypeSpec& rspec) {
    auto rts = rspec.getTypeSpec();
    if (rts != QTS_COMPLEXLIST && rts != QTS_COMPLEXSOFTLIST
            && !(rts == QTS_TYPE && rspec.isRuntimeBaseType(NT_LIST))) {
        return false;
    }
    for (const auto& at : param->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        if (at.spec.match(rspec, mnm, mnf, mr, true) == QTI_NOT_EQUAL) {
            continue;
        }
        return at.spec.getTypeSpec() == QTS_TYPE && at.spec.isRuntimeBaseType(NT_LIST)
            && qore_is_softlist_fallback_list_spec(param, at);
    }
    return false;
}

// Returns true if QTS_COMPLEXSOFTLIST(elem_ti) wrapping a container rspec returns QTI_NEAR (3) at runtime via
// runtimeAcceptsValue(elem_ti, n, fold) (capped at QTI_NEAR), rather than QTI_AMBIGUOUS (2) or QTI_WILDCARD (1).
static bool qore_softlist_wrap_runtime_near(const QoreTypeInfo* elem_ti, const QoreTypeSpec& rspec, int depth = 0) {
    if (depth > 8 || !QoreTypeInfo::hasType(elem_ti)) {
        return false;
    }
    auto rts = rspec.getTypeSpec();
    for (const auto& at : elem_ti->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        qore_type_result_e s = at.spec.match(rspec, mnm, mnf, mr, true);
        if (s == QTI_NOT_EQUAL) {
            continue;
        }
        auto ts = at.spec.getTypeSpec();
        if (rts == QTS_HASHDECL) {
            if (ts == QTS_HASHDECL) {
                return at.exact && s == QTI_IDENT;
            }
            if (ts == QTS_COMPLEXHASH) {
                return is_auto_vti(at.spec.getComplexHash());
            }
            if (ts == QTS_TYPE) {
                return at.spec.isRuntimeBaseType(NT_HASH);
            }
            if (ts == QTS_COMPLEXSOFTLIST) {
                return qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec, depth + 1);
            }
            return false;
        }
        if (rts == QTS_COMPLEXHASH) {
            const QoreTypeInfo* vti = rspec.getComplexHash();
            if (ts == QTS_COMPLEXHASH) {
                const QoreTypeInfo* inner = at.spec.getComplexHash();
                if (is_auto_vti(inner)) {
                    return true;
                }
                bool elem_mnm = false;
                return at.exact && vti && QoreTypeInfo::parseAccepts(inner, vti, elem_mnm) && !elem_mnm;
            }
            if (ts == QTS_TYPE) {
                return at.spec.isRuntimeBaseType(NT_HASH);
            }
            if (ts == QTS_COMPLEXSOFTLIST) {
                return qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec, depth + 1);
            }
            return false;
        }
        if (rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST) {
            const QoreTypeInfo* vti = rspec.getComplexList();
            if (ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST) {
                const QoreTypeInfo* inner = at.spec.getComplexList();
                if (is_auto_vti(inner)) {
                    return true;
                }
                bool elem_mnm = false;
                if (at.exact && vti && QoreTypeInfo::parseAccepts(inner, vti, elem_mnm) && !elem_mnm) {
                    return true;
                }
                if (ts == QTS_COMPLEXSOFTLIST) {
                    return qore_softlist_wrap_runtime_near(inner, rspec, depth + 1);
                }
                return false;
            }
            if (ts == QTS_TYPE) {
                return at.spec.isRuntimeBaseType(NT_LIST);
            }
            return false;
        }
        if (rts == QTS_COMPLEXBUFFER) {
            if (ts == QTS_COMPLEXBUFFER) {
                const QoreComplexBufferTypeInfo* target = QoreTypeInfo::getComplexBufferType(at.spec.getComplexBuffer());
                const QoreComplexBufferTypeInfo* source = QoreTypeInfo::getComplexBufferType(rspec.getComplexBuffer());
                if (!target || !source || target->getBufferElementType() != source->getBufferElementType()
                        || (!target->hasNullableElements() && source->hasNullableElements())) {
                    continue;
                }
                bool needs_nullable_copy = target->hasNullableElements() && !source->hasNullableElements();
                return needs_nullable_copy || at.exact;
            }
            if (ts == QTS_TYPE) {
                return at.spec.isRuntimeBaseType(NT_BUFFER);
            }
            if (ts == QTS_COMPLEXSOFTLIST) {
                return qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec, depth + 1);
            }
            return false;
        }
        return false;
    }
    return false;
}

// Computes the maximum runtime primary score that param can reach for a single non-NOTHING return spec rs of a
// multi-member argument type (optional *T or union<...>) so parse-time variant selection defers when a container
// variant can tie or outscore another variant at runtime. Stops at the first guaranteed-matching accept spec
// (mirroring runtimeAcceptsCallArgImpl()) so broader-before-exact unions do not over-report a later member's score.
static qore_type_result_e qore_container_max_runtime_score(const QoreTypeInfo* param, const QoreTypeSpec& rspec) {
    auto rts = rspec.getTypeSpec();
    const bool is_list_like = (rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST);
    if (rts != QTS_HASHDECL && rts != QTS_COMPLEXHASH && !is_list_like && rts != QTS_COMPLEXBUFFER) {
        return QTI_NOT_EQUAL;
    }
    if (rts == QTS_COMPLEXHASH && (!rspec.getComplexHash() || is_auto_vti(rspec.getComplexHash()))) {
        return QTI_NOT_EQUAL;
    }
    if (is_list_like && (!rspec.getComplexList() || is_auto_vti(rspec.getComplexList()))) {
        return QTI_NOT_EQUAL;
    }
    qore_type_result_e best = QTI_NOT_EQUAL;
    for (const auto& at : param->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        qore_type_result_e s = at.spec.match(rspec, mnm, mnf, mr, true);
        auto ts = at.spec.getTypeSpec();
        if (s == QTI_NOT_EQUAL) {
            if (is_list_like && ts == QTS_COMPLEXSOFTLIST
                    && qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec)) {
                return (best > QTI_NEAR) ? best : QTI_NEAR;
            }
            continue;
        }
        qore_type_result_e cur = QTI_NOT_EQUAL;
        bool may_fallthrough = mnm;
        if (rts == QTS_HASHDECL) {
            const TypedHashDecl* arg_hd = rspec.getHashDecl();
            const typed_hash_decl_private* source = typed_hash_decl_private::get(*arg_hd);
            switch (ts) {
                case QTS_HASHDECL: {
                    const TypedHashDecl* param_hd = at.spec.getHashDecl();
                    const typed_hash_decl_private* target = typed_hash_decl_private::get(*param_hd);
                    if (source->parseEqual(*target)) {
                        cur = at.exact ? QTI_IDENT : QTI_NEAR;
                    } else {
                        bool t_mnm = false;
                        bool t_mnf = false;
                        qore_type_result_e grv = qore_parameterized_hashdecl_accepts(param_hd, arg_hd, t_mnm, t_mnf);
                        if (grv != QTI_NOT_EQUAL) {
                            cur = (at.exact && grv == QTI_IDENT) ? QTI_IDENT : QTI_NEAR;
                        } else if (!target->isParameterizedHashDecl() && source->isDescendantOf(*target)) {
                            cur = QTI_NEAR;
                        }
                    }
                    break;
                }
                case QTS_COMPLEXHASH:
                    if (is_auto_vti(at.spec.getComplexHash())) {
                        cur = QTI_NEAR;
                    }
                    break;
                case QTS_TYPE:
                    if (at.spec.isRuntimeBaseType(NT_HASH)) {
                        cur = QTI_NEAR;
                    }
                    break;
                case QTS_COMPLEXSOFTLIST:
                    if (qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec)) {
                        cur = QTI_NEAR;
                    }
                    break;
                default:
                    break;
            }
        } else if (rts == QTS_COMPLEXHASH) {
            const QoreTypeInfo* vti = rspec.getComplexHash();
            switch (ts) {
                case QTS_COMPLEXHASH: {
                    const QoreTypeInfo* elem_ti = at.spec.getComplexHash();
                    if (is_auto_vti(elem_ti)) {
                        cur = QTI_NEAR;
                    } else {
                        bool elem_mnm = false;
                        if (QoreTypeInfo::parseAccepts(elem_ti, vti, elem_mnm) && !elem_mnm) {
                            cur = at.exact ? QTI_IDENT : QTI_NEAR;
                        }
                    }
                    break;
                }
                case QTS_TYPE:
                    if (at.spec.isRuntimeBaseType(NT_HASH)) {
                        cur = QTI_NEAR;
                    }
                    break;
                case QTS_COMPLEXSOFTLIST:
                    if (qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec)) {
                        cur = QTI_NEAR;
                    }
                    break;
                default:
                    break;
            }
        } else if (is_list_like) {
            const QoreTypeInfo* vti = rspec.getComplexList();
            if (ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST) {
                const QoreTypeInfo* elem_ti = at.spec.getComplexList();
                if (is_auto_vti(elem_ti)) {
                    cur = QTI_NEAR;
                } else {
                    bool elem_mnm = false;
                    if (QoreTypeInfo::parseAccepts(elem_ti, vti, elem_mnm) && !elem_mnm) {
                        cur = at.exact ? QTI_IDENT : QTI_NEAR;
                    }
                }
            } else if (ts == QTS_TYPE && at.spec.isRuntimeBaseType(NT_LIST)) {
                cur = QTI_NEAR;
                if (qore_is_softlist_fallback_list_spec(param, at)) {
                    may_fallthrough = true;
                }
            }
        } else {
            // rts == QTS_COMPLEXBUFFER
            const QoreComplexBufferTypeInfo* source = QoreTypeInfo::getComplexBufferType(rspec.getComplexBuffer());
            if (ts == QTS_COMPLEXBUFFER) {
                const QoreComplexBufferTypeInfo* target = QoreTypeInfo::getComplexBufferType(at.spec.getComplexBuffer());
                if (target && source && target->getBufferElementType() == source->getBufferElementType()
                        && (target->hasNullableElements() || !source->hasNullableElements())) {
                    bool needs_nullable_copy = target->hasNullableElements() && !source->hasNullableElements();
                    cur = (!needs_nullable_copy && at.exact) ? QTI_IDENT : QTI_NEAR;
                }
            } else if (ts == QTS_TYPE && at.spec.isRuntimeBaseType(NT_BUFFER)) {
                cur = QTI_NEAR;
            } else if (ts == QTS_COMPLEXSOFTLIST) {
                if (qore_softlist_wrap_runtime_near(at.spec.getComplexList(), rspec)) {
                    cur = QTI_NEAR;
                }
            }
        }
        if (cur > best) {
            best = cur;
        }
        if (!may_fallthrough) {
            return best;
        }
    }
    return best;
}

// the parse-time counterpart of runtimeAcceptsCallArg() for containers: see the container call-argument ranking
// table above qore_adjust_runtime_container_call_match(), which the rules here must follow (qore#8993)
qore_type_result_e QoreTypeInfo::parseAcceptsCallArg(const QoreTypeInfo* param, const QoreTypeInfo* arg,
        bool& may_not_match, bool& may_need_filter, qore_type_result_e& max_result, int& quality,
        bool& container_rank, bool known_initial_assignment) {
    qore_type_result_e rc = parseAccepts(param, arg, may_not_match, may_need_filter, max_result,
        known_initial_assignment);
    quality = rc;
    container_rank = false;
    if (rc <= QTI_WILDCARD || may_not_match || !hasType(param) || !hasType(arg)) {
        return rc;
    }
    // A date return spec alone does not say whether a restricted union keeps or converts the argument.
    // Let the runtime rank the actual date, including for a call through a plain date variable.
    if (param->isUnion() && param->validatesInputImpl() && parseReturns(arg, NT_DATE) != QTI_NOT_EQUAL) {
        may_not_match = true;
        max_result = QTI_IDENT;
        quality = QTI_AMBIGUOUS;
        return QTI_AMBIGUOUS;
    }
    // Unwrap bounded type parameter arguments identically to parseAccepts() so generic functions calling overloaded
    // functions with T: hash<Foo> / T: list<int> get the same container ranking and max_result.
    if (!param->return_vec.empty() && !param->return_vec[0].spec.getTypeParameterTypeInfo()) {
        if (const QoreTypeInfo* src = getTypeParameterSourceType(arg)) {
            arg = src;
        }
    }
    if (arg->return_vec.size() != 1) {
        // An optional (*T) or union argument has multiple return specs; compute the highest runtime score any
        // container component can reach so parse-time resolution defers when a container variant can tie or beat
        // another variant at runtime.
        for (const auto& rs : arg->return_vec) {
            if (rs.spec.getTypeSpec() == QTS_TYPE && rs.spec.isRuntimeBaseType(NT_NOTHING)) {
                continue;
            }
            // a list that only softlist<T>'s catch-all list spec takes may be refused at run time, as for an
            // argument of the list's type below, so the call is not committed to the variant (qore#8993)
            if (!may_not_match && qore_softlist_catch_all_takes(param, rs.spec)) {
                may_not_match = true;
            }
            qore_type_result_e rt_max = qore_container_max_runtime_score(param, rs.spec);
            if (rt_max != QTI_NOT_EQUAL && (max_result == QTI_UNASSIGNED || max_result < rt_max)) {
                max_result = rt_max;
            }
        }
        return rc;
    }

    const QoreTypeSpec& rspec = arg->return_vec[0].spec;
    auto rts = rspec.getTypeSpec();
    const bool is_typed_nonlist_container = (rts == QTS_HASHDECL || rts == QTS_COMPLEXBUFFER
        || (rts == QTS_COMPLEXHASH && rspec.getComplexHash() && !is_auto_vti(rspec.getComplexHash())));

    // Non-list value (scalar or container) wrapped into softlist<T> / *softlist<T> scores QTI_NEAR at runtime
    // (QoreTypeSpec::runtimeAcceptsValueImpl), not QTI_IDENT, so cap parse-time call matching identically.
    // For typed containers, cap rc to QTI_AMBIGUOUS (with max_result = QTI_NEAR and quality = 1) so direct container
    // overloads such as *hash<auto> (rc = QTI_AMBIGUOUS, max_result = QTI_NEAR, quality = 2) win at parse time too.
    // If an earlier non-softlist union spec matched before a later softlist<T> gave QTI_IDENT, runtime stops at that
    // earlier spec: containers fall through to score matched_at below, while scalars cap rc to first_rc.
    if (rc == QTI_IDENT) {
        qore_type_result_e first_rc = QTI_UNASSIGNED;
        int sl_match = qore_check_nonlist_softlist_ident_match(param, rspec, first_rc);
        if (sl_match > 0) {
            if (is_typed_nonlist_container) {
                rc = QTI_AMBIGUOUS;
                quality = qore_softlist_wrap_quality_parse(qore_first_softlist_elem_type(param, rspec), rspec);
                container_rank = true;
            } else {
                rc = QTI_NEAR;
                quality = QTI_NEAR;
            }
            if (max_result == QTI_IDENT || max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                max_result = QTI_NEAR;
            }
            return rc;
        }
        if (sl_match < 0 && !is_typed_nonlist_container) {
            rc = first_rc;
            quality = first_rc;
            // the best score at run time is the score of the earlier spec, as runtime matching stops there
            max_result = first_rc;
            return rc;
        }
    } else if (rc == QTI_AMBIGUOUS && rts != QTS_COMPLEXLIST && rts != QTS_COMPLEXSOFTLIST && rts != QTS_EMPTYLIST
            && !(rts == QTS_TYPE && rspec.isRuntimeBaseType(NT_LIST))) {
        // softlist<auto> / *softlist<auto> wrapping a non-list value returns QTI_WILDCARD (1) at runtime
        // (QoreTypeSpec::runtimeAcceptsValueImpl via autoTypeInfo), while parseAccepts() lifts QTI_WILDCARD to
        // QTI_AMBIGUOUS (2). Mirror runtime so standalone softlist<auto> matches union<softlist<auto>, T>.
        for (const auto& at : param->getAcceptSpecs()) {
            bool mnm = false;
            bool mnf = false;
            qore_type_result_e mr = QTI_UNASSIGNED;
            if (at.spec.match(rspec, mnm, mnf, mr, true) != QTI_NOT_EQUAL) {
                if (at.spec.getTypeSpec() == QTS_COMPLEXSOFTLIST
                        && qore_is_softlist_auto_elem(at.spec.getComplexList())) {
                    rc = QTI_WILDCARD;
                    quality = QTI_WILDCARD;
                    max_result = QTI_WILDCARD;
                    return rc;
                }
                break;
            }
        }
    }

    // Only typed container arguments participate in container quality ranking
    const bool is_typed_list = ((rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST) && rspec.getComplexList()
        && !is_auto_vti(rspec.getComplexList()));
    if (!is_typed_nonlist_container && !is_typed_list) {
        return rc;
    }

    // Find the first accept spec in param that matches rspec (same order as runtimeAcceptsCallArgImpl()).
    // If parseAccepts() returned QTI_IDENT from a *later* union member while the first matching spec is broader
    // (e.g., union<hash<auto>, hash<Foo>> or union<list<auto>, list<int>>), runtime stops at the first spec, so
    // cap rc to QTI_AMBIGUOUS to mirror runtimeAcceptsCallArgImpl().
    const QoreAcceptSpec* matched_at = nullptr;
    qore_type_result_e matched_s = QTI_NOT_EQUAL;
    for (const auto& at : param->getAcceptSpecs()) {
        bool mnm = false;
        bool mnf = false;
        qore_type_result_e mr = QTI_UNASSIGNED;
        qore_type_result_e s = at.spec.match(rspec, mnm, mnf, mr, true);
        if (s != QTI_NOT_EQUAL) {
            matched_at = &at;
            matched_s = s;
            break;
        }
    }
    if (!matched_at) {
        return rc;
    }

    const bool is_opt = parseReturnsInline(param, NT_NOTHING) != QTI_NOT_EQUAL;
    auto ts = matched_at->spec.getTypeSpec();
    const bool first_is_ident = (matched_at->exact && matched_s == QTI_IDENT);
    if (rc == QTI_IDENT && !first_is_ident) {
        qore_type_result_e first_rc = matched_at->exact ? matched_s
            : (matched_s == QTI_IDENT ? QTI_AMBIGUOUS : matched_s);
        // Nested softlist<...<auto>> wrapping a non-list container returns QTI_WILDCARD (1) at runtime.
        if (ts == QTS_COMPLEXSOFTLIST && qore_is_softlist_auto_elem(matched_at->spec.getComplexList())) {
            first_rc = QTI_WILDCARD;
        }
        // QTS_TYPE(NT_ALL) inside a typed union (e.g. softlist in union<softlist, hash<Foo>>) returns QTI_AMBIGUOUS
        // at runtime (QoreTypeSpec::runtimeAcceptsValueImpl), not QTI_WILDCARD.
        if (first_rc == QTI_WILDCARD && ts == QTS_TYPE && matched_at->spec.isRuntimeBaseType(NT_ALL)) {
            first_rc = QTI_AMBIGUOUS;
        }
        qore_type_result_e capped = (first_rc < QTI_AMBIGUOUS) ? first_rc : QTI_AMBIGUOUS;
        rc = capped;
        quality = capped;
        if (max_result == QTI_IDENT) {
            max_result = capped;
        }
    }

    if (rts == QTS_HASHDECL) {
        if (rc == QTI_IDENT) {
            quality = QTI_IDENT;
            container_rank = true;
            return rc;
        }
        const TypedHashDecl* arg_hd = rspec.getHashDecl();
        const typed_hash_decl_private* source = typed_hash_decl_private::get(*arg_hd);
        switch (ts) {
            case QTS_HASHDECL: {
                const TypedHashDecl* param_hd = matched_at->spec.getHashDecl();
                const typed_hash_decl_private* target = typed_hash_decl_private::get(*param_hd);
                if (source->parseEqual(*target)) {
                    quality = 6;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                bool t_mnm = false;
                bool t_mnf = false;
                qore_type_result_e grv = qore_parameterized_hashdecl_accepts(param_hd, arg_hd, t_mnm, t_mnf);
                if (grv != QTI_NOT_EQUAL) {
                    quality = (grv == QTI_IDENT) ? 6 : (is_opt ? 4 : 5);
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                if (!target->isParameterizedHashDecl() && source->isDescendantOf(*target)) {
                    quality = is_opt ? 4 : 5;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                break;
            }
            case QTS_COMPLEXHASH:
                if (is_auto_vti(matched_at->spec.getComplexHash())) {
                    quality = 2;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                break;
            case QTS_TYPE:
                if (matched_at->spec.isRuntimeBaseType(NT_HASH)) {
                    quality = 3;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                break;
            case QTS_COMPLEXSOFTLIST:
                if (qore_softlist_wrap_runtime_near(matched_at->spec.getComplexList(), rspec)) {
                    quality = qore_softlist_wrap_quality_parse(matched_at->spec.getComplexList(), rspec);
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                }
                return rc;
            default:
                break;
        }
        return rc;
    }

    if (rts == QTS_COMPLEXHASH) {
        const QoreTypeInfo* vti = rspec.getComplexHash();
        switch (ts) {
            case QTS_COMPLEXHASH: {
                const QoreTypeInfo* elem_ti = matched_at->spec.getComplexHash();
                if (is_auto_vti(elem_ti)) {
                    if (rc == QTI_IDENT) {
                        rc = QTI_AMBIGUOUS;
                        if (max_result == QTI_IDENT) {
                            max_result = QTI_NEAR;
                        }
                    }
                    quality = 2;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                if (rc == QTI_IDENT) {
                    if (equal(elem_ti, vti)) {
                        quality = is_opt ? 4 : 5;
                    } else {
                        quality = is_opt ? 1 : 2;
                    }
                    container_rank = true;
                    return rc;
                }
                bool elem_mnm = false;
                if (parseAccepts(elem_ti, vti, elem_mnm) && !elem_mnm) {
                    if (matched_at->exact) {
                        // Required/exact widened complex hash returns QTI_IDENT at runtime
                        quality = is_opt ? 1 : 2;
                        if (max_result == QTI_UNASSIGNED || max_result < QTI_IDENT) {
                            max_result = QTI_IDENT;
                        }
                    } else {
                        quality = equal(elem_ti, vti) ? 6 : 4;
                        container_rank = true;
                        if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                            max_result = QTI_NEAR;
                        }
                    }
                    return rc;
                }
                return rc;
            }
            case QTS_TYPE:
                if (matched_at->spec.isRuntimeBaseType(NT_HASH)) {
                    quality = 3;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                break;
            case QTS_COMPLEXSOFTLIST:
                if (qore_softlist_wrap_runtime_near(matched_at->spec.getComplexList(), rspec)) {
                    quality = qore_softlist_wrap_quality_parse(matched_at->spec.getComplexList(), rspec);
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                }
                return rc;
            default:
                break;
        }
        return rc;
    }

    if (rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST) {
        const QoreTypeInfo* vti = rspec.getComplexList();
        if (ts == QTS_COMPLEXLIST || ts == QTS_COMPLEXSOFTLIST) {
            const QoreTypeInfo* elem_ti = matched_at->spec.getComplexList();
            if (is_auto_vti(elem_ti)) {
                if (rc == QTI_IDENT) {
                    rc = QTI_AMBIGUOUS;
                    if (max_result == QTI_IDENT) {
                        max_result = QTI_NEAR;
                    }
                }
                quality = 2;
                container_rank = true;
                if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                    max_result = QTI_NEAR;
                }
                return rc;
            }
            bool elem_mnm = false;
            bool elem_accepted = parseAccepts(elem_ti, vti, elem_mnm) && !elem_mnm;
            if (rc == QTI_IDENT) {
                if (ts == QTS_COMPLEXSOFTLIST && !elem_accepted) {
                    // softlist<list<T>> wrapping list<T> as a single element scores QTI_NEAR with quality 1 at runtime;
                    // cap rc to QTI_AMBIGUOUS (max_result = QTI_NEAR) so direct container variants win at parse time too.
                    rc = QTI_AMBIGUOUS;
                    quality = qore_softlist_wrap_quality_parse(elem_ti, rspec);
                    container_rank = true;
                    if (max_result == QTI_IDENT || max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                    return rc;
                }
                if (equal(elem_ti, vti)) {
                    quality = is_opt ? 4 : 5;
                } else {
                    quality = is_opt ? 1 : 2;
                }
                container_rank = true;
                return rc;
            }
            if (elem_accepted) {
                if (matched_at->exact) {
                    // Required/exact widened complex list returns QTI_IDENT at runtime
                    quality = is_opt ? 1 : 2;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_IDENT) {
                        max_result = QTI_IDENT;
                    }
                } else {
                    quality = equal(elem_ti, vti) ? 6 : 4;
                    container_rank = true;
                    if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                        max_result = QTI_NEAR;
                    }
                }
                return rc;
            }
            if (ts == QTS_COMPLEXSOFTLIST && qore_softlist_wrap_runtime_near(elem_ti, rspec)) {
                quality = qore_softlist_wrap_quality_parse(elem_ti, rspec);
                container_rank = true;
                if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                    max_result = QTI_NEAR;
                }
            }
            return rc;
        }
        if (ts == QTS_TYPE && matched_at->spec.isRuntimeBaseType(NT_LIST)) {
            if (qore_is_softlist_fallback_list_spec(param, *matched_at)) {
                // softlist<T>'s catch-all NT_LIST spec validates each element at runtime (is_softlist_catch_all)
                // and rejects non-empty lists whose element type is incompatible with T.
                may_not_match = true;
                quality = 1;
                if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                    max_result = QTI_NEAR;
                }
                return rc;
            }
            quality = 3;
            container_rank = true;
            if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                max_result = QTI_NEAR;
            }
            return rc;
        }
        return rc;
    }

    // Typed buffer argument: buffer<V>
    assert(rts == QTS_COMPLEXBUFFER);
    if (rc == QTI_IDENT) {
        quality = QTI_IDENT;
        container_rank = true;
        return rc;
    }
    const QoreComplexBufferTypeInfo* source = getComplexBufferType(rspec.getComplexBuffer());
    if (ts == QTS_COMPLEXBUFFER) {
        const QoreComplexBufferTypeInfo* target = getComplexBufferType(matched_at->spec.getComplexBuffer());
        if (target && source && target->getBufferElementType() == source->getBufferElementType()
                && (target->hasNullableElements() || !source->hasNullableElements())) {
            bool needs_nullable_copy = target->hasNullableElements() && !source->hasNullableElements();
            quality = needs_nullable_copy ? (is_opt ? 4 : 5) : 6;
            container_rank = true;
            if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                max_result = QTI_NEAR;
            }
            return rc;
        }
    } else if (ts == QTS_TYPE && matched_at->spec.isRuntimeBaseType(NT_BUFFER)) {
        quality = 3;
        container_rank = true;
        if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
            max_result = QTI_NEAR;
        }
        return rc;
    } else if (ts == QTS_COMPLEXSOFTLIST) {
        if (qore_softlist_wrap_runtime_near(matched_at->spec.getComplexList(), rspec)) {
            quality = qore_softlist_wrap_quality_parse(matched_at->spec.getComplexList(), rspec);
            container_rank = true;
            if (max_result == QTI_UNASSIGNED || max_result < QTI_NEAR) {
                max_result = QTI_NEAR;
            }
        }
        return rc;
    }

    return rc;
}

qore_type_result_e QoreTypeInfo::referenceTargetMatch(const QoreTypeInfo* first, const QoreTypeInfo* second) {
    if (first == second || !hasType(first) || !hasType(second)) {
        qore_type_result_e rv = runtimeTypeMatch(first, second);
        return rv != QTI_NOT_EQUAL || !outputSuperSetOf(first, second) ? rv : QTI_AMBIGUOUS;
    }
    QoreSpecMatches matches;
    qore_type_result_e rv = first->runtimeTypeMatch(second, matches);
    return rv != QTI_NOT_EQUAL || !first->outputSuperSetOf(second, matches) ? rv : QTI_AMBIGUOUS;
}

qore_type_result_e QoreTypeInfo::runtimeTypeMatch(const QoreTypeInfo* typeInfo) const {
    QoreSpecMatches matches;
    return runtimeTypeMatch(typeInfo, matches);
}

qore_type_result_e QoreTypeInfo::runtimeTypeMatch(const QoreTypeInfo* typeInfo, QoreSpecMatches& matches) const {
    //printd(5, "QoreTypeInfo::runtimeTypeMatch() '%s' <=> '%s'\n", tname.c_str(), typeInfo->tname.c_str());
    bool aot_deferred_result = false;
    if (qore_type_info_aot_deferred_compare(this, typeInfo, aot_deferred_result) && aot_deferred_result) {
        return QTI_IDENT;
    }

    if (typeInfo->return_vec.size() != return_vec.size() || typeInfo->getAcceptVecSize() != getAcceptVecSize()) {
        return QTI_NOT_EQUAL;
    }

    // two typed callable types match if the signature of the second is compatible with the first's; the specs do not
    // hold the signature (qore#6660)
    if (__builtin_expect(complex_code && typeInfo->complex_code, 0)) {
        if (complexCodeTypesEqual(this, typeInfo)) {
            return QTI_IDENT;
        }
        return checkComplexCodeCompatibility(this, typeInfo) ? QTI_AMBIGUOUS : QTI_NOT_EQUAL;
    }

    // check accept types
    qore_type_result_e rc = QTI_IDENT;
    for (size_t i = 0; i < getAcceptVecSize(); ++i) {
        bool may_not_match;
        qore_type_result_e res = matches.match(getAcceptSpec(i).spec, typeInfo->getAcceptSpec(i).spec, may_not_match);
        //printd(5, " + accept: %s %d <=> %s %d: %d\n", QoreTypeInfo::getName(getAcceptSpec(i).spec.getBaseTypeInfo()), getAcceptSpec(i).spec.getTypeSpec(), QoreTypeInfo::getName(typeInfo->getAcceptSpec(i).spec.getBaseTypeInfo()), typeInfo->getAcceptSpec(i).spec.getTypeSpec(), res);
        if (res < QTI_NEAR) {
            return QTI_NOT_EQUAL;
        }
        if (res < rc) {
            rc = res;
        }
    }

    // check return types
    for (size_t i = 0; i < return_vec.size(); ++i) {
        bool may_not_match;
        qore_type_result_e res = matches.match(return_vec[i].spec, typeInfo->return_vec[i].spec, may_not_match);
        //printd(5, " + return: %s %d <=> %s %d: %d\n", QoreTypeInfo::getName(return_vec[i].spec.getBaseTypeInfo()), return_vec[i].spec.getTypeSpec(), QoreTypeInfo::getName(typeInfo->return_vec[i].spec.getBaseTypeInfo()), typeInfo->return_vec[i].spec.getTypeSpec(), res);
        if (res < QTI_NEAR) {
            return QTI_NOT_EQUAL;
        }
        if (res < rc) {
            rc = res;
        }
    }

    return rc;
}

bool QoreTypeInfo::acceptsUnionUnchecked(const QoreTypeInfo* target, const QoreTypeInfo* source) {
    assert(target && target->isUnion());
    const auto* tu = static_cast<const QoreUnionTypeInfo*>(target);
    const orphanable_type_vec_view_t tmembers(tu->getOrphanableMemberTypes());
    const bool t_or_nothing = tu->isOrNothing();
    auto target_accepts_member = [&](const QoreTypeInfo* sm) -> bool {
        // Fast path: exact pointer match avoids calling acceptsInputUnchecked/superSetOf on non-matching
        // same-base-type members (e.g. 59 distinct classes before the matching class)
        for (const QoreTypeInfo* tm : tmembers) {
            if (tm == sm) {
                return true;
            }
        }
        const bool sm_or_nothing = t_or_nothing && parseAcceptsReturns(sm, NT_NOTHING);
        const qore_type_t sm_base = (sm && sm->return_vec.size() == 1) ? sm->return_vec[0].spec.getType() : NT_ALL;
        for (const QoreTypeInfo* tm : tmembers) {
            if (sm_base != NT_ALL && tm->getAcceptSpecs().size() == 1) {
                qore_type_t tm_acc = tm->getAcceptSpecs()[0].spec.getType();
                if (tm_acc != NT_ALL && tm_acc != sm_base) {
                    continue;
                }
            }
            const QoreTypeInfo* check_tm = sm_or_nothing ? get_or_nothing_type_check(tm) : tm;
            if (acceptsInputUnchecked(check_tm, sm)) {
                return true;
            }
        }
        return false;
    };
    if (source && source->isUnion()) {
        const auto* su = static_cast<const QoreUnionTypeInfo*>(source);
        for (const QoreTypeInfo* sm : orphanable_type_vec_view_t(su->getOrphanableMemberTypes())) {
            if (!target_accepts_member(sm)) {
                return false;
            }
        }
        return true;
    }
    return target_accepts_member(source);
}

static bool qore_common_type_contains(const QoreTypeInfo* target, const QoreTypeInfo* source);

//! Extra containment checks for non-union types after target->superSetOf(source) succeeds (qore#10115):
//! superSetOf() compares signatures, which do not distinguish date<absolute>, date<relative>, and plain date,
//! or nested container value types
static bool qore_common_type_contains_non_union_extra(const QoreTypeInfo* target, const QoreTypeInfo* source) {
    if (int target_sub = QoreTypeInfo::getDateSubtype(target)) {
        if (target_sub != QoreTypeInfo::getDateSubtype(source)) {
            return false;
        }
    }
    if (const QoreTypeInfo* tv = QoreTypeInfo::getReturnComplexHashOrNothing(target)) {
        const QoreTypeInfo* sv = QoreTypeInfo::getReturnComplexHashOrNothing(source);
        return !sv || tv == autoTypeInfo || tv == autoNoNarrowTypeInfo || qore_common_type_contains(tv, sv);
    }
    if (const QoreTypeInfo* tv = QoreTypeInfo::getReturnComplexListOrNothing(target)) {
        const QoreTypeInfo* sv = QoreTypeInfo::getReturnComplexListOrNothing(source);
        return !sv || tv == autoTypeInfo || tv == autoNoNarrowTypeInfo || qore_common_type_contains(tv, sv);
    }
    if (const QoreTypeInfo* tv = QoreTypeInfo::getReturnComplexSoftListOrNothing(target)) {
        const QoreTypeInfo* sv = QoreTypeInfo::getReturnComplexSoftListOrNothing(source);
        return !sv || tv == autoTypeInfo || tv == autoNoNarrowTypeInfo || qore_common_type_contains(tv, sv);
    }
    return true;
}

//! Returns true if \a target contains all values of \a source, taking date subtypes, union members, and nested
//! container value types into account (qore#10115): superSetOf() compares signatures, which do not distinguish
//! date<absolute>, date<relative>, and plain date
static bool qore_common_type_contains(const QoreTypeInfo* target, const QoreTypeInfo* source) {
    if (target == source) {
        return true;
    }
    if (!QoreTypeInfo::hasType(target)) {
        return QoreTypeInfo::hasType(source);
    }
    if (!QoreTypeInfo::hasType(source)) {
        return false;
    }
    // Fast path for non-union types (Refs #10115): superSetOf() already enforces NT_NOTHING
    // containment and rejects mismatched base types directly without calling parseAcceptsReturns().
    if (!source->isUnion() && !target->isUnion()) {
        return QoreTypeInfo::superSetOf(target, source) && qore_common_type_contains_non_union_extra(target, source);
    }
    if (QoreTypeInfo::parseAcceptsReturns(source, NT_NOTHING)
            && !QoreTypeInfo::parseAcceptsReturns(target, NT_NOTHING)) {
        return false;
    }
    if (source->isUnion()) {
        const auto* su = static_cast<const QoreUnionTypeInfo*>(source);
        for (const QoreTypeInfo* sm : orphanable_type_vec_view_t(su->getOrphanableMemberTypes())) {
            if (!qore_common_type_contains(target, sm)) {
                return false;
            }
        }
        return true;
    }
    const auto* tu = static_cast<const QoreUnionTypeInfo*>(target);
    const orphanable_type_vec_view_t tmembers(tu->getOrphanableMemberTypes());
    // Fast path: exact pointer match avoids O(N^2) superSetOf calls on distinct same-base-type members
    for (const QoreTypeInfo* tm : tmembers) {
        if (tm == source) {
            return true;
        }
    }
    const bool sm_or_nothing = tu->isOrNothing() && QoreTypeInfo::parseAcceptsReturns(source, NT_NOTHING);
    const qore_type_t sm_base = source->return_vec.size() == 1 ? source->return_vec[0].spec.getType() : NT_ALL;
    for (const QoreTypeInfo* tm : tmembers) {
        if (sm_base != NT_ALL && tm->getAcceptSpecs().size() == 1) {
            qore_type_t tm_acc = tm->getAcceptSpecs()[0].spec.getType();
            if (tm_acc != NT_ALL && tm_acc != sm_base) {
                continue;
            }
        }
        const QoreTypeInfo* check_tm = sm_or_nothing ? get_or_nothing_type_check(tm) : tm;
        if (qore_common_type_contains(check_tm, source)) {
            return true;
        }
    }
    return false;
}

bool QoreTypeInfo::matchCommonType(const QoreTypeInfo*& ctype, const QoreTypeInfo* ntype) {
    // issue #3005: if the first element had no type, then there is no common type
    if (!ctype || ctype == anyTypeInfo) {
        ctype = nullptr;
        return false;
    }
    if (ctype == ntype) {
        return true;
    }
    if (!QoreTypeInfo::hasType(ntype)) {
        // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
        ctype = ntype == anyTypeInfo ? nullptr : ntype;
        return false;
    }

    // ctype |* NOTHING -> *type
    // only call get_or_nothing_type() if ctype doesn't already accept NOTHING
    if (QoreTypeInfo::isType(ntype, NT_NOTHING)) {
        if (!QoreTypeInfo::parseAcceptsReturns(ctype, NT_NOTHING)) {
            ctype = get_or_nothing_type(ctype);
        }
        return ctype != autoTypeInfo ? true : false;
    }

    // ctype==NOTHING | type -> *type
    if (QoreTypeInfo::isType(ctype, NT_NOTHING)) {
        ctype = get_or_nothing_type_check(ntype);
        return ctype != autoTypeInfo ? true : false;
    }

    // ctype |* *ctype -> *ctype
    // if the new type is a true superset of the existing common type (respecting date subtypes and nested container
    // value types), then use the new type
    if (!QoreTypeInfo::hasType(ctype)) {
        return true;
    }
    if (!ctype->isUnion() && !ntype->isUnion()) {
        if (ntype->superSetOf(ctype) && qore_common_type_contains_non_union_extra(ntype, ctype)) {
            ctype = ntype;
            return true;
        }
        // The existing common type can already contain the new type, for example
        // *hash<Info> followed by hash<Info>. Preserve it before rejecting types
        // with multiple return alternatives; folding must work in either order.
        if (ctype->superSetOf(ntype) && qore_common_type_contains_non_union_extra(ctype, ntype)) {
            return true;
        }
    } else {
        if (qore_common_type_contains(ntype, ctype)) {
            ctype = ntype;
            return true;
        }
        if (qore_common_type_contains(ctype, ntype)) {
            return true;
        }
    }

    // two typed callables of different signatures have the type code in common (qore#6660)
    if (__builtin_expect(ctype->isComplexCode() && ntype->isComplexCode(), 0)) {
        ctype = static_cast<const QoreComplexCodeTypeInfo*>(ctype)->isOrNothing()
                || static_cast<const QoreComplexCodeTypeInfo*>(ntype)->isOrNothing()
            ? codeOrNothingTypeInfo : codeTypeInfo;
        return true;
    }

    // try to find a common base type
    // if we're dealing with types that return multiple types, then they are not compatible
    if (ctype->return_vec.size() > 1 || ntype->return_vec.size() > 1) {
        // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
        ctype = autoTypeInfo;
        return false;
    }

    // see if we have a complex type
    const QoreTypeInfo* bti = ctype->return_vec[0].spec.getBaseTypeInfo();
    if (bti == ntype->return_vec[0].spec.getBaseTypeInfo()) {
        // an enum value is not a value of its base type or of another enum with the same base type: an enum type and
        // a different type have no common type, so that a container whose value type is taken from its values keeps
        // its enum values, and a container of a declared type converts them when they are stored in it (qore#6274)
        if (ctype->return_vec[0].spec.getEnum() != ntype->return_vec[0].spec.getEnum()) {
            ctype = autoTypeInfo;
            return false;
        }
        // issue #3429: when performing type folding with complex types, do not use subtype "any" but rather use "auto"
        if (bti == hashTypeInfo) {
            // Check if both are hashdecls before degrading to autoHashTypeInfo
            // Fixes issue where hashdecl type infos from different module load instances are incorrectly
            // degraded to hash<auto>, causing overload resolution failures and type checking errors
            const TypedHashDecl* hd1 = ctype->return_vec[0].spec.getHashDecl();
            const TypedHashDecl* hd2 = ntype->return_vec[0].spec.getHashDecl();
            if (hd1 && hd2) {
                const typed_hash_decl_private* thd1 = typed_hash_decl_private::get(*hd1);
                const typed_hash_decl_private* thd2 = typed_hash_decl_private::get(*hd2);
                // Preserve hashdecl structure only when both types describe
                // the same declaration or a parent/child hierarchy.  Unrelated
                // hashdecls must fall back to hash<auto>; otherwise the first
                // element's hashdecl is incorrectly applied to later elements.
                if (thd1->equal(*thd2) || thd2->isDescendantOf(*thd1)) {
                    return true;
                }
                if (thd1->isDescendantOf(*thd2)) {
                    ctype = ntype;
                    return true;
                }
            }
            ctype = autoHashTypeInfo;
        } else if (bti == listTypeInfo) {
            ctype = autoListTypeInfo;
        } else if (bti == softListTypeInfo) {
            ctype = softAutoListTypeInfo;
        } else if (bti == hashOrNothingTypeInfo) {
            ctype = autoHashOrNothingTypeInfo;
        } else if (bti == listOrNothingTypeInfo) {
            ctype = autoListOrNothingTypeInfo;
        } else if (bti == softListOrNothingTypeInfo) {
            ctype = softAutoListOrNothingTypeInfo;
        } else {
            ctype = bti;
        }
        return true;
    }
    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    ctype = autoTypeInfo;
    return false;
}

//! returns true if the container spec \a target keeps the values of the container spec \a source as they are: a
//! list or hash of typed callables for a list or hash of code (qore#6660)
/** Before the signature of a typed callable was part of its type, list<code> and list<code<...>> were the same type,
    and a container of closures kept the type of its closures where a container of code was expected; called only
    for specs that are not equal
*/
static __attribute__((noinline)) bool qore_spec_keeps_typed_callables(const QoreTypeSpec& target,
        const QoreTypeSpec& source) {
    q_typespec_t ts = target.getTypeSpec();
    if (ts != source.getTypeSpec() || (ts != QTS_COMPLEXLIST && ts != QTS_COMPLEXHASH && ts != QTS_COMPLEXSOFTLIST)) {
        return false;
    }
    const QoreTypeInfo* tv = target.getElementType();
    if (tv != codeTypeInfo && tv != codeOrNothingTypeInfo) {
        return false;
    }
    const QoreTypeInfo* sv = source.getElementType();
    if (!sv || !sv->isComplexCode()) {
        return false;
    }
    return tv == codeOrNothingTypeInfo || !static_cast<const QoreComplexCodeTypeInfo*>(sv)->isOrNothing();
}

bool QoreTypeInfo::superSetOf(const QoreTypeInfo* t) const {
    if (beyond_limit && isRefused(this)) {
        return false;
    }
    if (this == t) {
        return true;
    }
    if (getAcceptVecSize() < t->getAcceptVecSize() || return_vec.size() < t->return_vec.size())
        return false;

    // the specs of a typed callable type do not hold its signature (qore#6660); plain code is a superset of every
    // typed callable type, as its specs give
    if (__builtin_expect(complex_code, 0)) {
        return qore_complex_code_super_set_of(this, t);
    }

    for (unsigned i = 0; i < t->getAcceptVecSize(); ++i) {
        if (t->getAcceptSpec(i).spec != getAcceptSpec(i).spec
                && !qore_spec_keeps_typed_callables(getAcceptSpec(i).spec, t->getAcceptSpec(i).spec))
            return false;
    }

    for (unsigned i = 0; i < t->return_vec.size(); ++i) {
        if (!qore_spec_pair_in(t->return_vec[i].spec, return_vec[i].spec, t->getAcceptSpecs(), getAcceptSpecs(),
                    t->getAcceptVecSize())
                && t->return_vec[i].spec != return_vec[i].spec
                && !qore_spec_keeps_typed_callables(return_vec[i].spec, t->return_vec[i].spec))
            return false;
    }

    return true;
}

bool QoreTypeInfo::outputSuperSetOf(const QoreTypeInfo* t) const {
    QoreSpecMatches matches;
    return outputSuperSetOf(t, matches);
}

bool QoreTypeInfo::outputSuperSetOf(const QoreTypeInfo* t, QoreSpecMatches& matches) const {
    if (return_vec.size() < t->return_vec.size())
        return false;

    for (unsigned i = 0; i < t->return_vec.size(); ++i) {
        bool may_not_match;
        if (!matches.match(return_vec[i].spec, t->return_vec[i].spec, may_not_match))
            return false;
        if (may_not_match)
            return false;
    }

    return true;
}

bool QoreTypeInfo::outputAccepts(const QoreTypeInfo* t) const {
    for (auto& ti : t->return_vec) {
        bool found = false;
        for (auto& i : return_vec) {
            bool may_not_match = false;
            bool may_need_filter = false;
            if (i.spec.match(ti.spec, may_not_match, may_need_filter) != QTI_NOT_EQUAL && !may_not_match
                && !may_need_filter) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

void QoreTypeInfo::acceptInputIntern(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
        const char* param_name, QoreValue& n, LValueHelper* lvhelper, q_lvalue_vts_e vts) const {
    acceptInputInternImpl(xsink, arg_type, obj, param_num, param_name, n, lvhelper, vts, DefaultTypeFilterPolicy{});
}

void QoreTypeInfo::acceptInputIntern(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
        const char* param_name, QoreValue& n, LexicalSemanticPolicy policy, LValueHelper* lvhelper,
        q_lvalue_vts_e vts) const {
    acceptInputInternImpl(xsink, arg_type, obj, param_num, param_name, n, lvhelper, vts,
        LexicalTypeFilterPolicy{policy});
}

void QoreTypeInfo::acceptInputParam(const QoreTypeInfo* ti, int param_num, const char* param_name, QoreValue& n,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    if (hasType(ti)) {
        if (ti->acceptsRuntimeValueWithoutFilter(n)) {
            return;
        }
        ti->acceptInputIntern(xsink, "parameter", false, param_num, param_name, n, policy);
    } else if (ti != autoTypeInfo) {
        stripTypeInfo(n, xsink);
    }
}

#ifdef DEBUG
//! Asserts that a runtime type check of a derived type that names a user declaration is made in a thread that
//! publishes an epoch of type retirement (issue #6419)
/** Otherwise the declaration can be freed while the check reads it: code that checks values in a thread outside Qore
    code (a module's own thread) must enter a Program first.  A declaration's own type is not checked: it is read from
    an owner that keeps the declaration.  Not checked at library cleanup, when nothing is freed anymore.
*/
static void qore_type_check_epoch_assert(const QoreTypeInfo* ti) {
    if (type_owner_cleanup.load(std::memory_order_relaxed) || !qore_thread_has_no_type_epoch()
            || dynamic_cast<const QoreClassTypeInfo*>(ti) || dynamic_cast<const QoreHashDeclTypeInfo*>(ti)
            || dynamic_cast<const QoreEnumTypeInfo*>(ti)) {
        return;
    }
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        const QoreTypeSpec& spec = as.spec;
        bool user = qore_user_class_owner(spec.getClass()) || qore_user_hashdecl_owner(spec.getHashDecl())
            || qore_user_enum_owner(spec.getEnum());
        if (!user) {
            switch (spec.getTypeSpec()) {
                case QTS_COMPLEXHASH:
                case QTS_COMPLEXLIST:
                case QTS_COMPLEXSOFTLIST:
                case QTS_COMPLEXHARDREF:
                case QTS_COMPLEXREF:
                    user = qore_user_decl_type_owner(spec.getOrphanableTypeInfo());
                    break;
                default:
                    break;
            }
        }
        if (user) {
            fprintf(stderr, "type check of '%s' in a thread that publishes no epoch of type retirement (issue #6419; "
                "quiescent wait depth %u: a type check in a quiescent wait is a misuse, qore#8758)\n",
                QoreTypeInfo::getName(ti), qore_quiescent_wait_depth());
            assert(false);
        }
    }
}
#endif

template <typename FilterPolicy>
void QoreTypeInfo::acceptDeadValue(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
        const char* param_name, QoreValue& n, LValueHelper* lvhelper, FilterPolicy policy) const {
    // a type that accepts no value takes it as no value, and converts it as it converts no value (ex: an empty list
    // for softlist); otherwise the value is not accepted (qore#7760)
    if (!runtimeTakesNothing(this)) {
        doAcceptError(false, arg_type, obj, param_num, param_name, n, xsink);
        return;
    }
    // room for the save first (qore#8081)
    if (lvhelper) {
        lvhelper->reserveTemp();
    }
    QoreValue old = n;
    n = QoreValue();
    if (lvhelper) {
        // released after the lvalue's lock, as other values that a conversion replaces
        lvhelper->saveTemp(old);
    } else {
        old.discard(xsink);
        if (xsink && *xsink) {
            return;
        }
    }
    acceptInputInternImpl(xsink, arg_type, obj, param_num, param_name, n, lvhelper, QLVTS_None, policy);
    // an optional soft list type gives an empty list, as the soft list type does: the value is a list that is no
    // more, not no value given (qore#7760)
    if (n.isNothing() && !(xsink && *xsink) && !isUnion()) {
        const QoreTypeInfo* elem_ti = getReturnComplexSoftListOrNothing(this);
        if (elem_ti || this == softListOrNothingTypeInfo) {
            // a weak or opaque store refuses the new list, which the reference would designate (qore#7619)
            if (policy.refuseDeadValueList(this, xsink)) {
                return;
            }
            n = elem_ti ? new QoreListNode(elem_ti) : new QoreListNode();
        }
    }
}

template <typename FilterPolicy>
void QoreTypeInfo::acceptInputInternImpl(ExceptionSink* xsink, const char* arg_type, bool obj, int param_num,
        const char* param_name, QoreValue& n, LValueHelper* lvhelper, q_lvalue_vts_e vts, FilterPolicy policy) const {
#ifdef DEBUG
    qore_type_check_epoch_assert(this);
#endif
    // Pass the key designation through conversions too, including checks that report their own mismatch.
    if (vts == QLVTS_Hash || vts == QLVTS_HashDecl) {
        arg_type = "key";
    }
    // CRITICAL FIX Phase 2: Prioritize complex hash/list handlers for optional types
    // For optional types (return_vec.size() > 1), we need to ensure complex hash/list
    // handlers are tried BEFORE hashdecl handlers to prevent incorrect routing.
    // This prevents inner hashdecls from being extracted and applied to outer containers.

    if (return_vec.size() > 1 && return_vec[1].spec.match(NT_NOTHING) == QTI_IDENT) {
        // This is a proper optional type. For optional complex hashes/lists, try those first.
        // Check if return_vec[0] indicates a complex hash or list
        q_typespec_t base_typespec = return_vec[0].spec.getTypeSpec();
        if (base_typespec == QTS_COMPLEXHASH || base_typespec == QTS_COMPLEXLIST ||
            base_typespec == QTS_COMPLEXSOFTLIST) {
            // Try complex hash/list specs first
            for (auto& t : getAcceptSpecs()) {
                q_typespec_t spec_type = t.spec.getTypeSpec();
                if (spec_type == QTS_COMPLEXHASH || spec_type == QTS_COMPLEXLIST ||
                    spec_type == QTS_COMPLEXSOFTLIST) {
                    if (t.spec.acceptInputImpl(xsink, *this, t, arg_type, obj, param_num, param_name, n, lvhelper, policy)) {
                        return;
                    }
                }
            }
            // If complex handlers didn't work, try hashdecl/other handlers
            for (auto& t : getAcceptSpecs()) {
                q_typespec_t spec_type = t.spec.getTypeSpec();
                if (spec_type != QTS_COMPLEXHASH && spec_type != QTS_COMPLEXLIST &&
                    spec_type != QTS_COMPLEXSOFTLIST) {
                    if (t.spec.acceptInputImpl(xsink, *this, t, arg_type, obj, param_num, param_name, n, lvhelper, policy)) {
                        return;
                    }
                }
            }
            doAcceptError(false, arg_type, obj, param_num, param_name, n, xsink, vts);
            return;
        }
    }

    // Normal routing for non-optional or non-complex types
    for (auto& t : getAcceptSpecs()) {
        if (t.spec.acceptInputImpl(xsink, *this, t, arg_type, obj, param_num, param_name, n, lvhelper, policy)) {
            return;
        }
    }
    // with %broken-soft-types, a non-optional soft scalar type converts SQL NULL to its zero or empty value
    if (policy.brokenSoftTypes() && n.getType() == NT_NULL && brokenSoftNullImpl()) {
        discard(n.assign(getDefaultQoreValueImpl()), xsink);
        return;
    }
    doAcceptError(false, arg_type, obj, param_num, param_name, n, xsink, vts);
}

qore_type_result_e QoreTypeInfo::parseAcceptsIntern(const QoreAcceptSpec& at, const QoreReturnSpec& rt,
        bool& may_not_match, bool& may_need_filter, bool& t_no_match, bool& ok, qore_type_result_e& max_result,
        bool known_initial_assignment) {
    //printd(5, "QoreTypeInfo::parseAcceptsIntern() at: %d rt: %d rc: %d\n", (int)at.spec.getTypeSpec(),
    //    (int)rt.spec.getTypeSpec(), at.spec.match(rt.spec, may_not_match, may_need_filter));
    qore_type_result_e res = at.spec.match(rt.spec, may_not_match, may_need_filter, max_result,
        known_initial_assignment);
    switch (res) {
        case QTI_IDENT:
            if (at.exact && rt.exact) {
                if (at.map && !may_need_filter) {
                    may_need_filter = true;
                }
                return QTI_IDENT;
            }
        // fall down to next case
        case QTI_NEAR:
        case QTI_AMBIGUOUS:
        case QTI_WILDCARD:
            if (at.map && !may_need_filter) {
                may_need_filter = true;
            }
            if (t_no_match) {
                t_no_match = false;
                if (!ok) {
                    ok = true;
                    if (may_not_match) {
                        return res;
                    }
                }
            }

        // fall down to default
        default:
            break;
    }
    return QTI_NOT_EQUAL;
}

bool QoreParseTypeInfo::paramTypesIdentical(
        const QoreTypeInfo* ti_a, const QoreParseTypeInfo* pti_a,
        const QoreTypeInfo* ti_b, const QoreParseTypeInfo* pti_b,
        bool& recheck) {
    // Both resolved types: direct comparison
    if (ti_a && ti_b) {
        return QoreTypeInfo::isInputIdentical(ti_a, ti_b);
    }
    // a resolved, b unresolved
    if (ti_a && pti_b) {
        return parseStageOneIdenticalWithParsed(pti_b, ti_a, recheck);
    }
    // a unresolved, b resolved
    if (pti_a && ti_b) {
        return parseStageOneIdenticalWithParsed(pti_a, ti_b, recheck);
    }
    // Both unresolved: compare parse-time types
    if (pti_a && pti_b) {
        return parseStageOneIdentical(pti_a, pti_b, recheck);
    }
    // Both untyped (nullptr): identical
    return true;
}

namespace {
// a result of an arithmetic operator that has no parse type here (a buffer, or SQL NULL)
constexpr qore_type_t QORE_ARITH_UNTYPED = -1;

// a value type that can be the value of an operand, with the type of the member of the operand type that gives it
struct qore_arith_value_t {
    qore_type_t type;
    //! the type of the member: a type of values of this value type only (ex: hash<X>), or nullptr if it is not known
    //! more precisely than the base type
    const QoreTypeInfo* member;
};

// the member type of an operand type for its values of one value type, if a value of the member type has that type
// itself: a base type, a hash type, a hashdecl, a class or a list type, but not a soft list type (ex: softlist<int>),
// whose values are lists of another type
const QoreTypeInfo* qore_arith_member_type(const QoreTypeSpec& spec) {
    switch (spec.getTypeSpec()) {
        case QTS_TYPE:
        case QTS_CLASS:
        case QTS_HASHDECL:
        case QTS_COMPLEXHASH:
        case QTS_COMPLEXLIST:
            return spec.getTypeInfo();
        default:
            return nullptr;
    }
}

// the value types that can be the value of an operand of the given type, as their runtime type codes, with the member
// types that give them
// returns false if the type does not restrict them: then every type is possible
bool qore_arith_value_types(const QoreTypeInfo* ti, std::vector<qore_arith_value_t>& types) {
    if (!QoreTypeInfo::hasType(ti) || ti == autoTypeInfo || ti == autoNoNarrowTypeInfo || ti == anyTypeInfo) {
        return false;
    }
    for (const QoreReturnSpec& r : ti->return_vec) {
        // the type of a value of a type parameter is known only when the code runs; QoreTypeSpec::getType() gives
        // NT_NOTHING for it (see QoreTypeInfo::isType())
        switch (r.spec.getTypeSpec()) {
            case QTS_TYPEPARAM:
            case QTS_WILDCARD:
            case QTS_INITIALIZER_FILTER:
                return false;
            default:
                break;
        }
        qore_type_t t = r.spec.getType();
        if (t == NT_ALL || t < 0) {
            return false;
        }
        const QoreTypeInfo* member = t == NT_NOTHING ? nothingTypeInfo : qore_arith_member_type(r.spec);
        bool found = false;
        for (qore_arith_value_t& v : types) {
            if (v.type == t) {
                found = true;
                // two members of one value type: the value type is not known more precisely
                if (v.member != member) {
                    v.member = nullptr;
                }
                break;
            }
        }
        if (!found) {
            types.push_back({t, member});
        }
    }
    return !types.empty();
}

// every value type, for an operand whose type does not restrict its values
const std::vector<qore_arith_value_t>& qore_arith_all_value_types() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static const std::vector<qore_arith_value_t>& all = *new std::vector<qore_arith_value_t>{
        {NT_NOTHING, nothingTypeInfo}, {NT_INT, nullptr}, {NT_FLOAT, nullptr}, {NT_NUMBER, nullptr},
        {NT_STRING, nullptr}, {NT_DATE, nullptr}, {NT_BOOLEAN, nullptr}, {NT_BINARY, nullptr}, {NT_LIST, nullptr},
        {NT_HASH, nullptr}, {NT_OBJECT, nullptr}, {NT_NULL, nullptr}, {NT_BUFFER, nullptr},
    };
    return all;
}

bool qore_arith_is_int(qore_type_t t) {
    return t == NT_INT || t == NT_CHAR;
}

// the runtime result type of the operator for operand values of the given types, mirroring the evalImpl() of each
// operator (QorePlusOperatorNode, QoreMinusOperatorNode, QoreMultiplicationOperatorNode)
qore_type_t qore_arith_runtime_result(QoreArithParseOp op, qore_type_t lt, qore_type_t rt) {
    if (lt == NT_BUFFER || rt == NT_BUFFER) {
        return QORE_ARITH_UNTYPED;
    }
    switch (op) {
        case QoreArithParseOp::Plus:
            if (lt == NT_LIST || rt == NT_LIST) {
                return NT_LIST;
            }
            // a char is added as a one-character string
            if (lt == NT_STRING || rt == NT_STRING || lt == NT_CHAR || rt == NT_CHAR) {
                return NT_STRING;
            }
            if (lt == NT_DATE || rt == NT_DATE) {
                return NT_DATE;
            }
            if (lt == NT_NUMBER || rt == NT_NUMBER) {
                return NT_NUMBER;
            }
            if (lt == NT_FLOAT || rt == NT_FLOAT) {
                return NT_FLOAT;
            }
            if (lt == NT_INT || rt == NT_INT) {
                return NT_INT;
            }
            if (lt == NT_HASH) {
                return NT_HASH;
            }
            if (lt == NT_OBJECT) {
                return rt == NT_HASH ? NT_HASH : NT_OBJECT;
            }
            if (rt == NT_HASH || rt == NT_OBJECT) {
                return rt;
            }
            if (lt == NT_BINARY || rt == NT_BINARY) {
                return NT_BINARY;
            }
            return NT_NOTHING;

        case QoreArithParseOp::Minus:
            if (rt == NT_NOTHING) {
                // the left value itself
                if (lt == NT_NULL) {
                    return QORE_ARITH_UNTYPED;
                }
                return qore_arith_is_int(lt) ? NT_INT : lt;
            }
            if (lt == NT_DATE || rt == NT_DATE) {
                return NT_DATE;
            }
            if (lt == NT_NUMBER || rt == NT_NUMBER) {
                return NT_NUMBER;
            }
            if (lt == NT_FLOAT || rt == NT_FLOAT) {
                return NT_FLOAT;
            }
            if (qore_arith_is_int(lt) || qore_arith_is_int(rt)) {
                return NT_INT;
            }
            if (lt == NT_HASH && (rt == NT_LIST || rt == NT_STRING)) {
                return NT_HASH;
            }
            return NT_NOTHING;

        case QoreArithParseOp::Divide:
            // QoreDivisionOperatorNode::doDivision()
            if (lt == NT_NUMBER || rt == NT_NUMBER) {
                return NT_NUMBER;
            }
            if (qore_arith_is_int(lt) && qore_arith_is_int(rt)) {
                return NT_INT;
            }
            return NT_FLOAT;

        case QoreArithParseOp::Multiply:
            if (lt == NT_DATE || rt == NT_DATE) {
                return NT_DATE;
            }
            if (lt == NT_NUMBER || rt == NT_NUMBER) {
                return NT_NUMBER;
            }
            if (lt == NT_FLOAT || rt == NT_FLOAT) {
                return NT_FLOAT;
            }
            if (qore_arith_is_int(lt) || qore_arith_is_int(rt)) {
                return NT_INT;
            }
            return NT_NOTHING;
    }
    assert(false);
    return QORE_ARITH_UNTYPED;
}

// the parse type of a runtime result type, or nullptr if it has none here
const QoreTypeInfo* qore_arith_result_type(qore_type_t t) {
    switch (t) {
        case NT_INT: return bigIntTypeInfo;
        case NT_FLOAT: return floatTypeInfo;
        case NT_NUMBER: return numberTypeInfo;
        case NT_STRING: return stringTypeInfo;
        case NT_DATE: return dateTypeInfo;
        case NT_BOOLEAN: return boolTypeInfo;
        case NT_BINARY: return binaryTypeInfo;
        case NT_LIST: return autoListTypeInfo;
        case NT_HASH: return autoHashTypeInfo;
        case NT_OBJECT: return objectTypeInfo;
        default: return nullptr;
    }
}

bool qore_arith_is_container(qore_type_t t) {
    return t == NT_LIST || t == NT_HASH || t == NT_OBJECT;
}
}

QoreArithParseResult qore_arith_parse_result_type(QoreArithParseOp op, const QoreTypeInfo* lti,
        const QoreTypeInfo* rti, const QoreTypeInfo*& result, bool& single,
        qore_arith_container_rule_t container_rule) {
    result = nullptr;
    std::vector<qore_arith_value_t> lv, rv;
    bool lk = qore_arith_value_types(lti, lv);
    bool rk = qore_arith_value_types(rti, rv);
    const std::vector<qore_arith_value_t>& lvals = lk ? lv : qore_arith_all_value_types();
    const std::vector<qore_arith_value_t>& rvals = rk ? rv : qore_arith_all_value_types();
    single = lk && rk && lv.size() == 1 && rv.size() == 1;

    // the result types with the value types that they are types of
    std::vector<std::pair<qore_type_t, const QoreTypeInfo*>> types;
    bool has_nothing = false;
    bool container = false;
    for (const qore_arith_value_t& l : lvals) {
        for (const qore_arith_value_t& r : rvals) {
            qore_type_t t = qore_arith_runtime_result(op, l.type, r.type);
            if (t == NT_NOTHING) {
                has_nothing = true;
                continue;
            }
            const QoreTypeInfo* ti = qore_arith_result_type(t);
            if (!ti) {
                return QoreArithParseResult::Untyped;
            }
            if (qore_arith_is_container(t)) {
                container = true;
                // the container that the operator gives for the members, if it is known more precisely (ex: the
                // left hash of hash<X> - string has the type of the left operand)
                if (container_rule) {
                    const QoreTypeInfo* member_ti = container_rule(l.type, l.member, r.type, r.member);
                    if (member_ti && QoreTypeInfo::isType(member_ti, t)) {
                        ti = member_ti;
                    }
                }
            }
            std::pair<qore_type_t, const QoreTypeInfo*> entry(t, ti);
            if (std::find(types.begin(), types.end(), entry) == types.end()) {
                types.push_back(entry);
            }
        }
    }
    // a result of a value type with the base type of the value type takes every value of the value type, so the other
    // result types of the value type are not needed
    std::vector<qore_type_t> base_types;
    for (const auto& e : types) {
        if (e.second == qore_arith_result_type(e.first)) {
            base_types.push_back(e.first);
        }
    }
    types.erase(std::remove_if(types.begin(), types.end(), [&base_types](const std::pair<qore_type_t,
            const QoreTypeInfo*>& e) {
        return e.second != qore_arith_result_type(e.first)
            && std::find(base_types.begin(), base_types.end(), e.first) != base_types.end();
    }), types.end());
    // the members are ordered so that a value of each result type is taken by its own member: a union takes a value
    // with its first member that accepts it, and a float accepts an int by converting it, so an int result type comes
    // before a float result type (ex: union<int, float> for *float + int, not union<float, int>, which made 2.0 of 2)
    // a constant array: nothing to destroy (qore#8424)
    static constexpr qore_type_t order[] = {
        NT_INT, NT_FLOAT, NT_NUMBER, NT_STRING, NT_DATE, NT_BOOLEAN, NT_BINARY, NT_LIST, NT_HASH, NT_OBJECT,
    };
    std::stable_sort(types.begin(), types.end(), [](const std::pair<qore_type_t, const QoreTypeInfo*>& a,
            const std::pair<qore_type_t, const QoreTypeInfo*>& b) {
        return std::find(std::begin(order), std::end(order), a.first)
            < std::find(std::begin(order), std::end(order), b.first);
    });
    type_vec_t result_types;
    result_types.reserve(types.size());
    for (const auto& e : types) {
        result_types.push_back(e.second);
    }
    result = result_types.empty() ? nothingTypeInfo : qore_get_union_type(result_types, has_nothing);
    return container ? QoreArithParseResult::Container : QoreArithParseResult::Scalar;
}

bool qore_arith_container_rule_matches(const QoreTypeInfo* rule_ti, const QoreTypeInfo* arith_ti) {
    for (qore_type_t t : {NT_LIST, NT_HASH, NT_OBJECT}) {
        if (QoreTypeInfo::isType(arith_ti, t)) {
            return QoreTypeInfo::isType(rule_ti, t);
        }
    }
    return false;
}

bool qore_arith_may_give_nothing(const QoreValue& left, const QoreTypeInfo* lti, const QoreValue& right,
        const QoreTypeInfo* rti) {
    const bool left_hidden = qore_operator_may_give_nothing(left);
    const bool right_hidden = qore_operator_may_give_nothing(right);
    return (left_hidden || right_hidden)
        && (left_hidden || QoreTypeInfo::parseReturns(lti, NT_NOTHING) != QTI_NOT_EQUAL
            || qore_parse_hash_literal_value_may_be_nothing(left))
        && (right_hidden || QoreTypeInfo::parseReturns(rti, NT_NOTHING) != QTI_NOT_EQUAL
            || qore_parse_hash_literal_value_may_be_nothing(right));
}

const QoreTypeInfo* qore_resolve_raw_construct_type(const QoreTypeInfo* ti) {
    if (!ti || QoreTypeInfo::getParameterizedClassType(ti)) {
        return ti;
    }
    const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(ti);
    if (!qc || !qc->hasTypeParameters() || !qore_class_private::get(*qc)->rawConstructionDefaultsToAuto()) {
        return ti;
    }
    type_vec_t auto_args(qc->getTypeParameterCount(), autoTypeInfo);
    return qc->getTypeInfo(auto_args, QoreTypeInfo::parseAcceptsReturns(ti, NT_NOTHING));
}
