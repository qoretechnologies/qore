/* indent-tabs-mode: nil -*- */
/*
    QoreValue.cpp

    NaN-boxed QoreValue implementation - 8 bytes instead of 16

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
#include <qore/QoreBigIntNode.h>
#include <qore/QoreBigFloatNode.h>
#include <qore/QoreEnumDecl.h>
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_enum_decl_private.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"

#include "qore/intern/QoreLogicalEqualsOperatorNode.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include <qore/QoreBufferNode.h>
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"

#include <bit>

// Type name constants
const char* qoreBoolTypeName = "bool";
const char* qoreIntTypeName = "integer";
const char* qoreFloatTypeName = "float";
const char* qoreCharTypeName = "char";

// ============================================================================
// Constructors
// ============================================================================

// Note: QoreValue() and QoreValue(bool) are now constexpr inline in header

QoreValue::QoreValue(int i) {
    set(static_cast<int64>(i));
}

QoreValue::QoreValue(unsigned int i) {
    set(static_cast<int64>(i));
}

QoreValue::QoreValue(long i) {
    set(static_cast<int64>(i));
}

QoreValue::QoreValue(unsigned long i) {
    set(static_cast<int64>(i));
}

QoreValue::QoreValue(unsigned long long i) {
    set(static_cast<int64>(i));
}

QoreValue::QoreValue(int64 i) {
    set(i);
}

QoreValue::QoreValue(double f) {
    set(f);
}

QoreValue::QoreValue(AbstractQoreNode* n) {
    set(n);
}

QoreValue::QoreValue(const AbstractQoreNode* n) {
    if (!n || n->getType() == NT_NOTHING) {
        bits = VAL_NOTHING;
    } else {
        bits = TAG_POINTER | (reinterpret_cast<uint64_t>(const_cast<AbstractQoreNode*>(n)) & PAYLOAD_MASK);
    }
}

// Note: Copy constructor is now constexpr defaulted in header

// ============================================================================
// Type checking
// ============================================================================

bool QoreValue::isNothing() const {
    if (bits == VAL_NOTHING) {
        return true;
    }
    if (isPointer()) {
        return is_nothing(getPointerUnsafe());
    }
    return false;
}

bool QoreValue::isNull() const {
    if (bits == VAL_NULL) {
        return true;
    }
    if (isPointer()) {
        return is_null(getPointerUnsafe());
    }
    return false;
}

bool QoreValue::isNullOrNothing() const {
    if (bits == VAL_NOTHING || bits == VAL_NULL) {
        return true;
    }
    if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return is_nothing(n) || is_null(n);
    }
    return false;
}

// ============================================================================
// Short string operations
// ============================================================================

bool QoreValue::tryMakeShortString(QoreValue& out, const char* str, size_t len) {
    if (len > SHORTSTR_MAX_BYTES) {
        return false;
    }

    // Encoding: bits 63-52 = 0xFFC (base tag), bits 51-48 = length (0-6)
    uint64_t tagWithLen = (0xFFCULL << 52) | (static_cast<uint64_t>(len) << 48);

    // Pack string bytes into bits 0-47 (big-endian for lexicographic comparison)
    uint64_t strBits = 0;
    for (size_t i = 0; i < len; i++) {
        strBits |= static_cast<uint64_t>(static_cast<unsigned char>(str[i])) << (40 - i * 8);
    }

    out.bits = tagWithLen | strBits;
    return true;
}

QoreValue QoreValue::makeShortString(const char* str, size_t len) {
    QoreValue v{};
    bool ok = tryMakeShortString(v, str, len);
    assert(ok && "String too long for inline storage");
    (void)ok;
    return v;
}

QoreValue QoreValue::makeStringValue(const char* str, size_t len, const QoreEncoding* enc) {
    if (!str) {
        str = "";
        len = 0;
    }

    const QoreEncoding* value_enc = enc ? enc : QCS_DEFAULT;
    if (value_enc == QCS_UTF8) {
        QoreValue v;
        if (tryMakeShortString(v, str, len)) {
            return v;
        }
    }
    return QoreValue(new QoreStringNode(str, len, value_enc));
}

QoreValue QoreValue::makeStringValue(const char* str, size_t len) {
    return makeStringValue(str, len, QCS_DEFAULT);
}

QoreValue QoreValue::makeStringValue(const char* str, const QoreEncoding* enc) {
    return makeStringValue(str, str ? strlen(str) : 0, enc);
}

QoreValue QoreValue::makeStringValue(const char* str) {
    return makeStringValue(str, str ? strlen(str) : 0, QCS_DEFAULT);
}

QoreValue QoreValue::makeStringValue(const std::string& str, const QoreEncoding* enc) {
    return makeStringValue(str.data(), str.size(), enc);
}

QoreValue QoreValue::makeStringValue(const std::string& str) {
    return makeStringValue(str.data(), str.size(), QCS_DEFAULT);
}

QoreValue QoreValue::makeUtf8StringValue(const char* str, size_t len) {
    return makeStringValue(str, len, QCS_UTF8);
}

QoreValue QoreValue::makeUtf8StringValue(const char* str) {
    return makeStringValue(str, str ? strlen(str) : 0, QCS_UTF8);
}

QoreValue QoreValue::makeChar(unsigned codepoint) {
    assert(isValidCharCodepoint(codepoint));
    QoreValue v;
    v.setChar(codepoint);
    return v;
}

QoreValue QoreValue::makeCharFromString(const QoreString& str, ExceptionSink* xsink) {
    if (!str.size()) {
        if (xsink) {
            xsink->raiseException("INVALID-CHAR-CONVERSION",
                "cannot convert an empty string to char; exactly one Unicode codepoint is required");
        }
        return QoreValue();
    }

    // a character has no bytes of its own in a stateful encoding (ex: ISO-2022-JP), so the character is decoded
    // from the text in UTF-8
    if (qore_string_private::get(str)->isStateful()) {
        ExceptionSink local_xsink;
        QoreString utf8(QCS_UTF8);
        if (qore_string_private::get(str)->statefulToUtf8(utf8, xsink ? xsink : &local_xsink)) {
            local_xsink.clear();
            return QoreValue();
        }
        return makeCharFromString(utf8, xsink);
    }

    unsigned clen = 0;
    unsigned codepoint = str.getUnicodePointFromBytePos(0, clen, xsink);
    if (xsink && *xsink) {
        return QoreValue();
    }
    if (clen != str.size()) {
        if (xsink) {
            xsink->raiseException("INVALID-CHAR-CONVERSION",
                "cannot convert a string with more than one Unicode codepoint to char");
        }
        return QoreValue();
    }
    if (!isValidCharCodepoint(codepoint)) {
        if (xsink) {
            xsink->raiseException("INVALID-CHAR-CONVERSION",
                "Unicode codepoint U+%08X exceeds maximum U+10FFFF", codepoint);
        }
        return QoreValue();
    }
    return makeChar(codepoint);
}

QoreValue QoreValue::makeCharFromStringAt(const QoreString& str, qore_offset_t offset, ExceptionSink* xsink) {
    TempString ch(str.substr(offset, 1, xsink));
    if (xsink && *xsink) {
        return QoreValue();
    }
    if (!ch) {
        return QoreValue();
    }
    return makeCharFromString(**ch, xsink);
}

QoreStringNode* QoreValue::makeCharString(unsigned codepoint, const QoreEncoding* enc, ExceptionSink* xsink) {
    if (!isValidCharCodepoint(codepoint)) {
        if (xsink) {
            xsink->raiseException("INVALID-CHAR-CONVERSION",
                "Unicode codepoint U+%08X exceeds maximum U+10FFFF", codepoint);
        }
        return nullptr;
    }

    QoreStringNode* rv = new QoreStringNode("", enc ? enc : QCS_UTF8);
    int err = xsink ? rv->concatUnicode(codepoint, xsink) : rv->concatUnicode(codepoint);
    if (err) {
        rv->deref();
        return nullptr;
    }
    return rv;
}

// ============================================================================
// Opaque references
// ============================================================================

QoreValue qore_value_ops::makeOpaqueIntern(AbstractQoreNode* n, uint64_t opaque_tag) {
    assert(n);
    uint64_t p = reinterpret_cast<uint64_t>(n);
    // the 48-bit payload must hold the whole pointer; this is the same assumption TAG_POINTER makes
    assert((p & ~QoreValue::PAYLOAD_MASK) == 0);
    n->ref();
    QoreValue rv;
    rv.bits = opaque_tag | (p & QoreValue::PAYLOAD_MASK);
    return rv;
}

void qore_value_ops::opaqueRegisterImpl(QoreValue* b) {
    // Registration is balanced against the strong references held THROUGH opaque values, not
    // against the number of assignments: every copy of an opaque value takes its own reference, so
    // every copy must take its own registration, or the first release would untrack a target that
    // other copies still hold.
    if (!b->isOpaque()) {
        return;
    }
    AbstractQoreNode* n = reinterpret_cast<AbstractQoreNode*>(b->payload());
    // an object knows its own Program; a hash or a list does not, so the Program responsible for
    // breaking a cycle through it is the one that created the reference
    QoreProgram* pgm = b->isOpaqueObject()
        ? static_cast<QoreObject*>(n)->getProgram()
        : getProgram();
    if (pgm) {
        qore_program_private::registerOpaqueTarget(n, pgm);
    }
}

void qore_value_ops::opaqueDeregisterImpl(QoreValue* b) {
    if (!b->isOpaque()) {
        return;
    }
    // the registry records the owning Program, so the release path needs only the target
    qore_program_private::deregisterOpaqueTarget(reinterpret_cast<AbstractQoreNode*>(b->payload()));
}

QoreValue QoreValue::makeOpaqueObject(QoreObject* o) {
    assert(o);
    QoreValue rv = qore_value_ops::makeOpaqueIntern(o, TAG_OPAQUE_OBJECT);
    // register with the owning Program so teardown can break any cycle this edge holds up; the
    // target is the key, so the matching release finds the same Program
    qore_value_ops(rv).opaqueRegister();
    return rv;
}

QoreValue QoreValue::makeOpaqueHash(QoreHashNode* h) {
    assert(h);
    QoreValue rv = qore_value_ops::makeOpaqueIntern(h, TAG_OPAQUE_HASH);
    qore_value_ops(rv).opaqueRegister();
    return rv;
}

QoreValue QoreValue::makeOpaqueList(QoreListNode* l) {
    assert(l);
    QoreValue rv = qore_value_ops::makeOpaqueIntern(l, TAG_OPAQUE_LIST);
    qore_value_ops(rv).opaqueRegister();
    return rv;
}

QoreObject* QoreValue::getOpaqueObject() const {
    assert(isOpaqueObject());
    return reinterpret_cast<QoreObject*>(payload());
}

QoreHashNode* QoreValue::getOpaqueHash() const {
    assert(isOpaqueHash());
    return reinterpret_cast<QoreHashNode*>(payload());
}

QoreListNode* QoreValue::getOpaqueList() const {
    assert(isOpaqueList());
    return reinterpret_cast<QoreListNode*>(payload());
}

QoreValue QoreValue::resolveIndirect() const {
    // An opaque reference reports its target's type through getType(), but it is not a plain
    // pointer value.  A caller doing what this accessor is for -- dispatch on getType(), then read
    // the node with get<T>() -- would get the type of a list and a null QoreListNode* back, and
    // dereference it.  Hand back the target as an ordinary value instead, so that no caller has to
    // know that opaque references exist at all.
    if (isOpaqueObject()) {
        return QoreValue(getOpaqueObject());
    }
    if (isOpaqueHash()) {
        return QoreValue(getOpaqueHash());
    }
    if (isOpaqueList()) {
        return QoreValue(getOpaqueList());
    }

    switch (getType()) {
        case NT_WEAKREF: {
            QoreObject* o = get<const WeakReferenceNode>()->get();
            // a weak reference does not keep its target alive, so it can already be deleted
            return o->isValid() ? QoreValue(o) : QoreValue();
        }
        // borrowed, as documented: the caller reads it while it knows that it is referenced (see
        // WeakListReferenceNode::borrow())
        case NT_WEAKREF_HASH:
            return QoreValue(get<const WeakHashReferenceNode>()->borrow());
        case NT_WEAKREF_LIST:
            return QoreValue(get<const WeakListReferenceNode>()->borrow());
        default:
            break;
    }
    return *this;
}

QoreValue QoreValue::resolveIndirectRef() const {
    // an opaque reference is resolved as in resolveIndirect(), with a reference of its own
    if (isOpaqueObject()) {
        return QoreValue(getOpaqueObject()).refSelf();
    }
    if (isOpaqueHash()) {
        return QoreValue(getOpaqueHash()).refSelf();
    }
    if (isOpaqueList()) {
        return QoreValue(getOpaqueList()).refSelf();
    }

    switch (getType()) {
        case NT_WEAKREF: {
            // the weak reference keeps the object allocated, but not referenced: a reference is taken only while
            // its count is not zero, as a reference taken once the last one was released would make an object
            // whose release has started reachable again
            QoreObject* o = get<const WeakReferenceNode>()->get();
            if (!o->optRef()) {
                return QoreValue();
            }
            if (!o->isValid()) {
                // the object has been deleted: its destructor has run, so the release of this reference runs none
                ExceptionSink xsink;
                o->deref(&xsink);
                return QoreValue();
            }
            return QoreValue(o);
        }
        // a new reference to the list or hash, or a new empty one that cannot be changed if its free has started
        // (qore#7198, qore#7231)
        case NT_WEAKREF_HASH:
            return QoreValue(get<const WeakHashReferenceNode>()->lock());
        case NT_WEAKREF_LIST:
            return QoreValue(get<const WeakListReferenceNode>()->lock());
        default:
            break;
    }
    return refSelf();
}

void QoreValue::getShortString(char* buf) const {
    assert(isShortString());
    size_t len = shortStringLen();
    for (size_t i = 0; i < len; i++) {
        buf[i] = static_cast<char>((bits >> (40 - i * 8)) & 0xFF);
    }
    buf[len] = '\0';
}

// ============================================================================
// Type conversions
// ============================================================================

// note: qore_plus_equals_int_operand_steps() in lib/QoreLib.cpp is a copy of these steps for the += operator (with a
// char converted as its one-character string); keep it in step when a value tag is added or a step changes
int64 QoreValue::getAsBigInt() const {
    if (isInt()) {
        return getInt();
    }
    if (isFloat()) {
        // saturated; NaN gives 0, as for a number (issue #6181)
        return q_float_to_int64(getDouble());
    }
    if (isBool()) {
        return getBool() ? 1 : 0;
    }
    if (isChar()) {
        return static_cast<int64>(getChar());
    }
    if (isEnum()) {
        return getEnumMember()->getValue().getAsBigInt();
    }
    if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getAsBigInt() : 0;
    }
    if (isShortString()) {
        // Convert short string to int
        char buf[8];
        getShortString(buf);
        return strtoll(buf, nullptr, 10);
    }
    return 0;
}

// note: qore_plus_equals_nonfloat_float_operand() in lib/QoreLib.cpp is a copy of these steps for the += operator
// (with a char converted as its one-character string); keep it in step when a value tag is added or a step changes
double QoreValue::getAsFloat() const {
    if (isFloat()) {
        return getDouble();
    }
    if (isInt()) {
        return static_cast<double>(getInt());
    }
    if (isBool()) {
        return getBool() ? 1.0 : 0.0;
    }
    if (isChar()) {
        return static_cast<double>(getChar());
    }
    if (isEnum()) {
        return getEnumMember()->getValue().getAsFloat();
    }
    if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getAsFloat() : 0.0;
    }
    if (isShortString()) {
        char buf[8];
        getShortString(buf);
        return strtod(buf, nullptr);
    }
    return 0.0;
}

bool QoreValue::getAsBool() const {
    if (isBool()) {
        return getBool();
    }
    if (isInt()) {
        return getInt() != 0;
    }
    if (isFloat()) {
        return getDouble() != 0.0;
    }
    if (isChar()) {
        return true;
    }
    if (isEnum()) {
        return getEnumMember()->getValue().getAsBool();
    }
    if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getAsBool() : false;
    }
    if (isShortString()) {
        // a short string has the same value as the same string in a QoreStringNode
        char buf[8];
        getShortString(buf);
        return qore_string_get_as_bool(buf, shortStringLen());
    }
    if (isNothing() || isNull()) {
        return false;
    }
    return false;
}

template <bool Strict>
static bool qore_get_as_bool_lexical(const QoreValue& value) {
    // Keep inline scalar conversions independent of native invocation context too.
    if (value.isBool()) {
        return value.getBool();
    }
    if (value.isInt()) {
        return value.getInt() != 0;
    }
    if (value.isFloat()) {
        return value.getDouble() != 0.0;
    }
    if (value.isEnum()) {
        return qore_get_as_bool_lexical<Strict>(value.getEnumMember()->getValue());
    }
    switch (value.getType()) {
        case NT_STRING: {
            auto convert = [](const char* text, size_t size) -> bool {
                return Strict ? q_strtod(text) != 0.0
                    : size && (size != 1 || text[0] != '0');
            };
            if (value.isShortString()) {
                char text[8];
                value.getShortString(text);
                return convert(text, value.shortStringLen());
            }
            return QoreAsciiCompatStringHelper::withText(*value.get<const QoreStringNode>(), convert);
        }
        case NT_LIST:
            return !Strict && !value.get<const QoreListNode>()->empty();
        case NT_HASH:
            return !Strict && !value.get<const QoreHashNode>()->empty();
        case NT_BINARY:
            return !Strict && !value.get<const BinaryNode>()->empty();
        case NT_BUFFER:
            return !Strict && !value.get<const QoreBufferNode>()->empty();
        case NT_OBJECT:
            return !Strict && qore_object_ops(value.get<const QoreObject>()).getAsBoolDefault();
        case NT_WEAKREF: {
            const QoreObject* target = value.get<const WeakReferenceNode>()->get();
            return !Strict && target->isValid() && qore_object_ops(target).getAsBoolDefault();
        }
        // the size of a list or hash, read with a reference of its own, as another thread can free it meanwhile; a
        // freed container reads as empty (qore#7375; see WeakListReferenceNode::getAsBoolImpl())
        case NT_WEAKREF_LIST: {
            if (Strict) {
                return false;
            }
            ExceptionSink xsink;
            ReferenceHolder<QoreListNode> l(value.get<const WeakListReferenceNode>()->lock(), &xsink);
            return !l->empty();
        }
        case NT_WEAKREF_HASH: {
            if (Strict) {
                return false;
            }
            ExceptionSink xsink;
            ReferenceHolder<QoreHashNode> h(value.get<const WeakHashReferenceNode>()->lock(), &xsink);
            return !h->empty();
        }
        case NT_FUNCREF:
        case NT_RUNTIME_CLOSURE:
            return !Strict;
        default:
            // The remaining value types have no compatibility-dependent boolean conversion.
            return value.getAsBool();
    }
}

bool LexicalSemanticPolicy::getAsBoolDefault(const QoreValue& value) {
    return qore_get_as_bool_lexical<false>(value);
}

bool LexicalSemanticPolicy::getAsBoolStrict(const QoreValue& value) {
    return qore_get_as_bool_lexical<true>(value);
}

bool LexicalSemanticPolicy::getAsBool(const QoreValue& value) const {
    return strictBoolean() ? qore_get_as_bool_lexical<true>(value) : qore_get_as_bool_lexical<false>(value);
}

// ============================================================================
// QoreValue API
// ============================================================================

//! The type of an enum value: the type of its value
/** Out of line, so that QoreValue::getType() keeps no value on its stack and needs no stack frame (and no stack
    protector check) for the other kinds of value (qore#7936)
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD qore_type_t qore_enum_value_type(const QoreValue& v) {
    return v.getEnumMember()->getValue().getType();
}

qore_type_t QoreValue::getType() const {
    // the tags of a node and an integer first, the types of most of the values that the runtime checks (#7006): no
    // other kind of value has either tag (an encoded double, a special value, a short string, an opaque value and an
    // enum have tags of their own), so the type is the one that the tests below give
    const uint64_t t = tag();
    if (t == TAG_POINTER) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getType() : NT_NOTHING;
    }
    if (t == TAG_INT48) {
        return NT_INT;
    }
    // no value, the most frequent value after those (an unassigned value, the result of a call that returns nothing),
    // and an opaque value, which holds a node as a pointer value does; after the opaque test the value is not a
    // pointer value, so it is no value or null only as VAL_NOTHING or VAL_NULL, which isNothing() and isNull() were
    // called for (qore#7936)
    if (bits == VAL_NOTHING) {
        return NT_NOTHING;
    }
    if (isOpaque()) {
        AbstractQoreNode* n = getPointerUnsafe();
        return n ? n->getType() : NT_NOTHING;
    }
    if (isFloat()) {
        return NT_FLOAT;
    }
    if (isBool()) {
        return NT_BOOLEAN;
    }
    if (isChar()) {
        return NT_CHAR;
    }
    if (isEnum()) {
        // Return the base type for C++ dispatch compatibility
        return qore_enum_value_type(*this);
    }
    if (bits == VAL_NULL) {
        return NT_NULL;
    }
    if (isShortString()) {
        return NT_STRING;
    }
    return NT_NOTHING;
}

const char* QoreValue::getTypeName() const {
    if (isFloat()) {
        return qoreFloatTypeName;
    }
    if (isInt()) {
        return qoreIntTypeName;
    }
    if (isBool()) {
        return qoreBoolTypeName;
    }
    if (isChar()) {
        return qoreCharTypeName;
    }
    if (isEnum()) {
        // Return base type name for internal use / backward compatibility
        return getEnumMember()->getValue().getTypeName();
    }
    if (isShortString()) {
        return "string";
    }
    if (isNull()) {
        return "NULL";
    }
    if (isPointer()) {
        return get_type_name(getPointerUnsafe());
    }
    return "nothing";
}

AbstractQoreNode* QoreValue::getInternalNode() {
    if (isEnum()) {
        return getEnumMember()->getValue().getInternalNode();
    }
    return isPointer() ? getPointerUnsafe() : nullptr;
}

const AbstractQoreNode* QoreValue::getInternalNode() const {
    if (isEnum()) {
        return getEnumMember()->getValue().getInternalNode();
    }
    return isPointer() ? getPointerUnsafe() : nullptr;
}

bool QoreValue::isValue() const {
    // Match old behavior: NOTHING is not considered a "value" for constant folding
    // In the old implementation, NOTHING was represented as QV_Node with v.n=nullptr,
    // and isValue() returned false for it
    if (isNothing()) {
        return false;
    }
    if (!isPointer()) {
        return true;
    }
    AbstractQoreNode* n = getPointerUnsafe();
    return n && n->is_value();
}

bool QoreValue::needsEval() const {
    if (!isPointer()) {
        return false;
    }
    AbstractQoreNode* n = getPointerUnsafe();
    return n && n->needs_eval();
}

bool QoreValue::hasEffect() const {
    if (!isPointer()) {
        return false;
    }
    AbstractQoreNode* n = getPointerUnsafe();
    return n && node_has_effect(n);
}

bool QoreValue::isScalar() const {
    // NOTHING and NULL are not scalars, whether NULL is held inline or as the QoreNullNode
    if (isNullOrNothing()) {
        return false;
    }
    if (!isPointer()) {
        return true;  // int, float, bool, char, short string are all scalar
    }
    qore_type_t t = getType();
    return t == NT_STRING || t == NT_NUMBER;
}

bool QoreValue::isConstant() const {
    qore_type_t t = getType();
    return (t >= NT_NOTHING && t <= NT_NUMBER) || t == NT_CHAR;
}

bool QoreValue::hasNode() const {
    return isPointer() && getPointerUnsafe() != nullptr;
}

bool QoreValue::isReferenceCounted() const {
    if (isEnum()) {
        return true;
    }
    AbstractQoreNode* n = getOwnedNodeIntern();
    return n && n->isReferenceCounted();
}

bool QoreValue::derefCanThrowException() const {
    AbstractQoreNode* n = getOwnedNodeIntern();
    if (!n) {
        return false;
    }
    qore_type_t t = n->getType();
    // References can own a closure variable, and call-reference wrappers can own a closure. Releasing their last
    // reference can therefore run an object's destructor just as releasing a container can.
    return t == NT_OBJECT || t == NT_HASH || t == NT_LIST || t == NT_CLOSURE || t == NT_RUNTIME_CLOSURE
        || t == NT_REFERENCE || t == NT_FUNCREF;
}

// ============================================================================
// Comparison operations
QoreValue QoreValue::getEnumBaseValue() const {
    assert(isEnum());
    return getEnumMember()->getValue();
}

// ============================================================================

bool QoreValue::isEqualHard(const QoreValue& other) const {
    return qore_value_ops(this).isEqualHardIntern(other, nullptr);
}

bool QoreValue::isEqualHard(const QoreValue& other, ExceptionSink* xsink) const {
    assert(xsink);
    return qore_value_ops(this).isEqualHardIntern(other, xsink);
}

// xsink is null when an exception raised while comparing nodes is to be discarded
bool qore_value_ops::isEqualHardInternImpl(QoreValue* b, const QoreValue& other, ExceptionSink* xsink) {
    // Fast path: identical bits (but not for floats due to NaN != NaN)
    if (b->bits == other.bits) {
        // Must check for NaN - two identical NaN values are not equal per IEEE 754
        if (b->isFloat()) {
            double v = b->getAsFloat();
            return v == v;  // NaN != NaN, so this returns false for NaN
        }
        return true;
    }

    // TAG_ENUM hard comparison: enums are only === to the same enum member
    if (b->isEnum() || other.isEnum()) {
        if (b->isEnum() && other.isEnum()) {
            return b->getEnumMember() == other.getEnumMember();
        }
        // enum !== non-enum (strict type safety)
        return false;
    }

    // Get types
    qore_type_t t = b->getType();
    if (t != other.getType()) {
        return false;
    }

    switch (t) {
        case NT_INT:
            return b->getAsBigInt() == other.getAsBigInt();
        case NT_BOOLEAN:
            return b->getAsBool() == other.getAsBool();
        case NT_FLOAT: {
            // Handle -0.0 == 0.0 and NaN != NaN
            double a = b->getAsFloat();
            double b = other.getAsFloat();
            return a == b;
        }
        case NT_CHAR:
            return b->getChar() == other.getChar();
        case NT_STRING: {
            // Short strings have identical bits when equal.  If only one side
            // is inline, compare string contents instead of falling through to
            // pointer-only node comparison.
            if (b->isShortString() && other.isShortString()) {
                return false;
            }
            // an encoding conversion error means that the strings are not equal
            ExceptionSink str_xsink;
            QoreStringNodeValueHelper lhs(*b);
            QoreStringNodeValueHelper rhs(other);
            const QoreStringNode* lstr = *lhs;
            const QoreStringNode* rstr = *rhs;
            bool rv = lstr && rstr && lstr->equalSoft(*rstr, &str_xsink);
            str_xsink.clear();
            return rv;
        }
        case NT_NOTHING:
        case NT_NULL:
            return true;
        default:
            break;
    }

    // Node comparison
    if (b->isPointer() && other.isPointer()) {
        if (!xsink) {
            // the values are not equal if an exception is raised
            ExceptionSink local_xsink;
            bool rv = !compareHard(b->getPointerUnsafe(), other.getPointerUnsafe(), &local_xsink);
            if (local_xsink) {
                local_xsink.clear();
                return false;
            }
            return rv;
        }
        bool rv = !compareHard(b->getPointerUnsafe(), other.getPointerUnsafe(), xsink);
        return rv && !*xsink;
    }

    return false;
}

bool QoreValue::isEqualSoft(const QoreValue& other, ExceptionSink* xsink) const {
    return QoreLogicalEqualsOperatorNode::softEqualNative(*this, other, xsink);
}

bool QoreValue::isEqualValue(const QoreValue& other) const {
    // Check if exactly the same value (for nodes, same pointer)
    return bits == other.bits;
}

// ============================================================================
// Value assignment and manipulation
// ============================================================================

void QoreValue::set(const QoreValue& val) {
    bits = val.bits;
}

void QoreValue::set(AbstractQoreNode* n) {
    if (!n || n == &Nothing || n->getType() == NT_NOTHING) {
        bits = VAL_NOTHING;
    } else {
        bits = TAG_POINTER | (reinterpret_cast<uint64_t>(n) & PAYLOAD_MASK);
    }
}

void QoreValue::set(double f) {
    // the bits of the double (a bit cast, not memcpy(), which a fortified C library checks; see QoreJITIncludes.h)
    uint64_t double_bits = std::bit_cast<uint64_t>(f);

    // Doubles whose encoding (raw bits + DOUBLE_ENCODE_OFFSET) would land in a value tag must be
    // stored as a QoreBigFloatNode: bits >= 0xFFF8000000000000 (negative NaNs) would reach TAG_INT48
    // and above, and the finite negative doubles from 0xFFBF000000000000 up to 0xFFDF000000000000
    // would be read back as short strings or opaque references.
    if (rawDoubleCollidesWithTag(double_bits)) {
        QoreBigFloatNode* n = new QoreBigFloatNode(f);
        bits = TAG_POINTER | (reinterpret_cast<uint64_t>(n) & PAYLOAD_MASK);
    } else {
        // Normal inline encoding
        bits = double_bits + DOUBLE_ENCODE_OFFSET;
    }
}

void QoreValue::setLargeInt(int64 i) {
    // Allocate a QoreBigIntNode for large integers
    QoreBigIntNode* n = new QoreBigIntNode(i);
    bits = TAG_POINTER | (reinterpret_cast<uint64_t>(n) & PAYLOAD_MASK);
}

void QoreValue::clear() {
    bits = VAL_NOTHING;
}

void QoreValue::discard(ExceptionSink* xsink) {
    if (isEnum()) {
        getEnumMember()->deref();
        bits = VAL_NOTHING;
        return;
    }
    // an opaque reference owns its payload exactly like a pointer value does
    AbstractQoreNode* n = getOwnedNodeIntern();
    if (n) {
        qore_value_ops(this).opaqueDeregister();
        n->deref(xsink);
    }
    bits = VAL_NOTHING;
}

AbstractQoreNode* QoreValue::assign(const QoreValue& n) {
    AbstractQoreNode* rv = takeIfNode();
    bits = n.bits;
    return rv;
}

AbstractQoreNode* QoreValue::assign(AbstractQoreNode* n) {
    AbstractQoreNode* rv = takeIfNode();
    set(n);
    return rv;
}

AbstractQoreNode* QoreValue::assign(int64 n) {
    AbstractQoreNode* rv = takeIfNode();
    set(n);
    return rv;
}

AbstractQoreNode* QoreValue::assign(double n) {
    AbstractQoreNode* rv = takeIfNode();
    set(n);
    return rv;
}

AbstractQoreNode* QoreValue::assign(bool n) {
    AbstractQoreNode* rv = takeIfNode();
    set(n);
    return rv;
}

AbstractQoreNode* QoreValue::assignNothing() {
    AbstractQoreNode* rv = takeIfNode();
    bits = VAL_NOTHING;
    return rv;
}

void QoreValue::swap(QoreValue& val) {
    uint64_t tmp = bits;
    bits = val.bits;
    val.bits = tmp;
}

void QoreValue::sanitize() {
    // an opaque reference must keep its representation: converting it would make the edge visible
    // to the collector again
    if (!isPointer() || isOpaque()) {
        return;
    }
    AbstractQoreNode* n = getPointerUnsafe();
    if (!n) {
        bits = VAL_NOTHING;
        return;
    }

    // Try to convert node to inline representation
    qore_type_t t = n->getType();
    switch (t) {
        case NT_INT: {
            int64 i = n->getAsBigInt();
            if (fitsInline(i)) {
                n->deref(nullptr);
                set(i);
            }
            break;
        }
        case NT_FLOAT: {
            double f = n->getAsFloat();
            n->deref(nullptr);
            set(f);
            break;
        }
        case NT_BOOLEAN: {
            bool b = n->getAsBool();
            n->deref(nullptr);
            set(b);
            break;
        }
        case NT_NOTHING: {
            n->deref(nullptr);
            bits = VAL_NOTHING;
            break;
        }
        case NT_NULL: {
            n->deref(nullptr);
            bits = VAL_NULL;
            break;
        }
        case NT_STRING: {
            // Try to convert short strings to inline
            // note: safe; n is the node that this value holds
            QoreStringNode* str = reinterpret_cast<QoreStringNode*>(n);
            size_t len = str->size();
            if (len <= SHORTSTR_MAX_BYTES && str->getEncoding() == QCS_UTF8) {
                QoreValue shortStr;
                if (tryMakeShortString(shortStr, str->c_str(), len)) {
                    n->deref(nullptr);
                    bits = shortStr.bits;
                }
            }
            break;
        }
        default:
            // Keep as pointer
            break;
    }
}

// ============================================================================
// Reference counting
// ============================================================================

void QoreValue::ref() const {
    if (isEnum()) {
        getEnumMember()->ref();
        return;
    }
    // an opaque reference owns its payload exactly like a pointer value does
    AbstractQoreNode* n = getOwnedNodeIntern();
    if (n) {
        n->ref();
        qore_value_ops(this).opaqueRegister();
    }
}

QoreValue QoreValue::refSelf() const {
    ref();
    return *this;
}

QoreValue QoreValue::makeEnum(const QoreEnumMember* member) {
    member->ref();
    return makeEnumBorrowed(member);
}

// ============================================================================
// Node operations
// ============================================================================

AbstractQoreNode* QoreValue::takeNode() {
    assert(isPointer());
    return takeNodeIntern();
}

AbstractQoreNode* QoreValue::takeNodeIntern() {
    assert(isPointer());
    AbstractQoreNode* rv = getPointerUnsafe();
    // the reference is leaving the opaque representation, so it is no longer an edge the collector
    // must be told about
    qore_value_ops(this).opaqueDeregister();
    bits = VAL_NOTHING;
    return rv;
}

AbstractQoreNode* QoreValue::takeIfNode() {
    // Enum declarations contain scalar values only; releasing one cannot run a Qore destructor.
    if (isEnum()) {
        discard(nullptr);
        return nullptr;
    }
    // an opaque reference owns its payload, so it must be handed to the caller for dereferencing;
    // assign() uses this to release the value being overwritten
    if (!isPointer()) {
        return nullptr;
    }
    return takeNodeIntern();
}

// ============================================================================
// String conversion
// ============================================================================

int QoreValue::getAsString(QoreString& str, int format_offset, ExceptionSink* xsink) const {
    if (isEnum()) {
        return getEnumMember()->getValue().getAsString(str, format_offset, xsink);
    }
    if (isNothing()) {
        qore_string_private::get(str)->concatAsciiName(
            (format_offset == FMT_YAML_SHORT || format_offset <= FMT_YAML_LONG)
                ? YamlNullString : NothingTypeString);
        return 0;
    }
    if (isNull()) {
        qore_string_private::get(str)->concatAsciiName(NullTypeString);
        return 0;
    }

    if (isInt()) {
        str.sprintf(QLLD, getInt());
    } else if (isBool()) {
        qore_string_private::get(str)->concatAsciiName(getBool() ? TrueString : FalseString);
    } else if (isChar()) {
        SimpleRefHolder<QoreStringNode> ch(makeCharString(getChar(), QCS_UTF8, xsink));
        if (!ch) {
            return -1;
        }
        // the YAML formats also escape control characters (qore#301)
        if (q_yaml_format(format_offset)) {
            str.concat('c');
            return q_concat_yaml_quoted(str, **ch, '\'', xsink);
        }
        str.concat("c'");
        str.concatEscape(*ch, '\'', '\\', xsink);
        if (xsink && *xsink) {
            return -1;
        }
        str.concat('\'');
    } else if (isFloat()) {
        double val = getDouble();
        // in the YAML formats, non-finite values must be rendered as ".nan", ".inf", and "-.inf"
        if (!q_yaml_format(format_offset) || !q_concat_yaml_nonfinite(str, val)) {
            size_t offset = str.size();
            str.sprintf("%.9g", val);
            q_fix_decimal(&str, offset);
        }
    } else if (isShortString()) {
        char buf[8];
        getShortString(buf);
        QoreString tmp(buf, shortStringLen(), QCS_UTF8);
        // the YAML formats also escape control characters (qore#301)
        if (q_yaml_format(format_offset)) {
            return q_concat_yaml_quoted(str, tmp, '"', xsink);
        }
        str.concat('"');
        str.concatEscape(&tmp, '\"', '\\', xsink);
        if (xsink && *xsink) {
            return -1;
        }
        str.concat('"');
    } else if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        if (n) {
            return n->getAsString(str, format_offset, xsink);
        }
    }
    return 0;
}

QoreString* QoreValue::getAsString(bool& del, int format_offset, ExceptionSink* xsink) const {
    if (isEnum()) {
        return getEnumMember()->getValue().getAsString(del, format_offset, xsink);
    }
    if (isNothing()) {
        del = false;
        return (format_offset == FMT_YAML_SHORT || format_offset <= FMT_YAML_LONG)
            ? &YamlNullString : &NothingTypeString;
    }
    if (isNull()) {
        del = false;
        return &NullTypeString;
    }

    if (isInt()) {
        del = true;
        return new QoreStringMaker(QLLD, getInt());
    }
    if (isBool()) {
        del = false;
        return getBool() ? &TrueString : &FalseString;
    }
    if (isChar()) {
        del = true;
        // the YAML formats render a char as an escaped char literal, as they do when it is in a container (qore#301)
        if (q_yaml_format(format_offset)) {
            std::unique_ptr<QoreString> rv(new QoreString(QCS_UTF8));
            if (getAsString(*rv, format_offset, xsink)) {
                return nullptr;
            }
            return rv.release();
        }
        QoreString* rv = new QoreString("", QCS_UTF8);
        if (rv->concatUnicode(getChar(), xsink)) {
            delete rv;
            return nullptr;
        }
        return rv;
    }
    if (isFloat()) {
        del = true;
        double val = getDouble();
        // in the YAML formats, non-finite values must be rendered as ".nan", ".inf", and "-.inf"
        if (q_yaml_format(format_offset)) {
            std::unique_ptr<QoreString> rv(new QoreString);
            if (q_concat_yaml_nonfinite(*rv, val)) {
                return rv.release();
            }
        }
        return q_fix_decimal(new QoreStringMaker("%.9g", val), 0);
    }
    if (isShortString()) {
        del = true;
        QoreString* rv = new QoreString(QCS_UTF8);
        if (getAsString(*rv, format_offset, xsink)) {
            delete rv;
            return nullptr;
        }
        return rv;
    }
    if (isPointer()) {
        AbstractQoreNode* n = getPointerUnsafe();
        if (n) {
            return n->getAsString(del, format_offset, xsink);
        }
    }
    del = false;
    return &NothingTypeString;
}

// ============================================================================
// Evaluation
// ============================================================================

QoreValue QoreValue::eval(ExceptionSink* xsink) const {
    if (!isPointer()) {
        return refSelf();
    }
    AbstractQoreNode* n = getPointerUnsafe();
    if (!n) {
        return *this;
    }
    // Need to use internal evaluation - AbstractQoreNode::eval returns QoreValue
    // which is now the new NaN-boxed type
    bool needs_deref = true;
    QoreValue result = n->eval(needs_deref, xsink);
    // If needs_deref is false, the node returned itself without adding a reference.
    // Since the caller of this single-arg version expects a referenced value,
    // we need to add a reference.
    if (!needs_deref) {
        result.ref();
    }
    return result;
}

QoreValue QoreValue::eval(bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref == true);
    if (!isPointer()) {
        needs_deref = false;
        return *this;
    }
    AbstractQoreNode* n = getPointerUnsafe();
    if (!n) {
        needs_deref = false;
        return *this;
    }
    return n->eval(needs_deref, xsink);
}

QoreValue qore_value_ops::evalImpl(QoreValue* b, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) {
    assert(needs_deref == true);
    if (!b->isPointer()) {
        needs_deref = false;
        return *b;
    }
    AbstractQoreNode* n = b->getPointerUnsafe();
    if (!n) {
        needs_deref = false;
        return *b;
    }
    return qore_abstract_node_ops(n).eval(rc, needs_deref, xsink);
}

// ============================================================================
// Type information
// ============================================================================

const QoreTypeInfo* QoreValue::getTypeInfo() const {
    if (isFloat()) {
        return floatTypeInfo;
    }
    if (isInt()) {
        return bigIntTypeInfo;
    }
    if (isBool()) {
        return boolTypeInfo;
    }
    if (isChar()) {
        return charTypeInfo;
    }
    if (isEnum()) {
        return getEnumMember()->getEnumDecl()->getTypeInfo();
    }
    if (isShortString()) {
        return stringTypeInfo;
    }
    // NULL held inline has the type of the QoreNullNode, not "nothing"
    if (bits == VAL_NULL) {
        return nullTypeInfo;
    }
    if (isPointer()) {
        return getTypeInfoForValue(getPointerUnsafe());
    }
    return nothingTypeInfo;
}

const QoreTypeInfo* QoreValue::getFullTypeInfo() const {
    if (isEnum()) {
        return getEnumMember()->getEnumDecl()->getTypeInfo();
    }
    qore_type_t t = getType();
    if (t == NT_OBJECT && isPointer()) {
        const QoreObject* obj = reinterpret_cast<const QoreObject*>(getPointerUnsafe());
        if (obj) {
            return obj->getClass()->getTypeInfo();
        }
    }
    if (t == NT_HASH && isPointer()) {
        const QoreHashNode* h = reinterpret_cast<const QoreHashNode*>(getPointerUnsafe());
        if (h) {
            // Check for hashdecl first (typed hash with specific structure)
            const TypedHashDecl* thd = h->getHashDecl();
            if (thd) {
                return thd->getTypeInfo();
            }
            // Check for complex type info (e.g., hash<StatInfo> from cast expressions)
            const QoreTypeInfo* complex_type = qore_hash_private::get(*h)->complexTypeInfo;
            if (complex_type) {
                return complex_type;
            }
        }
    }
    if (t == NT_LIST && isPointer()) {
        const QoreListNode* l = reinterpret_cast<const QoreListNode*>(getPointerUnsafe());
        if (l) {
            const QoreTypeInfo* complex_type = qore_list_private::get(*l)->complexTypeInfo;
            if (complex_type) {
                return complex_type;
            }
        }
    }
    if (t == NT_BUFFER && isPointer()) {
        const QoreBufferNode* b = reinterpret_cast<const QoreBufferNode*>(getPointerUnsafe());
        if (b) {
            return b->getTypeInfo();
        }
    }
    return getTypeInfo();
}

const char* QoreValue::getFullTypeName() const {
    if (isEnum()) {
        return QoreTypeInfo::getName(getEnumMember()->getEnumDecl()->getTypeInfo());
    }
    if (isFloat()) {
        return qoreFloatTypeName;
    }
    if (isInt()) {
        return qoreIntTypeName;
    }
    if (isBool()) {
        return qoreBoolTypeName;
    }
    if (isChar()) {
        return qoreCharTypeName;
    }
    if (isShortString()) {
        return "string";
    }
    if (isNull()) {
        return "NULL";
    }
    if (isPointer()) {
        return get_full_type_name(getPointerUnsafe());
    }
    return "nothing";
}

const char* QoreValue::getFullTypeName(bool with_namespaces) const {
    if (isEnum()) {
        const QoreTypeInfo* ti = getEnumMember()->getEnumDecl()->getTypeInfo();
        return with_namespaces ? QoreTypeInfo::getPath(ti) : QoreTypeInfo::getName(ti);
    }
    if (isFloat()) {
        return qoreFloatTypeName;
    }
    if (isInt()) {
        return qoreIntTypeName;
    }
    if (isBool()) {
        return qoreBoolTypeName;
    }
    if (isChar()) {
        return qoreCharTypeName;
    }
    if (isShortString()) {
        return "string";
    }
    if (isNull()) {
        return "NULL";
    }
    if (isPointer()) {
        return get_full_type_name(getPointerUnsafe(), with_namespaces);
    }
    return "nothing";
}

const char* QoreValue::getFullTypeName(bool with_namespaces, QoreString& scratch) const {
    if (isEnum()) {
        const QoreTypeInfo* ti = getEnumMember()->getEnumDecl()->getTypeInfo();
        return with_namespaces ? QoreTypeInfo::getPath(ti) : QoreTypeInfo::getName(ti);
    }
    if (isFloat()) {
        return qoreFloatTypeName;
    }
    if (isInt()) {
        return qoreIntTypeName;
    }
    if (isBool()) {
        return qoreBoolTypeName;
    }
    if (isChar()) {
        return qoreCharTypeName;
    }
    if (isShortString()) {
        return "string";
    }
    if (isNull()) {
        return "NULL";
    }
    if (isPointer()) {
        return get_full_type_name(getPointerUnsafe(), with_namespaces, scratch);
    }
    return "nothing";
}

// ============================================================================
// Operators
// ============================================================================

// Note: operator= and operator bool are now inline in header

// ============================================================================
// RAII Helper Classes
// ============================================================================

ValueHolder::~ValueHolder() {
    v.discard(xsink);
}

QoreValue ValueHolder::getReferencedValue() {
    return v.refSelf();
}

QoreValue ValueHolder::release() {
    if (v.isPointer()) {
        return QoreValue(v.takeNodeIntern());
    }
    QoreValue rv = v;
    v.clear();
    return rv;
}

ValueOptionalRefHolder::~ValueOptionalRefHolder() {
    if (needs_deref) {
        v.discard(xsink);
    }
}

void ValueOptionalRefHolder::ensureReferencedValue() {
    if (!needs_deref) {
        needs_deref = true;
        v.ref();
    }
}

QoreValue ValueOptionalRefHolder::getReferencedValue() {
    if (needs_deref) {
        needs_deref = false;
        return v;
    }
    return v.refSelf();
}

QoreValue ValueOptionalRefHolder::takeReferencedValue() {
    if (v.isPointer()) {
        if (needs_deref) {
            needs_deref = false;
            return QoreValue(v.takeNodeIntern());
        }
        AbstractQoreNode* n = v.getPointerUnsafe();
        if (n) {
            n->ref();
        }
        return QoreValue(v.takeNodeIntern());
    }
    if (needs_deref) {
        needs_deref = false;
    } else {
        v.ref();
    }
    return v;
}

ValueEvalRefHolder::ValueEvalRefHolder(ExceptionSink* xs)
    : ValueOptionalRefHolder(xs) {
}

// Backwards-compatible constructor that gets RuntimeConfig from TLS
ValueEvalRefHolder::ValueEvalRefHolder(const AbstractQoreNode* exp, ExceptionSink* xs)
    : ValueOptionalRefHolder(xs) {
    RuntimeConfig& rc = rc_get_current_ref();
    qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

// Backwards-compatible constructor that gets RuntimeConfig from TLS
ValueEvalRefHolder::ValueEvalRefHolder(const QoreValue exp, ExceptionSink* xs)
    : ValueOptionalRefHolder(xs) {
    RuntimeConfig& rc = rc_get_current_ref();
    qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

ValueEvalRefHolder::ValueEvalRefHolder(RuntimeConfig& rc, const AbstractQoreNode* exp, ExceptionSink* xs)
    : ValueOptionalRefHolder(xs) {
    qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

ValueEvalRefHolder::ValueEvalRefHolder(RuntimeConfig& rc, const QoreValue exp, ExceptionSink* xs)
    : ValueOptionalRefHolder(xs) {
    qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

int qore_value_eval_ref_holder_ops::evalInternImpl(ValueEvalRefHolder* b, RuntimeConfig& rc, const AbstractQoreNode* exp) {
    if (!exp) {
        b->needs_deref = false;
        return 0;
    }
    b->needs_deref = true;
    b->v = qore_abstract_node_ops(exp).eval(rc, b->needs_deref, b->xsink);
    return b->xsink && *b->xsink ? -1 : 0;
}

int qore_value_eval_ref_holder_ops::evalInternImpl(ValueEvalRefHolder* b, RuntimeConfig& rc, const QoreValue& exp) {
    b->needs_deref = true;
    b->v = qore_value_ops(exp).eval(rc, b->needs_deref, b->xsink);
    return b->xsink && *b->xsink ? -1 : 0;
}

// Backwards-compatible eval that gets RuntimeConfig from TLS
int ValueEvalRefHolder::eval(const AbstractQoreNode* exp) {
    v.discard(xsink);
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

// Backwards-compatible eval that gets RuntimeConfig from TLS
int ValueEvalRefHolder::eval(const QoreValue exp) {
    v.discard(xsink);
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_value_eval_ref_holder_ops(this).evalIntern(rc, exp);
}

int qore_value_eval_ref_holder_ops::evalImpl(ValueEvalRefHolder* b, RuntimeConfig& rc, const AbstractQoreNode* exp) {
    b->v.discard(b->xsink);
    return qore_value_eval_ref_holder_ops(b).evalIntern(rc, exp);
}

int qore_value_eval_ref_holder_ops::evalImpl(ValueEvalRefHolder* b, RuntimeConfig& rc, const QoreValue exp) {
    b->v.discard(b->xsink);
    return qore_value_eval_ref_holder_ops(b).evalIntern(rc, exp);
}

ValueEvalOptimizedRefHolder::ValueEvalOptimizedRefHolder(const QoreValue& exp, ExceptionSink* xs)
    : ValueEvalRefHolder(xs) {
    eval(exp);
}

ValueEvalOptimizedRefHolder::ValueEvalOptimizedRefHolder(ExceptionSink* xs)
    : ValueEvalRefHolder(xs) {
}

int ValueEvalOptimizedRefHolder::eval(const QoreValue& exp) {
    if (!exp.needsEval()) {
        needs_deref = false;
        v = exp;
        return 0;
    }
    this->needs_deref = true;
    bool local_nd = true;
    v = exp.eval(local_nd, xsink);
    this->needs_deref = local_nd;
    return xsink && *xsink ? -1 : 0;
}
