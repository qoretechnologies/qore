/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreValue.h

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

#ifndef _QORE_QOREVALUE_H
#define _QORE_QOREVALUE_H

#include <qore/common.h>
#include <qore/node_types.h>

#include <cstdint>
#include <cstring>
#include <cassert>
#include <type_traits>
#include <string>

// ============================================================================
// Legacy type definitions - kept for QoreLValue and binary module compatibility
// ============================================================================

typedef unsigned char valtype_t;

//! @defgroup QoreValue type constants
/** the possible values for QoreValue::type (legacy - use type checking methods instead)
 */
///@{
#define QV_Bool  (valtype_t)0  //!< for boolean values
#define QV_Int   (valtype_t)1  //!< for integer values
#define QV_Float (valtype_t)2  //!< for floating-point values
#define QV_Node  (valtype_t)3  //!< for heap-allocated values
#define QV_Ref   (valtype_t)4  //!< for references (when used with lvalues)
#define QV_Enum  (valtype_t)5  //!< for enum values (stores const QoreEnumMember*)
#define QV_Value (valtype_t)6  //!< for inline QoreValue storage in lvalues
///@}

// Forward declarations
class AbstractQoreNode;
class QoreStringNode;
class QoreString;
class QoreEncoding;
class ExceptionSink;
class QoreTypeInfo;
class QoreValue;
class RuntimeConfig;
class QoreEnumMember;
class QoreObject;
class QoreHashNode;
class QoreListNode;

//! this is the union that stores values in QoreLValue (legacy - kept for QoreLValue compatibility)
/** The may_alias attribute tells the compiler that pointers to this type may alias with any other
    pointer type, preventing strict-aliasing-based misoptimizations when the same memory is accessed
    through different pointer contexts (e.g., via LValueHelper's dual val/qv pointer pattern).
*/
#if defined(__GNUC__) || defined(__clang__)
union __attribute__((may_alias)) qore_value_u {
#else
union qore_value_u {
#endif
    bool b;                     //!< for boolean values
    int64 i;                    //!< for integer values
    double f;                   //!< for double values
    AbstractQoreNode* n;        //!< for all heap-allocated values
    const QoreEnumMember* em;   //!< for enum member pointers (QV_Enum)
    uint64_t qv;                //!< for inline QoreValue bits (QV_Value)
};

// ============================================================================
// QoreSimpleValue - Trivially copyable value type for unions and varargs
// ============================================================================

//! Minimal value type with uninitialized default constructor for use in unions
/** This struct is designed for use in:
    - C unions (requires trivial default constructor)
    - varargs passing (requires trivial copy)

    WARNING: Default constructor leaves bits UNINITIALIZED.
    Convert to QoreValue before calling any methods.

    @code
    // In union:
    union { QoreSimpleValue qv; ... };

    // When using:
    QoreValue(u.qv).someMethod();  // Convert first!
    @endcode

    @see QoreValue for the safe version with initialized default constructor
*/
struct QoreSimpleValue {
    //! The raw 64-bit NaN-boxed value - PUBLIC for direct access in parser
    uint64_t bits;

    //! Default constructor - leaves bits UNINITIALIZED (required for unions)
    QoreSimpleValue() noexcept = default;

    //! Copy constructor - trivial
    QoreSimpleValue(const QoreSimpleValue&) noexcept = default;

    //! Copy assignment - trivial
    QoreSimpleValue& operator=(const QoreSimpleValue&) noexcept = default;

    //! Construct from QoreValue (implicit conversion)
    DLLLOCAL inline QoreSimpleValue(const QoreValue& v) noexcept;

    //! Assignment from QoreValue
    DLLLOCAL inline QoreSimpleValue& operator=(const QoreValue& v) noexcept;

    //! Returns the raw bits for debugging/serialization
    DLLLOCAL uint64_t rawBits() const noexcept { return bits; }

    //! Set raw bits directly (for deserialization)
    DLLLOCAL void setRawBits(uint64_t b) noexcept { bits = b; }

    //! Explicit bool conversion - true if the value is not NOTHING; NULL is a value
    /** The same as QoreValue::operator bool(): NOTHING is encoded as 0 in every representation, and NULL is a value
        however it is held (inline, or as the QoreNullNode)
    */
    DLLLOCAL explicit operator bool() const noexcept {
        return bits != 0;
    }
};

// Compile-time verification that QoreSimpleValue is trivially copyable (required for unions/varargs)
static_assert(std::is_trivially_copyable<QoreSimpleValue>::value,
    "QoreSimpleValue must be trivially copyable for use in unions and varargs");
static_assert(std::is_trivially_default_constructible<QoreSimpleValue>::value,
    "QoreSimpleValue must be trivially default constructible for use in unions");
static_assert(sizeof(QoreSimpleValue) == 8, "QoreSimpleValue must be exactly 8 bytes");

//! namespace for implementation details of QoreValue functions
namespace detail {
    //! used in QoreLValue::get() - returns T* for class types
    template<typename Type>
    struct QoreValueCastHelper {
        typedef Type * Result;

        //! used by QoreValue::get()
        template<typename QV>
        static Result cast(QV *qv) {
            assert(qv->isPointer());
            assert(!qv->getInternalNode() || dynamic_cast<Result>(qv->getInternalNode()));
            return reinterpret_cast<Result>(qv->getInternalNode());
        }

        //! used by QoreLValue::get() - takes type parameter for compatibility
        template<typename QV>
        static Result cast(QV *qv, [[maybe_unused]] valtype_t type) {
            assert(type == QV_Node);
            return reinterpret_cast<Result>(qv->v.n);
        }
    };

    //! used in QoreLValue::get() - specialization for bool
    template<>
    struct QoreValueCastHelper<bool> {
        typedef bool Result;

        template<typename QV>
        static bool cast(QV *qv) {
            return qv->getAsBool();
        }

        template<typename QV>
        static bool cast(QV *qv, valtype_t) {
            return qv->v.b;
        }
    };

    //! used in QoreLValue::get() - specialization for double
    template<>
    struct QoreValueCastHelper<double> {
        typedef double Result;

        template<typename QV>
        static double cast(QV *qv) {
            return qv->getAsFloat();
        }

        template<typename QV>
        static double cast(QV *qv, valtype_t) {
            return qv->v.f;
        }
    };

    //! used in QoreLValue::get() - specialization for int64
    template<>
    struct QoreValueCastHelper<int64> {
        typedef int64 Result;

        template<typename QV>
        static int64 cast(QV *qv) {
            return qv->getAsBigInt();
        }

        template<typename QV>
        static int64 cast(QV *qv, valtype_t) {
            return qv->v.i;
        }
    };
} // namespace detail

/*
 * ============================================================================
 * NaN-Boxing Encoding Scheme
 * ============================================================================
 *
 * IEEE 754 double-precision format:
 *   [sign:1][exponent:11][mantissa:52]
 *
 * ENCODING OVERVIEW:
 *   Doubles are stored with a +2^48 offset to shift them below the tag space.
 *   All other types use high bits as tags.
 *
 * BIT LAYOUT:
 *   Doubles:       Encoded value < 0xFFF9... (after adding 2^48 offset), outside the short-string
 *                  and opaque tag families; the doubles that would encode into a tag (negative NaNs
 *                  and finite negative doubles with raw bits 0xFFBF...-0xFFDE...) are stored as
 *                  QoreBigFloatNode pointers (see QoreValue::rawDoubleCollidesWithTag())
 *   Short strings: Bits 63-52 = 0xFFC, bits 51-48 = length (0-6), bits 47-0 = data
 *   Integers:      Bits 63-48 = 0xFFF9, bits 47-0 = 48-bit signed value
 *   Pointers:      Bits 63-48 = 0xFFFA, bits 47-0 = 48-bit address
 *   Special:       Bits 63-48 = 0xFFFB, bits 47-0 = discriminator (0-3)
 *   Char:          Bits 63-48 = 0xFFFC, bits 20-0 = Unicode codepoint
 *
 * TAG ALLOCATION (bits 63-48):
 *   < 0xFFC0:      Encoded doubles (raw bits + 2^48)
 *   0xFFC0-0xFFC6: Short strings (length in bits 51-48)
 *   0xFFC7-0xFFCF: Reserved by the short-string decoder family
 *   0xFFD0-0xFFD2: Opaque references (kind in bits 51-48)
 *   0xFFD3-0xFFDF: Reserved by the opaque reference decoder family
 *   0xFFE0-0xFFF8: Encoded doubles (raw bits + 2^48)
 *   0xFFF9:        48-bit signed integers
 *   0xFFFA:        Pointers to AbstractQoreNode
 *   0xFFFB:        Special values (nothing=0, null=1, false=2, true=3)
 *   0xFFFC:        Unicode character codepoint
 *   0xFFFD:        Enum member pointers
 *   0xFFFE-0xFFFF: Reserved for future plugin immediate tags
 *
 * INTEGER RANGE: +/-140,737,488,355,328 (+/-2^47)
 *   - Covers virtually all practical integer usage
 *   - Larger integers stored as QoreBigIntNode pointers (transparent to user)
 *
 * SHORT STRING CAPACITY: Up to 6 bytes UTF-8
 *   - ASCII: up to 6 characters ("status", "value", etc.)
 *   - CJK: up to 2 characters
 *   - Comparison is single uint64 compare (18x faster than strcmp)
 *
 * PERFORMANCE IMPROVEMENTS (vs 16-byte QoreValue):
 *   - Memory: 50% reduction
 *   - Type checking: 1.9x faster
 *   - Mixed operations: 1.2x faster
 *   - Short string compare: 18x faster
 *   - Function calls: 10-20% faster (single register vs. two)
 */

//! The main value class in Qore, designed to be passed by value
/** This class uses NaN-boxing to store multiple types in a single 64-bit word:
    - doubles stored with offset encoding
    - 48-bit signed integers stored inline
    - short strings (up to 6 bytes) stored inline
    - pointers to AbstractQoreNode for heap-allocated values
    - special values (nothing, null, true, false)
*/
#if defined(__GNUC__) || defined(__clang__)
class __attribute__((may_alias)) QoreValue {
#else
class QoreValue {
#endif
    friend class qore_value_ops;
    friend class ValueHolder;
    friend class ValueOptionalRefHolder;
    friend class ValueEvalRefHolder;

private:
    uint64_t bits;

