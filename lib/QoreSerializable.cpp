/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSerializable.qpp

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

#include "qore/Qore.h"
#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/LexicalReflection.h"
#include "qore/intern/QoreSerializable.h"
#include "qore/intern/QC_Serializable.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreWeakContainer.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/QorePluginRegistry.h"
#include "qore/intern/qore_encoding_private.h"
#include <qore/QoreEnumDecl.h>
#include "qore/intern/QoreSandboxProvenance.h"

#include <string>
#include <set>
#include <cstdint>
#include <cctype>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include <memory>

// a type, class, enum or module name in serialized data is resolved as a C string, which would be cut at a NUL
// character and name another type, class, enum or module than the data does
static int qore_check_deserialized_name(const QoreString& name, const char* what, ExceptionSink* xsink) {
    return q_check_no_nul(name.c_str(), name.size(), what, "names in serialized data", "DESERIALIZATION-ERROR", xsink);
}

//! Gets the name that serialized data gives for a hashdecl
/** The type arguments of a concrete declaration of a generic hashdecl are written with their paths, as the value types
    of lists and hashes are, as their names alone can belong to other declarations when the data is read.  For the same
    reason, the path of the generic declaration starts with "::"

    @param hd the hashdecl
    @param name the name is returned here
    @param xsink SERIALIZATION-ERROR is raised here if the type of a concrete declaration could not be read back

    @return 0 for OK, -1 if an exception was raised

    @see qore_find_serialized_hashdecl()
*/
static int qore_get_serialized_hashdecl_name(const TypedHashDecl& hd, std::string& name, ExceptionSink* xsink) {
    const typed_hash_decl_private* hp = typed_hash_decl_private::get(hd);
    if (!hp->isParameterizedHashDecl()) {
        name = hd.getNamespacePath();
        return 0;
    }
    if (qore_check_serialized_type(hd.getTypeInfo(), "a hash of", xsink)) {
        return -1;
    }
    name = hp->getPath();
    return 0;
}

// the header is raw bytes, compared as bytes: a static QoreString took the default encoding of the time of its
// initialization, which depends on the order of the initialization of the translation units and is not the default
// encoding of the process when it is set with --charset or QORE_CHARSET, so the header of a stream could not match it
// (qore#6722)
static constexpr char QoreSerializationTypeString[] = "QS";
static constexpr char QoreSerializationVersionString[] = "1.2";

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::vector<std::string>> serialization_versions_storage(std::vector<std::string>{
    "1.0",
    "1.1",
    "1.2",
});
static std::vector<std::string>& serialization_versions = serialization_versions_storage.value;

typedef std::set<std::string> strset_t;

// maximum string length for error message for string matching errors
#define QORE_SERIALIZATION_STRING_ERROR_MAX_LEN 80

namespace {
constexpr bool code_is_int(qore_stream_type t) {
    return t == qore_stream_type::INT1
        || t == qore_stream_type::INT2
        || t == qore_stream_type::INT4
        || t == qore_stream_type::INT8;
}

constexpr bool code_is_string(qore_stream_type t) {
    return t == qore_stream_type::STRING
        || t == qore_stream_type::UTF8_STRING;
}
}

//! Frees the entries of a list that its caller holds and that no code can reach; the list stays valid
/** The list can hold itself, directly or through its entries
*/
static void qore_clear_unreachable_list(QoreListNode& l, ExceptionSink* xsink) {
    qore_list_private* p = qore_list_private::get(l);
    const size_t len = p->length;
    p->length = 0;
    p->obj_count = 0;
    for (size_t i = 0; i < len; ++i) {
        p->entry[i].discard(xsink);
    }
}

//! Frees the members of a hash that its caller holds and that no code can reach; the hash stays valid
/** The hash can hold itself, directly or through its members
*/
static void qore_clear_unreachable_hash(QoreHashNode& h, ExceptionSink* xsink) {
    qore_hash_private* p = qore_hash_private::get(h);
    p->freeMembersOutOfLine(xsink);
    p->obj_count = 0;
    p->sbClear();
}

QoreValue ObjectIndexMap::makeWeakReference(const QoreValue& v) {
    assert(v.getType() == NT_HASH || v.getType() == NT_LIST);
    if (!reachable) {
        // the entry is made first: nothing can fail once the weak reference exists
        uncounted_refs.push_back(nullptr);
    }
    AbstractQoreNode* rv;
    if (v.getType() == NT_HASH) {
        rv = new WeakHashReferenceNode(const_cast<QoreHashNode*>(v.get<QoreHashNode>()), false, reachable);
    } else {
        rv = new WeakListReferenceNode(const_cast<QoreListNode*>(v.get<QoreListNode>()), false, reachable);
    }
    if (!reachable) {
        uncounted_refs.back() = rv->refSelf();
    }
    return rv;
}

void ObjectIndexMap::startCounts() {
    for (AbstractQoreNode* n : uncounted_refs) {
        // no weak reference was made for the last entry if memory ran out
        if (!n) {
            continue;
        }
        if (n->getType() == NT_WEAKREF_HASH) {
            static_cast<WeakHashReferenceNode*>(n)->startCount();
        } else {
            assert(n->getType() == NT_WEAKREF_LIST);
            static_cast<WeakListReferenceNode*>(n)->startCount();
        }
        n->deref(xs);
    }
    uncounted_refs.clear();
}

ObjectIndexMap::~ObjectIndexMap() {
    // before any list or hash is emptied or released, and before the caller gets the value
    startCounts();
    if (*xs || std::uncaught_exceptions() > uncaught) {
        // Keep every indexed owner until all incomplete objects are invalidated.
        // Releasing one owner at a time could run another incomplete object's destructor.
        // This is exception cleanup and must finish even if cancellation is pending.
        for (auto& i : *this) {
            if (i.second.getType() == NT_OBJECT) {
                qore_object_private::get(*i.second.get<QoreObject>())->obliterateMembers(xs);
            }
        }
        // Lists and hashes that hold each other or themselves would keep each other when the index releases them, and
        // are emptied, if no object of the index was filled and no static variable was set.  No code can hold or read
        // one of them then: they were made by this deserialization, only it has made weak references to them, and
        // the code that can run while they are filled (the default values of hashdecl members, the methods of an
        // iterator that is converted to the list type of such a member, the deserializers of plugin values) is not
        // given any of them.  This holds for the destructors that run here as well.
        // Each is held by the index while it is emptied, and its elements are released without recursion, whatever
        // the depth (see qore_container_free_helper).
        // Later, a method can have kept a list or hash, also for another thread, which can change the reference
        // counts while they are read: the lists and hashes are only released then.
        if (!reachable) {
            for (auto& i : *this) {
                if (i.second.getType() == NT_LIST) {
                    qore_clear_unreachable_list(*i.second.get<QoreListNode>(), xs);
                } else if (i.second.getType() == NT_HASH) {
                    qore_clear_unreachable_hash(*i.second.get<QoreHashNode>(), xs);
                }
            }
        }
    }
    for (auto& i : *this) {
        i.second.discard(xs);
    }
}

//! Holds an object made for serialized data until the index of the objects takes it
/** An object that is not taken was not filled, and is released without running the destructors of its classes, as the
    objects of the index are when the data are refused (see ObjectIndexMap::~ObjectIndexMap())
*/
class UnfilledObjectHolder {
public:
    //! takes the reference of the object
    DLLLOCAL UnfilledObjectHolder(QoreObject* obj, ExceptionSink* xsink) : obj(obj), xsink(xsink) {
    }

    DLLLOCAL ~UnfilledObjectHolder() {
        if (obj) {
            qore_object_private::get(*obj)->obliterateMembers(xsink);
            obj->deref(xsink);
        }
    }

    UnfilledObjectHolder(const UnfilledObjectHolder&) = delete;
    UnfilledObjectHolder& operator=(const UnfilledObjectHolder&) = delete;

    //! the reference was taken over
    DLLLOCAL void release() {
        obj = nullptr;
    }

private:
    QoreObject* obj;
    ExceptionSink* xsink;
};

static int stream_read_string(ExceptionSink* xsink, InputStream& stream, QoreString& str, int max_size = -1) {
    assert(max_size);
    str.clear();

    unsigned char c;
    while (true) {
        int64 rc = stream.checkCount(stream.read(&c, 1, xsink), 1, xsink);
        if (*xsink) {
            return -1;
        }
        if (!rc) {
            xsink->raiseException("DESERIALIZATION-ERROR", "end of stream found while reading string value");
            return -1;
        }

        if (!c) {
            break;
        }

        if (max_size > 0 && str.size() == (size_t)max_size) {
            xsink->raiseException("DESERIALIZATION-ERROR", "string exceeded maximum size of %d while reading string value", max_size);
            return -1;
        }

        str.concat(c);
    }

    return 0;
}

static bool has_bin(const QoreString& str) {
    // see if string has binary data in it
    for (const char* p = str.c_str(), * e = p + str.size(); p < e; ++p) {
        if (*p < 32 || *p > 126) {
            return true;
        }
    }

    return false;
}

static int binary_string_deserialization_error(const char* type, const char* expected, ExceptionSink* xsink) {
    xsink->raiseException("DESERIALIZATION-ERROR", "stream data does not match expected %s string value '%s'; read " \
        "binary (non-string) data instead", type, expected);
    return -1;
}

static int check_deserialization_string(const QoreString& str, const char* expected, const char* type,
    ExceptionSink* xsink) {
    if (!(str == expected)) {
        bool bin = has_bin(str);

        if (bin) {
            return binary_string_deserialization_error(type, expected, xsink);
        } else {
            if (str.size() > QORE_SERIALIZATION_STRING_ERROR_MAX_LEN) {
                ExceptionSink xsink2;
                std::unique_ptr<QoreString> tmp(str.substr(0, QORE_SERIALIZATION_STRING_ERROR_MAX_LEN, &xsink2));
                if (xsink2) {
                    // in case of an encoding error generating the error message, return a binary error instead
                    xsink2.clear();
                    return binary_string_deserialization_error(type, expected, xsink);
                }
                xsink->raiseException("DESERIALIZATION-ERROR", "expecting %s string value '%s' from " \
                    "stream; got '%s...' (string length %ld truncated to %d characters for display) instead", type,
                    expected, tmp->c_str(), str.size(), QORE_SERIALIZATION_STRING_ERROR_MAX_LEN);
            } else {
                xsink->raiseException("DESERIALIZATION-ERROR", "expecting %s string value '%s' from " \
                    "stream; got '%s' instead", type, expected, str.c_str());
            }
        }
        return -1;
    }
    return 0;
}

static int binary_string_deserialization_error_list(const char* type, const QoreString& expected, ExceptionSink* xsink) {
    xsink->raiseException("DESERIALIZATION-ERROR", "stream data does not match expected one of %s string values %s; " \
        "read binary (non-string) data instead", type, expected.c_str());
    return -1;
}

static int check_deserialization_string(const QoreString& str, const std::vector<std::string>& versions,
    const char* type, ExceptionSink* xsink) {
    for (auto& i : versions) {
        if (str == i) {
            return 0;
        }
    }

    bool bin = has_bin(str);

    // create descriptive string for exception
    QoreString desc;
    for (auto& i : versions) {
        desc.sprintf("'%s', ", i.c_str());
    }
    desc.terminate(desc.size() - 2);

    if (bin) {
            return binary_string_deserialization_error_list(type, desc, xsink);
    } else {
        if (str.size() > QORE_SERIALIZATION_STRING_ERROR_MAX_LEN) {
            ExceptionSink xsink2;
            std::unique_ptr<QoreString> tmp(str.substr(0, QORE_SERIALIZATION_STRING_ERROR_MAX_LEN, &xsink2));
            if (xsink2) {
                // in case of an encoding error generating the error message, return a binary error instead
                xsink2.clear();
                return binary_string_deserialization_error_list(type, desc, xsink);
            }
            xsink->raiseException("DESERIALIZATION-ERROR", "expecting one of %s string values %s from "
                "stream; got '%s...' (string length %ld truncated to %d characters for display) instead", type,
                desc.c_str(), tmp->c_str(), str.size(), QORE_SERIALIZATION_STRING_ERROR_MAX_LEN);
        } else {
            xsink->raiseException("DESERIALIZATION-ERROR", "expecting one of %s string values %s from stream; got "
                "'%s' instead", type, desc.c_str(), str.c_str());
        }
    }
    return -1;
}

const qore_class_private* qore_serialization_caller_class() {
    // in the frame of a builtin function, whose own frame has no class, or of a method of a builtin class (such as
    // Serializable), the class context of the code that called it; the same for every form of the call
    const qore_class_private* class_ctx = qore_innermost_frame_is_builtin() ? runtime_get_caller_class()
        : runtime_get_class();
    return class_ctx && !class_ctx->sys && !class_ctx->isSandboxDeclared(true) ? class_ctx : nullptr;
}

bool qore_serialization_calling_code_trusted() {
    // the code that invokes the builtin, also through a call reference or a closure that other code created: not the
    // code of a restricted Program (the code of a trusted, governed, sandbox is trusted; qore#7737)
    // (each Program that takes part in the builtin call: a builtin that another builtin called in another Program,
    // through Program::callFunction() or call_function() through it, records that Program, which is not the code that
    // made the call, so the Programs of the builtins that called it and of the code that called them count as well;
    // a builtin call whose calling code is not known is not trusted, qore#7907; code that is not a builtin's caller is
    // judged below)
    if (qore_innermost_frame_is_builtin() && qore_builtin_call_has_restricted_program()) {
        return false;
    }
    const qore_class_private* class_ctx = qore_innermost_frame_is_builtin() ? runtime_get_caller_class()
        : runtime_get_class();
    if (class_ctx && !class_ctx->sys) {
        // the code of a class that trusted code declared acts for itself
        return !class_ctx->isSandboxDeclared(true);
    }
    // the code of a trusted Program outside a class acts for itself; library code acts for its caller; the code of a
    // trusted (governed) sandbox is trusted, as for the private access of reflection (qore#7737)
    const QoreProgram* pgm = getProgram();
    if (pgm && !qore_program_is_restricted(pgm) && !qore_program_is_library_module(pgm)) {
        return true;
    }
    return !qore_caller_is_restricted();
}

bool qore_serializable_receiver_function(const QoreFunction* func) {
    // by the class ID and the name, not by the identity of the function: nothing guarantees that the copies of a class
    // in other Programs (the classes that a Program declares or imports) share the builtin method functions of the
    // root namespace's class; a sandbox cannot declare a class with the ID of Serializable or add a method to it, so
    // the match cannot be spoofed, and a call that does not match keeps its frame, which counts (fails closed)
    const QoreClass* cls = func ? func->getClass() : nullptr;
    if (!cls || cls->getID() != CID_SERIALIZABLE || static_cast<const MethodFunctionBase*>(func)->isStatic()) {
        return false;
    }
    const char* name = func->getName();
    return !strcmp(name, "serialize") || !strcmp(name, "serializeToData");
}

bool QoreSerializationCaller::restricts(const qore_class_private& decl, bool internal, const QoreObject* obj) {
    // a trusted API gives all state, except the lent state below, as code restricted from a lent domain only is not
    // sandboxed and so can call the trusted APIs
    if (!unrestricted) {
#ifdef DEBUG
        assertFrame();
#endif
        if (!class_ctx_known) {
            class_ctx = qore_serialization_caller_class();
            class_ctx_known = true;
        }
        // the code of a class that trusted code declared, for the declarations that it has private access to: all of
        // its own, and the private declarations of its parent and child classes, not those of other classes of an
        // object's hierarchy (such as a sibling base class); for an object with lent state, not the code of a class
        // that code restricted from a domain that the object is lent for declared, unless the object is of that
        // class (the owner rule of its members, qore#8007)
        if (class_ctx && (decl.isClassContext(class_ctx)
            || (!internal && decl.runtimeCheckPrivateClassAccess(class_ctx)))) {
            return obj && qore_object_private::get(*obj)->lentStateDenied(*class_ctx);
        }
        // any other code: withheld if restricted code is in the chain of callers (qore#7737)
        if (chainSandboxed()) {
            return true;
        }
    }
    // and the lent state of an object (an object that trusted code lent, qore#7052, what its methods create and copies
    // of them) from code restricted from a domain that it is lent for, also by parse options only: the object's state
    // holds what the host lent it, such as its credentials (qore#7983)
    return obj && qore_object_private::get(*obj)->lent_state && lentRestricted();
}

bool QoreSerializationCaller::lentRestricted() {
    if (lent_restricted < 0) {
        lent_restricted = qore_caller_restricts_lent_domain() ? 1 : 0;
    }
    return lent_restricted;
}

void QoreSerializationCaller::decideReceiverCaller() {
    receiver_caller_trusted = receiver && !qore_receiver_caller_is_sandboxed(receiver);
}

bool QoreSerializationCaller::chainSandboxed() {
    if (chain_sandboxed < 0) {
        chain_sandboxed = qore_receiver_caller_is_restricted(receiver) ? 1 : 0;
    }
    return chain_sandboxed;
}

#ifdef DEBUG
void QoreSerializationCaller::recordFrame() {
    dbg_stack_loc = get_runtime_stack_location();
    dbg_class = runtime_get_class();
    dbg_caller_class = runtime_get_caller_class();
    dbg_pgm = getProgram();
}

void QoreSerializationCaller::assertFrame() const {
    assert(get_runtime_stack_location() == dbg_stack_loc);
    assert(runtime_get_class() == dbg_class);
    assert(runtime_get_caller_class() == dbg_caller_class);
    assert(getProgram() == dbg_pgm);
}
#endif

bool QoreSerializationCaller::withholds(const qore_class_private& decl, bool internal, const QoreObject* obj) {
    return decl.sandboxSerializationProtected() && restricts(decl, internal, obj);
}

void QoreSerializable::raiseWithheldError(const QoreClass& cls, const char* kind, const char* name, bool lent,
        ExceptionSink* xsink) {
    if (lent) {
        xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize non-public %s '%s::%s' of an object that "
            "trusted code lent: class '%s' was declared by trusted code and does not inherit 'SandboxSerializable', "
            "so its non-public state is not serialized for code restricted from a functional domain that the object "
            "is lent for (file system, network, external information); a trusted host serializes it with "
            "Program::serialize() or Program::serializeToData()", kind, cls.getName(), name, cls.getName());
        return;
    }
    xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize non-public %s '%s::%s': class '%s' was declared by "
        "trusted code and does not inherit 'SandboxSerializable', so its non-public state is not serialized for "
        "sandboxed code or for code that sandboxed code calls; a trusted host serializes it with "
        "Program::serialize() or Program::serializeToData()", kind, cls.getName(), name, cls.getName());
}

int QoreInternalSerializationContext::serializeObject(const QoreObject& obj, std::string& index_str,
        ExceptionSink* xsink) {
    imap_t::iterator i = QoreSerializable::serializeObjectToIndex(obj, *this, xsink);
    if (*xsink) {
        return -1;
    }
    index_str = i->second.index;
    return 0;
}

int QoreInternalSerializationContext::serializeStaticVars(const QoreClass& cls, ExceptionSink* xsink) {
    cset_t::iterator i = cset.lower_bound(&cls);
    if (i != cset.end() && *i == &cls) {
        return 0;
    }
    cset.insert(i, &cls);
    const qore_class_private* qc = qore_class_private::get(cls);
    ReferenceHolder<QoreHashNode> h(xsink);
    QoreClassStaticMemberIterator mi(cls);
    while (mi.next()) {
        const QoreExternalStaticMember& m = mi.getMember();
        // a non-public static variable of a class that trusted code declared that is withheld from the calling code
        // (qore#7146)
        const bool withheld = m.getAccess() != Public && caller.withholds(*qc, m.getAccess() == Internal, nullptr);
        // refused before its initializer runs, so that the calling code gets no exception of the initializer
        if (withheld && reinterpret_cast<const QoreVarInfo&>(m).isInitPending()) {
            QoreSerializable::raiseWithheldError(cls, "static var", mi.getName(), false, xsink);
            return -1;
        }
        // this can be the first access to the variable, which runs its initializer
        ValueHolder v(qore_reflection_static_member_value(m, xsink), xsink);
        if (*xsink) {
            xsink->appendLastDescription(" (while serializing static var '%s::%s')", cls.getName(), mi.getName());
            return -1;
        }
        // a withheld variable without a value is left out as any other one
        if (!v) {
            continue;
        }
        if (withheld) {
            QoreSerializable::raiseWithheldError(cls, "static var", mi.getName(), false, xsink);
            return -1;
        }
        if (!h) {
            h = new QoreHashNode(autoTypeInfo);
        }
        h->setKeyValue(mi.getName(), serializeValue(*v, xsink), xsink);
        if (*xsink) {
            return -1;
        }
    }
    if (h) {
        std::string str = cls.getNamespacePath();
        setSVars(str.c_str(), h.release(), xsink);
    }

    return 0;
}

int QoreInternalSerializationContext::serializeHash(const QoreHashNode& h, std::string& index_str,
        ExceptionSink* xsink) {
    imap_t::iterator i = QoreSerializable::serializeHashToIndex(h, *this, xsink);
    if (*xsink) {
        return -1;
    }
    index_str = i->second.index;
    return 0;
}

int QoreInternalSerializationContext::serializeList(const QoreListNode& l, std::string& index_str,
        ExceptionSink* xsink) {
    imap_t::iterator i = QoreSerializable::serializeListToIndex(l, *this, xsink);
    if (*xsink) {
        return -1;
    }
    index_str = i->second.index;
    return 0;
}

QoreValue QoreInternalSerializationContext::serializeValue(const QoreValue val, ExceptionSink* xsink) {
    return QoreSerializable::serializeValue(val, *this, xsink);
}

QoreValue QoreInternalDeserializationContext::deserializeContainer(const char* index_str, ExceptionSink* xsink) {
    return QoreSerializable::deserializeIndexedContainer(index_str, *this, xsink);
}

QoreValue QoreInternalDeserializationContext::deserializeValue(const QoreValue val, ExceptionSink* xsink) {
    return QoreSerializable::deserializeData(val, *this, xsink);
}

int QoreSerializationContext::serializeObject(const QoreObject& obj, std::string& index, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalSerializationContext*>(this)->serializeObject(obj, index, xsink);
}

int QoreSerializationContext::serializeHash(const QoreHashNode& h, std::string& index, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalSerializationContext*>(this)->serializeHash(h, index, xsink);
}

int QoreSerializationContext::serializeList(const QoreListNode& h, std::string& index, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalSerializationContext*>(this)->serializeList(h, index, xsink);
}

QoreValue QoreSerializationContext::serializeValue(const QoreValue val, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalSerializationContext*>(this)->serializeValue(val, xsink);
}

void QoreSerializationContext::addModule(const char* module) {
    reinterpret_cast<QoreInternalSerializationContext*>(this)->addModule(module);
}

int64 QoreSerializationContext::getFlags() const {
    return reinterpret_cast<const QoreInternalSerializationContext*>(this)->flags;
}

QoreValue QoreDeserializationContext::deserializeContainer(const char* index, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalDeserializationContext*>(this)->deserializeContainer(index, xsink);
}

QoreValue QoreDeserializationContext::deserializeValue(const QoreValue val, ExceptionSink* xsink) {
    return reinterpret_cast<QoreInternalDeserializationContext*>(this)->deserializeValue(val, xsink);
}

int64 QoreDeserializationContext::getFlags() const {
    return reinterpret_cast<const QoreInternalDeserializationContext*>(this)->flags;
}

// adds the index entry for a source node before its data is serialized, so that recursive references resolve to it;
// the entry reserves the node's address until the context is destroyed, even if the node is released first
template <typename T>
static imap_t::iterator serialization_add_index(QoreInternalSerializationContext& context, const QoreString& str,
        imap_t::iterator hint, const T& node) {
    assert(context.imap.find(str.c_str()) == context.imap.end());
    return context.imap.emplace_hint(hint, std::piecewise_construct, std::forward_as_tuple(str.c_str()),
        std::forward_as_tuple(std::to_string(context.imap.size()), QoreSerializationIdentity(node)));
}

static QoreHashNode* serialization_get_index(imap_t::iterator i, bool weak) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclIndexedObjectSerializationInfo, nullptr), nullptr);
    qore_hash_private* h = qore_hash_private::get(**rv);
    h->setKeyValueIntern(weak ? "_weak" : "_index", new QoreStringNode(i->second.index.c_str()));
    return rv.release();
}

//! gives the list or hash whose elements a serialization writes
/** The elements are taken when the serialization of the container starts: the container is held by reference and is
    used as it is, or a copy of it is used if a reference is not enough for that.  The output has the elements of
    the container at that time.

    @param c the container to serialize, which the caller holds with a reference of its own when it makes this call;
    set to the container whose elements are written
*/
static void qore_set_serialization_source(ReferenceHolder<QoreHashNode>& c) {
    if (qore_stable_view_needs_copy(**c)) {
        c = c->copy();
    }
}

static void qore_set_serialization_source(ReferenceHolder<QoreListNode>& c) {
    if (qore_stable_view_needs_copy(**c)) {
        c = c->copy();
    }
}