    // ========================================================================
    // Tag constants
    // ========================================================================

    //! Double encoding offset: Adding 2^48 to doubles ensures that after encoding,
    //! all valid doubles (including -inf, negative NaNs) are < DOUBLE_BOUNDARY.
    static constexpr uint64_t DOUBLE_ENCODE_OFFSET = 0x0001000000000000ULL;  // 2^48

    //! Boundary for double detection: encoded doubles are always below this value.
    static constexpr uint64_t DOUBLE_BOUNDARY   = 0xFFF9000000000000ULL;

    // Non-double tag values and tag families.
    static constexpr uint16_t TAG16_INT48       = 0xFFF9;
    static constexpr uint16_t TAG16_POINTER     = 0xFFFA;
    static constexpr uint16_t TAG16_SPECIAL     = 0xFFFB;
    static constexpr uint16_t TAG16_CHAR        = 0xFFFC;
    static constexpr uint16_t TAG16_ENUM        = 0xFFFD;
    static constexpr uint16_t TAG12_SHORTSTR    = 0xFFC;
    static constexpr uint16_t TAG16_SHORTSTR_FIRST = 0xFFC0;
    static constexpr uint16_t TAG16_SHORTSTR_LAST  = 0xFFCF;
    //! opaque references: 0xFFD + (kind in bits 48-51), so 0xFFD0-0xFFD2 are used
    static constexpr uint16_t TAG12_OPAQUE      = 0xFFD;
    static constexpr uint16_t TAG16_OPAQUE_FIRST = 0xFFD0;
    static constexpr uint16_t TAG16_OPAQUE_LAST  = 0xFFDF;
    static constexpr uint16_t TAG16_PLUGIN_IMMEDIATE_FIRST = 0xFFFE;
    static constexpr uint16_t TAG16_PLUGIN_IMMEDIATE_LAST  = 0xFFFF;

    static constexpr uint64_t TAG_INT48         = static_cast<uint64_t>(TAG16_INT48) << 48;
    static constexpr uint64_t TAG_POINTER       = static_cast<uint64_t>(TAG16_POINTER) << 48;
    static constexpr uint64_t TAG_SPECIAL       = static_cast<uint64_t>(TAG16_SPECIAL) << 48;
    static constexpr uint64_t TAG_CHAR          = static_cast<uint64_t>(TAG16_CHAR) << 48;
    //! Short strings: 0xFFC + (length in bits 48-50), so 0xFFC0-0xFFC6
    static constexpr uint64_t TAG_SHORTSTR_BASE = static_cast<uint64_t>(TAG12_SHORTSTR) << 52;
    //! Enum values: stores a member pointer and owns a reference to its declaration, without allocation
    static constexpr uint64_t TAG_ENUM          = static_cast<uint64_t>(TAG16_ENUM) << 48;
    //! Opaque references: stores the referenced node inline; a strong reference the DGC scanner
    //! does not follow.  Unlike every other inline tag, this one OWNS its payload.
    static constexpr uint64_t TAG_OPAQUE_BASE   = static_cast<uint64_t>(TAG12_OPAQUE) << 52;
    //! the opaque kind occupies bits 48-51
    static constexpr unsigned OPAQUE_KIND_SHIFT = 48;
    static constexpr uint64_t OPAQUE_KIND_OBJECT = 0;
    static constexpr uint64_t OPAQUE_KIND_HASH   = 1;
    static constexpr uint64_t OPAQUE_KIND_LIST   = 2;
    static constexpr uint64_t TAG_OPAQUE_OBJECT = TAG_OPAQUE_BASE | (OPAQUE_KIND_OBJECT << OPAQUE_KIND_SHIFT);
    static constexpr uint64_t TAG_OPAQUE_HASH   = TAG_OPAQUE_BASE | (OPAQUE_KIND_HASH << OPAQUE_KIND_SHIFT);
    static constexpr uint64_t TAG_OPAQUE_LIST   = TAG_OPAQUE_BASE | (OPAQUE_KIND_LIST << OPAQUE_KIND_SHIFT);

    static_assert(TAG16_SHORTSTR_LAST < TAG16_INT48,
        "short-string tag family must remain below the non-double value tag boundary");
    static_assert(TAG16_OPAQUE_FIRST > TAG16_SHORTSTR_LAST,
        "opaque tag family must not overlap the short-string tag family");
    static_assert(TAG16_OPAQUE_LAST < TAG16_INT48,
        "opaque tag family must remain below the non-double value tag boundary");
    static_assert(TAG16_OPAQUE_FIRST == TAG16_SHORTSTR_LAST + 1,
        "the short-string and opaque tag families must be contiguous so that the doubles colliding "
        "with them form a single raw range (see rawDoubleCollidesWithTag())");
    static_assert(TAG16_INT48 < TAG16_PLUGIN_IMMEDIATE_FIRST,
        "inline integer tag must not collide with plugin immediate tags");
    static_assert(TAG16_POINTER < TAG16_PLUGIN_IMMEDIATE_FIRST,
        "pointer tag must not collide with plugin immediate tags");
    static_assert(TAG16_SPECIAL < TAG16_PLUGIN_IMMEDIATE_FIRST,
        "special-value tag must not collide with plugin immediate tags");
    static_assert(TAG16_CHAR < TAG16_PLUGIN_IMMEDIATE_FIRST,
        "char tag must not collide with plugin immediate tags");
    static_assert(TAG16_ENUM < TAG16_PLUGIN_IMMEDIATE_FIRST,
        "enum tag must not collide with plugin immediate tags");

    // Masks
    static constexpr uint64_t TAG_MASK          = 0xFFFF000000000000ULL;
    static constexpr uint64_t PAYLOAD_MASK      = 0x0000FFFFFFFFFFFFULL;  // 48 bits

    // Special value encodings
    // NOTHING is encoded as 0 so that default/zero-initialized QoreValue is NOTHING
    // This allows QoreValue() = default to work correctly for static storage and value initialization
    static constexpr uint64_t VAL_NOTHING       = 0;
    // Other special values use TAG_SPECIAL with discriminator in low bits
    static constexpr uint64_t VAL_NULL          = TAG_SPECIAL | 1;
    static constexpr uint64_t VAL_FALSE         = TAG_SPECIAL | 2;
    static constexpr uint64_t VAL_TRUE          = TAG_SPECIAL | 3;

    //! Minimum 48-bit signed integer value: -140,737,488,355,328
    static constexpr int64_t INT48_MIN = -(1LL << 47);
    //! Maximum 48-bit signed integer value: 140,737,488,355,327
    static constexpr int64_t INT48_MAX = (1LL << 47) - 1;