QoreValue QoreSerializable::serializeValue(const QoreValue val, QoreInternalSerializationContext& context,
        ExceptionSink* xsink) {
    // serialization recurses with the nesting of the data, which is unbounded
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    if (val.isEnum()) {
        const QoreEnumMember* member = val.getEnumMember();
        const QoreEnumDecl* ed = member->getEnumDecl();
        // Record module dependency
        const char* module_name = ed->getModuleName();
        if (module_name) {
            context.mset.insert(module_name);
        }
        // Return hash with _enum path and _member name; using member name (not value) ensures
        // unambiguous round-trip even if multiple members share the same value
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
        rv->setKeyValue("_enum", new QoreStringNode(ed->getNamespacePath()), xsink);
        rv->setKeyValue("_member", new QoreStringNode(member->getName()), xsink);
        return rv.release();
    }
    // a value for which code can run is held by a reference of its own while it is serialized
    switch (val.getType()) {
        case NT_INT:
        case NT_STRING:
        case NT_BOOLEAN:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_NOTHING:
        case NT_NULL:
        case NT_BINARY:
        case NT_DATE:
            return val.refSelf();

        case NT_PLUGIN_VALUE: {
            ValueHolder holder(val.refSelf(), xsink);
            QorePluginSerializedValueInfo plugin_value;
            if (qore_plugin_serialize_value_node(val.getInternalNode(), plugin_value, xsink)) {
                return QoreValue();
            }
            context.mset.insert(plugin_value.module_name);
            ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
            rv->setKeyValue("_plugin", new QoreStringNode(plugin_value.module_name), xsink);
            if (*xsink) {
                return QoreValue();
            }
            rv->setKeyValue("_plugin_type_id", static_cast<int64>(plugin_value.local_type_id), xsink);
            if (*xsink) {
                return QoreValue();
            }
            rv->setKeyValue("_plugin_serializer_version",
                static_cast<int64>(plugin_value.serializer_format_version), xsink);
            if (*xsink) {
                return QoreValue();
            }
            ReferenceHolder<BinaryNode> payload(new BinaryNode, xsink);
            if (!plugin_value.payload.empty()) {
                payload->append(plugin_value.payload.data(), plugin_value.payload.size());
            }
            rv->setKeyValue("_plugin_payload", payload.release(), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        case NT_OBJECT: {
            ValueHolder holder(val.refSelf(), xsink);
            ValueHolder rv(serializeObjectToData(*val.get<const QoreObject>(), false, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        // a weak reference does not keep its target alive: a reference whose target no longer exists is no value,
        // as reading it gives, and is serialized as no value
        case NT_WEAKREF: {
            ValueHolder holder(val.refSelf(), xsink);
            const QoreObject* obj = val.get<WeakReferenceNode>()->get();
            if (!obj || !obj->isValid()) {
                return QoreValue();
            }
            ValueHolder rv(serializeObjectToData(*obj, true, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        case NT_WEAKREF_HASH: {
            ValueHolder holder(val.refSelf(), xsink);
            // serialized with a reference of its own, or as a new empty hash if it was freed (qore#7198)
            ReferenceHolder<QoreHashNode> h(val.get<WeakHashReferenceNode>()->lock(), xsink);
            ValueHolder rv(serializeHashToData(**h, true, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        case NT_WEAKREF_LIST: {
            ValueHolder holder(val.refSelf(), xsink);
            // serialized with a reference of its own, or as a new empty list if it was freed (qore#7198)
            ReferenceHolder<QoreListNode> l(val.get<WeakListReferenceNode>()->lock(), xsink);
            ValueHolder rv(serializeListToData(**l, true, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        case NT_HASH: {
            ValueHolder holder(val.refSelf(), xsink);
            ValueHolder rv(serializeHashToData(*val.get<const QoreHashNode>(), false, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        case NT_LIST: {
            ValueHolder holder(val.refSelf(), xsink);
            ValueHolder rv(serializeListToData(*val.get<const QoreListNode>(), false, context, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        default:
            break;
    }

    xsink->raiseException("SERIALIZATION-ERROR", "Cannot serialize type '%s'; type is not supported for "
        "serialization", val.getTypeName());
    return QoreValue();
}

QoreHashNode* QoreSerializable::serializeToData(const QoreValue val, int64 flags, ExceptionSink* xsink) {
    QoreInternalSerializationContext context(xsink, flags);
    return serializeToDataIntern(val, context, xsink);
}

QoreHashNode* QoreSerializable::serializeToDataTrusted(const QoreValue val, int64 flags, ExceptionSink* xsink) {
    QoreInternalSerializationContext context(xsink, flags, true);
    // the owner rule of the non-public members of objects with the provenance of a sandbox (qore#7033) is lifted only
    // for calling code whose own Program no sandbox with tenant isolation governs, such as trusted code that serves a
    // tenant; not for a governed tenant, which may use the trusted forms (or for a call reference that it invokes,
    // whose calling Program is its own); decided once, at the start, from the Program of the calling code that the
    // trust check resolves; fails closed (qore#7146)
    {
        QoreProgram* calling_pgm = qore_builtin_caller_program();
        if (!calling_pgm) {
            calling_pgm = getProgram();
        }
        context.caller.setOwnerRuleLifted(calling_pgm && !qore_program_tenant_isolated_state(calling_pgm));
    }
    return serializeToDataIntern(val, context, xsink);
}

QoreHashNode* QoreSerializable::serializeReceiverToData(const QoreObject& self, int64 flags, ExceptionSink* xsink) {
    QoreInternalSerializationContext context(xsink, flags);
    context.caller.setReceiver(&self);
    // the exemption of the receiver's provenance frame is decided once, at the start of the call; the code that the
    // call runs afterwards (the serialization hooks of the object's classes, the methods of an output stream that the
    // call writes to) sees the frame unmarked for the rest of the call, so that it counts for that code, as for the
    // static form (qore#7146)
    context.caller.chainSandboxed();
    context.caller.lentRestricted();
    context.caller.decideReceiverCaller();
    qore_clear_serializing_receiver_frame(&self);
    return serializeToDataIntern(&self, context, xsink);
}

void QoreSerializable::serializeTrusted(const QoreValue val, OutputStream& stream, int64 flags,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(serializeToDataTrusted(val, flags, xsink), xsink);
    if (*xsink) {
        return;
    }
    serializeToStream(**h, stream, xsink);
}

QoreHashNode* QoreSerializable::serializeToDataIntern(const QoreValue val, QoreInternalSerializationContext& context,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclSerializationInfo, xsink), xsink);

    ValueHolder data(serializeValue(val, context, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (!context.mset.empty()) {
        ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);
        for (auto& i : context.mset) {
            l->push(new QoreStringNode(i), xsink);
        }
        rv->setKeyValue("_modules", l.release(), xsink);
    }

    if (context.index) {
        rv->setKeyValue("_index", context.index.release(), xsink);
    }

    if (context.svars) {
        rv->setKeyValue("_sdata", context.svars.release(), xsink);
    }

    rv->setKeyValue("_data", data.release(), xsink);

    return rv.release();
}

imap_t::iterator QoreSerializable::serializeObjectToIndex(const QoreObject& obj,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    // with QSF_DATA_ONLY, an object is rejected before any code of its class runs and before it is indexed
    // (qore#7973); every path to an object (values, weak references, serialization contexts) comes here first
    if (context.flags & QSF_DATA_ONLY) [[unlikely]] {
        xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize an object of class '%s' with "
            "QSF_DATA_ONLY: the flag serializes only data and rejects objects", obj.getClassName());
        return context.imap.end();
    }

    // see if object is in index
    QoreString str;
    qore_get_ptr_hash(str, &obj);

    imap_t::iterator i = context.imap.lower_bound(str.c_str());

    return i != context.imap.end() && i->first == str.c_str()
        ? i
        : serializeObjectToIndexIntern(obj, context, str, i, xsink);
}

QoreValue QoreSerializable::serializeObjectToData(const QoreObject& obj, bool weak,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    imap_t::iterator i = serializeObjectToIndex(obj, context, xsink);
    return *xsink ? QoreValue() : serialization_get_index(i, weak);
}

imap_t::iterator QoreSerializable::serializeObjectToIndexIntern(const QoreObject& self,
        QoreInternalSerializationContext& context, const QoreString& str, imap_t::iterator hint,
        ExceptionSink* xsink) {
    // code that is restricted or acts for restricted code cannot serialize a shared object (qore#7673, qore#7737);
    // checked before the object is added to the index, so that a refused object aborts the serialization
    {
        const qore_object_private* opriv = qore_object_private::get(self);
        if (opriv->isShared()) [[unlikely]] {
            if (opriv->checkSharedSerialize(xsink, context.caller.chainSandboxed())) {
                return context.imap.end();
            }
        }
    }

    const QoreClass& cls = *self.getClass();

    if (context.flags & QSF_INCLUDE_STATIC_CLASS_VARS) {
        QoreClassHierarchyIterator i(*self.getClass());
        while (i.next()) {
            if (context.serializeStaticVars(i.get(), xsink)) {
                return context.imap.end();
            }
        }
        imap_t::iterator i0 = context.imap.find(str.c_str());
        if (i0 != context.imap.end()) {
            return i0;
        }
    }

    // the non-public members only for code that may read them as a whole: trusted code, or sandboxed code whose sandbox
    // created the object (qore#7033); a trusted API gives all state to calling code that the owner rules do not apply
    // to, as its output is never given to sandboxed code (Program::serialize(), Serializable::serializeTrusted(),
    // qore#7146); the code that called a builtin method that serializes its receiver is judged without the receiver's
    // provenance frame, as the caller of the static form is (qore#7146)
    bool non_public = context.caller.ownerRuleLifted() || context.caller.receiverCallerTrusted()
        || qore_object_private::get(self)->callerReadsNonPublicMembers();

    // first write object to index
    imap_t::iterator i = serialization_add_index(context, str, hint, self);
    const std::string& index_str = i->second.index;

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclObjectSerializationInfo, xsink), xsink);
    h->setKeyValue("_class", new QoreStringNode(cls.getNamespacePath()), xsink);
    const QoreTypeInfo* object_type_info = self.getInstantiatedTypeInfo();
    if (object_type_info) {
        if (qore_check_serialized_type(object_type_info, "an object of", xsink)) {
            return context.imap.end();
        }
        h->setKeyValue("_object_type", new QoreStringNode(QoreTypeInfo::getPath(object_type_info)), xsink);
    }

    ReferenceHolder<QoreHashNode> class_data(xsink);

    QoreClassHierarchyIterator ci(cls);
    while (ci.next()) {
        // do not process virtual classes
        if (ci.isVirtual()) {
            continue;
        }

        const QoreClass& current_cls = ci.get();

        // insert module if necessary
        {
            const char* module_name = current_cls.getModuleName();
            if (module_name) {
                context.mset.insert(module_name);
            }
        }

        // check if the class inherits Serializable and throw an exception if not
        {
            bool priv = false;
            if (!current_cls.getClass(*QC_SERIALIZABLE, priv)) {
                SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("Cannot serialize class '%s' as it does "
                    "not inherit 'Serializable' and therefore is not eligible for serialization",
                    current_cls.getName()));
                if (!current_cls.isSystem()) {
                    desc->sprintf("; to correct this error, declare Serializable as a parent class of '%s'",
                        current_cls.getName());
                }
                if (&cls != &current_cls) {
                    desc->sprintf(" (while serializing an object of class '%s')", cls.getName());
                }
                xsink->raiseException("SERIALIZATION-ERROR", desc.release());
                return context.imap.end();
            }
        }

        // serialize class members for each member of the hierarchy separately
        ReferenceHolder<QoreHashNode> class_members(xsink);

        if (current_cls.isSystem()) {
            q_serializer_t serializer = current_cls.getSerializer();
            if (!serializer) {
                SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("Cannot serialize class '%s' as it is a "
                    "builtin class with no serializer", current_cls.getName()));
                if (&cls != &current_cls) {
                    desc->sprintf(" (while serializing an object of class '%s')", cls.getName());
                }
                xsink->raiseException("SERIALIZATION-ERROR", desc.release());
                return context.imap.end();
            }
            RuntimeConfig& rc = rc_get_current_ref();

            // get class private data for serialization call
            ReferenceHolder<AbstractPrivateData> private_data(self.getReferencedPrivateData(current_cls.getID(),
                xsink), xsink);
            if (*xsink) {
                return context.imap.end();
            }

            class_members = serializer(self, **private_data, reinterpret_cast<QoreSerializationContext&>(context),
                rc, xsink);
            if (*xsink) {
                return context.imap.end();
            }
        } else {
            const qore_class_private* current_priv = qore_class_private::get(current_cls);
            // the non-public declarations of a class that trusted code declared that are withheld from the calling
            // code: a member with a value raises an exception (qore#7146)
            bool protect = current_priv->sandboxSerializationProtected();

            // see if the local class has a serializeMembers() method defined; the method of a protected class is not
            // called for code that does not get all of its state, as its output cannot be filtered (qore#7146), nor
            // for code that may not read the non-public members of the object as a whole (qore#7033): the automatic
            // members are serialized then, with the rule of each
            const QoreMethod* serializeMembers = !non_public
                || (protect && context.caller.restricts(*current_priv, true, &self))
                ? nullptr : current_cls.findLocalMethod("serializeMembers");

            // iterate all nornal members in the class
            QoreClassMemberIterator mi(ci.get());
            while (mi.next()) {
                const QoreExternalNormalMember& m = mi.getMember();
                // skip members marked as transient
                if (m.isTransient()) {
                    continue;
                }
                const char* mname = mi.getName();

                ValueHolder val(self.getReferencedMemberNoMethod(mname, &current_cls, xsink), xsink);
                if (*xsink) {
                    return context.imap.end();
                }

                // skip members with no value
                if (!val) {
                    continue;
                }

                // a non-public member that is withheld from the calling code (qore#7146)
                if (protect && m.getAccess() != Public
                    && context.caller.restricts(*current_priv, m.getAccess() == Internal, &self)) {
                    raiseWithheldError(current_cls, "member", mname, !context.caller.chainSandboxed(), xsink);
                    return context.imap.end();
                }
                // a non-public member of an object whose non-public members the calling code may not read as a
                // whole: the code is sandboxed and its sandbox did not create the object (qore#7033)
                if (!non_public && m.getAccess() != Public) {
                    xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize non-public member '%s::%s' of an "
                        "object of class '%s' that the sandbox of the calling code did not create",
                        current_cls.getName(), mname, cls.getName());
                    return context.imap.end();
                }

                ValueHolder new_val(serializeValue(*val, context, xsink), xsink);
                if (*xsink) {
                    xsink->appendLastDescription(" (while serializing object member '%s::%s')", current_cls.getName(),
                        mname);
                    return context.imap.end();
                }

                if (!class_members) {
                    class_members = new QoreHashNode(autoTypeInfo);
                }
                class_members->setKeyValue(mname, new_val.release(), xsink);
            }

            if (serializeMembers) {
                ReferenceHolder<QoreListNode> call_args(xsink);
                if (class_members) {
                    call_args = new QoreListNode(autoTypeInfo);
                    call_args->push(class_members.release(), xsink);
                }

                ValueHolder val(xsink);
                {
                    ObjectSubstitutionHelper osh(const_cast<QoreObject*>(&self), qore_class_private::get(current_cls));
                    val = const_cast<QoreObject&>(self).evalMethod(*serializeMembers, *call_args, xsink);
                }
                if (*xsink) {
                    return context.imap.end();
                }
                if (val) {
                    if (val->getType() != NT_HASH) {
                        xsink->raiseException("SERIALIZATION-ERROR", "%s::serializeMembers() returned type '%s'; "
                            "expecting 'hash' or 'nothing'",
                            current_cls.getName(), val->getFullTypeName());
                        return context.imap.end();
                    }
                    // serialize data returned
                    ReferenceHolder<QoreHashNode> serialized_member_data(new QoreHashNode(autoTypeInfo), xsink);
                    ReferenceHolder<QoreHashNode> source(val->get<QoreHashNode>()->hashRefSelf(), xsink);
                    qore_set_serialization_source(source);
                    ConstHashIterator mhi(*source);
                    while (mhi.next()) {
                        ValueHolder new_val(serializeValue(mhi.get(), context, xsink), xsink);
                        if (*xsink) {
                            xsink->appendLastDescription(" (while serializing hash key '%s')", mhi.getKey());
                            return context.imap.end();
                        }
                        serialized_member_data->setKeyValue(mhi.getKey(), new_val.release(), xsink);
                    }
                    class_members = serialized_member_data.release();
                } else {
                    class_members = nullptr;
                }
            }
        }

        if (class_members) {
            if (!class_data) {
                class_data = new QoreHashNode(autoHashTypeInfo);
            }
            std::string class_path = current_cls.getNamespacePath();
            class_data->setKeyValue(class_path.c_str(), class_members.release(), xsink);
        }
    }

    if (class_data) {
        h->setKeyValue("_class_data", class_data.release(), xsink);
    }

    context.setIndex(index_str.c_str(), h.release(), xsink);

    return i;
}

imap_t::iterator QoreSerializable::serializeHashToIndex(const QoreHashNode& h,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    // see if object is in index
    QoreString str;
    qore_get_ptr_hash(str, &h);

    imap_t::iterator i = context.imap.lower_bound(str.c_str());

    return i != context.imap.end() && i->first == str.c_str()
        ? i
        : serializeHashToIndexIntern(h, context, str, i, xsink);
}

QoreValue QoreSerializable::serializeHashToData(const QoreHashNode& h, bool weak,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    imap_t::iterator i = serializeHashToIndex(h, context, xsink);
    return *xsink ? QoreValue() : serialization_get_index(i, weak);
}

imap_t::iterator QoreSerializable::serializeHashToIndexIntern(const QoreHashNode& h,
        QoreInternalSerializationContext& context, const QoreString& str,
        imap_t::iterator hint, ExceptionSink* xsink) {
    // first write to imap
    imap_t::iterator i = serialization_add_index(context, str, hint, h);
    const std::string& index_str = i->second.index;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclHashSerializationInfo, xsink), xsink);

    const TypedHashDecl* thd = h.getHashDecl();
    if (thd) {
        // a runtime hashdecl (qore#2152) is in no namespace: its name resolves to nothing, or worse to another
        // hashdecl of the same name, on the deserializing side
        if (thd->isRuntime()) {
            xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize a hash of the hashdecl '%s', which was "
                "created at runtime and has no name that a deserializer can resolve", thd->getName());
            return context.imap.end();
        }
        const char* module_name = thd->getModuleName();
        //printd(5, "hashdecl '%s' mod: '%s'\n", thd->getNamespacePath().c_str(), module_name);
        if (module_name) {
            context.mset.insert(module_name);
        }
        std::string name;
        if (qore_get_serialized_hashdecl_name(*thd, name, xsink)) {
            return context.imap.end();
        }
        rv->setKeyValue("_hash", new QoreStringNode(name), xsink);
    } else {
        // issue #3318: write complex type to stream, if any
        const QoreTypeInfo* vti = h.getValueTypeInfo();
        //printd(5, "QoreSerializable::serializeHashToData() vti: '%s'\n", QoreTypeInfo::getName(vti));
        // Persist namespace-qualified types: short class names can resolve to a different
        // module when several schema providers are loaded in the same program.
        if (qore_check_serialized_type(vti, "a hash with values of", xsink)) {
            return context.imap.end();
        }
        rv->setKeyValue("_hash", new QoreStringNodeMaker("^%s", QoreTypeInfo::getPath(vti)), xsink);
    }

    // serialize hash members
    ReferenceHolder<QoreHashNode> hash_members(xsink);

    ReferenceHolder<QoreHashNode> source(h.hashRefSelf(), xsink);
    qore_set_serialization_source(source);
    ConstHashIterator hi(*source);
    while (hi.next()) {
        ValueHolder new_val(serializeValue(hi.get(), context, xsink), xsink);
        if (*xsink) {
            xsink->appendLastDescription(" (while serializing hash key '%s')", hi.getKey());
            return context.imap.end();
        }

        if (!hash_members) {
            hash_members = new QoreHashNode(autoTypeInfo);
        }
        // always set the hash key even if it has no value
        hash_members->setKeyValue(hi.getKey(), new_val.release(), xsink);
    }

    if (hash_members) {
        rv->setKeyValue("_members", hash_members.release(), xsink);
    }

    context.setIndex(index_str.c_str(), rv.release(), xsink);

    return i;
}

imap_t::iterator QoreSerializable::serializeListToIndex(const QoreListNode& l,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    // see if object is in index
    QoreString str;
    qore_get_ptr_hash(str, &l);

    imap_t::iterator i = context.imap.lower_bound(str.c_str());

    return i != context.imap.end() && i->first == str.c_str()
        ? i
        : serializeListToIndexIntern(l, context, str, i, xsink);
}

QoreValue QoreSerializable::serializeListToData(const QoreListNode& l, bool weak,
        QoreInternalSerializationContext& context, ExceptionSink* xsink) {
    imap_t::iterator i = serializeListToIndex(l, context, xsink);
    return *xsink ? QoreValue() : serialization_get_index(i, weak);
}

imap_t::iterator QoreSerializable::serializeListToIndexIntern(const QoreListNode& l,
        QoreInternalSerializationContext& context, const QoreString& str,
        imap_t::iterator hint, ExceptionSink* xsink) {
    // first write to imap
    imap_t::iterator i = serialization_add_index(context, str, hint, l);
    const std::string& index_str = i->second.index;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclListSerializationInfo, xsink), xsink);

    // issue #3318: write complex type to stream, if any
    const QoreTypeInfo* vti = l.getValueTypeInfo();
    //printd(5, "QoreSerializable::serializeHashToData() vti: '%s'\n", QoreTypeInfo::getName(vti));
    if (qore_check_serialized_type(vti, "a list with elements of", xsink)) {
        return context.imap.end();
    }
    rv->setKeyValue("_list", new QoreStringNode(QoreTypeInfo::getPath(vti)), xsink);

    ReferenceHolder<QoreListNode> serialized_list(xsink);

    ReferenceHolder<QoreListNode> source(l.listRefSelf(), xsink);
    qore_set_serialization_source(source);
    ConstListIterator li(*source);
    while (li.next()) {
        ValueHolder new_val(serializeValue(li.getValue(), context, xsink), xsink);
        if (*xsink) {
            xsink->appendLastDescription(" (while serializing list element %lu)", li.index() + 1);
            return context.imap.end();
        }

        if (!serialized_list) {
            serialized_list = new QoreListNode(autoTypeInfo);
        }

        serialized_list->push(new_val.release(), xsink);
    }

    if (serialized_list) {
        rv->setKeyValue("_elements", serialized_list.release(), xsink);
    }

    context.setIndex(index_str.c_str(), rv.release(), xsink);

    return i;
}

//! Returns the type of a list or hash with the value type read from serialized data
/** The text of the value type can be within the limits of types when the type of the container is not: such a container
    keeps its value type

    @return nullptr if the container has no value type, or if the type could not be made, with an exception raised
*/
static const QoreTypeInfo* qore_get_deserialized_container_type(const QoreTypeInfo* vti, bool hash,
        ExceptionSink* xsink) {
    if (vti == anyTypeInfo) {
        return nullptr;
    }
    const QoreTypeInfo* rv = hash ? qore_get_complex_hash_type(vti) : qore_get_complex_list_type(vti);
    if (QoreTypeInfo::isRefused(rv)) {
        qore_raise_type_limit_error(xsink, "deserialize", hash ? "hash" : "list", rv);
        return nullptr;
    }
    return rv;
}

//! Sets the declared type of an indexed list before its elements are deserialized
/** An indexed container can be referenced before it is filled.  An assignment of an untyped container to a typed
    member, or its insertion in a typed container, converts the value, which copies it; filling the original
    container afterwards cannot reach the copy, so the reference is silently lost.  Giving the container its
    declared type when it is created means that such an assignment keeps the container itself.

    @param l the indexed list
    @param oh the serialized list description
    @param xsink Qore-language exception information

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_set_indexed_list_type(QoreListNode& l, const QoreHashNode& oh, ExceptionSink* xsink) {
    QoreValue v = oh.getKeyValue("_list");
    if (v.getType() != NT_STRING) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_list' key has invalid type '%s'; expecting 'string'",
            v.getTypeName());
        return -1;
    }
    QoreStringValueHelper type(v);
    if (qore_check_deserialized_name(**type, "list type name", xsink)) {
        return -1;
    }
    const char* value_type = type->c_str();
    const QoreTypeInfo* vti = qore_get_type_from_string_intern(value_type);
    if (!vti) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'list has value type '%s' which cannot be matched to a "
            "known type%s", qore_get_type_text_shown(value_type).c_str(),
            qore_get_type_text_reason(value_type).c_str());
        return -1;
    }
    // Qore 2.2 allowed typed lists (e.g. list<int>) to hold elements without a value (NOTHING) via sparse indexing
    // or delete.  If the serialized elements contain NOTHING and vti rejects it (excluding object types handled by
    // qore_deserialized_no_value()), widen to list<*T> here before any indexed container references this list, so
    // enclosing typed hashes, hashdecls, or class members see list<*T> and refuse it naming the member/key (qore#10043)
    if (QoreTypeInfo::hasType(vti) && !QoreTypeInfo::parseAcceptsReturns(vti, NT_NOTHING)
            && !QoreTypeInfo::parseAcceptsReturns(vti, NT_OBJECT)) {
        const QoreValue elements = oh.getKeyValue("_elements");
        if (elements.getType() == NT_LIST) {
            ConstListIterator li(*elements.get<const QoreListNode>());
            while (li.next()) {
                if (li.getValue().isNothing()) {
                    ValueHolder probe(xsink);
                    ExceptionSink tsink;
                    QoreTypeInfo::acceptAssignment(vti, "<list element>", *probe, &tsink);
                    if (tsink) {
                        tsink.clear();
                        vti = get_or_nothing_type(vti);
                    }
                    break;
                }
            }
        }
    }
    qore_list_private::get(l)->complexTypeInfo = qore_get_deserialized_container_type(vti, false, xsink);
    return *xsink ? -1 : 0;
}

//! Returns true if the text is one name followed by one list of type arguments in angle brackets, which ends it
/** Other text could be read as a type as well, but does not name a single declaration
*/
static bool qore_is_concrete_hashdecl_name(const char* name) {
    const char* p = name;
    while (qore_isalnum(*p) || *p == '_' || *p == ':') {
        ++p;
    }
    if (p == name || *p != '<') {
        return false;
    }
    size_t depth = 0;
    for (; *p; ++p) {
        if (*p == '<') {
            ++depth;
        } else if (*p == '>' && !--depth) {
            return !p[1];
        }
    }
    return false;
}

//! Returns the hashdecl for a name in serialized data
/** The namespaces hold only the generic declaration of a generic hashdecl; a concrete declaration, such as
    \c "::Qore::KeyValueInfo<int>", is found by the generic declaration and the type arguments in the name

    @param name the name in the data
    @param source what gives the name, for the exception
    @param xsink Qore-language exception information

    @return the hashdecl, or nullptr with an exception raised if the current Program has none with the name

    @see qore_get_serialized_hashdecl_name()
*/
static const TypedHashDecl* qore_find_serialized_hashdecl(const char* name, const char* source,
        ExceptionSink* xsink) {
    const TypedHashDecl* hd = nullptr;
    // why the name cannot be read as a type, if it has type arguments
    std::string reason;
    if (!strchr(name, '<')) {
        const QoreNamespace* pns = nullptr;
        hd = getProgram()->findHashDecl(name, pns);
    } else if (qore_is_concrete_hashdecl_name(name)) {
        std::string type_name("hash<");
        type_name += name;
        type_name += '>';
        const QoreTypeInfo* ti = qore_get_type_from_string_intern(type_name.c_str());
        if (!ti) {
            reason = qore_get_type_text_reason(type_name.c_str());
        } else if (QoreTypeInfo::isRefused(ti)) {
            qore_raise_type_limit_error(xsink, "deserialize", "hash", ti);
            return nullptr;
        } else {
            hd = QoreTypeInfo::getUniqueReturnHashDecl(ti);
            if (hd && !typed_hash_decl_private::get(*hd)->isParameterizedHashDecl()) {
                hd = nullptr;
            }
        }
    }
    if (!hd) {
        xsink->raiseException("DESERIALIZATION-ERROR", "%s that a '%s' typed hash should be deserialized, but no such "
            "typed hash (hashdecl) could be found in the current Program object%s", source,
            qore_get_type_text_shown(name).c_str(), reason.c_str());
    }
    return hd;
}

//! Sets the declared type of an indexed hash before its members are deserialized
/** @see qore_set_indexed_list_type() for why the type cannot wait for the contents

    @param h the indexed hash
    @param oh the serialized hash description
    @param xsink Qore-language exception information

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_set_indexed_hash_type(QoreHashNode& h, const QoreHashNode& oh, ExceptionSink* xsink) {
    QoreValue v = oh.getKeyValue("_hash");
    if (v.getType() != NT_STRING) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_hash' key has invalid type '%s'; expecting 'string'",
            v.getTypeName());
        return -1;
    }
    QoreStringValueHelper type(v);
    if (qore_check_deserialized_name(**type, "hash type name", xsink)) {
        return -1;
    }
    const char* type_str = type->c_str();
    if (type_str[0] == '^') {
        // v1.0 data uses '^hash^' for a hash without a value type
        if (!strcmp(type_str, "^hash^")) {
            return 0;
        }
        const char* value_type = type_str + 1;
        const QoreTypeInfo* vti = qore_get_type_from_string_intern(value_type);
        if (!vti) {
            xsink->raiseException("DESERIALIZATION-ERROR", "'hash has value type '%s' which cannot be matched to a "
                "known type%s", qore_get_type_text_shown(value_type).c_str(),
                qore_get_type_text_reason(value_type).c_str());
            return -1;
        }
        qore_hash_private::get(h)->complexTypeInfo = qore_get_deserialized_container_type(vti, true, xsink);
        return *xsink ? -1 : 0;
    }
    const TypedHashDecl* hd = qore_find_serialized_hashdecl(type_str, "'_hash' key indicates", xsink);
    if (!hd) {
        return -1;
    }
    // the members are set when the hash is deserialized in place
    assert(!typed_hash_decl_private::get(*hd)->isUnfinished());
    qore_hash_private::get(h)->setHashDecl(hd);
    return 0;
}

//! Gives the hash or list of the serialized data to iterate while code of the program can run
/** Such code (deserializeMembers() methods, member initializers, destructors) can change the data that the program gave
    in place through a weak reference, whatever its reference count is, so a copy is iterated then, whose elements are
    referenced.  The data read from a stream cannot be reached, and is not copied (qore#9759)
*/
template <typename T>
class DeserializeDataHelper {
public:
    //! Creates the object
    /** @param data the data to iterate
        @param context the deserialization context
        @param xsink for exceptions raised when the copy is released
        @param values_only if true, no code runs for an element itself, only for what an element contains: the data is
        then copied only if an element can contain something for which code runs
    */
    DLLLOCAL DeserializeDataHelper(const T* data, const QoreInternalDeserializationContext& context,
            ExceptionSink* xsink, bool values_only = false)
            : copy(context.program_data && (!values_only || hasContainer(data)) ? data->copy() : nullptr, xsink),
            data(copy ? *copy : data) {
    }

    DLLLOCAL const T* operator*() const {
        return data;
    }

private:
    ReferenceHolder<T> copy;
    const T* data;

    //! Returns true if code of the program can run when the element is deserialized
    DLLLOCAL static bool isContainer(const QoreValue& v) {
        switch (v.getType()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_DATE:
            case NT_STRING:
            case NT_BINARY:
                return false;
            case NT_HASH: {
                // a reference to an entry of the index is only looked up
                const QoreHashNode* h = v.get<const QoreHashNode>();
                return h->size() != 1 || h->getKeyValue("_index").getType() != NT_STRING;
            }
        }
        return true;
    }

    DLLLOCAL static bool hasContainer(const QoreHashNode* h) {
        ConstHashIterator i(h);
        while (i.next()) {
            if (isContainer(i.get())) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL static bool hasContainer(const QoreListNode* l) {
        ConstListIterator i(l);
        while (i.next()) {
            if (isContainer(i.getValue())) {
                return true;
            }
        }
        return false;
    }
};

//! Replaces the entries of a copy of the index of the serialized data by copies of them
/** @param index the copy of the index, which only the deserialization has
    @param xsink for exceptions

    @return 0 = OK, -1 = an entry is not a hash; an exception was raised
*/
static int qore_copy_index_entries(QoreHashNode& index, ExceptionSink* xsink) {
    HashIterator i(index);
    while (i.next()) {
        QoreCheckedValueHolder holder(xsink);
        const QoreHashNode* entry = holder.resolve<const QoreHashNode>(i.get(), "DESERIALIZATION-ERROR",
            "the entry '%s' of '_index'", i.getKey());
        if (!entry) {
            return -1;
        }
        // the copy has the type of the entry
        ReferenceHolder<QoreHashNode> copy(entry->copy(), xsink);
        hash_assignment_priv ha(*qore_hash_private::get(index), i.getKey(), true);
        ValueHolder old(ha.swap(copy.release()), xsink);
    }
    return 0;
}

QoreValue QoreSerializable::deserialize(ExceptionSink* xsink, const QoreHashNode& h, int64 flags, bool program_data) {
    QoreInternalDeserializationContext context(xsink, flags);
    context.program_data = program_data;
    // read in the frame of the builtin, before any other code runs
    context.calling_pgm = qore_builtin_caller_program();
    context.current_pgm = getProgram();
    return deserializeIntern(xsink, h, context);
}

QoreValue QoreSerializable::deserializeForProgram(ExceptionSink* xsink, QoreProgram* pgm, const QoreHashNode& h,
        int64 flags, bool program_data) {
    // the data is deserialized for the trusted calling code in the context of the target Program; the names of the
    // data are checked against the classes of the calling code's Programs: the Program of the calling code's class (a
    // library module's, for the code of its class) and the Programs of the thread's stack (the application's that
    // library code runs for)
    std::vector<QoreProgram*> caller_pgms;
    {
        const qore_class_private* caller_cls = qore_innermost_frame_is_builtin() ? runtime_get_caller_class()
            : runtime_get_class();
        if (caller_cls && !caller_cls->sys && caller_cls->cls->getProgram()) {
            caller_pgms.push_back(caller_cls->cls->getProgram());
        }
        qore_thread_program_stack(caller_pgms);
        caller_pgms.erase(std::remove(caller_pgms.begin(), caller_pgms.end(), pgm), caller_pgms.end());
    }
    // the restrictions of the calling code decide which classes are allowed, not those of the target Program: the
    // calling code is read before the target Program is entered.  If it is not known, only the current Program is
    // asked, such as the Program of a call that is made through a Program object
    const QoreProgram* current_pgm = getProgram();
    const QoreProgram* calling_pgm = qore_builtin_caller_program();
    if (!calling_pgm) {
        calling_pgm = current_pgm;
    }
    ProgramThreadCountContextHelper tch(xsink, pgm, true);
    if (*xsink) {
        return QoreValue();
    }
    QoreInternalDeserializationContext context(xsink, flags, std::move(caller_pgms));
    context.program_data = program_data;
    context.calling_pgm = calling_pgm;
    context.current_pgm = current_pgm;
    return deserializeIntern(xsink, h, context);
}

QoreValue QoreSerializable::deserializeForProgram(ExceptionSink* xsink, QoreProgram* pgm, InputStream& stream,
        int64 flags) {
    ReferenceHolder<QoreHashNode> h(deserializeToData(xsink, stream, flags), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return deserializeForProgram(xsink, pgm, **h, flags, false);
}

int QoreSerializable::checkProgramDeserializeClass(QoreInternalDeserializationContext& context, const char* cname,
        ExceptionSink* xsink) {
    bool found = false;
    for (QoreProgram* caller_pgm : context.caller_pgms) {
        if (!caller_pgm) {
            continue;
        }
        const QoreClass* ccls = caller_pgm->findClass(cname, xsink);
        if (*xsink) {
            return -1;
        }
        if (!ccls) {
            continue;
        }
        // a class that trusted code declared with non-public members or static variables
        const qore_class_private* cc = qore_class_private::get(*ccls);
        if (!cc->isSandboxDeclared(false) && cc->hasNonPublicState()) {
            found = true;
            break;
        }
    }
    if (!found) {
        return 0;
    }
    xsink->raiseException("DESERIALIZATION-ERROR", "class '%s' of the data names a class declared by sandboxed code in "
        "the target Program, but a class with non-public state declared by trusted code in the Program of the calling "
        "code; the data cannot be deserialized in the target Program", cname);
    return -1;
}

int QoreSerializable::checkDeserializationRefused(QoreInternalDeserializationContext& context, const QoreClass& cls,
        const QoreObject* obj, ExceptionSink* xsink) {
    QoreClassHierarchyIterator ci(cls);
    while (ci.next()) {
        if (ci.isVirtual()) {
            continue;
        }
        const qore_class_private* qc = qore_class_private::get(ci.get());
        if (qc->sys || !qc->sandboxSerializationProtected()) {
            continue;
        }
        QoreClassMemberIterator mi(ci.get());
        while (mi.next()) {
            const QoreExternalNormalMember& m = mi.getMember();
            if (m.getAccess() == Public || m.isTransient()) {
                continue;
            }
            if (context.caller.restricts(*qc, m.getAccess() == Internal, obj)) {
                if (!context.caller.chainSandboxed()) {
                    // an object that trusted code lends, created in a method of a lent object (qore#7983)
                    xsink->raiseException("DESERIALIZATION-ERROR", "code restricted from a functional domain that a "
                        "lent object is lent for cannot deserialize an object of class '%s' that trusted code lends: "
                        "class '%s' was declared by trusted code, does not inherit 'SandboxSerializable' and has "
                        "non-public members", cls.getName(), ci.get().getName());
                    return -1;
                }
                xsink->raiseException("DESERIALIZATION-ERROR", "sandboxed code cannot deserialize an object of "
                    "class '%s': class '%s' was declared by trusted code, does not inherit 'SandboxSerializable' and "
                    "has non-public members", cls.getName(), ci.get().getName());
                return -1;
            }
        }
    }
    return 0;
}

//! Returns true if the member that is set for a name in the data of a class of an object is declared transient
/** @param cls the class whose data have the name; its own member or the one that it inherits decides
    @param obj_cls the class of the object: decides if \a cls has no member with the name or cannot access it, as the
    member is then found there when it is set; a member that can be used only in the class that declares it is not found
    from another class
    @param name the name in the data
    @param rest_only if true, the members that \a cls declares, or inherits and can access, do not count: only those of
    the other classes of the object

    A member that a class inherits does not have the flag, which is read from the class that declares the member
*/
static bool qore_is_transient_member(const qore_class_private& cls, const qore_class_private& obj_cls,
        const char* name, bool rest_only) {
    const QoreMemberInfo* mi = cls.members.find(name);
    if (!mi || mi->access == Inaccessible) {
        const QoreMemberInfo* obj_mi = obj_cls.members.find(name);
        if (obj_mi && obj_mi->access <= Private) {
            mi = obj_mi;
        } else if (rest_only) {
            return false;
        }
    } else if (rest_only) {
        return false;
    }
    if (mi && !mi->local()) {
        const qore_class_private* decl = mi->getClass();
        mi = decl ? decl->members.find(name) : nullptr;
    }
    return mi && mi->getTransient();
}

int qore_class_private::initTransientMembers(QoreObject& o, ExceptionSink* xsink) const {
    assert(xsink);
    const auto [first, last] = members.localRange();
    bool has_transient_init = false;
    bool has_code_init = false;
    for (auto it = first; it != last; ++it) {
        const QoreMemberInfo& info = *it->second;
        if (info.local() && info.getTransient() && !info.exp.isNothing()) {
            has_transient_init = true;
            if (info.initIsCode()) {
                has_code_init = true;
                break;
            }
        }
    }
    if (!has_transient_init) {
        return 0;
    }

#ifdef QORE_MANAGE_STACK
    if (check_stack(xsink)) {
        return -1;
    }
#endif

    // set the object and declaring-class context so member references, self, and closures in
    // transient member initializers bind to the deserialized object (qore#8794)
    QoreClassSourceProgramInfo spgm_info;
    CodeContextHelperBase cch("deserialize", &o, this, xsink, false, spgm_info);
    SelfInstantiatorHelper sih(&selfid, &o, xsink);
    // MEMORY-ALLOCATION-ERROR if self cannot be instantiated (qore#8470)
    if (!sih) {
        return -1;
    }

    QoreHideCallSiteHelper hide_call_site(has_code_init);
    QoreDeclaringProgramHelper src_pgm_helper;
    if (has_code_init) {
        if (spgm_info.pgm) {
            if (spgm_info.referenced) {
                spgm_info.pgm->ref();
                if (src_pgm_helper.enterReferenced(spgm_info.pgm, xsink)) {
                    return -1;
                }
            }
        } else if (enterSourceProgramForInit(src_pgm_helper, xsink)) {
            return -1;
        }
    }
    // the initializers are the code of the class: they run in its Program, as at construction (see
    // initMembersInDeclaringPrograms()), also when the code of another Program deserializes the object
    QoreMemberInitProgramHolder init_pgm;
    if (has_code_init && enterProgramForMemberInit(init_pgm, xsink)) {
        return -1;
    }

    // mirror MemberInitParseOptionsHelper from initMember() in lib/QoreClass.cpp so transient
    // initializers run under the declaring code's parse options without changing the constructor path
    struct TransientMemberInitParseOptionsHelper {
        bool swapped = false;
        const AbstractStatement* old_stmt = nullptr;
        const QoreProgramLocation* old_loc = nullptr;
        QoreParseOptions old_po;
        RuntimeConfig* rc = nullptr;
        QoreParseOptions old_rc_po;

        TransientMemberInitParseOptionsHelper(const QoreMemberInfo& info) {
            if (!info.has_decl_po) {
                return;
            }
            RuntimeConfig& trc = rc_get_tls_ref();
            if (runtime_get_parse_options() == info.decl_pwo.parse_options
                    && trc.getParseOptions() == info.decl_pwo.parse_options) {
                return;
            }
            swap_runtime_parse_options(info.decl_pwo.parse_options, old_stmt, old_loc, old_po);
            rc = &trc;
            old_rc_po = rc->getParseOptions();
            rc->setParseOptions(info.decl_pwo.parse_options);
            swapped = true;
        }

        ~TransientMemberInitParseOptionsHelper() {
            if (!swapped) {
                return;
            }
            rc->setParseOptions(old_rc_po);
            update_runtime_statement_location(old_stmt, old_loc, old_po);
        }
    };

    qore_object_private* opriv = qore_object_private::get(o);
    const QoreTypeInfo* obj_type = opriv->instantiated_type
        ? opriv->instantiated_type.get()
        : opriv->theclass->getTypeInfo();

    for (auto it = first; it != last; ++it) {
        const QoreMemberInfo& info = *it->second;
        if (!info.local() || !info.getTransient() || info.exp.isNothing()) {
            continue;
        }
        if (qore_check_cancel(xsink, "object deserialization")) {
            return -1;
        }
        QoreProgramLocationHelper l(info.loc);
        TransientMemberInitParseOptionsHelper init_po(info);
        ++q_user_code_runs;
        QoreScopedEvalHolder val(info.exp, true, xsink);
        if (*xsink) {
            return -1;
        }
        const QoreTypeInfo* member_type = qore_substitute_type_params_if_needed_inline(info.getInitializerTypeInfo(),
            obj_type);
        if (QoreTypeInfo::hasType(member_type) || QoreTypeInfo::mayRequireFilter(member_type, *val)) {
            val.ensureReferencedValue();
            QoreTypeInfo::acceptInputMember(member_type, it->first, *val, xsink);
            if (*xsink) {
                return -1;
            }
        }
        // Assign unconditionally when an initializer expression is present, even if it evaluates to
        // NOTHING, so a NOTHING-returning initializer intentionally overwrites any crafted payload
        // value (unlike the old `if (!val) continue;` check).
        if (o.setMemberValue(it->first, cls, val.takeReferencedValue(), xsink)) {
            return -1;
        }
    }

    return 0;
}

//! Returns the domains that the parse options \a po deny for each public constructor of \a cls or of a base class, or 0
/** A class is refused if each of its public constructors is in a denied domain, and also if one of its base classes is
    refused so, whatever its own constructors declare: they call a constructor of each base class.  A private
    constructor is not one that the calling code can use, so it does not count, also not one of a base class that a
    subclass can call; it does not refuse the class either, as no constructor is called for the data: a class is not
    refused for having only private constructors.

    The domain of the class itself is checked before (see qore_check_deserialized_class()); it includes those of the
    base classes, but not the domains that are declared on constructors
*/
static int64 qore_get_denied_constructor_domains(const QoreClass& cls, const QoreParseOptions& po) {
    std::vector<const QoreClass*> todo{&cls};
    std::set<const QoreClass*> done;
    while (!todo.empty()) {
        const QoreClass* qc = todo.back();
        todo.pop_back();
        if (!done.insert(qc).second) {
            continue;
        }
        if (const BCList* scl = qore_class_private::get(*qc)->scl) {
            for (const BCNode* n : *scl) {
                if (n->sclass) {
                    todo.push_back(n->sclass);
                }
            }
        }
        const QoreMethod* m = qc->getConstructor();
        if (!m) {
            continue;
        }
        int64 denied = 0;
        for (const AbstractQoreFunctionVariant* v : qore_method_private::get(*m)->getFunction()->getVariantList()) {
            if (METHVB_const(v)->getAccess() != Public) {
                continue;
            }
            const int64 vdenied = qore_parse_options_denied_domains(po, v->getFunctionality());
            if (!vdenied) {
                denied = 0;
                break;
            }
            denied |= vdenied;
        }
        if (denied) {
            return denied;
        }
    }
    return 0;
}

//! Checks that parse options allow a public constructor of a class and of each of its base classes
/** @return 0 for OK, -1 if CREATE-OBJECT-ERROR was raised
*/
static int qore_check_deserialized_constructors(const QoreClass& cls, const QoreParseOptions& po,
        ExceptionSink* xsink) {
    if (int64 denied = qore_get_denied_constructor_domains(cls, po)) {
        xsink->raiseException("CREATE-OBJECT-ERROR", "current Program sandboxing restrictions do not allow access to "
            "the constructors of the '%s' class; functional domain: %s", cls.getName(),
            qore_describe_source_domains(denied).c_str());
        return -1;
    }
    return 0;
}

//! Checks that the parse options of a Program allow a class and its constructors
/** @return 0 for OK, -1 if CREATE-OBJECT-ERROR was raised
*/
static int qore_check_deserialized_class_for_program(const QoreClass& cls, const QoreProgram& pgm,
        ExceptionSink* xsink) {
    if (cls.runtimeCheckDomain(pgm, xsink)) {
        return -1;
    }
    return qore_check_deserialized_constructors(cls, pgm.getParseOptions(), xsink);
}

//! Checks that the calling code is allowed the class of an object in serialized data
/** The domain of the class is asked first, then those of the constructors: the class, and a public constructor of it
    and of each of its base classes, must be in no functional domain that the parse options of the Program of the
    calling code deny.  The class must not be abstract.  Only the code that made the call counts: trusted code, also the
    code of a module, that deserializes data for a restricted caller gets the classes that its own Program allows.  This
    is where the rule differs from create_object(), which adds the restrictions of a restricted caller to those of
    module code.

    A call through a call reference runs in the Program of the code that made the reference, which is asked as well.
    Each Program is asked for itself, as some domains must be allowed explicitly.

    If the calling code is not known, the rule of create_object() for code of the current Program is applied, with the
    effective parse options, which can have the restrictions of a caller.

    @param cls the class of an object in the data
    @param context the deserialization context with the Programs to ask
    @param pgm the current Program
    @param xsink CREATE-OBJECT-ERROR or ABSTRACT-CLASS-ERROR is raised here

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_check_deserialized_class(const QoreClass& cls, const QoreInternalDeserializationContext& context,
        const QoreProgram* pgm, ExceptionSink* xsink) {
    if (context.calling_pgm) {
        if (qore_check_deserialized_class_for_program(cls, *context.calling_pgm, xsink)
            || (context.current_pgm && context.current_pgm != context.calling_pgm
                && qore_check_deserialized_class_for_program(cls, *context.current_pgm, xsink))) {
            return -1;
        }
    } else {
        if (qore_class_private::runtimeCheckInstantiateClassByName(cls, pgm, xsink)) {
            return -1;
        }
        // the same options as those that runtimeCheckInstantiateClassByName() checks the domain of the class with
        if (pgm && (qore_check_deserialized_constructors(cls,
                pgm->getParseOptions() & ~get_module_own_access_parse_options(), xsink)
            || qore_check_deserialized_constructors(cls, qore_relieve_running_module_code_declared_domains(
                runtime_get_parse_options(), qore_get_thread_data(), pgm), xsink))) {
            return -1;
        }
    }
    return cls.runtimeCheckInstantiateClass(xsink);
}

QoreValue QoreSerializable::deserializeIntern(ExceptionSink* xsink, const QoreHashNode& h,
        QoreInternalDeserializationContext& context) {
    assert(hashdeclSerializationInfo->equal(h.getHashDecl()));
    if (qore_check_cancel(xsink, "object deserialization")) {
        return QoreValue();
    }
    int64 flags = context.flags;

    QoreProgram* pgm = getProgram();

    // load any required modules
    QoreValue val = h.getKeyValue("_modules");
    if (val) {
        if (val.getType() != NT_LIST) {
            xsink->raiseException("DESERIALIZATION-ERROR", "invalid '_modules' type; expecting 'list', got '%s'",
                val.getFullTypeName());
            return QoreValue();
        }

        // loading a module runs its code
        DeserializeDataHelper<QoreListNode> modules(val.get<const QoreListNode>(), context, xsink);
        ConstListIterator li(*modules);
        while (li.next()) {
            val = li.getValue();
            if (val.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "invalid type '%s' of an element of '_modules'; "
                    "expecting 'string'", val.getFullTypeName());
                return QoreValue();
            }
            QoreStringValueHelper str(val);
            if (qore_check_deserialized_name(**str, "module name", xsink)) {
                return QoreValue();
            }
            QorePluginAOTModuleInfo plugin_info;
            if (!qore_plugin_get_aot_module_info(str->c_str(), plugin_info, nullptr)) {
                continue;
            }
            QMM.runTimeLoadModule(*xsink, *xsink, str->c_str(), pgm);
            if (*xsink) {
                return QoreValue();
            }
        }
    }

    val = h.getKeyValue("_index");
    if (val) {
        if (val.getType() != NT_HASH) {
            xsink->raiseException("DESERIALIZATION-ERROR", "invalid '_index' type; expecting 'hash', got '%s'",
                val.getFullTypeName());
            return QoreValue();
        }
        DeserializeDataHelper<QoreHashNode> index(val.get<const QoreHashNode>(), context, xsink);
        // the entries are read in more than one pass over the index: they are copied with it, so that every pass
        // reads the same values
        if (context.program_data && qore_copy_index_entries(const_cast<QoreHashNode&>(**index), xsink)) {
            return QoreValue();
        }
        // an entry can be a weak reference to its hash
        QoreCheckedValueHolder oh_holder(xsink);
        // first check the classes of all the objects, before any object is created: data with an object that is refused
        // create none.  The class of each object is kept for the pass that creates them, in the order of the index
        std::vector<const QoreClass*> object_classes;
        ConstHashIterator ci(*index);
        while (ci.next()) {
            const char* key = ci.getKey();
            const QoreHashNode* oh = oh_holder.resolve<const QoreHashNode>(ci.get(), "DESERIALIZATION-ERROR",
                "the entry '%s' of '_index'", key);
            if (!oh) {
                return QoreValue();
            }
            if (!hashdeclObjectSerializationInfo->equal(oh->getHashDecl())) {
                continue;
            }
            QoreValue v = oh->getKeyValue("_class");
            // the key can be missing in data that was changed
            if (v.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_class' key of the entry '%s' of '_index' has "
                    "invalid type '%s'; expecting 'string'", key, v.getTypeName());
                return QoreValue();
            }
            QoreStringValueHelper cname_str(v);
            if (qore_check_deserialized_name(**cname_str, "class name", xsink)) {
                return QoreValue();
            }
            const char* cname = cname_str->c_str();
            const QoreClass* cls = pgm->findClass(cname, xsink);
            if (!cls) {
                if (!*xsink) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "Cannot find class '%s' required for "
                        "deserialization", cname);
                }
                return QoreValue();
            }
            // an object of a class of a Program that answers for the host in a lent Program call, made from a
            // class name in the data, cannot carry the record of the call: its methods would run outside of it,
            // as with create_object() (qore#8690)
            if (qore_lent_call_check_object_by_name(*cls, xsink)) {
                return QoreValue();
            }
            // the value of an enum member cannot run user code (qore#9207): a user class has deserialization hooks
            // and a destructor
            if (!cls->isSystem() && qore_enum_member_eval_refuses_user_code(xsink, "the deserialization of an "
                    "object of a user class")) {
                return QoreValue();
            }
            // code that does not get the state of a class cannot create an object of a class whose hierarchy has
            // non-public state that the class declares, without the object's constructor (qore#7146)
            if (qore_class_private::get(*cls)->sandboxDeserializationRefused()
                && checkDeserializationRefused(context, *cls, nullptr, xsink)) {
                return QoreValue();
            }
            // for Program::deserialize(): a name that names a class of the caller with protected state must not
            // name a class of sandboxed code in the target Program, which would get that state (qore#7146)
            if (context.checksCallerClasses() && qore_class_private::get(*cls)->isSandboxDeclared(true)
                && checkProgramDeserializeClass(context, cname, xsink)) {
                return QoreValue();
            }
            // the class must be in no functional domain that the calling code is denied, and not abstract
            if (qore_check_deserialized_class(*cls, context, pgm, xsink)) {
                return QoreValue();
            }
            object_classes.push_back(cls);
        }

        // then create the objects and their indices
        size_t object_index = 0;
        ConstHashIterator hi(*index);
        while (hi.next()) {
            const char* key = hi.getKey();
            const QoreHashNode* oh = oh_holder.resolve<const QoreHashNode>(hi.get(), "DESERIALIZATION-ERROR",
                "the entry '%s' of '_index'", key);
            if (!oh) {
                return QoreValue();
            }
            if (hashdeclObjectSerializationInfo->equal(oh->getHashDecl())) {
                assert(object_index < object_classes.size());
                const QoreClass* cls = object_classes[object_index++];
                QoreStringValueHelper cname_str(oh->getKeyValue("_class"));
                const char* cname = cname_str->c_str();
                // Rule 3 (qore#9788): check cheap thread-over flag before walking class hierarchy
                if (qore_sandbox_seen() && qore_sandbox_has_over_on_thread()
                        && qore_class_private::get(*cls)->hasGovernedHierarchyDestructor()
                        && qore_class_private::get(*cls)->checkPostExpiryConstruction(xsink, "deserialization")) {
                    return QoreValue();
                }
                // the object has the Program of its class, as a constructed or copied object does; the deserializing
                // Program only for a class without one
                QoreProgram* obj_pgm = cls->getProgram();
                QoreObject* obj = new QoreObject(cls, obj_pgm ? obj_pgm : pgm);
                // held until the map of the objects takes it: a refusal or a std::bad_alloc before then releases it
                // (qore#8468)
                UnfilledObjectHolder obj_holder(obj, xsink);
                // an object with lent state, as a method of a lent object creates it, is refused as well to code
                // restricted from a domain that it is lent for (qore#7983)
                if (qore_class_private::get(*cls)->sandboxDeserializationRefused()
                    && qore_object_private::get(*obj)->lent_state
                    && checkDeserializationRefused(context, *cls, obj, xsink)) {
                    return QoreValue();
                }
                QoreValue v = oh->getKeyValue("_object_type");
                if (v) {
                    if (v.getType() != NT_STRING) {
                        xsink->raiseException("DESERIALIZATION-ERROR", "'_object_type' key for class '%s' has "
                            "invalid type '%s'; expecting 'string'", cname, v.getTypeName());
                        return QoreValue();
                    }
                    QoreStringValueHelper type_str(v);
                    if (qore_check_deserialized_name(**type_str, "object type name", xsink)) {
                        return QoreValue();
                    }
                    const QoreTypeInfo* object_type = qore_get_type_from_string_intern(type_str->c_str());
                    const QoreParameterizedClassTypeInfo* pcti = QoreTypeInfo::getParameterizedClassType(object_type);
                    if (!pcti || QoreTypeInfo::parseAcceptsReturns(object_type, NT_NOTHING)
                            || pcti->getBaseClass() != cls) {
                        xsink->raiseException("DESERIALIZATION-ERROR", "'_object_type' key has value '%s', which "
                            "is not a concrete parameterized object type for serialized class '%s'%s",
                            qore_get_type_text_shown(type_str->c_str()).c_str(), cname,
                            object_type ? "" : qore_get_type_text_reason(type_str->c_str()).c_str());
                        return QoreValue();
                    }
                    obj->setInstantiatedTypeInfo(object_type);
                }
                assert(context.oimap.find(key) == context.oimap.end());
                context.oimap.insert(oimap_t::value_type(key, obj));
                obj_holder.release();
            } else if (hashdeclHashSerializationInfo->equal(oh->getHashDecl())) {
                ReferenceHolder<QoreHashNode> holder(new QoreHashNode(autoTypeInfo), xsink);
                if (qore_set_indexed_hash_type(**holder, *oh, xsink)) {
                    return QoreValue();
                }
                // a weak reference in the data can designate it: it is pinned before any container holds it, so that
                // its holders count it as needing a scan from the start (qore#7318)
                qore_weak_target_pin(QoreValue(*holder));
                assert(context.oimap.find(key) == context.oimap.end());
                context.oimap.insert(oimap_t::value_type(key, holder.release()));
            } else if (hashdeclListSerializationInfo->equal(oh->getHashDecl())) {
                ReferenceHolder<QoreListNode> holder(new QoreListNode(autoTypeInfo), xsink);
                if (qore_set_indexed_list_type(**holder, *oh, xsink)) {
                    return QoreValue();
                }
                // a weak reference in the data can designate it: it is pinned before any container holds it, so that
                // its holders count it as needing a scan from the start (qore#7318)
                qore_weak_target_pin(QoreValue(*holder));
                assert(context.oimap.find(key) == context.oimap.end());
                context.oimap.insert(oimap_t::value_type(key, holder.release()));
            } else {
                if (!*xsink) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "Invalid data in container index in serialized "
                        "data");
                }
                return QoreValue();
            }
        }

        // fill the indexed containers before any object is deserialized; object member assignments and user
        // deserializeMembers() code must see complete containers, and a container that refers to another must
        // find it with its contents
        while (hi.next()) {
            const char* key = hi.getKey();
            const QoreHashNode* oh = oh_holder.resolve<const QoreHashNode>(hi.get(), "DESERIALIZATION-ERROR",
                "the entry '%s' of '_index'", key);
            if (!oh) {
                return QoreValue();
            }

            if (hashdeclHashSerializationInfo->equal(oh->getHashDecl())) {
                QoreValue v = oh->getKeyValue("_hash");
                if (v.getType() != NT_STRING) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "'_hash' key has invalid type '%s'; expecting "
                        "'string'", v.getTypeName());
                    return QoreValue();
                }

                QoreHashNode* val = context.oimap.find(key)->second.get<QoreHashNode>();
                // deserialize in place
                QoreStringNodeValueHelper type(v);
                ValueHolder result(deserializeHashData(**type, *oh, context, xsink, val), xsink);
                if (*xsink) {
                    return QoreValue();
                }
            } else if (hashdeclListSerializationInfo->equal(oh->getHashDecl())) {
                QoreValue v = oh->getKeyValue("_list");
                QoreListNode* val = context.oimap.find(key)->second.get<QoreListNode>();
                // deserialize in place
                ValueHolder result(deserializeListData(v, *oh, context, xsink, val), xsink);
                if (*xsink) {
                    return QoreValue();
                }
            }
            if (qore_check_cancel(xsink, "container deserialization")) {
                return QoreValue();
            }
        }

        // deserialize the objects
        while (hi.next()) {
            const char* key = hi.getKey();
            const QoreHashNode* oh = oh_holder.resolve<const QoreHashNode>(hi.get(), "DESERIALIZATION-ERROR",
                "the entry '%s' of '_index'", key);
            if (!oh) {
                return QoreValue();
            }

            if (!hashdeclObjectSerializationInfo->equal(oh->getHashDecl())) {
                // the containers were deserialized above
                continue;
            }
            QoreObject* obj = context.oimap.find(key)->second.get<QoreObject>();
            context.oimap.setReachable();

            const QoreClass& cls = *obj->getClass();

            // deserialize each class in the hierarchy separately
            QoreValue v = oh->getKeyValue("_class_data");
            QoreCheckedValueHolder mh_holder(xsink);
            const QoreHashNode* mh = mh_holder.resolveOrNothing<const QoreHashNode>(v, "DESERIALIZATION-ERROR",
                "'_class_data' of the entry '%s' of '_index'", key);
            if (*xsink) {
                return QoreValue();
            }
            // each class of the hierarchy reads its data from the same copy
            ReferenceHolder<QoreHashNode> mh_copy(mh && context.program_data ? mh->copy() : nullptr, xsink);
            if (mh_copy) {
                mh = *mh_copy;
            }
            // make sure we use all the keys in the hash
            size_t found = 0;

            // Pre-check that every non-virtual builtin class in the hierarchy has a deserializer before
            // running any user deserializeMembers() hook or parent deserializer
            {
                QoreClassHierarchyIterator pre(cls);
                while (pre.next()) {
                    if (pre.isVirtual()) {
                        continue;
                    }
                    const QoreClass& mcls = pre.get();
                    bool priv = false;
                    if (mcls.isSystem() && mcls.getClass(*QC_SERIALIZABLE, priv) && !mcls.getDeserializer()) {
                        SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("Cannot deserialize class '%s' "
                            "as it is a builtin class with no deserializer", mcls.getName()));
                        if (&cls != &mcls) {
                            desc->sprintf(" (while deserializing an object of class '%s')", cls.getName());
                        }
                        xsink->raiseException("DESERIALIZATION-ERROR", desc.release());
                        return QoreValue();
                    }
                }
            }

            // ensure that the serialization hash includes all classes necessary for the parsent class
            QoreClassHierarchyIterator chi(cls);

            while (chi.next()) {
                // do not process virtual classes
                if (chi.isVirtual()) {
                    continue;
                }

                const QoreClass& mcls = chi.get();

                //printd(5, "iterating %p '%s' GOT CHILD %p '%s'\n", cls, cls->getName(), mcls,
                //    mcls.getNamespacePath().c_str());

                // check if the class inherits Serializable and throw an exception if not
                {
                    bool priv = false;
                    if (!mcls.getClass(*QC_SERIALIZABLE, priv)) {
                        xsink->raiseException("DESERIALIZATION-ERROR", "cannot deserialize class '%s' as it does not "
                            "inherit 'Serializable' and therefore is not eligible for deserialization'",
                            mcls.getName());
                        return QoreValue();
                    }
                }

                std::string class_path = mcls.getNamespacePath();

                QoreCheckedValueHolder cmh_holder(xsink);
                const QoreHashNode* cmh = nullptr;

                QoreValue cv{};
                if (mh) {
                    bool exists;
                    cv = mh->getKeyValueExistence(class_path.c_str(), exists);
                    if (exists) {
                        ++found;
                        cmh = cmh_holder.resolveOrNothing<const QoreHashNode>(cv, "DESERIALIZATION-ERROR",
                            "serialized data for class '%s'", mcls.getName());
                        if (*xsink) {
                            return QoreValue();
                        }
                    }
                }

                if (mcls.isSystem()) {
                    q_deserializer_t deserializer = mcls.getDeserializer();
                    if (!deserializer) {
                        SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("Cannot deserialize class '%s' "
                            "as it is a builtin class with no deserializer", mcls.getName()));
                        if (&cls != &mcls) {
                            desc->sprintf(" (while deserializing an object of class '%s')", cls.getName());
                        }
                        xsink->raiseException("DESERIALIZATION-ERROR", desc.release());
                        return QoreValue();
                    }
                    RuntimeConfig& rc = rc_get_current_ref();

                    deserializer(*obj, cmh, reinterpret_cast<QoreDeserializationContext&>(context), rc, xsink);
                    if (*xsink || qore_check_cancel(xsink, "object deserialization")) {
                        return QoreValue();
                    }
                } else {
                    const qore_class_private* mcls_priv = qore_class_private::get(mcls);
                    // see if the local class has a deserializeMembers() method defined
                    const QoreMethod* deserializeMembers = mcls.findLocalMethod("deserializeMembers");
                    // the method of a class that trusted code declared is not called for code that does not get its
                    // state, as it can set any state from the data (qore#7146)
                    if (deserializeMembers && context.caller.withholds(*mcls_priv, true, obj)) {
                        xsink->raiseException("DESERIALIZATION-ERROR", "%s cannot deserialize an object of class "
                            "'%s': class '%s' was declared by trusted code, does not inherit 'SandboxSerializable' and "
                            "has a deserializeMembers() method", context.caller.chainSandboxed() ? "sandboxed code"
                            : "code restricted from a functional domain that a lent object is lent for",
                            cls.getName(), mcls.getName());
                        return QoreValue();
                    }

                    // build deserialized meember hash for deserializeMembers() method if it exists
                    ReferenceHolder<QoreHashNode> dmh(deserializeMembers ? new QoreHashNode(autoTypeInfo) : nullptr,
                        xsink);
                    // the names in the data are those of the class's own serializeMembers() method, not of members
                    const bool own_names = deserializeMembers && mcls.findLocalMethod("serializeMembers");

                    if (cmh) {
                        // deserialize members
                        DeserializeDataHelper<QoreHashNode> cmh_data(cmh, context, xsink);
                        ConstHashIterator cmhi(*cmh_data);
                        while (cmhi.next()) {
                            // no member that a class declared by trusted code declares non-public, transient or not
                            // (qore#7146)
                            bool internal = false;
                            const qore_class_private* decl = mcls_priv->sandboxSerialProtectedDecl(cmhi.getKey(),
                                internal);
                            if (decl && context.caller.restricts(*decl, internal, obj)) {
                                xsink->raiseException("DESERIALIZATION-ERROR", "%s cannot set non-public member '%s' "
                                    "of class '%s' by deserialization: it was declared by trusted code that does not "
                                    "inherit 'SandboxSerializable'", context.caller.chainSandboxed() ? "sandboxed code"
                                    : "code restricted from a functional domain that a lent object is lent for",
                                    cmhi.getKey(), mcls.getName());
                                return QoreValue();
                            }
                            // the class gives a transient member its value, not the data; a deserializeMembers()
                            // method decides on the transient members that its class has, but gets no value for one of
                            // another class of the object, such as a derived class, which it does not know
                            if (!own_names && qore_is_transient_member(*mcls_priv, *qore_class_private::get(cls),
                                    cmhi.getKey(), deserializeMembers)) {
                                continue;
                            }
                            ValueHolder vh(deserializeData(cmhi.get(), context, xsink), xsink);
                            if (*xsink) {
                                return QoreValue();
                            }

                            if (!deserializeMembers) {
                                obj->setMemberValue(cmhi.getKey(), &mcls, vh.release(), xsink);
                                if (*xsink) {
                                    xsink->appendLastDescription(" (while deserializing member '%s' of class '%s')",
                                        cmhi.getKey(), mcls.getName());
                                    return QoreValue();
                                }
                            } else {
                                dmh->setKeyValue(cmhi.getKey(), vh.release(), xsink);
                                if (*xsink) {
                                    return QoreValue();
                                }
                            }
                        }
                    }

                    if (deserializeMembers) {
                        ReferenceHolder<QoreListNode> call_args(new QoreListNode(autoTypeInfo), xsink);
                        call_args->push(dmh.release(), xsink);
                        ObjectSubstitutionHelper osh(obj, qore_class_private::get(mcls));
                        ValueHolder val(obj->evalMethod(*deserializeMembers, *call_args, xsink), xsink);
                        if (*xsink || qore_check_cancel(xsink, "object deserialization")) {
                            return QoreValue();
                        }
                    } else {
                        // initialize transient members in object and declaring-class context (qore#8794)
                        if (mcls.hasTransientMember() && mcls_priv->initTransientMembers(*obj, xsink)) {
                            return QoreValue();
                        }
                    }
                }
            }

            // get hierarchy size in terms of serialized data
            size_t hsize = mh ? mh->size() : 0;
            // throw an exception if we did not use all the keys in the serialization hash
            if (found < hsize) {
                // get list of "extra" classes in serialization hash
                strset_t strset;

                // first get a set of all classes in the serialization hash
                ConstHashIterator chi2(mh);
                while (chi2.next()) {
                    strset.insert(chi2.getKey());
                }

                // remove all matching classes in the hierarchy
                QoreClassHierarchyIterator chi3(cls);
                while (chi3.next()) {
                    strset_t::iterator i = strset.find(chi3.get().getNamespacePath());
                    if (i != strset.end()) {
                        strset.erase(i);
                    }
                }

                // create the error string
                SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("Incompatible class hierarchy; %d "
                    "class%s in serialization data, but %d used for deserialization; unmatched classes: ",
                    static_cast<int>(hsize), hsize == 1 ? "" : "es", static_cast<int>(found)));

                for (auto& i : strset) {
                    desc->sprintf("'%s', ", i.c_str());
                }

                desc->terminate(desc->size() - 2);

                xsink->raiseException("DESERIALIZATION-ERROR", desc.release());
                return QoreValue();
            }
            // the rules for member writes that a deserializeMembers() method set are in force from here on (qore#9701)
            if (qore_object_private::get(*obj)->activateMemberRules(xsink)) {
                return QoreValue();
            }
        }
    }

    if (flags & QDF_STATIC_CLASS_VARS) {
        val = h.getKeyValue("_sdata");
        if (val) {
            if (val.getType() != NT_HASH) {
                xsink->raiseException("DESERIALIZATION-ERROR", "invalid '_sdata' type; expecting 'hash', got '%s'",
                    val.getFullTypeName());
                return QoreValue();
            }
            const QoreHashNode* svars = val.get<const QoreHashNode>();
            // a static variable of a class can be read by any thread
            context.oimap.setReachable();
            if (deserializeStaticClassVars(xsink, *svars, context)) {
                return QoreValue();
            }
        }
    }

    return deserializeData(h.getKeyValue("_data"), context, xsink);
}

int QoreSerializable::deserializeStaticClassVars(ExceptionSink* xsink, const QoreHashNode& svars,
        QoreInternalDeserializationContext& context) {
    DeserializeDataHelper<QoreHashNode> svars_data(&svars, context, xsink);
    ConstHashIterator i(*svars_data);
    QoreProgram* pgm = getProgram();
    while (i.next()) {
        const char* cname = i.getKey();
        const QoreClass* cls = pgm->findClass(cname, xsink);
        if (*xsink) {
            return -1;
        }
        if (!cls) {
            xsink->raiseException("DESERIALIZATION-ERROR", "Cannot find class '%s' to set static class vars; failed "
                "to deserialize data", cname);
            return -1;
        }
        // for Program::deserialize(): as for the classes of objects (qore#7146)
        if (context.checksCallerClasses() && qore_class_private::get(*cls)->isSandboxDeclared(true)
            && checkProgramDeserializeClass(context, cname, xsink)) {
            return -1;
        }
        QoreValue v = i.get();
        if (v.getType() != NT_HASH) {
            xsink->raiseException("DESERIALIZATION-ERROR", "Class '%s' static var value expected with type 'hash'; "
                "got type '%s' instead", cname, v.getFullTypeName());
            return -1;
        }
        DeserializeDataHelper<QoreHashNode> mh(v.get<const QoreHashNode>(), context, xsink);
        ConstHashIterator ci(*mh);
        while (ci.next()) {
            const QoreExternalStaticMember* m = cls->findLocalStaticMember(ci.getKey());
            if (!m) {
                xsink->raiseException("DESERIALIZATION-ERROR", "Class '%s' has no static var '%s'", cname,
                    ci.getKey());
                return -1;
            }
            // sandboxed code cannot set the non-public static variables of a class that trusted code declared
            // (qore#7146)
            if (m->getAccess() != Public
                && context.caller.withholds(*qore_class_private::get(*cls), m->getAccess() == Internal, nullptr)) {
                xsink->raiseException("DESERIALIZATION-ERROR", "sandboxed code cannot set non-public static var "
                    "'%s::%s': the class was declared by trusted code and does not inherit 'SandboxSerializable'",
                    cname, ci.getKey());
                return -1;
            }
            ValueHolder v(deserializeData(ci.get(), context, xsink), xsink);
            if (*xsink) {
                return -1;
            }
            // QDF_MERGE_STATIC_CLASS_VARS includes the QDF_STATIC_CLASS_VARS bit, so all its bits must be set
            if ((context.flags & QDF_MERGE_STATIC_CLASS_VARS) == QDF_MERGE_STATIC_CLASS_VARS
                && v->getType() == NT_HASH) {
                ValueHolder vh(qore_reflection_static_member_value(*m, xsink), xsink);
                if (*xsink) {
                    xsink->appendLastDescription(" (while merging static var '%s::%s')", cname, ci.getKey());
                    return -1;
                }
                if (vh->getType() == NT_HASH) {
                    ReferenceHolder<QoreHashNode> h(vh->get<const QoreHashNode>()->realCopy(), xsink);
                    h->merge(v->get<const QoreHashNode>(), xsink);
                    if (*xsink) {
                        return -1;
                    }
                    // the merged hash replaces the deserialized value; its reference passes to "v"
                    v = h.release();
                }
            }
            if (m->setValue(*v, xsink)) {
                xsink->appendLastDescription(" (while setting static var '%s::%s')", cname, ci.getKey());
                return -1;
            }
        }
    }
    return 0;
}

QoreValue QoreSerializable::deserializeIndexedContainer(const char* key, QoreInternalDeserializationContext& context,
        ExceptionSink* xsink) {
    oimap_t::const_iterator i = context.oimap.find(key);
    if (i == context.oimap.end()) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_index' value '%s' is invalid; no such index exists", key);
        return QoreValue();
    }

    return i->second.refSelf();
}

QoreValue QoreSerializable::deserializeIndexedWeakReference(const char* key,
        QoreInternalDeserializationContext& context, ExceptionSink* xsink) {
    oimap_t::const_iterator i = context.oimap.find(key);
    if (i == context.oimap.end()) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_weak' value '%s' is invalid; no such index exists", key);
        return QoreValue();
    }
    if (i->second.getType() == NT_OBJECT) {
        return new WeakReferenceNode(const_cast<QoreObject*>(i->second.get<QoreObject>()));
    }
    return context.oimap.makeWeakReference(i->second);
}

QoreValue QoreSerializable::deserializeEnumData(const QoreStringNode& enum_path,
        const QoreStringNode& member_name, ExceptionSink* xsink) {
    if (qore_check_deserialized_name(enum_path, "enum name", xsink)
        || qore_check_deserialized_name(member_name, "enum member name", xsink)) {
        return QoreValue();
    }
    const QoreNamespace* pns = nullptr;
    const QoreEnumDecl* ed = getProgram()->findEnum(enum_path.c_str(), pns);
    if (!ed) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_enum' key indicates enum '%s' should be deserialized, "
            "but no such enum could be found in the current Program object", enum_path.c_str());
        return QoreValue();
    }
    const QoreEnumMember* member = ed->findMember(member_name.c_str());
    if (!member) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'%s' is not a valid member of enum '%s'",
            member_name.c_str(), enum_path.c_str());
        return QoreValue();
    }
    return QoreValue::makeEnum(member);
}

QoreValue QoreSerializable::deserializeData(const QoreValue val, QoreInternalDeserializationContext& context,
        ExceptionSink* xsink) {
    // deserialization recurses with the nesting of the data, which is unbounded and can come from untrusted input
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    if (val.getType() == NT_HASH) {
        const QoreHashNode* h = val.get<const QoreHashNode>();
        // Check for enum type marker; require both _enum and _member to avoid
        // collision with user data that happens to have an "_enum" key
        QoreValue ev = h->getKeyValue("_enum");
        if (ev) {
            QoreValue mv = h->getKeyValue("_member");
            if (mv) {
                if (ev.getType() != NT_STRING) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "'_enum' key has invalid type '%s'; "
                        "expecting 'string'", ev.getTypeName());
                    return QoreValue();
                }
                if (mv.getType() != NT_STRING) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "'_member' key has invalid type '%s'; "
                        "expecting 'string'", mv.getTypeName());
                    return QoreValue();
                }
                QoreStringNodeValueHelper enum_path(ev);
                QoreStringNodeValueHelper member_name(mv);
                return deserializeEnumData(**enum_path, **member_name, xsink);
            }
        }
        QoreValue pv = h->getKeyValue("_plugin");
        QoreValue tv = h->getKeyValue("_plugin_type_id");
        QoreValue sv = h->getKeyValue("_plugin_serializer_version");
        QoreValue bv = h->getKeyValue("_plugin_payload");
        bool has_plugin_marker = h->existsKey("_plugin");
        bool has_plugin_type_id = h->existsKey("_plugin_type_id");
        bool has_plugin_serializer_version = h->existsKey("_plugin_serializer_version");
        bool has_plugin_payload = h->existsKey("_plugin_payload");
        if (has_plugin_marker || has_plugin_type_id || has_plugin_serializer_version || has_plugin_payload) {
            if (!has_plugin_marker || !has_plugin_type_id || !has_plugin_serializer_version
                    || !has_plugin_payload) {
                xsink->raiseException("DESERIALIZATION-ERROR", "incomplete plugin value marker; expecting "
                    "'_plugin', '_plugin_type_id', '_plugin_serializer_version', and '_plugin_payload' keys");
                return QoreValue();
            }
            if (pv.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin' key has invalid type '%s'; "
                    "expecting 'string'", pv.getTypeName());
                return QoreValue();
            }
            if (tv.getType() != NT_INT) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_type_id' key has invalid type '%s'; "
                    "expecting 'int'", tv.getTypeName());
                return QoreValue();
            }
            if (sv.getType() != NT_INT) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_serializer_version' key has invalid "
                    "type '%s'; expecting 'int'", sv.getTypeName());
                return QoreValue();
            }
            if (bv.getType() != NT_BINARY) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_payload' key has invalid type '%s'; "
                    "expecting 'binary'", bv.getTypeName());
                return QoreValue();
            }
            int64 type_id = tv.getAsBigInt();
            int64 serializer_version = sv.getAsBigInt();
            if (type_id < 0 || type_id > UINT16_MAX) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_type_id' value " QLLD
                    " is outside the valid uint16 range", type_id);
                return QoreValue();
            }
            if (serializer_version < 0 || serializer_version > UINT16_MAX) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_serializer_version' value " QLLD
                    " is outside the valid uint16 range", serializer_version);
                return QoreValue();
            }
            const BinaryNode* payload = bv.get<const BinaryNode>();
            if (payload->size() > UINT32_MAX) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_plugin_payload' length %lu exceeds the plugin "
                    "serializer uint32 payload limit", payload->size());
                return QoreValue();
            }
            QoreStringValueHelper module_name(pv);
            if (qore_check_deserialized_name(**module_name, "plugin module name", xsink)) {
                return QoreValue();
            }
            return qore_plugin_deserialize_value(module_name->c_str(), static_cast<uint16_t>(type_id),
                static_cast<uint16_t>(serializer_version), static_cast<const uint8_t*>(payload->getPtr()),
                static_cast<uint32_t>(payload->size()), xsink);
        }
        QoreValue v = h->getKeyValue("_hash");
        if (v) {
            if (v.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_hash' key has invalid type '%s'; expecting "
                    "'string'", v.getTypeName());
                return QoreValue();
            }

            QoreStringNodeValueHelper type(v);
            return deserializeHashData(**type, *h, context, xsink);
        }
        v = h->getKeyValue("_index");
        if (v) {
            if (v.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_index' key has invalid type '%s'; expecting 'string'",
                    v.getTypeName());
                return QoreValue();
            }
            QoreStringValueHelper key(v);
            return deserializeIndexedContainer(key->c_str(), context, xsink);
        }
        v = h->getKeyValue("_weak");
        if (v) {
            if (v.getType() != NT_STRING) {
                xsink->raiseException("DESERIALIZATION-ERROR", "'_weak' key has invalid type '%s'; expecting 'string'",
                    v.getTypeName());
                return QoreValue();
            }
            QoreStringValueHelper key(v);
            return deserializeIndexedWeakReference(key->c_str(), context, xsink);
        }
        v = h->getKeyValue("_list");
        if (v) {
            return deserializeListData(v, *h, context, xsink);
        }

        xsink->raiseException("DESERIALIZATION-ERROR", "hash hash no type information for deserialization; expecting "
            "'_hash', '_index', '_weak', '_list', or plugin value marker keys; none was found");
        return QoreValue();
    }

    // for backwards compatibility with data serialized by serializer 1.0
    if (val.getType() == NT_LIST) {
        return deserializeListData(*val.get<const QoreListNode>(), context, xsink);
    }

    return val.refSelf();
}

//! returns the object, list or hash that \a val refers to and that is not converted, or no value
/** It is held by the index of the data, or by the program if the data has a weak reference of its own.  Only the index
    holds another reference to a list or hash that was read, and it holds every object.  It can still be empty, as the
    containers and objects of the index are filled one after the other.

    @return the target with a reference of its own, which the caller releases; a list or hash that was released is
    given as an empty one of the same type (see WeakListReferenceNode::lock())
*/
static QoreValue qore_deserialized_index_target(const QoreValue& val) {
    switch (val.getType()) {
        case NT_OBJECT:
            return val.refSelf();
        case NT_LIST:
            return val.get<const QoreListNode>()->is_unique() ? QoreValue() : val.refSelf();
        case NT_HASH:
            return val.get<const QoreHashNode>()->is_unique() ? QoreValue() : val.refSelf();
        case NT_WEAKREF:
            return QoreValue(val.get<const WeakReferenceNode>()->get()).refSelf();
        case NT_WEAKREF_LIST:
            return val.get<const WeakListReferenceNode>()->lock();
        case NT_WEAKREF_HASH:
            return val.get<const WeakHashReferenceNode>()->lock();
        default:
            return QoreValue();
    }
}

//! returns true if the type \a ti takes every value of the type of \a target without converting it
static bool qore_deserialized_target_type_accepted(const QoreTypeInfo* ti, const QoreValue& target) {
    bool may_not_match = false;
    bool may_need_filter = false;
    return QoreTypeInfo::parseAccepts(ti, target.getTypeInfo(), may_not_match, may_need_filter) != QTI_NOT_EQUAL
        && !may_not_match && !may_need_filter;
}

//! returns true if the type \a ti takes \a target, which the caller holds, without converting it
static bool qore_deserialized_target_accepted(const QoreTypeInfo* ti, const QoreValue& target, ExceptionSink& tsink) {
    // an object that was deleted, or a list or hash that was released: its type decides
    if (QoreTypeInfo::isDeadValue(target)) {
        return qore_deserialized_target_type_accepted(ti, target);
    }
    // the check of a weak assignment, which refuses every conversion to another value
    ValueHolder conv(target.refSelf(), &tsink);
    QoreTypeInfo::acceptAssignmentWeak(ti, "<value>", *conv, &tsink, true);
    if (tsink) {
        // an object that another thread deleted during the check
        if (target.getType() == NT_OBJECT && QoreTypeInfo::isDeadValue(target)) {
            tsink.clear();
            return qore_deserialized_target_type_accepted(ti, target);
        }
        return false;
    }
    if (conv->getInternalNode() == target.getInternalNode()) {
        return true;
    }
    return target.getType() != NT_OBJECT && conv->getType() == target.getType()
        && qore_weak_assignment_conversion(target, *conv, true, ti, &tsink) >= 0;
}

//! returns true if the exception raised is the refusal of a value by a type, which is cleared
/** Any other exception, such as an interrupt or a memory limit, is moved to \a xsink
*/
static bool qore_deserialized_type_refusal(ExceptionSink& tsink, ExceptionSink* xsink) {
    const QoreValue err = tsink.getExceptionErr();
    if (err.getType() != NT_STRING || strcmp(QoreStringValueHelper(err)->c_str(), "RUNTIME-TYPE-ERROR")) {
        xsink->assimilate(tsink);
        return false;
    }
    tsink.clear();
    return true;
}

//! returns true if the type \a ti would convert the list or hash \a val, which holds a list or hash of the index, a
//! weak reference to a list or hash, or an iterator
/** Such a value is refused, as a list or hash of the index is: it is never converted.  Each list or hash of the index
    has another reference, that of the index; one in the place of a value has none.  %Qore writes each list and hash to
    the index, or (before the index held them) each one in its place, so its data has no value in its place that holds
    one of the index.  A weak reference to a list or hash counts as one of the index and is not followed.  An iterator
    counts too, so that none of its methods is called.  Any other object is not searched: it is in the index in both
    forms, and is not converted.

    A list or hash that is shared for another reason, such as the default value of a hashdecl member that is a constant,
    is taken for one of the index too; this concerns only values of data written before the index held lists and hashes.

    @param tsink for exceptions, also for the refusal of the type
*/
static bool qore_deserialized_converts_index(const QoreTypeInfo* ti, const QoreValue& val, ExceptionSink& tsink) {
    if ((val.getType() != NT_LIST && val.getType() != NT_HASH) || QoreTypeInfo::isDeadValue(val)
        || qore_deserialized_target_type_accepted(ti, val)) {
        return false;
    }
    // an empty list or hash of the same type, also without an element type, shows if the type converts the value
    ValueHolder empty(val.getType() == NT_LIST
        ? QoreValue(qore_list_private::get(*val.get<const QoreListNode>())->getCopy())
        : QoreValue(qore_hash_private::get(*val.get<const QoreHashNode>())->getCopy()), &tsink);
    if (qore_deserialized_target_accepted(ti, *empty, tsink)) {
        return false;
    }
    // only lists and hashes in the place of a value are searched, each of which is in one place, so the search ends
    std::vector<QoreValue> todo(1, val);
    auto in_index = [&todo] (const QoreValue& v) {
        switch (v.getType()) {
            case NT_LIST:
            case NT_HASH:
                todo.push_back(v);
                return !v.getInternalNode()->is_unique();
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH:
                return true;
            case NT_OBJECT: {
                if (QoreTypeInfo::isDeadValue(v)) {
                    return false;
                }
                // the test that the conversion makes, which calls no method; it raises an exception for an iterator
                // with methods that cannot be called here, which is refused like any other one
                ExceptionSink isink;
                AbstractIteratorHelper iterator(&isink, "hard-list iterator materialization",
                    const_cast<QoreObject*>(v.get<const QoreObject>()));
                const bool is_iterator = iterator || isink;
                isink.clear();
                return is_iterator;
            }
            default:
                return false;
        }
    };
    while (!todo.empty()) {
        const QoreValue c = todo.back();
        todo.pop_back();
        if (c.getType() == NT_LIST) {
            ConstListIterator i(c.get<const QoreListNode>());
            while (i.next()) {
                if (in_index(i.getValue())) {
                    return true;
                }
            }
        } else {
            ConstHashIterator i(c.get<const QoreHashNode>());
            while (i.next()) {
                if (in_index(i.get())) {
                    return true;
                }
            }
        }
    }
    return false;
}

//! converts \a val as an assignment to an element of type \a ti does; \a key is nullptr for an element of a list
static void qore_accept_deserialized_element(const QoreTypeInfo* ti, const char* key, ValueHolder& val,
        ExceptionSink* xsink) {
    if (key) {
        QoreTypeInfo::acceptInputKey(ti, key, *val, xsink);
    } else {
        QoreTypeInfo::acceptAssignment(ti, "<list element assignment>", *val, xsink, qore_get_native_semantic_policy(),
            QLVTS_List);
    }
}

//! returns true if \a ti is a plain hash or list type and \a val is a hash or list with any element type
/** A plain hash or list type takes every such value, so the value can be kept as it is.  %Qore stores a list with an
    element type without converting it in a hash with the value type list that a hash literal made.  Functions written
    in C++ could store a hash<auto> or list<auto> in this way, as get_module_hash() did (#10222).  So data written by
    %Qore has such elements.

    A hash of a hashdecl is refused for a plain hash type, as is a hash or list for a container with an element type.
    Not covered, and refused like any other value of another type: a weak reference to such a hash or list, and a union
    with a plain hash or list type as one of its types.
*/
static bool qore_deserialized_plain_container(const QoreTypeInfo* ti, const QoreValue& val) {
    switch (val.getType()) {
        case NT_HASH:
            return (ti == hashTypeInfo || ti == hashOrNothingTypeInfo) && !val.get<const QoreHashNode>()->getHashDecl();
        case NT_LIST:
            return ti == listTypeInfo || ti == listOrNothingTypeInfo || ti == softListTypeInfo
                || ti == softListOrNothingTypeInfo;
        default:
            return false;
    }
}

//! checks a value read for a typed list or hash against the element type, and converts it as an assignment does
/** An object, list or hash that the index of the data holds is never converted, whether \a val is the value itself or a
    weak reference to it: the copy would not be the value that the data refers to, and would lose the elements that are
    read later.  Correct data never needs it, as the value was converted when it was stored.  The same applies to the
    target of a weak reference that the program put into the data.

    A hash or list of the index for a plain hash or list type is kept as it is, with its element type (see
    qore_deserialized_plain_container()); a weak reference to one is refused like any other value of another type.

    @param key the key of the hash, or nullptr for a list
*/
static int qore_check_deserialized_element(const QoreTypeInfo* ti, const char* key, ValueHolder& val,
        ExceptionSink* xsink) {
    // the common case; a weak reference has the type of its target
    if (QoreTypeInfo::acceptsInputUnchecked(ti, val->getTypeInfo())) {
        return 0;
    }
    // held until the check has ended
    ValueHolder target(qore_deserialized_index_target(*val), xsink);
    // val holds the target as well, unless it is a weak reference
    if (*target && qore_deserialized_plain_container(ti, *val)) {
        return 0;
    }
    const QoreValue& checked = *target ? *target : *val;
    ExceptionSink tsink;
    bool refused = qore_deserialized_converts_index(ti, checked, tsink);
    if (tsink && !qore_deserialized_type_refusal(tsink, xsink)) {
        return -1;
    }
    if (*target && !refused) {
        if (qore_deserialized_target_accepted(ti, *target, tsink)) {
            // released here, as this can be the last reference: an exception of a destructor ends the deserialization
            target.release().discard(xsink);
            return *xsink ? -1 : 0;
        }
        if (tsink && !qore_deserialized_type_refusal(tsink, xsink)) {
            return -1;
        }
        refused = true;
    }
    if (refused) {
        std::string where = key ? "key '" + std::string(key) + "'" : "<list element assignment>";
        xsink->raiseException("RUNTIME-TYPE-ERROR", "%s expects type '%s', but got type '%s' instead", where.c_str(),
            QoreTypeInfo::getName(ti), QoreTypeInfo::getName(checked.getTypeInfo()));
        return -1;
    }
    ScopedTypeCheckSink ts(xsink);
    qore_accept_deserialized_element(ti, key, val, *ts);
    if (!key && ts.raised()) {
        (*ts)->appendLastDescription(" (while converting types for list<%s> subtype)", QoreTypeInfo::getName(ti));
    }
    return ts.raised() ? -1 : 0;
}

//! handles an element without a value of a typed list or hash; returns false if it is not stored or for an exception
/** The element gets what the element type makes of no value.  If the type does not accept it, the element is kept
    without a value if the type can hold an object, as a weak reference to an object that was deleted is written so.
    Otherwise false is returned: the key of a hash is left out, as an assignment that failed left such a key in the hash
    before %Qore 3.0, and a list is refused

    @param key the key of the hash, or nullptr for a list
*/
static bool qore_deserialized_no_value(const QoreTypeInfo* ti, const char* key, ValueHolder& val,
        ExceptionSink* xsink) {
    ExceptionSink tsink;
    qore_accept_deserialized_element(ti, key, val, &tsink);
    if (!tsink) {
        return true;
    }
    if (!qore_deserialized_type_refusal(tsink, xsink)) {
        return false;
    }
    val.release().discard(nullptr);
    return QoreTypeInfo::parseAcceptsReturns(ti, NT_OBJECT);
}

QoreValue QoreSerializable::deserializeHashData(const QoreStringNode& type, const QoreHashNode& h,
        QoreInternalDeserializationContext& context, ExceptionSink* xsink, QoreHashNode* rval) {
    if (qore_check_deserialized_name(type, "hash type name", xsink)) {
        return QoreValue();
    }
    // code of the program that is run for the members can remove the type from the data
    SimpleRefHolder<QoreStringNode> type_holder(type.stringRefSelf());
    // get members, if any
    const QoreValue members = h.getKeyValue("_members");

    if (members && members.getType() != NT_HASH) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_members' key has invalid type '%s'; expecting 'hash' or "
            "'nothing'", members.getTypeName());
        return QoreValue();
    }

    // a hash of the index has had its type since it was created (see qore_set_indexed_hash_type()), as other containers
    // can hold it already; the type is not taken from the data again
    const TypedHashDecl* hd = rval ? rval->getHashDecl() : nullptr;
    const bool is_hashdecl = rval ? hd != nullptr : type[0] != '^';

    // deserialize members first, then return hash
    ReferenceHolder<QoreHashNode> rv(xsink);
    if (rval && !is_hashdecl) {
        // The index retains ownership of the in-place target, including on error.
        rv = rval->hashRefSelf();
    } else {
        rv = new QoreHashNode(autoTypeInfo);
    }
    qore_hash_private* ph = qore_hash_private::get(**rv);
    // the type is set before the members, which are checked against it; make sure we can still deserialize v1.0 data
    // where the type value is '^hash^'
    if (!rval && !is_hashdecl && type != "^hash^") {
        const char* value_type = type.c_str() + 1;
        const QoreTypeInfo* vti = qore_get_type_from_string_intern(value_type);
        //printd(5, "QoreSerializable::deserializeHashData() vti: '%s'\n", value_type);
        if (!vti) {
            xsink->raiseException("DESERIALIZATION-ERROR", "'hash has value type '%s' which cannot be matched to a "
                "known type%s", qore_get_type_text_shown(value_type).c_str(),
                qore_get_type_text_reason(value_type).c_str());
            return QoreValue();
        }
        ph->complexTypeInfo = qore_get_deserialized_container_type(vti, true, xsink);
        if (*xsink) {
            return QoreValue();
        }
    }
    // the members of a hashdecl are checked when the hash is made below
    const QoreTypeInfo* value_ti = is_hashdecl ? nullptr : rv->getValueTypeInfo();
    const bool check_values = QoreTypeInfo::hasType(value_ti);
    if (members) {
        // deserialize hash members
        DeserializeDataHelper<QoreHashNode> data(members.get<const QoreHashNode>(), context, xsink, true);
        ConstHashIterator mi(*data);
        while (mi.next()) {
            ValueHolder val(deserializeData(mi.get(), context, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            if (check_values) {
                if (val->isNothing()) {
                    if (!qore_deserialized_no_value(value_ti, mi.getKey(), val, xsink)) {
                        if (*xsink) {
                            return QoreValue();
                        }
                        continue;
                    }
                } else if (qore_check_deserialized_element(value_ti, mi.getKey(), val, xsink)) {
                    return QoreValue();
                }
            }
            // stored as it is: the index and other containers can refer to the hash already
            ph->setKeyValueIntern(mi.getKey(), val.release());
        }
    }

    if (!is_hashdecl) {
        return rv.release();
    }

    if (!hd) {
        hd = qore_find_serialized_hashdecl(type.c_str(), "'_hash' key indicates", xsink);
        if (!hd) {
            return QoreValue();
        }
    }

    // do the runtime cast
    return typed_hash_decl_private::get(*hd)->newHash(*rv, true, xsink, rval);
}

QoreValue QoreSerializable::deserializeListData(QoreValue v, const QoreHashNode& h,
        QoreInternalDeserializationContext& context, ExceptionSink* xsink, QoreListNode* rval) {
    if (v.getType() != NT_STRING) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_list' key has invalid type '%s'; expecting 'string'",
            v.getTypeName());
        return QoreValue();
    }

    // get element type
    QoreStringValueHelper type(v);
    if (qore_check_deserialized_name(**type, "list type name", xsink)) {
        return QoreValue();
    }
    const char* value_type = type->c_str();
    const QoreTypeInfo* vti = qore_get_type_from_string_intern(value_type);
    if (!vti) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'list has value type '%s' which cannot be matched to a "
            "known type%s", qore_get_type_text_shown(value_type).c_str(),
            qore_get_type_text_reason(value_type).c_str());
        return QoreValue();
    }

    const QoreTypeInfo* list_type = qore_get_deserialized_container_type(vti, false, xsink);
    if (*xsink) {
        return QoreValue();
    }

    // get elements, if any
    const QoreValue elements = h.getKeyValue("_elements");

    if (elements && elements.getType() != NT_LIST) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'_elements' key has invalid type '%s'; expecting 'list' "
            "or 'nothing'", elements.getTypeName());
        return QoreValue();
    }

    // a list of the index has had its type since it was created (see qore_set_indexed_list_type()), as other containers
    // can hold it already; the type is not taken from the data again
    if (elements.isNothing()) {
        return rval ? rval->listRefSelf() : new QoreListNode(vti);
    }
    // the type is set before the elements, which are checked against it
    ReferenceHolder<QoreListNode> typed_list(!rval && QoreTypeInfo::hasType(vti) ? new QoreListNode(vti) : nullptr,
        xsink);
    ValueHolder rv(deserializeListData(*elements.get<const QoreListNode>(), context, xsink,
        typed_list ? *typed_list : rval), xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (!rval && !typed_list) {
        // set after the elements, whose own types a list without an element type would remove
        qore_list_private::get(*rv->get<QoreListNode>())->complexTypeInfo = list_type;
    }
    return rv.release();
}

QoreValue QoreSerializable::deserializeListData(const QoreListNode& l, QoreInternalDeserializationContext& context,
        ExceptionSink* xsink, QoreListNode* rval) {
    // Borrow the index target; the returned value always owns a separate reference.
    ReferenceHolder<QoreListNode> rv(rval ? rval->listRefSelf() : new QoreListNode(autoTypeInfo), xsink);

    qore_list_private* pl = qore_list_private::get(**rv);
    const QoreTypeInfo* element_ti = rv->getValueTypeInfo();
    const bool check_elements = QoreTypeInfo::hasType(element_ti);

    DeserializeDataHelper<QoreListNode> data(&l, context, xsink, true);
    ConstListIterator li(*data);
    while (li.next()) {
        ValueHolder val(deserializeData(li.getValue(), context, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (check_elements) {
            bool kept = false;
            if (val->isNothing()) {
                kept = qore_deserialized_no_value(element_ti, nullptr, val, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                if (!kept) {
                    // Qore 2.2 serialized typed list with an element without a value: widen to list<*T> so the data
                    // can be read without altering values; subsequent elements are still checked against *T, and any
                    // enclosing container declared list<T> refuses list<*T> naming its member/key (qore#10043)
                    const QoreTypeInfo* nullable_ti = get_or_nothing_type(element_ti);
                    const QoreTypeInfo* widened_list_ti = qore_get_deserialized_container_type(nullable_ti, false,
                        xsink);
                    if (*xsink) {
                        return QoreValue();
                    }
                    pl->complexTypeInfo = widened_list_ti;
                    element_ti = rv->getValueTypeInfo();
                    kept = true;
                }
            }
            // the value is stored as it is after its check, which QoreListNode::push() does not make for every type
            if ((!kept && qore_check_deserialized_element(element_ti, nullptr, val, xsink))
                || pl->checkValid(xsink)
                || pl->pushWithoutTypeConversion(val.release(), xsink)) {
                return QoreValue();
            }
        } else if (rv->push(val.release(), xsink)) {
            return QoreValue();
        }
    }

    return rv.release();
}

void QoreSerializable::serialize(const QoreValue val, OutputStream& stream, int64 flags, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(serializeToData(val, flags, xsink), xsink);
    if (*xsink) {
        return;
    }

    serializeToStream(**h, stream, xsink);
}


void QoreSerializable::serialize(const QoreObject& self, OutputStream& stream, int64 flags, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(serializeReceiverToData(self, flags, xsink), xsink);
    if (*xsink) {
        return;
    }

    serializeToStream(**h, stream, xsink);
}

void QoreSerializable::serializeToStream(const QoreHashNode& h, OutputStream& stream, ExceptionSink* xsink) {
    assert(hashdeclSerializationInfo->equal(h.getHashDecl()));

    serializeValueToStream(&h, stream, xsink);
    //xsink->raiseException("SERIALIZATION-ERROR", "unimplemented");
}

int QoreSerializable::serializeValueToStream(const QoreValue val, OutputStream& stream, ExceptionSink* xsink) {
    if (!stream.check(xsink)) {
        return -1;
    }

    // write header to output stream
    stream.write(QoreSerializationTypeString, sizeof(QoreSerializationTypeString), xsink);
    if (*xsink) {
        return -1;
    }
    stream.write(QoreSerializationVersionString, sizeof(QoreSerializationVersionString), xsink);
    if (*xsink) {
        return -1;
    }

    // must reference the output stream for the assignment to StreamWriter
    stream.ref();
    ReferenceHolder<StreamWriter> writer(new StreamWriter(xsink, &stream, QCS_UTF8), xsink);

    return serializeValueToStream(val, **writer, xsink);
}

int QoreSerializable::serializeValueToStream(const QoreValue val, StreamWriter& writer, ExceptionSink* xsink) {
    // writing recurses with the nesting of the data, which is unbounded
    if (q_check_stack(xsink)) {
        return -1;
    }
    if (val.isEnum()) {
        const QoreEnumMember* member = val.getEnumMember();
        const QoreEnumDecl* ed = member->getEnumDecl();
        // NOTE: module dependency tracking for enums is handled by the hash-based
        // serializeValue() path, which is called by the top-level serialize() before
        // stream writing; this low-level method mirrors that design for other types
        // Write ENUM type code
        if (writer.writei1(qore_stream_type::ENUM, xsink)) {
            return -1;
        }
        // Write enum namespace path as string
        std::string path = ed->getNamespacePath();
        if (serializeIntToStream(path.size(), writer, xsink)) {
            return -1;
        }
        if (writer.write(path.c_str(), path.size(), xsink)) {
            return -1;
        }
        // Write member name (not value) to ensure unambiguous round-trip
        const char* name = member->getName();
        size_t name_len = strlen(name);
        if (serializeIntToStream(name_len, writer, xsink)) {
            return -1;
        }
        return writer.write(name, name_len, xsink);
    }
    switch (val.getType()) {
        case NT_HASH:
            return serializeHashToStream(*val.get<QoreHashNode>(), writer, xsink);

        case NT_STRING: {
            QoreStringValueHelper str(val);
            return serializeStringToStream(writer, str->c_str(), str->size(), str->getEncoding(), xsink);
        }

        case NT_INT: {
            return serializeIntToStream(val.getAsBigInt(), writer, xsink);
        }

        case NT_BOOLEAN: {
            return serializeBoolToStream(val.getAsBool(), writer, xsink);
        }

        case NT_LIST: {
            return serializeListToStream(*val.get<QoreListNode>(), writer, xsink);
        }

        case NT_FLOAT: {
            return serializeFloatToStream(val.getAsFloat(), writer, xsink);
        }

        case NT_NUMBER: {
            return serializeNumberToStream(*val.get<QoreNumberNode>(), writer, xsink);
        }

        case NT_DATE: {
            return serializeDateToStream(*val.get<DateTimeNode>(), writer, xsink);
        }

        case NT_BINARY: {
            return serializeBinaryToStream(*val.get<BinaryNode>(), writer, xsink);
        }

        case NT_NULL: {
            // write data type code to stream
            return writer.writei1(qore_stream_type::SQLNULL, xsink);
        }

        case NT_NOTHING: {
            // write data type code to stream
            return writer.writei1(qore_stream_type::NOTHING, xsink);
        }

        default:
            break;
    }

    xsink->raiseException("SERIALIZATION-ERROR", "cannot serialize type '%s'; type is not supported for serialization",
        val.getTypeName());
    return -1;
}

int QoreSerializable::serializeHashToStream(const QoreHashNode& h, StreamWriter& writer, ExceptionSink* xsink) {
    // write hashdecl type to stream, if any, otherwise -1
    {
        const TypedHashDecl* thd = h.getHashDecl();
        if (thd) {
            std::string path;
            if (qore_get_serialized_hashdecl_name(*thd, path, xsink)) {
                return -1;
            }

            // write data type code to stream
            if (writer.writei1(qore_stream_type::HASHDECL, xsink)) {
                return -1;
            }

            // write hashdecl string size to stream
            if (serializeIntToStream(path.size(), writer, xsink)) {
                return -1;
            }

            // write string
            if (writer.write(path.c_str(), path.size(), xsink)) {
                return -1;
            }
        } else {
            // write data type code to stream
            if (writer.writei1(qore_stream_type::HASH, xsink)) {
                return -1;
            }
        }
    }

    // write hash size to stream
    if (serializeIntToStream(h.size(), writer, xsink)) {
        return -1;
    }

    ConstHashIterator hi(h);
    while (hi.next()) {
        // write key string to stream
        if (serializeStringToStream(writer, hi.getKey(), strlen(hi.getKey()), QCS_DEFAULT, xsink)) {
            return -1;
        }

        if (serializeValueToStream(hi.get(), writer, xsink)) {
            return -1;
        }
    }

    return 0;
}

int QoreSerializable::serializeStringToStream(const QoreStringNode& str, StreamWriter& writer, ExceptionSink* xsink) {
    return serializeStringToStream(writer, str.c_str(), str.size(), str.getEncoding(), xsink);
}

int QoreSerializable::serializeStringToStream(StreamWriter& writer, const char* str, size_t len, const QoreEncoding* enc, ExceptionSink* xsink) {
    // write string encoding if not UTF-8
    if (enc && enc != QCS_UTF8) {
        // write data type code to stream
        if (writer.writei1(qore_stream_type::STRING, xsink)) {
            return -1;
        }
        // get encoding string
        const char* enc_str = enc->getCode();
        size_t enc_len = strlen(enc_str);

        // write encoding string size to stream
        if (QoreSerializable::serializeIntToStream(enc_len, writer, xsink)) {
            return -1;
        }

        // write string
        if (writer.write(enc_str, enc_len, xsink)) {
            return -1;
        }
    } else {
        // write data type code to stream
        if (writer.writei1(qore_stream_type::UTF8_STRING, xsink)) {
            return -1;
        }
    }

    // write string size
    if (QoreSerializable::serializeIntToStream(len, writer, xsink)) {
        return -1;
    }

    // write string
    return writer.write(str, len, xsink);
}

int QoreSerializable::serializeIntToStream(int64 i, StreamWriter& writer, ExceptionSink* xsink) {
    if ((i >= -128) & (i <= 127)) {
        // write data type code to stream
        if (!writer.writei1(qore_stream_type::INT1, xsink)) {
            // write integer to stream
            return writer.writei1((signed char)i, xsink);
        }
    } else if ((i >= -32768) && (i <= 32767)) {
        // write data type code to stream
        if (!writer.writei1(qore_stream_type::INT2, xsink)) {
            // write integer to stream
            return writer.writei2((int16_t)i, xsink);
        }
    } else if ((i >= -2147483648) && (i <= 2147483647)) {
        // write data type code to stream
        if (!writer.writei1(qore_stream_type::INT4, xsink)) {
            // write integer to stream
            return writer.writei4((int32_t)i, xsink);
        }
    } else {
        // write data type code to stream
        if (!writer.writei1(qore_stream_type::INT8, xsink)) {
            // write integer to stream
            return writer.writei8((int64_t)i, xsink);
        }
    }

    return -1;
}

int QoreSerializable::serializeBoolToStream(bool b, StreamWriter& writer, ExceptionSink* xsink) {
    // write data type code to stream
    return writer.writei1(b ? qore_stream_type::BOOLEAN_TRUE : qore_stream_type::BOOLEAN_FALSE, xsink);
}

int QoreSerializable::serializeListToStream(const QoreListNode& l, StreamWriter& writer, ExceptionSink* xsink) {
    // write data type code to stream
    if (writer.writei1(qore_stream_type::LIST, xsink)) {
        return -1;
    }

    // write list size to stream
    if (serializeIntToStream(l.size(), writer, xsink)) {
        return -1;
    }

    ConstListIterator i(l);
    while (i.next()) {
        if (serializeValueToStream(i.getValue(), writer, xsink)) {
            return -1;
        }
    }

    return 0;
}

int QoreSerializable::serializeFloatToStream(double f, StreamWriter& writer, ExceptionSink* xsink) {
    // write data type code to stream
    if (!writer.writei1(qore_stream_type::FLOAT, xsink)) {
        // write value to stream
        int64* i = reinterpret_cast<int64*>(&f);
        return writer.writei8(*i, xsink);
    }

    return -1;
}

int QoreSerializable::serializeNumberToStream(const QoreNumberNode& n, StreamWriter& writer, ExceptionSink* xsink) {
    // write data type code to stream
    if (writer.writei1(qore_stream_type::QORENUMBER, xsink)) {
        return -1;
    }

    QoreString tmp;
    n.toString(tmp, QORE_NF_SCIENTIFIC|QORE_NF_RAW);
    if (tmp == "inf") {
        tmp.set("@inf@n");
    } else if (tmp == "-inf") {
        tmp.set("-@inf@n");
    } else if (tmp == "nan") {
        tmp.set("@nan@n");
    } else {
        tmp.concat('n');
    }
    // append precision
    tmp.sprintf("{%u}", n.getPrec());

    // write number string size
    if (QoreSerializable::serializeIntToStream(tmp.size(), writer, xsink)) {
        return -1;
    }

    // write number string
    return writer.write(tmp.c_str(), tmp.size(), xsink);
}

// absolute dates:
//   utc zones:    int epoch | int us | int offset
//   region zones: int epoch | int us | string region
// relative dates:
//   int size "P..."
int QoreSerializable::serializeDateToStream(const DateTimeNode& n, StreamWriter& writer, ExceptionSink* xsink) {
    if (n.isAbsolute()) {
        // write data type code to stream
        if (writer.writei1(qore_stream_type::ABSDATE, xsink)) {
            return -1;
        }

        // write epoch to stream
        int64 epoch = n.getEpochSecondsUTC();
        if (serializeIntToStream(epoch, writer, xsink)) {
            return -1;
        }

        // write microseconds to stream
        int us = n.getMicrosecond();
        if (serializeIntToStream(us, writer, xsink)) {
            return -1;
        }

        // write zone type to stream
        const AbstractQoreZoneInfo* zone = n.getZone();
        //printd(5, "QoreSerializable::serializeDateToStream() epoch: " QLLD " us: %d zone: '%s'\n", epoch, us, AbstractQoreZoneInfo::getRegionName(zone));
        if (dynamic_cast<const QoreOffsetZoneInfo*>(zone)) {
            int utc_offset = AbstractQoreZoneInfo::getUTCOffset(zone);

            // write UTC offset to stream
            if (serializeIntToStream(utc_offset, writer, xsink)) {
                return -1;
            }
        } else {
            const char* region = AbstractQoreZoneInfo::getRegionName(zone);
            assert(region);

            if (serializeStringToStream(writer, region, strlen(region), nullptr, xsink)) {
                return -1;
            }
        }

        return 0;
    }

    // relative dates are written as strings to save serialization space on average
    // write relative date type code
    if (writer.writei1(qore_stream_type::RELDATE, xsink)) {
        return -1;
    }

    QoreString str;

    if (n.hasValue()) {
        qore_tm info;
        n.getInfo(info);

        if (info.year) {
            str.sprintf("%dY", info.year);
        }
        if (info.month) {
            str.sprintf("%dM", info.month);
        }
        if (info.day) {
            str.sprintf("%dD", info.day);
        }

        bool has_t = false;

        if (info.hour) {
            str.sprintf("T%dH", info.hour);
            has_t = true;
        }
        if (info.minute) {
            if (!has_t) {
                str.concat('T');
                has_t = true;
            }
            str.sprintf("%dM", info.minute);
        }
        if (info.second) {
            if (!has_t) {
                str.concat('T');
                has_t = true;
            }
            str.sprintf("%dS", info.second);
        }
        if (info.us) {
            if (!has_t) {
                str.concat('T');
                has_t = true;
            }
            str.sprintf("%du", info.us);
        }
    } else {
        str.concat("0D");
    }

    // write string size
    if (QoreSerializable::serializeIntToStream(str.size(), writer, xsink)) {
        return -1;
    }

    // write string
    return writer.write(str.c_str(), str.size(), xsink);
}

int QoreSerializable::serializeBinaryToStream(const BinaryNode& n, StreamWriter& writer, ExceptionSink* xsink) {
    // write data type code to stream
    if (writer.writei1(qore_stream_type::QOREBINARY, xsink)) {
        return -1;
    }

    // write size to stream
    if (serializeIntToStream(n.size(), writer, xsink)) {
        return -1;
    }

    return writer.write(n.getPtr(), n.size(), xsink);
}

QoreHashNode* QoreSerializable::deserializeToData(ExceptionSink* xsink, InputStream& stream, int64 flags) {
    if (!stream.check(xsink)) {
        return nullptr;
    }

    // read serialization stream type
    QoreString str;
    if (stream_read_string(xsink, stream, str, 50)) {
        return nullptr;
    }

    if (check_deserialization_string(str, QoreSerializationTypeString, "header type", xsink)) {
        return nullptr;
    }

    // read serialization stream version
    if (stream_read_string(xsink, stream, str, 50)) {
        return nullptr;
    }

    if (check_deserialization_string(str, serialization_versions, "header version", xsink)) {
        return nullptr;
    }

    // must reference the input stream for the assignment to StreamReader
    stream.ref();
    ReferenceHolder<StreamReader> reader(new StreamReader(xsink, &stream, QCS_UTF8), xsink);

    ValueHolder val(deserializeValueFromStream(xsink, **reader, flags), xsink);
    if (*xsink) {
        return nullptr;
    }
    QoreHashNode* h = val->getType() == NT_HASH ? val->get<QoreHashNode>() : nullptr;

    //printd(5, "QoreSerializable::deserialize() h: %p val: '%s' hd: %p '%s' (%p %d)\n", h, val->getFullTypeName(),
    //    h->getHashDecl(), h->getHashDecl() ? h->getHashDecl()->getName() : "n/a", hashdeclSerializationInfo,
    //    h->getHashDecl() == hashdeclSerializationInfo);
    if (!h || !hashdeclSerializationInfo->equal(h->getHashDecl())) {
        xsink->raiseException("DESERIALIZATION-ERROR", "expecting a SerializationInfo hash from the serialization "
            "stream; got type '%s' instead", val->getFullTypeName());
        return nullptr;
    }

    val.release();
    return h;
}

QoreValue QoreSerializable::deserialize(ExceptionSink* xsink, InputStream& stream, int64 flags) {
    ReferenceHolder<QoreHashNode> h(deserializeToData(xsink, stream, flags), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return deserialize(xsink, **h, flags, false);
}

QoreValue QoreSerializable::deserializeValueFromStream(ExceptionSink* xsink, StreamReader& reader, int64 flags) {
    // reading recurses with the nesting of the data in the stream, which is unbounded and can come from untrusted
    // input
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    // read data type code
    qore_stream_type code = static_cast<qore_stream_type>(reader.readi1(xsink));
    if (*xsink) {
        return -1;
    }

    switch (code) {
        case qore_stream_type::HASH:
        case qore_stream_type::HASHDECL:
            return deserializeHashFromStream(xsink, reader, code, flags);

        case qore_stream_type::STRING:
        case qore_stream_type::UTF8_STRING:
            return deserializeStringFromStream(reader, code, flags, xsink);

        case qore_stream_type::INT1:
        case qore_stream_type::INT2:
        case qore_stream_type::INT4:
        case qore_stream_type::INT8:
            return deserializeIntFromStream(reader, code, xsink);

        case qore_stream_type::BOOLEAN_TRUE:
            return true;

        case qore_stream_type::BOOLEAN_FALSE:
            return false;

        case qore_stream_type::LIST:
            return deserializeListFromStream(xsink, reader, flags);

        case qore_stream_type::FLOAT:
            return deserializeFloatFromStream(reader, xsink);

        case qore_stream_type::QORENUMBER:
            return deserializeNumberFromStream(reader, xsink);

        case qore_stream_type::ABSDATE:
            return deserializeAbsDateFromStream(reader, xsink);

        case qore_stream_type::RELDATE:
            return deserializeRelDateFromStream(reader, xsink);

        case qore_stream_type::QOREBINARY:
            return deserializeBinaryFromStream(reader, xsink);

        case qore_stream_type::SQLNULL:
            return &Null;

        case qore_stream_type::NOTHING:
            return QoreValue();

        case qore_stream_type::ENUM:
            return deserializeEnumFromStream(xsink, reader);

        default:
            break;
    }

    xsink->raiseException("DESERIALIZATION-ERROR", "invalid serialization type code %d", (int)code);
    return QoreValue();
}

QoreValue QoreSerializable::deserializeEnumFromStream(ExceptionSink* xsink, StreamReader& reader) {
    // Read enum path string
    QoreString path_str;
    if (readStringFromStream(reader, path_str, "enum path", xsink)) {
        return QoreValue();
    }
    // Read member name string
    QoreString member_str;
    if (readStringFromStream(reader, member_str, "enum member name", xsink)) {
        return QoreValue();
    }
    if (qore_check_deserialized_name(path_str, "enum name", xsink)
        || qore_check_deserialized_name(member_str, "enum member name", xsink)) {
        return QoreValue();
    }

    // Look up enum in current program
    const QoreNamespace* pns = nullptr;
    const QoreEnumDecl* ed = getProgram()->findEnum(path_str.c_str(), pns);
    if (!ed) {
        xsink->raiseException("DESERIALIZATION-ERROR", "stream data indicates enum '%s' should be deserialized, "
            "but no such enum could be found in the current Program object", path_str.c_str());
        return QoreValue();
    }
    // Find member by name
    const QoreEnumMember* member = ed->findMember(member_str.c_str());
    if (!member) {
        xsink->raiseException("DESERIALIZATION-ERROR", "'%s' is not a valid member of enum '%s'",
            member_str.c_str(), path_str.c_str());
        return QoreValue();
    }
    return QoreValue::makeEnum(member);
}

int64 QoreSerializable::readIntFromStream(ExceptionSink* xsink, StreamReader& reader, const char* type, bool can_be_negative) {
    // read int code
    qore_stream_type code = static_cast<qore_stream_type>(reader.readi1(xsink));
    if (*xsink) {
        return 0;
    }

    if (!code_is_int(code)) {
        xsink->raiseException("DESERIALIZATION-ERROR", "expecting integer code for the %s value; got invalid code %d instead", type, code);
        return 0;
    }

    int64 value = deserializeIntFromStream(reader, code, xsink);
    if (*xsink) {
        return 0;
    }

    if (!can_be_negative && value < 0) {
        xsink->raiseException("DESERIALIZATION-ERROR", "stream data gives an invalid %s value (" QLLD ")", type, value);
        return 0;
    }

    return value;
}

//! raises DESERIALIZATION-ERROR for a list or hash whose element count is larger than the data, replacing the
//! END-OF-STREAM-ERROR of the element after the end of the data (#6502)
static void raise_count_read_error(ExceptionSink* xsink, const char* what, const char* elem, int64 size, int64 done) {
    QoreStringValueHelper err(xsink->getExceptionErr());
    if (strcmp(err->c_str(), "END-OF-STREAM-ERROR")) {
        return;
    }
    xsink->clear();
    xsink->raiseException("DESERIALIZATION-ERROR", "stream data gives a %s of " QLLD " %s%s, but the data ends after "
        QLLD " of them", what, size, elem, size == 1 ? "" : "s", done);
}

QoreHashNode* QoreSerializable::deserializeHashFromStream(ExceptionSink* xsink, StreamReader& reader,
        qore_stream_type code, int64 flags) {
    const TypedHashDecl* thd;
    int64 size;
    if (code == qore_stream_type::HASHDECL) {
        // read hashdecl path string
        QoreString path_str;
        if (readStringFromStream(reader, path_str, "hashdecl tag", xsink)
            || qore_check_deserialized_name(path_str, "hashdecl name", xsink)) {
            return nullptr;
        }

        thd = qore_find_serialized_hashdecl(path_str.c_str(), "stream data indicates", xsink);
        if (!thd) {
            return nullptr;
        }
    } else {
        assert(code == qore_stream_type::HASH);
        thd = nullptr;
    }

    // now read in the number of hash keys
    size = readIntFromStream(xsink, reader, "hash size");
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    // read in hash keys
    for (int64 i = 0; i < size; ++i) {
        // read key type (must be string)
        code = static_cast<qore_stream_type>(reader.readi1(xsink));
        if (*xsink) {
            raise_count_read_error(xsink, "hash", "key", size, i);
            return nullptr;
        }
        if (!code_is_string(code)) {
            xsink->raiseException("DESERIALIZATION-ERROR", "expecting string type for hash key; got type %d instead",
                static_cast<int>(code));
            return nullptr;
        }

        SimpleRefHolder<QoreStringNode> key(deserializeStringFromStream(reader, code, flags, xsink));
        if (*xsink) {
            return nullptr;
        }

        // convert key string to QCS_DEFAULT if necessary
        TempEncodingHelper tstr(**key, QCS_DEFAULT, xsink);
        if (*xsink) {
            return nullptr;
        }
        // a key with a NUL character cannot be a hash key; the data cannot be deserialized to a hash
        if (QoreHashNode::checkKey(tstr->c_str(), tstr->size(), "DESERIALIZATION-ERROR", "serialized hash key",
                xsink)) {
            return nullptr;
        }

        ValueHolder val(deserializeValueFromStream(xsink, reader, flags), xsink);
        if (*xsink) {
            if (thd) {
                xsink->appendLastDescription(" (while deserializing hashdecl '%s')", thd->getName());
            }
            return nullptr;
        }

        h->setKeyValue(tstr->c_str(), val.release(), xsink);
    }

    return thd ? typed_hash_decl_private::get(*thd)->newHash(*h, true, xsink) : h.release();
}

//! the most bytes of a string or binary value that are read from serialized data before the next bytes are read
/** The size of a value in the data is not trusted: its memory grows with the bytes actually read (#6502)
*/
static constexpr int64 QORE_DESERIALIZE_CHUNK = 65536;

//! raises DESERIALIZATION-ERROR for a value whose bytes could not be read, replacing an END-OF-STREAM-ERROR
static void raise_value_read_error(ExceptionSink* xsink, const char* type, int64 size, int64 done) {
    if (*xsink) {
        QoreStringValueHelper err(xsink->getExceptionErr());
        if (strcmp(err->c_str(), "END-OF-STREAM-ERROR")) {
            return;
        }
        xsink->clear();
    }
    xsink->raiseException("DESERIALIZATION-ERROR", "stream data gives a %s of " QLLD " byte%s, but the data ends after "
        QLLD " of them", type, size, size == 1 ? "" : "s", done);
}

int QoreSerializable::readStringFromStream(StreamReader& reader, QoreString& str, const char* type, ExceptionSink* xsink) {
    // read string size
    int64 size = readIntFromStream(xsink, reader, "string size");
    if (*xsink) {
        return -1;
    }
    // read in string data in chunks: the memory grows with the data read, not with the size in the data
    int64 done = 0;
    while (done < size) {
        int64 n = QORE_MIN(size - done, QORE_DESERIALIZE_CHUNK);
        str.reserve(done + n);
        if (reader.read(xsink, const_cast<char*>(str.c_str()) + done, n) == -1) {
            raise_value_read_error(xsink, QoreStringMaker("%s string", type).c_str(), size, done);
            return -1;
        }
        done += n;
    }
    str.terminate(size);
    return 0;
}

QoreStringNode* QoreSerializable::deserializeStringFromStream(StreamReader& reader, qore_stream_type code,
        int64 flags, ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode);

    const QoreEncoding* enc;
    if (code == qore_stream_type::STRING) {
        // read encoding string
        QoreString enc_str;
        if (readStringFromStream(reader, enc_str, "encoding", xsink)) {
            return nullptr;
        }
        // a name that selects neither a known encoding nor a standard character set would register a new
        // encoding for the life of the process, so it is registered only with QDF_REGISTER_ENCODINGS (issue #6483)
        enc = qore_find_untrusted_encoding(enc_str.c_str(), enc_str.size());
        if (!enc) {
            if (flags & QDF_REGISTER_ENCODINGS) {
                enc = QEM.findCreate(&enc_str);
            } else {
                if (memchr(enc_str.c_str(), '\0', enc_str.size())) {
                    xsink->raiseException("DESERIALIZATION-ERROR", "the character encoding name of a string in the "
                        "serialized data has a NUL character");
                } else {
                    xsink->raiseException("DESERIALIZATION-ERROR", "the character encoding '%s' of a string in the "
                        "serialized data is not known; use the Qore::QDF_REGISTER_ENCODINGS flag to register it, "
                        "for trusted data only", enc_str.c_str());
                }
                return nullptr;
            }
        }
    } else {
        assert(code == qore_stream_type::UTF8_STRING);
        enc = QCS_UTF8;
    }

    if (readStringFromStream(reader, **str, "data", xsink)) {
        return nullptr;
    }

    str->setEncoding(enc);
    return str.release();
}

int64 QoreSerializable::deserializeIntFromStream(StreamReader& reader, qore_stream_type code, ExceptionSink* xsink) {
    int64 i;
    switch (code) {
        case qore_stream_type::INT1: i = reader.readi1(xsink); break;
        case qore_stream_type::INT2: i = reader.readi2(xsink); break;
        case qore_stream_type::INT4: i = reader.readi4(xsink); break;
        case qore_stream_type::INT8: i = reader.readi8(xsink); break;
        default:
            assert(false);
            break;
    }

    return *xsink ? 0 : i;
}

QoreListNode* QoreSerializable::deserializeListFromStream(ExceptionSink* xsink, StreamReader& reader, int64 flags) {
    // read list size from stream
    int64 size = readIntFromStream(xsink, reader, "list size");
    if (*xsink) {
        return nullptr;
    }
    //printd(5, "QoreSerializable::deserializeListFromStream() list size: " QLLD "\n", size);

    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);

    for (int64 i = 0; i < size; ++i) {
        ValueHolder val(deserializeValueFromStream(xsink, reader, flags), xsink);
        if (*xsink) {
            raise_count_read_error(xsink, "list", "element", size, i);
            return nullptr;
        }
        rv->push(val.release(), xsink);
    }

    return rv.release();
}

double QoreSerializable::deserializeFloatFromStream(StreamReader& reader, ExceptionSink* xsink) {
    int64 i = reader.readi8(xsink);
    double* f = reinterpret_cast<double*>(&i);
    return *f;
}

static unsigned is_prec(const char* str, size_t len) {
    //printd(5, "is_prec str: '%s' len: %d strlen: %d\n", str, len, strlen(str));
    if (*str != '{') {
        return 0;
    }

    const char* p = str + 1;
    while (qore_isdigit(*p)) {
        ++p;
    }
    if (p == (str + 1) || *p != '}' || static_cast<size_t>(p - str + 1) != len) {
        return 0;
    }

    return static_cast<unsigned>(atoi(str + 1));
}

QoreNumberNode* QoreSerializable::deserializeNumberFromStream(StreamReader& reader, ExceptionSink* xsink) {
    QoreString tmp;
    if (readStringFromStream(reader, tmp, "arbitrary-precision number", xsink)) {
        return nullptr;
    }

    //printd(5, "QoreSerializable::deserializeNumberFromStream() tmp: '%s'\n", tmp.c_str());

    const char* val = tmp.c_str();
    bool sign = (*val == '-' || *val == '+');

    // check for @inf@ and @nan@
    if (!qore_ascii_strncasecmp(val + sign, "@nan@", 5) || !qore_ascii_strncasecmp(val + sign, "@inf@", 5)) {
        if (val[5 + sign] == 'n') {
            if (tmp.size() == static_cast<size_t>(6 + sign)) {
                return new QoreNumberNode(val);
            } else {
                unsigned prec = is_prec(val + sign + 6, tmp.size() - sign - 6);
                if (prec) {
                    return new QoreNumberNode(val, prec);
                }
            }
        }
        xsink->raiseException("DESERIALIZATION-ERROR", "invalid number string '%s' read from stream", tmp.c_str());
        return nullptr;
    }

    const char* p = strchr(val, '{');
    if (p) {
        unsigned prec = is_prec(p, tmp.size() - (p - val));
        //printd(5, "%s prec %d\n", val, prec);
        if (prec) {
            return new QoreNumberNode(val, prec);
        } else {
            xsink->raiseException("DESERIALIZATION-ERROR", "invalid number string '%s' read from stream", tmp.c_str());
            return nullptr;
        }
    }

    return new QoreNumberNode(val);
}

// absolute dates:
//   utc zones:    int epoch | int us | int offset
//   region zones: int epoch | int us | string region
DateTimeNode* QoreSerializable::deserializeAbsDateFromStream(StreamReader& reader, ExceptionSink* xsink) {
    // read in epoch
    int64 epoch = readIntFromStream(xsink, reader, "absolute date epoch", true);
    if (*xsink) {
        return nullptr;
    }

    int64 us = readIntFromStream(xsink, reader, "absolute date microseconds", true);
    if (*xsink) {
        return nullptr;
    }

    // read key type (must be string)
    qore_stream_type zt = static_cast<qore_stream_type>(reader.peekCheck(xsink));
    if (*xsink) {
        return nullptr;
    }

    if (!code_is_int(zt) && zt != qore_stream_type::UTF8_STRING) {
        xsink->raiseException("DESERIALIZATION-ERROR", "invalid absolute date zone type %d read from stream; "
            "expecting an integer or UTF-8 string type", (int)zt);
        return nullptr;
    }

    const AbstractQoreZoneInfo* zone;
    if (code_is_int(zt)) {
        // read UTC offset
        int64 seconds_east = readIntFromStream(xsink, reader, "absolute date UTC offset", true);
        if (*xsink) {
            return nullptr;
        }

        zone = QTZM.findCreateDataOffsetZone(seconds_east, xsink);
        if (*xsink) {
            return nullptr;
        }
    } else {
        // read string data type code
#ifdef DEBUG
        qore_stream_type code = static_cast<qore_stream_type>(reader.readi1(xsink));
#else
        reader.readi1(xsink);
#endif
        if (*xsink) {
            return nullptr;
        }
#ifdef DEBUG
        assert(code == qore_stream_type::UTF8_STRING);
#endif

        QoreString region;
        if (readStringFromStream(reader, region, "absolute date region", xsink)) {
            return nullptr;
        }

        // a zone named in data is a region or the local zone, never a path: a path raises the error of an unknown
        // region
        zone = QTZM.findDataRegion(region, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    //printd(5, "QoreSerializable::deserializeDateFromStream() epoch: " QLLD " us: %d zone: '%s'\n", epoch, us,
    //    AbstractQoreZoneInfo::getRegionName(zone));

    return DateTimeNode::makeAbsolute(zone, epoch, us);
}

// relative dates:
//   int size "P..."
DateTimeNode* QoreSerializable::deserializeRelDateFromStream(StreamReader& reader, ExceptionSink* xsink) {
    QoreString str;
    if (readStringFromStream(reader, str, "relative date", xsink)) {
        return nullptr;
    }
    str.prepend("P");

    return new DateTimeNode(str.c_str());
}

BinaryNode* QoreSerializable::deserializeBinaryFromStream(StreamReader& reader, ExceptionSink* xsink) {
    // read size
    int64 size = readIntFromStream(xsink, reader, "binary object size");
    if (*xsink) {
        return nullptr;
    }

    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    // read in the data in chunks: the memory grows with the data read, not with the size in the data
    int64 done = 0;
    int64 cap = 0;
    while (done < size) {
        int64 n = QORE_MIN(size - done, QORE_DESERIALIZE_CHUNK);
        if (done + n > cap) {
            cap = QORE_MIN(size, QORE_MAX(done + n, cap * 2));
            if (rv->preallocate(cap)) {
                xsink->raiseException("DESERIALIZATION-ERROR", "cannot allocate " QLLD " bytes for a binary object "
                    "of " QLLD " bytes", cap, size);
                return nullptr;
            }
        }
        if (reader.read(xsink, static_cast<char*>(const_cast<void*>(rv->getPtr())) + done, n) == -1) {
            raise_value_read_error(xsink, "binary object", size, done);
            return nullptr;
        }
        done += n;
    }
    return rv.release();
}