    //! Maximum Unicode codepoint value.
    static constexpr unsigned CHAR_MAX_CODEPOINT = 0x10FFFF;

    // ========================================================================
    // Private helpers
    // ========================================================================

    //! Get tag (high 16 bits)
    DLLLOCAL uint64_t tag() const { return bits & TAG_MASK; }

    //! Get payload (low 48 bits)
    DLLLOCAL uint64_t payload() const { return bits & PAYLOAD_MASK; }

    //! Returns pointer without type check (internal use only)
    DLLLOCAL AbstractQoreNode* getPointerUnsafe() const {
        return reinterpret_cast<AbstractQoreNode*>(payload());
    }

    //! Returns the node owned by this value, whether held as a pointer or as an opaque reference
    /** Returns nullptr for every other representation. Reference-counting code uses the target of either
        kind of pointer. Collector traversal checks isOpaque() before following an edge.
    */
    DLLLOCAL AbstractQoreNode* getOwnedNodeIntern() const {
        if (isPointer()) {
            return reinterpret_cast<AbstractQoreNode*>(payload());
        }
        return nullptr;
    }

    //! Sets a large integer value (allocates QoreBigIntNode)
    DLLEXPORT void setLargeInt(int64 i);

    //! Returns the internal node pointer without reference count change
    DLLLOCAL AbstractQoreNode* takeNodeIntern();



    //! Aborts in debug builds if a string-typed get<T>() is applied to an inline short string
    /** An inline short string has no AbstractQoreNode, so get<T>() must return nullptr for it even
        though getType() returns NT_STRING; callers that dereference the result then crash.  Use
        QoreStringDataHelper for representation-independent access instead.
    */
    template <typename T>
    DLLLOCAL void checkShortStringAccess() const {
        using Base = typename std::remove_cv<typename std::remove_pointer<T>::type>::type;
        // a constant condition rather than "if constexpr": the body is valid for every type, and a public header
        // must compile under the C++ standard a module chooses; the Qore module build macros set none
        if (std::is_same<Base, QoreStringNode>::value || std::is_same<Base, QoreString>::value) {
            assert(!isShortString());
        }
    }

public:
    // ========================================================================
    // Double encoding limits
    // ========================================================================

    //! First raw double bit pattern whose inline encoding would land in the short-string tag family
    /** The short-string (0xFFC) and opaque (0xFFD) tag families lie inside the encoded double range,
        so the finite negative doubles from this bit pattern up to
        @ref RAW_DOUBLE_TAG_COLLISION_END (exclusive) cannot be stored inline.

        @since %Qore 3.0
    */
    static constexpr uint64_t RAW_DOUBLE_TAG_COLLISION_FIRST = TAG_SHORTSTR_BASE - DOUBLE_ENCODE_OFFSET;
    //! First raw double bit pattern past the doubles whose inline encoding would land in the opaque tag family
    /** @since %Qore 3.0 */
    static constexpr uint64_t RAW_DOUBLE_TAG_COLLISION_END = TAG_OPAQUE_BASE + (1ULL << 52) - DOUBLE_ENCODE_OFFSET;
    //! First raw double bit pattern whose inline encoding would reach the non-double tags (negative NaNs)
    /** @since %Qore 3.0 */
    static constexpr uint64_t RAW_DOUBLE_HIGH_TAG_FIRST = TAG_INT48 - DOUBLE_ENCODE_OFFSET;

    //! Returns true if the double with the given raw bits collides with a value tag when encoded inline
    /** Such a double is stored in a QoreBigFloatNode instead; see set(double).

        @since %Qore 3.0
    */
    static constexpr bool rawDoubleCollidesWithTag(uint64_t raw) {
        return raw >= RAW_DOUBLE_HIGH_TAG_FIRST
            || (raw >= RAW_DOUBLE_TAG_COLLISION_FIRST && raw < RAW_DOUBLE_TAG_COLLISION_END);
    }

    // ========================================================================
    // Constructors
    // ========================================================================

    //! Default constructor: initializes to NOTHING (safe)
    /** Unlike QoreSimpleValue, QoreValue's default constructor is safe and
        initializes the value to NOTHING. Use QoreSimpleValue only in unions
        or varargs where trivial construction is required.
    */
    DLLLOCAL constexpr QoreValue() noexcept : bits(0) {}

    //! Construct from QoreSimpleValue (implicit conversion)
    DLLLOCAL constexpr QoreValue(QoreSimpleValue sv) noexcept : bits(sv.bits) {}

    //! Creates a boolean value
    DLLLOCAL constexpr QoreValue(bool b) noexcept : bits(b ? VAL_TRUE : VAL_FALSE) {}

    //! Creates an integer value (stores inline if in 48-bit range, otherwise allocates QoreBigIntNode)
    DLLEXPORT QoreValue(int i);

    //! Creates an integer value
    DLLEXPORT QoreValue(unsigned int i);

    //! Creates an integer value
    DLLEXPORT QoreValue(long i);

    //! Creates an integer value
    DLLEXPORT QoreValue(unsigned long i);

    //! Creates an integer value
    DLLEXPORT QoreValue(unsigned long long i);

    //! Creates an integer value
    DLLEXPORT QoreValue(int64 i);

    //! Creates a floating-point value
    DLLEXPORT QoreValue(double f);

    //! Creates a value from an AbstractQoreNode pointer (takes reference)
    DLLEXPORT QoreValue(AbstractQoreNode* n);

    //! Creates a value from a const AbstractQoreNode pointer (sanitizes and may take reference)
    DLLEXPORT QoreValue(const AbstractQoreNode* n);

    //! Copy constructor (trivial - just copies bits)
    constexpr QoreValue(const QoreValue& other) noexcept = default;

    // ========================================================================
    // Type checking - all are very fast (single comparison or mask+compare)
    // ========================================================================

    //! Returns true if the value is a double
    DLLLOCAL bool isFloat() const {
        // Encoded doubles are below DOUBLE_BOUNDARY, but we must exclude:
        // - bits=0 (NOTHING)
        // - short strings (tag 0xFFC)
        // - opaque references (tag 0xFFD)
        uint64_t prefix = bits >> 52;
        return bits != 0 && bits < DOUBLE_BOUNDARY && prefix != TAG12_SHORTSTR && prefix != TAG12_OPAQUE;
    }

    //! Returns true if the value is an inline 48-bit integer
    DLLLOCAL bool isInt() const {
        return tag() == TAG_INT48;
    }

    //! Returns true if the value holds a pointer to an AbstractQoreNode
    /** This is true for an opaque reference as well: an opaque reference differs from an ordinary
        pointer value only in that the deterministic garbage collector does not follow it, so it
        behaves like a pointer value everywhere else — ownership, type queries, evaluation and
        every consumer that walks a container.  Use isOpaque() to tell them apart; the collector is
        the only code that needs to.
    */
    DLLLOCAL bool isPointer() const {
        return tag() == TAG_POINTER || isOpaque();
    }

    //! Returns true if the value holds a pointer to an AbstractQoreNode as an ordinary reference
    /** False for an opaque reference, an enum value, an inline short string and every other inline value; a single
        tag test for the fast path of code that handles those values separately
    */
    DLLLOCAL bool isPlainPointer() const {
        // one shift and compare, as for isShortString()
        return (bits >> 48) == TAG16_POINTER;
    }

    //! Returns true if the value is a short string stored inline
    DLLLOCAL bool isShortString() const {
        return (bits >> 52) == 0xFFC;
    }

    //! Returns true if the value is a TAG_ENUM value (inline enum member pointer)
    DLLLOCAL bool isEnum() const {
        return tag() == TAG_ENUM;
    }

    //! Returns true if the value is an inline Unicode character.
    DLLLOCAL bool isChar() const {
        return tag() == TAG_CHAR;
    }

    //! Returns true if the value is an opaque reference of any kind
    /** An opaque reference holds a strong reference to its target. isPointer() returns true and
        getInternalNode() returns the target node. The deterministic garbage collector checks the opaque
        tag when deciding which edges to follow. See @ref opaque_assignment_operator.

        @since %Qore 3.0
    */
    DLLLOCAL bool isOpaque() const {
        return (bits >> 52) == TAG12_OPAQUE;
    }

    //! Returns true if the value is an opaque reference to an object
    /** @since %Qore 3.0 */
    DLLLOCAL bool isOpaqueObject() const {
        return tag() == TAG_OPAQUE_OBJECT;
    }

    //! Returns true if the value is an opaque reference to a hash
    /** @since %Qore 3.0 */
    DLLLOCAL bool isOpaqueHash() const {
        return tag() == TAG_OPAQUE_HASH;
    }

    //! Returns true if the value is an opaque reference to a list
    /** @since %Qore 3.0 */
    DLLLOCAL bool isOpaqueList() const {
        return tag() == TAG_OPAQUE_LIST;
    }

    //! Returns true if the value is a boolean (true or false)
    DLLLOCAL bool isBool() const {
        return bits == VAL_TRUE || bits == VAL_FALSE;
    }

    //! Returns true if the value is boolean true
    DLLLOCAL bool isTrue() const {
        return bits == VAL_TRUE;
    }

    //! Returns true if the value is boolean false
    DLLLOCAL bool isFalse() const {
        return bits == VAL_FALSE;
    }

    //! Returns true if the value is NOTHING
    DLLEXPORT_BOUND bool isNothing() const;

    //! Returns true if the value is NULL
    DLLEXPORT_BOUND bool isNull() const;

    //! Returns true if the value is NOTHING or NULL
    DLLEXPORT bool isNullOrNothing() const;

    //! Returns true if the value is a special value (nothing, null, true, false)
    DLLLOCAL bool isSpecial() const {
        return bits == 0 || tag() == TAG_SPECIAL;
    }

    //! First reserved high-16-bit tag for future plugin immediates.
    DLLLOCAL static constexpr uint16_t firstPluginImmediateTag() noexcept {
        return TAG16_PLUGIN_IMMEDIATE_FIRST;
    }

    //! Last reserved high-16-bit tag for future plugin immediates.
    DLLLOCAL static constexpr uint16_t lastPluginImmediateTag() noexcept {
        return TAG16_PLUGIN_IMMEDIATE_LAST;
    }

    //! Returns true if a high-16-bit tag is reserved for future plugin immediates.
    DLLLOCAL static constexpr bool isReservedPluginImmediateTag(uint16_t tag) noexcept {
        return tag >= TAG16_PLUGIN_IMMEDIATE_FIRST && tag <= TAG16_PLUGIN_IMMEDIATE_LAST;
    }

    //! Returns true if a high-16-bit tag is owned by the built-in QoreValue encoding.
    DLLLOCAL static constexpr bool isBuiltinNanboxTag(uint16_t tag) noexcept {
        return tag == TAG16_INT48
            || tag == TAG16_POINTER
            || tag == TAG16_SPECIAL
            || tag == TAG16_CHAR
            || (tag >= TAG16_SHORTSTR_FIRST && tag <= TAG16_SHORTSTR_LAST)
            || (tag >= TAG16_OPAQUE_FIRST && tag <= TAG16_OPAQUE_LAST)
            || tag == TAG16_ENUM;
    }

    // ========================================================================
    // Value extraction (fast, no type conversion)
    // ========================================================================

    //! Extracts double value (asserts if not a double)
    DLLLOCAL double getDouble() const {
        assert(isFloat());
        uint64_t rawBits = bits - DOUBLE_ENCODE_OFFSET;
        double d;
        memcpy(&d, &rawBits, sizeof(d));
        return d;
    }

    //! Extracts inline 48-bit integer value (asserts if not an int)
    DLLLOCAL int64 getInt() const {
        assert(isInt());
        // Sign-extend from 48 bits to 64 bits
        int64 v = static_cast<int64>(payload());
        if (v & (1LL << 47)) {
            v |= 0xFFFF000000000000LL;
        }
        return v;
    }

    //! Extracts boolean value (asserts if not a bool)
    DLLLOCAL bool getBool() const {
        assert(isBool());
        return bits == VAL_TRUE;
    }

    //! Extracts a Unicode codepoint (asserts if not a char)
    DLLLOCAL unsigned getChar() const {
        assert(isChar());
        return static_cast<unsigned>(payload());
    }

    //! Extracts pointer value (asserts if not a pointer)
    DLLLOCAL AbstractQoreNode* getPtr() const {
        assert(isPointer());
        return getPointerUnsafe();
    }

    // ========================================================================
    // Short string operations
    // ========================================================================

    //! Try to create a short string inline.
    /** @param out receives the inline value on success
        @param str string bytes to store
        @param len byte length of \a str
        @return true if the string fits inline, false otherwise
    */
    DLLEXPORT static bool tryMakeShortString(QoreValue& out, const char* str, size_t len);

    //! Create a short string.
    /** @param str string bytes to store
        @param len byte length of \a str
        @return inline string value
        @note asserts if \a len is greater than SHORTSTR_MAX_BYTES
    */
    DLLEXPORT static QoreValue makeShortString(const char* str, size_t len);

    //! Create a Qore string value using default encoding.
    /** @param str string bytes to store
        @param len byte length of \a str
        @return string value, using inline storage when the effective encoding is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const char* str, size_t len);

    //! Create a Qore string value using default encoding.
    /** @param str null-terminated string bytes to store
        @return string value, using inline storage when the effective encoding is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const char* str);

    //! Create a Qore string value with the given encoding.
    /** @param str string bytes to store
        @param len byte length of \a str
        @param enc string encoding; QCS_DEFAULT is used when null
        @return string value, using inline storage when \a enc is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const char* str, size_t len, const QoreEncoding* enc);

    //! Create a Qore string value with the given encoding.
    /** @param str null-terminated string bytes to store
        @param enc string encoding; QCS_DEFAULT is used when null
        @return string value, using inline storage when \a enc is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const char* str, const QoreEncoding* enc);

    //! Create a Qore string value using default encoding.
    /** @param str string bytes to store
        @return string value, using inline storage when the effective encoding is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const std::string& str);

    //! Create a Qore string value with the given encoding.
    /** @param str string bytes to store
        @param enc string encoding; QCS_DEFAULT is used when null
        @return string value, using inline storage when \a enc is UTF-8 and the byte length fits
    */
    DLLEXPORT static QoreValue makeStringValue(const std::string& str, const QoreEncoding* enc);

    //! Create a UTF-8 Qore string value.
    /** @param str UTF-8 string bytes to store
        @param len byte length of \a str
        @return UTF-8 string value, using inline storage when the byte length fits
    */
    DLLEXPORT static QoreValue makeUtf8StringValue(const char* str, size_t len);

    //! Create a UTF-8 Qore string value.
    /** @param str null-terminated UTF-8 string bytes to store
        @return UTF-8 string value, using inline storage when the byte length fits
    */
    DLLEXPORT static QoreValue makeUtf8StringValue(const char* str);

    //! Returns true if the codepoint is valid for a char value.
    DLLLOCAL static bool isValidCharCodepoint(unsigned codepoint) {
        return codepoint <= CHAR_MAX_CODEPOINT;
    }

    //! Create a char value from a Unicode codepoint.
    DLLEXPORT static QoreValue makeChar(unsigned codepoint);

    //! Create a char value from a string that must contain exactly one codepoint.
    DLLEXPORT static QoreValue makeCharFromString(const QoreString& str, ExceptionSink* xsink);

    //! Create a char value from a single-character substring at the given character offset.
    DLLEXPORT static QoreValue makeCharFromStringAt(const QoreString& str, qore_offset_t offset,
            ExceptionSink* xsink);

    //! Create a one-character string from a Unicode codepoint.
    DLLEXPORT static QoreStringNode* makeCharString(unsigned codepoint, const QoreEncoding* enc,
            ExceptionSink* xsink);

    //! Creates an opaque reference to an object; takes a reference to the object
    /** The returned value owns a strong reference to \a o that the deterministic garbage collector
        does not follow.  A cycle running through an opaque reference cannot be collected by cycle
        detection; it is broken only by the holder releasing the reference or by the owning
        QoreProgram being torn down.

        @param o the object to reference; must not be nullptr

        @return a value holding an opaque reference to \a o

        @note this is the C++ equivalent of the @ref opaque_assignment_operator "@= operator"

        @since %Qore 3.0
    */
    DLLEXPORT static QoreValue makeOpaqueObject(QoreObject* o);

    //! Creates an opaque reference to a hash; takes a reference to the hash
    /** @param h the hash to reference; must not be nullptr

        @return a value holding an opaque reference to \a h

        @see makeOpaqueObject()

        @since %Qore 3.0
    */
    DLLEXPORT static QoreValue makeOpaqueHash(QoreHashNode* h);

    //! Creates an opaque reference to a list; takes a reference to the list
    /** @param l the list to reference; must not be nullptr

        @return a value holding an opaque reference to \a l

        @see makeOpaqueObject()

        @since %Qore 3.0
    */
    DLLEXPORT static QoreValue makeOpaqueList(QoreListNode* l);

    //! Returns the object referenced by an opaque object reference; asserts if not one
    /** @return the referenced object; no reference is returned

        @since %Qore 3.0
    */
    DLLEXPORT QoreObject* getOpaqueObject() const;

    //! Returns the hash referenced by an opaque hash reference; asserts if not one
    /** @return the referenced hash; no reference is returned

        @since %Qore 3.0
    */
    DLLEXPORT QoreHashNode* getOpaqueHash() const;

    //! Returns the list referenced by an opaque list reference; asserts if not one
    /** @return the referenced list; no reference is returned

        @since %Qore 3.0
    */
    DLLEXPORT QoreListNode* getOpaqueList() const;

    //! Returns the target of a weak or opaque reference; any other value is returned unchanged
    /** %Qore stores a value assigned with the @ref weak_assignment_operator "weak assignment operator (:=)"
        as a node that holds its target indirectly.  Reading such a value through
        the language unwraps it, but code that walks a hash or a list itself sees the stored node,
        and a \c switch on QoreValue::getType() that only handles \c NT_OBJECT, \c NT_HASH and
        \c NT_LIST silently misses it.  A value assigned with the
        @ref opaque_assignment_operator "opaque assignment operator (\@=)" reports its target's
        type and exposes its node directly. This call returns the target as an ordinary value.
        Every other value is returned unchanged, so it is safe to call on anything.

        Binary modules that iterate containers and read only the type of each value call this on each value before
        dispatching on its type (those that walk or keep the target call resolveIndirectRef() instead):

        @code
        QoreValue v = i.get().resolveIndirect();
        switch (v.getType()) {
            case NT_OBJECT: ...
        }
        @endcode

        @return the referenced value for a weak or opaque reference, otherwise the value itself; no
        reference is returned in either case

        @note a weak reference whose target has already been deleted resolves to NOTHING

        @note the list or hash of a weak reference is returned without a reference of its own: another thread can
        free it at any time, as a weak reference does not keep the entries of its list or hash; code that walks the
        entries of the target, or keeps the target or anything read from it, must use resolveIndirectRef() instead;
        this call is for reads of the type of the value or the size of a list or hash, and of values that the caller
        knows to be referenced (an opaque reference held by a container that the caller holds, for example)

        @see resolveIndirectRef()

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue resolveIndirect() const;

    //! Returns the target of a weak or opaque reference, or any other value, with a reference of its own
    /** Resolves the same target as resolveIndirect(), but the value returned always has a reference of its own,
        which the caller must release, so it stays valid while another thread releases the last reference to the
        target.  Binary modules that walk the entries of a list or hash that they reach through a container, or that
        keep the target, call this on each value before dispatching on its type:

        @code
        ValueHolder v(i.get().resolveIndirectRef(), xsink);
        switch (v->getType()) {
            case NT_LIST: {
                // the list is valid while v holds it
                ConstListIterator li(v->get<const QoreListNode>());
                ...
            }
        }
        @endcode

        A weak reference (\c :=) to a list or hash does not keep its entries: once the last reference to the list or
        hash has been released, another thread can be freeing them, and resolveIndirect() returns the list or hash
        as it is being freed.  This call reads it as the language reads a list or hash through a weak reference: as a
        new reference to it, or, once its free has started, as a new empty list or hash of its type that cannot be
        changed (a change raises \c LIST-ERROR or \c HASH-ERROR).

        @return a new reference to:
        - the list or hash of a weak reference, or a new empty one that cannot be changed if it was freed;
        - the object of a weak reference, or NOTHING if the object has been deleted or its last reference has been
          released;
        - the object, hash or list of an opaque reference, as an ordinary value;
        - the value itself for any other value

        @note the caller must release the value returned, for example with a ValueHolder, which needs an
        ExceptionSink: releasing the last reference to an object runs its destructor

        @see resolveIndirect()

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue resolveIndirectRef() const;

    //! Get length of short string (asserts if not a short string)
    DLLLOCAL size_t shortStringLen() const {
        assert(isShortString());
        size_t len = (bits >> 48) & 0xF;
        if (len > SHORTSTR_MAX_BYTES) {
            len = SHORTSTR_MAX_BYTES;
        }
        return len;
    }

    //! Extract short string into buffer (must have space for at least 7 bytes)
    DLLEXPORT void getShortString(char* buf) const;

    //! Fast short string comparison (single uint64 compare)
    DLLLOCAL bool shortStringEquals(const QoreValue& other) const {
        assert(isShortString() && other.isShortString());
        return bits == other.bits;
    }

    // ========================================================================
    // Type conversions (with type coercion)
    // ========================================================================

    //! Returns the value as a 64-bit integer with type conversion
    DLLEXPORT int64 getAsBigInt() const;

    //! Returns the value as a double with type conversion
    DLLEXPORT double getAsFloat() const;

    //! Returns the value as a boolean with type conversion
    DLLEXPORT bool getAsBool() const;

    // ========================================================================
    // QoreValue API
    // ========================================================================

    //! Returns the type code of the value
    DLLEXPORT_BOUND qore_type_t getType() const;

    //! Returns the type name as a string
    DLLEXPORT const char* getTypeName() const;

    //! Returns the internal node, including the target of an opaque reference, or nullptr for a non-node value
    DLLEXPORT AbstractQoreNode* getInternalNode();

    //! Returns the internal node, including the target of an opaque reference, or nullptr for a non-node value
    DLLEXPORT const AbstractQoreNode* getInternalNode() const;

    //! Returns true if the object holds a value (not a parse expression)
    DLLEXPORT bool isValue() const;

    //! Returns true if the value needs evaluation
    DLLEXPORT bool needsEval() const;

    //! Returns true if the value has side effects
    DLLEXPORT bool hasEffect() const;

    //! Returns true if the value is a scalar (int, bool, float, number, string)
    DLLEXPORT bool isScalar() const;

    //! Returns true if the value is a constant (does not require evaluation)
    DLLEXPORT bool isConstant() const;

    //! Returns true if the value contains a non-null AbstractQoreNode pointer
    DLLEXPORT bool hasNode() const;

    //! Returns true if the value is reference-counted
    DLLEXPORT bool isReferenceCounted() const;

    //! Returns true if dereferencing could throw an exception
    DLLEXPORT bool derefCanThrowException() const;

    // ========================================================================
    // Comparison operations
    // ========================================================================

    //! Hard comparison (no type conversion)
    /** An exception raised while comparing (for example \c STACK-LIMIT-EXCEEDED when comparing deeply nested
        containers) is discarded, and the values compare as not equal; use isEqualHard(const QoreValue&,
        ExceptionSink*) const to receive it
    */
    DLLEXPORT bool isEqualHard(const QoreValue& other) const;

    //! Hard comparison (no type conversion)
    /** @param other the value to compare
        @param xsink if an error occurs while comparing, the Qore-language exception info is added to this object;
        comparing containers recurses with their nesting, so \c STACK-LIMIT-EXCEEDED is raised if they are nested
        more deeply than the thread's stack allows

        @return true if the values are equal; false if they are not or if an exception was raised

        @since %Qore 3.0
    */
    DLLEXPORT bool isEqualHard(const QoreValue& other, ExceptionSink* xsink) const;

    //! Soft comparison (with type conversion)
    DLLEXPORT bool isEqualSoft(const QoreValue& other, ExceptionSink* xsink) const;

    //! Value comparison (checks if same pointer for nodes)
    DLLEXPORT bool isEqualValue(const QoreValue& other) const;

    // ========================================================================
    // Value assignment and manipulation
    // ========================================================================

    //! Sets an integer value (any current value is overwritten without dereferencing)
    DLLLOCAL void set(int64 i) {
        if (i >= INT48_MIN && i <= INT48_MAX) {
            bits = TAG_INT48 | (static_cast<uint64_t>(i) & PAYLOAD_MASK);
        } else {
            setLargeInt(i);
        }
    }

    //! Sets a double value (any current value is overwritten without dereferencing)
    /** For most doubles, stores them inline using offset encoding. However, doubles whose encoding
        would collide with an internal NaN-boxing tag (see rawDoubleCollidesWithTag()) are stored
        as a QoreBigFloatNode instead: negative NaNs (bit patterns >= 0xFFF8000000000000) and the
        finite negative doubles with bit patterns from 0xFFBF000000000000 up to 0xFFDF000000000000
        (magnitudes from about 2.18e307 to about 8.71e307).
    */
    DLLEXPORT void set(double f);

    //! Sets a boolean value (any current value is overwritten without dereferencing)
    DLLLOCAL void set(bool b) {
        bits = b ? VAL_TRUE : VAL_FALSE;
    }

    //! Sets a Unicode character value.
    DLLLOCAL void setChar(unsigned codepoint) {
        assert(isValidCharCodepoint(codepoint));
        bits = TAG_CHAR | codepoint;
    }

    //! Sets a value from another QoreValue (any current value is overwritten without dereferencing)
    DLLEXPORT void set(const QoreValue& val);

    //! Sets a node value (any current value is overwritten without dereferencing)
    DLLEXPORT void set(AbstractQoreNode* n);

    //! Sets the value to NOTHING (does not dereference any current node)
    DLLEXPORT void clear();

    //! Dereferences any contained node and sets to NOTHING
    DLLEXPORT void discard(ExceptionSink* xsink);

    //! Assigns a new value and returns any previous node value
    DLLEXPORT AbstractQoreNode* assign(const QoreValue& n);

    //! Assigns a node value and returns any previous node value
    DLLEXPORT AbstractQoreNode* assign(AbstractQoreNode* n);

    //! Assigns an integer and returns any previous node value
    DLLEXPORT AbstractQoreNode* assign(int64 n);

    //! Assigns a double and returns any previous node value
    DLLEXPORT AbstractQoreNode* assign(double n);

    //! Assigns a boolean and returns any previous node value
    DLLEXPORT AbstractQoreNode* assign(bool n);

    //! Assigns NOTHING and returns any previous node value
    DLLEXPORT AbstractQoreNode* assignNothing();

    //! Swaps values with another QoreValue
    DLLEXPORT void swap(QoreValue& val);

    //! Converts node values to efficient inline representation if possible
    DLLEXPORT void sanitize();

    // ========================================================================
    // Reference counting
    // ========================================================================

    //! Retains an owned payload, including an enum's declaration
    DLLEXPORT void ref() const;

    //! Retains an owned payload, including an enum's declaration, and returns *this
    DLLEXPORT QoreValue refSelf() const;

    // ========================================================================
    // Node operations
    // ========================================================================

    //! Takes and returns the node value, leaving this empty (asserts if not a node)
    DLLEXPORT AbstractQoreNode* takeNode();

    //! Takes and returns a node; releases an inline enum reference and returns nullptr for non-node values
    DLLEXPORT AbstractQoreNode* takeIfNode();

    //! Returns a pointer to an object of the given class (takes the pointer)
    template<typename T>
    DLLLOCAL T* take() {
        assert(isPointer());
        assert(dynamic_cast<T*>(getPointerUnsafe()));
        if (isOpaque()) {
            return reinterpret_cast<T*>(takeNode());
        }
        T* rv = reinterpret_cast<T*>(getPointerUnsafe());
        bits = VAL_NOTHING;
        return rv;
    }

    //! Returns the value as the given type (for pointer types, returns T directly)
    //! Returns nullptr if the value is not a pointer (e.g., NOTHING, inline int/float/bool)
    //! For TAG_ENUM values, delegates to the base value's get<T>()
    /** @warning this also returns nullptr for a string held in inline short string storage, even
        though getType() returns NT_STRING for such a value; never write
        <tt>v.get<QoreStringNode>()->c_str()</tt> after a <tt>getType() == NT_STRING</tt> check, as
        that is a null pointer dereference for any string of QoreValue::SHORTSTR_MAX_BYTES bytes or
        fewer.  Use QoreStringDataHelper for allocation-free, conversion-free access to the bytes,
        byte length, and encoding of a Qore string value in either representation.
    */
    template<typename T>
    DLLLOCAL typename std::enable_if<std::is_pointer<T>::value, T>::type get() {
        if (isEnum()) {
            QoreValue base = getEnumBaseValue();
            return base.get<T>();
        }
        if (!isPointer()) {
            checkShortStringAccess<T>();
            return nullptr;
        }
        assert(!getPointerUnsafe() || dynamic_cast<T>(getPointerUnsafe()));
        return reinterpret_cast<T>(getPointerUnsafe());
    }

    //! Returns the value as T* (for non-pointer types like const ReferenceNode, returns pointer to T)
    //! Returns nullptr if the value is not a pointer (e.g., NOTHING, inline int/float/bool)
    //! For TAG_ENUM values, delegates to the base value's get<T>()
    /** @warning this also returns nullptr for a string held in inline short string storage, even
        though getType() returns NT_STRING for such a value; never write
        <tt>v.get<QoreStringNode>()->c_str()</tt> after a <tt>getType() == NT_STRING</tt> check, as
        that is a null pointer dereference for any string of QoreValue::SHORTSTR_MAX_BYTES bytes or
        fewer.  Use QoreStringDataHelper for allocation-free, conversion-free access to the bytes,
        byte length, and encoding of a Qore string value in either representation.
    */
    template<typename T>
    DLLLOCAL typename std::enable_if<!std::is_pointer<T>::value && std::is_class<T>::value, T*>::type get() {
        if (isEnum()) {
            QoreValue base = getEnumBaseValue();
            return base.get<T>();
        }
        if (!isPointer()) {
            checkShortStringAccess<T>();
            return nullptr;
        }
        assert(!getPointerUnsafe() || dynamic_cast<T*>(getPointerUnsafe()));
        return reinterpret_cast<T*>(getPointerUnsafe());
    }

    //! Returns the value as T* const version (for non-pointer types like const ReferenceNode)
    //! Returns nullptr if the value is not a pointer (e.g., NOTHING, inline int/float/bool)
    //! For TAG_ENUM values, delegates to the base value's get<T>()
    /** @warning this also returns nullptr for a string held in inline short string storage, even
        though getType() returns NT_STRING for such a value; never write
        <tt>v.get<QoreStringNode>()->c_str()</tt> after a <tt>getType() == NT_STRING</tt> check, as
        that is a null pointer dereference for any string of QoreValue::SHORTSTR_MAX_BYTES bytes or
        fewer.  Use QoreStringDataHelper for allocation-free, conversion-free access to the bytes,
        byte length, and encoding of a Qore string value in either representation.
    */
    template<typename T>
    DLLLOCAL typename std::enable_if<!std::is_pointer<T>::value && std::is_class<T>::value, T*>::type get() const {
        if (isEnum()) {
            QoreValue base = getEnumBaseValue();
            return base.get<T>();
        }
        if (!isPointer()) {
            checkShortStringAccess<T>();
            return nullptr;
        }
        assert(!getPointerUnsafe() || dynamic_cast<T*>(const_cast<AbstractQoreNode*>(getPointerUnsafe())));
        return reinterpret_cast<T*>(const_cast<AbstractQoreNode*>(getPointerUnsafe()));
    }

    //! Returns the value as the given type with conversion (specialization for int64)
    template<typename T>
    DLLLOCAL typename std::enable_if<std::is_same<T, int64>::value, T>::type get() const {
        return getAsBigInt();
    }

    //! Returns the value as the given type with conversion (specialization for double)
    template<typename T>
    DLLLOCAL typename std::enable_if<std::is_same<T, double>::value, T>::type get() const {
        return getAsFloat();
    }

    //! Returns the value as the given type with conversion (specialization for bool)
    template<typename T>
    DLLLOCAL typename std::enable_if<std::is_same<T, bool>::value, T>::type get() const {
        return getAsBool();
    }

    // ========================================================================
    // String conversion
    // ========================================================================

    //! Appends string representation to the given QoreString
    DLLEXPORT int getAsString(QoreString& str, int format_offset, ExceptionSink* xsink) const;

    //! Returns string representation
    DLLEXPORT QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    // ========================================================================
    // Evaluation
    // ========================================================================

    //! Evaluates the value and returns the result
    DLLEXPORT QoreValue eval(ExceptionSink* xsink) const;

    //! Evaluates the value and returns the result with deref flag
    DLLEXPORT QoreValue eval(bool& needs_deref, ExceptionSink* xsink) const;

    // ========================================================================
    // Type information
    // ========================================================================

    //! Returns the QoreTypeInfo for the value
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! Returns the full QoreTypeInfo for the value
    DLLEXPORT const QoreTypeInfo* getFullTypeInfo() const;

    //! Returns the full type name
    DLLEXPORT const char* getFullTypeName() const;

    //! Returns the full type name with optional namespace paths
    DLLEXPORT const char* getFullTypeName(bool with_namespaces) const;

    //! Returns the full type name with optional namespace paths and scratch buffer
    DLLEXPORT const char* getFullTypeName(bool with_namespaces, QoreString& scratch) const;

    // ========================================================================
    // Operators
    // ========================================================================

    //! Assignment operator (trivial - just copies bits)
    QoreValue& operator=(const QoreValue& n) noexcept = default;

    //! Returns true if the value is not NOTHING; NULL is a value
    /** NULL gives the same result whether it is held inline (makeNull(), as the IR and JIT engines hold it) or as the
        QoreNullNode (as the AST interpreter mostly holds it), so C++ code reading a value, such as a builtin reading
        its arguments, sees the same value in every execution mode.  A value is NOTHING only as VAL_NOTHING: every
        constructor and setter stores a null pointer and the QoreNothingNode as VAL_NOTHING.  Use isNullOrNothing()
        to also exclude NULL, and getAsBool() for the value in a Qore boolean context.
    */
    DLLLOCAL explicit operator bool() const { return bits != VAL_NOTHING; }

    // ========================================================================
    // Raw access (for debugging and low-level operations)
    // ========================================================================

    //! Returns the raw 64-bit representation
    DLLLOCAL uint64_t rawBits() const { return bits; }

    // ========================================================================
    // Static factory methods for special values
    // ========================================================================

    //! Creates a NOTHING value
    DLLLOCAL static QoreValue makeNothing() { QoreValue v; v.bits = VAL_NOTHING; return v; }

    //! Creates a NULL value
    DLLLOCAL static QoreValue makeNull() { QoreValue v; v.bits = VAL_NULL; return v; }

    //! Creates a TRUE value
    DLLLOCAL static QoreValue makeTrue() { QoreValue v; v.bits = VAL_TRUE; return v; }

    //! Creates a FALSE value
    DLLLOCAL static QoreValue makeFalse() { QoreValue v; v.bits = VAL_FALSE; return v; }

    //! Creates an owned enum value, retaining the member's declaration without allocating a value node
    /** @param member a non-null member of a live enum declaration
        @return an enum value whose reference the caller must release with discard()
        @note The value retains the declaration, but does not keep its Program alive.
    */
    DLLEXPORT static QoreValue makeEnum(const QoreEnumMember* member);

    //! Creates a borrowed enum value; the caller must keep the declaration alive
    /** @param member a non-null member of a live enum declaration
        @return a borrowed enum value; use refSelf() to acquire an owned reference
    */
    DLLLOCAL static QoreValue makeEnumBorrowed(const QoreEnumMember* member) {
        QoreValue v;
        v.bits = TAG_ENUM | (reinterpret_cast<uint64_t>(member) & PAYLOAD_MASK);
        return v;
    }

    //! Returns true if an owned value must be released with discard(), including inline enum values
    DLLLOCAL bool needsRef() const {
        return isPointer() || isEnum();
    }

    //! Extracts the QoreEnumMember pointer from a TAG_ENUM value (asserts if not an enum)
    DLLLOCAL const QoreEnumMember* getEnumMember() const {
        assert(isEnum());
        return reinterpret_cast<const QoreEnumMember*>(payload());
    }

    //! Returns the base value of a TAG_ENUM value (defined in QoreValue.cpp to avoid incomplete type)
    DLLEXPORT QoreValue getEnumBaseValue() const;

    // ========================================================================
    // Integer range constants
    // ========================================================================

    //! Maximum bytes for inline short string storage
    /** @see QoreStringDataHelper for representation-independent access to Qore string values
    */
    static constexpr size_t SHORTSTR_MAX_BYTES = 6;

    //! Minimum value that can be stored inline (larger values use QoreBigIntNode)
    static constexpr int64 InlineIntMin = INT48_MIN;

    //! Maximum value that can be stored inline (larger values use QoreBigIntNode)
    static constexpr int64 InlineIntMax = INT48_MAX;

    //! Returns true if the given integer fits in inline storage
    DLLLOCAL static bool fitsInline(int64 i) {
        return i >= INT48_MIN && i <= INT48_MAX;
    }
};

// Compile-time size verification
static_assert(sizeof(QoreValue) == 8, "QoreValue must be exactly 8 bytes");

// ============================================================================
// QoreSimpleValue inline implementations (must be after QoreValue is defined)
// ============================================================================

inline QoreSimpleValue::QoreSimpleValue(const QoreValue& v) noexcept : bits(v.rawBits()) {}

inline QoreSimpleValue& QoreSimpleValue::operator=(const QoreValue& v) noexcept {
    bits = v.rawBits();
    return *this;
}

// ============================================================================
// RAII Helper Classes
// ============================================================================

//! Base class for holding a QoreValue object
class ValueHolderBase {
protected:
    //! the value held
    QoreValue v{};
    //! for possible Qore-language exceptions
    ExceptionSink* xsink;

public:
    //! creates an empty object
    DLLLOCAL ValueHolderBase(ExceptionSink* xs) : v(), xsink(xs) {
    }

    //! creates the object with the given value
    DLLLOCAL ValueHolderBase(QoreValue n_v, ExceptionSink* xs) : v(n_v), xsink(xs) {
    }

    //! returns the value being managed
    DLLLOCAL QoreValue* operator->() { return &v; }

    //! returns the value being managed
    DLLLOCAL const QoreValue* operator->() const { return &v; }

    //! returns the value being managed
    DLLLOCAL QoreValue& operator*() { return v; }

    //! returns the value being managed
    DLLLOCAL const QoreValue& operator*() const { return v; }
};

//! holds an object and dereferences it in the destructor
class ValueHolder : public ValueHolderBase {
public:
    //! creates an empty object
    DLLLOCAL ValueHolder(ExceptionSink* xs) : ValueHolderBase(xs) {
    }

    //! creates the object with the given value
    DLLLOCAL ValueHolder(QoreValue n_v, ExceptionSink* xs) : ValueHolderBase(n_v, xs) {
    }

    //! dereferences any contained node
    DLLEXPORT ~ValueHolder();

    //! returns a referenced value; caller owns the reference; the current object is left undisturbed
    DLLEXPORT QoreValue getReferencedValue();

    //! Transfers the complete value to the caller and leaves the holder empty
    /** An opaque value retains its tag and registration. Use releaseAs() to take its target as a raw node. */
    DLLEXPORT QoreValue release();

    //! Transfers the node reference to the caller and leaves the holder empty
    /** Taking an opaque target as a raw node ends the registration for this reference. */
    template<typename T>
    DLLLOCAL T* releaseAs() {
        T* rv = v.get<T*>();
        if (v.isOpaque()) {
            v.takeNode();
        } else {
            v.clear();
        }
        return rv;
    }

    //! assigns the object, any currently-held value is dereferenced before the assignment
    DLLLOCAL QoreValue& operator=(QoreValue nv) {
        v.discard(xsink);
        v = nv;
        return v;
    }

    //! returns true if the value is not NOTHING; NULL is a value
    DLLLOCAL operator bool() const {
        return (bool)v;
    }
};

//! Holds an element of a list or a member of a hash that builtin code reads, resolved and checked for its type
/** The declared type of a list or hash does not say what its elements hold: with \c %allow-weak-references an element of
    a \c list<hash<auto>>, for example, can be a weak reference to a hash, and QoreValue::get() does not check the type of
    a value.  Builtin code reads each element or member that comes from its caller with this class before it uses the
    value as a node of a certain type:

    @code
    QoreCheckedValueHolder holder(xsink);
    const QoreHashNode* h = holder.resolve<const QoreHashNode>(l->retrieveEntry(i), "MY-ERROR", "element %zu", i);
    if (!h) {
        return QoreValue();   // an exception was raised
    }
    // h is valid while holder holds it
    @endcode

    A weak reference to an object that was deleted gives no value: resolve() raises the exception as for \c NOTHING,
    and resolveOrNothing() returns \c nullptr without an exception.  A weak reference to a hash or list that was freed
    gives an empty one.

    The value has a reference of its own until the holder is destroyed or resolves another value, so it stays valid
    while another thread releases the target of a weak reference.

    @see QoreValue::resolveIndirectRef()

    @since %Qore 3.0; feature macro \c _QORE_HAS_CHECKED_VALUE_HOLDER
*/
class QoreCheckedValueHolder : public ValueHolder {
public:
    //! creates an empty object
    DLLLOCAL QoreCheckedValueHolder(ExceptionSink* xs) : ValueHolder(xs) {
    }

    //! Resolves a value that must have the type given
    /** @param val the element or member as it is stored; its reference is not used
        @param err the code of the exception raised if the value does not have the type
        @param fmt the description of the value for the exception, such as \c "element %zu", as for \c printf()

        @return the node, or \c nullptr if the value has another type or no value; an exception is raised then
    */
    template<typename T, typename... Args>
    DLLLOCAL T* resolve(const QoreValue val, const char* err, const char* fmt, Args... args) {
        static_assert(FormatArgs<Args...>::value,
            "an argument of the description must be a number or a pointer, such as a C string");
        return check(val, typeCode(static_cast<const T*>(nullptr)), false, err, fmt, args...) ? nullptr : v.get<T>();
    }

    //! Resolves a value that can be missing
    /** @param val the element or member as it is stored; its reference is not used
        @param err the code of the exception raised if the value has another type
        @param fmt the description of the value for the exception, as for \c printf()

        @return the node, or \c nullptr for \c NOTHING and \c NULL without an exception, and for a value of another type
        with an exception
    */
    template<typename T, typename... Args>
    DLLLOCAL T* resolveOrNothing(const QoreValue val, const char* err, const char* fmt, Args... args) {
        static_assert(FormatArgs<Args...>::value,
            "an argument of the description must be a number or a pointer, such as a C string");
        return check(val, typeCode(static_cast<const T*>(nullptr)), true, err, fmt, args...) || v.isNullOrNothing()
            ? nullptr : v.get<T>();
    }

    //! Holds the target of a weak or opaque reference, or the value itself, and checks its type
    /** @return 0 = OK, -1 = an exception was raised and the holder is empty
    */
    DLLEXPORT int check(const QoreValue val, qore_type_t type, bool or_nothing, const char* err, const char* fmt, ...);

private:
    // not implemented
    QoreCheckedValueHolder(const QoreCheckedValueHolder&) = delete;
    QoreCheckedValueHolder& operator=(const QoreCheckedValueHolder&) = delete;

    // public headers compile from C++11 on: no fold expression and no "if constexpr" here

    //! the arguments of the description go to check() as those of a C function with a variable number of arguments
    template<typename... Args>
    struct FormatArgs : public std::true_type {
    };

    template<typename First, typename... Rest>
    struct FormatArgs<First, Rest...> : public std::integral_constant<bool,
        (std::is_arithmetic<First>::value || std::is_pointer<First>::value) && FormatArgs<Rest...>::value> {
    };

    DLLLOCAL static qore_type_t typeCode(const QoreListNode*) {
        return NT_LIST;
    }

    template<typename T>
    DLLLOCAL static qore_type_t typeCode(const T*) {
        return T::getStaticTypeCode();
    }
};

//! defined if QoreCheckedValueHolder is available
#define _QORE_HAS_CHECKED_VALUE_HOLDER 1

//! allows storing a value and setting a boolean flag that indicates if the value should be dereference in the destructor or not
class ValueOptionalRefHolder : public ValueHolderBase {
private:
    // not implemented
    DLLLOCAL QoreValue& operator=(QoreValue& nv);

protected:
    //! flag indicating if the value should be dereferenced in the destructor or not
    bool needs_deref;

public:
    //! creates the object with the given values
    DLLLOCAL ValueOptionalRefHolder(QoreValue n_v, bool nd, ExceptionSink* xs) : ValueHolderBase(n_v, xs), needs_deref(nd) {
    }

    //! creates an empty object
    DLLLOCAL ValueOptionalRefHolder(ExceptionSink* xs) : ValueHolderBase(xs), needs_deref(false) {
    }

    DLLEXPORT ~ValueOptionalRefHolder();

    //! returns true if the value is temporary (needs dereferencing)
    DLLLOCAL bool isTemp() const { return needs_deref; }

    //! sets needs_deref = false
    DLLLOCAL void clearTemp() {
        if (needs_deref)
            needs_deref = false;
    }

    //! returns true if the value is not NOTHING; NULL is a value
    DLLLOCAL operator bool() const {
        return (bool)v;
    }

    //! assigns a new non-temporary value
    DLLLOCAL void setValue(QoreValue nv) {
        if (needs_deref) {
            v.discard(xsink);
            needs_deref = false;
        }
        v = nv;
    }

    //! assigns a new value
    DLLLOCAL void setValue(QoreValue nv, bool temp) {
        if (needs_deref)
            v.discard(xsink);
        if (needs_deref != temp)
            needs_deref = temp;
        v = nv;
    }

    // ensures that the held value is referenced
    DLLEXPORT void ensureReferencedValue();

    //! returns the stored node value and leaves the current object empty
    template<typename T>
    DLLLOCAL T* takeReferencedNode() {
        if (needs_deref) {
            needs_deref = false;
            return v.take<T>();
        }
        T* rv = v.get<T*>();
        rv->ref();
        v.clear();
        return rv;
    }

    //! returns a referenced value; caller owns the reference; the current object is not disturbed
    DLLEXPORT QoreValue getReferencedValue();

    //! returns the stored AbstractQoreNode pointer and sets the dereference flag as an output variable
    DLLLOCAL AbstractQoreNode* takeNode(bool& nd) {
        if (v.hasNode()) {
            nd = needs_deref;
            if (needs_deref) {
                needs_deref = false;
                return v.takeNode();
            }
            AbstractQoreNode* rv = v.getPointerUnsafe();
            v.clear();
            return rv;
        }
        nd = true;
        return v.takeNode();
    }

    //! returns the stored value and sets the dereference flag as an output variable
    DLLLOCAL QoreValue takeValue(bool& nd) {
        nd = needs_deref;
        needs_deref = false;
        QoreValue rv = v;
        if (v.isPointer()) {
            v.clear();
        }
        return rv;
    }

    //! returns the stored value which must be dereferenced if it is a node object
    DLLLOCAL void takeValueFrom(ValueOptionalRefHolder& val) {
        if (needs_deref)
            v.discard(xsink);
        v = val.takeValue(needs_deref);
    }

    //! returns a QoreValue after incrementing the reference count of any node value stored if necessary
    DLLEXPORT QoreValue takeReferencedValue();
};

//! evaluates an AbstractQoreNode and dereferences the stored value in the destructor
class ValueEvalRefHolder : public ValueOptionalRefHolder {
    friend class qore_value_eval_ref_holder_ops;
public:
    //! creates the object with with no evaluation
    DLLEXPORT ValueEvalRefHolder(ExceptionSink* xs);

    //! evaluates the exp argument (gets RuntimeConfig from TLS)
    DLLEXPORT ValueEvalRefHolder(const AbstractQoreNode* exp, ExceptionSink* xs);

    //! evaluates the exp argument (gets RuntimeConfig from TLS)
    DLLEXPORT ValueEvalRefHolder(const QoreValue exp, ExceptionSink* xs);

    //! evaluates the exp argument with RuntimeConfig
    DLLLOCAL ValueEvalRefHolder(RuntimeConfig& rc, const AbstractQoreNode* exp, ExceptionSink* xs);

    //! evaluates the exp argument with RuntimeConfig
    DLLLOCAL ValueEvalRefHolder(RuntimeConfig& rc, const QoreValue exp, ExceptionSink* xs);

    //! evaluates the argument (gets RuntimeConfig from TLS), returns -1 for error, 0 = OK
    DLLEXPORT int eval(const AbstractQoreNode* exp);

    //! evaluates the argument (gets RuntimeConfig from TLS), returns -1 for error, 0 = OK
    DLLEXPORT int eval(const QoreValue exp);


protected:

    };

//! evaluates an AbstractQoreNode and dereferences the stored value in the destructor
class ValueEvalOptimizedRefHolder : public ValueEvalRefHolder {
public:
    //! evaluates the exp argument
    DLLEXPORT ValueEvalOptimizedRefHolder(const QoreValue& exp, ExceptionSink* xs);

    //! creates the object with with no evaluation
    DLLEXPORT ValueEvalOptimizedRefHolder(ExceptionSink* xs);

    //! evaluates the argument, returns -1 for error, 0 = OK
    DLLEXPORT int eval(const QoreValue& exp);
};

//! "bool"
DLLEXPORT extern const char* qoreBoolTypeName;
//! "int"
DLLEXPORT extern const char* qoreIntTypeName;
//! "float"
DLLEXPORT extern const char* qoreFloatTypeName;
//! "char"
DLLEXPORT extern const char* qoreCharTypeName;

#endif // _QORE_QOREVALUE_H
