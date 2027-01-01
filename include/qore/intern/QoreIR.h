/* -*- indent-tabs-mode: nil -*- */
/*
    QoreIR.h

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

#ifndef _QORE_INTERN_QOREIR_H
#define _QORE_INTERN_QOREIR_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <qore/Qore.h>
#include "qore/intern/QoreCallTargetCheckCache.h"
#include <qore/intern/QoreTypeInfo.h>

//! how the thread of a background helper uses the object of the starting code (defined in qore_thread_intern.h)
enum QoreBackgroundHelperSelf : uint8_t;

class LocalVar;
class Var;
class VarRefNode;
class VarRefNewObjectNode;
class OnBlockExitStatement;
class QoreFunction;
class UserVariantBase;
class StatementBlock;
class AbstractStatement;
class CaseNodeRegex;
class QoreIRFunction;
class LVList;
class QoreIRInstruction;
class FunctionalOperator;
class ContextStatement;
class SummarizeStatement;
class CaseNode;
class CaseNodeRegex;
class QoreTypeInfo;
class QoreMethod;
class QoreClass;
class qore_class_private;
class QoreVarInfo;
class QoreCastOperatorNode;
class AbstractQoreFunctionVariant;
class QoreClosureParseNode;
class RuntimeConstantRefNode;
class ParseReferenceNode;
class NewHashDeclNode;
class NewComplexHashNode;
class NewComplexListNode;
class NewComplexBufferNode;
class VarRefNewObjectNode;
class QoreEnumMember;
struct QoreAOTMethodDispatchCache;

//! frees the method dispatch cache of an IR call site (defined in JITRuntime.cpp, where its type is complete)
DLLLOCAL void qore_ir_delete_method_dispatch_cache(QoreAOTMethodDispatchCache* cache);
class TypedHashDecl;
class AbstractQoreNode;

//! Returns true if \a lv can hold a reference at runtime
/** A declared reference obviously can, but so can an untyped ("auto") local:
    \c "auto r = \\v" stores a reference in it, and a reference passed to an \c "auto"
    parameter arrives the same way, so the declared type rules out neither.  A *write* to such
    a local has to go through LocalVar::getLValue() so that it follows the reference to the
    aliased variable, which means the local cannot live only in a private,
    runtime-stack-free slot, and the value caches must be invalidated afterwards because the
    write landed on another variable.  Reads need no such care: a reference bound to a
    non-reference local is dereferenced when the private slot is loaded.

    Untyped locals are common, so this is deliberately the widest test; callers narrow it with
    qore_ir_local_is_written() and, for body locals, with the reference-creation check in
    QoreIRFunction::computeIROnlyLocals().
*/
DLLLOCAL bool qore_ir_local_may_hold_reference(const LocalVar* lv);

//! returns true if a call of the method variant can run an override of it
/** The declared return type of a method does not bind an override, which can return any value, so the result of such
    a call has no type that the code can rely on (qore#8037); a static method, a final or \c private:internal one and
    a method of a final class have no override

    @param method the method, if known
    @param variant the variant that the call resolved
*/
DLLLOCAL bool qore_ir_method_call_may_run_override(const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant);

//! Returns true if \a lv is written anywhere in \a ir_func
/** Combines the StoreLocal inventory with the lvalue-path, COW-container and weak-store
    inventories, which together cover every way IR can assign a local.
*/
DLLLOCAL bool qore_ir_local_is_written(const QoreIRFunction& ir_func, const LocalVar* lv);

//! Collects the locals that the handlers of \a ir_func (on_exit, on_error, on_success, and their handlers) can write,
//! and those that \a ir_func creates a reference to, which a handler can write through the reference; returns false
//! if any local can be written (a write that the analysis cannot attribute to a local), as then \a written is not
//! complete (qore#6314)
/** Defined in QoreIRTakeOver.cpp, which is compiled outside the single compilation unit of libqore
*/
DLLLOCAL bool qore_ir_collect_handler_written_locals(const QoreIRFunction& ir_func,
        std::unordered_set<const void*>& written);

//! Returns true if \a ir_func can leave the function by a deoptimization: it has a guard with a deopt target
/** The deoptimization runs the function again from its parameters' runtime variables, so such a function takes no
    parameter over (native code: QoreIRToLLVM::preCreateLocalAllocas(); the IR interpreter:
    buildInterpreterAnalysis()).  A fast entry returns only the result of the function and cannot ask for the run.
    No lowering makes such a function (QoreIRLowering::maybeInsertNotNothingGuard(), qore#9381), which a debug build
    asserts at the end of the lowering of each function
*/
DLLLOCAL bool qore_ir_function_may_deopt(const QoreIRFunction& ir_func);

//! Splits the large function \a fn into a coordinator and bounded helpers before its JIT compilation (qore#6379)
/** Outlines regions of \a fn, a private copy of a function's IR, with the outliner of qcc (lib/QoreAOT.cpp,
    design/aot-function-outlining.md): \a fn becomes the coordinator, which calls its helpers
    (QoreIRFunction::jit_split_helpers), and its QoreIRFunction::ast_visible_body_locals gives the body locals that the
    wrapper of its native code instantiates, which include the IR-only locals that a helper shares with it.

    @return true if the function was split; false with the reason in \a why if not, when \a fn is unchanged
*/
DLLLOCAL bool qore_jit_split_function(QoreIRFunction& fn, std::string& why);

//! Sets QoreIRFunction::param_take_over of \a ir_func for the \a num_params parameters \a params of its signature
/** The AST interpreter's parameter takes the caller's temporary argument over (UserVariantBase::setupCall()), so a
    write to the parameter releases the argument, and the destructor of an object that the caller no longer holds runs
    at the write.  A parameter takes its argument over in this sense if it can hold an object (directly or in a
    container) and the function writes it; a write that the IR of the function does not record counts as well: one in
    a closure that captures the parameter (LocalVar::closureUse()), one through a reference to the parameter that the
    function creates, and one in a handler of the function (on_exit, on_error, on_success), which is a function of its
    own (QoreIROnBlockExitInstruction::handler_ir; qore#6004).  The function is walked once, for all of its
    parameters.  Defined in QoreIRTakeOver.cpp, which is compiled outside the single compilation unit of libqore
*/
DLLLOCAL void qore_ir_compute_param_take_over(QoreIRFunction& ir_func, LocalVar* const* params, unsigned num_params);

//! Returns true if a parameter of \a params takes its argument over (see qore_ir_compute_param_take_over()); if
//! \a take_over is not null, the keys of all such parameters are added to it
/** Called once per function by the IR interpreter's analysis and by native code generation, whose binding of such a
    parameter from the runtime stack takes the value over (see design/param-take-over.md); defined in
    QoreIRTakeOver.cpp
*/
DLLLOCAL bool qore_ir_collect_take_over_params(const QoreIRFunction& ir_func, const LocalVar* const* params,
        unsigned num_params, std::unordered_set<const void*>* take_over);

//! As qore_ir_collect_take_over_params() for the parameters of QoreIRFunction::param_local_vars, which every build of
//! an IR function sets, also those of the AOT compiler, which do not set QoreIRFunction::param_take_over
DLLLOCAL bool qore_ir_collect_take_over_params(const QoreIRFunction& ir_func,
        std::unordered_set<const void*>* take_over);

//! Returns true if \a inst is a range slice or an extract (also in an exception region, as an Invoke)
/** Its value is a new list, string or binary, a temporary that a call that takes it as an argument consumes as it consumes a
    call's result, so that a parameter that takes it over releases it when it is written, as in the AST interpreter
    (issue #5958); defined in QoreIRTakeOver.cpp
*/
DLLLOCAL bool qore_ir_is_sequence_temp(const QoreIRInstruction* inst);

DLLLOCAL bool qore_plugin_get_value_profile_info(const AbstractQoreNode* node, std::string& module_name,
    uint16_t& local_type_id, const QoreTypeInfo*& type_info);

/** IR opcode identifiers.

    IMPORTANT: Opcode IDs are explicitly numbered for binary compatibility.
    When adding new opcodes:
    - Always assign the next available ID after the current maximum
    - Never reuse or reassign an existing ID
    - Never insert opcodes in the middle of the enum
    - Update QORE_IR_MAX_OPCODE after adding new opcodes
    When removing opcodes:
    - Leave the ID as a gap (comment it out but preserve the number)
    - The runtime should handle unknown opcodes gracefully
*/
enum class QoreIROpcode : uint16_t {
    // Constants (0-6)
    ConstInt            = 0,
    ConstFloat          = 1,
    ConstBool           = 2,
    ConstNothing        = 3,
    ConstNull           = 4,
    ConstString         = 5,
    ConstDate           = 6,

    // List/Hash construction (7-18)
    MakeList            = 7,
    MakeHash            = 8,
    CreateEmptyList     = 9,    // Create empty list for functional operator results
    CreateSizedList     = 10,   // Create list with pre-allocated capacity (for typed map loops)
    ListAppend          = 11,   // Append value to list (for map/select loops)
    ListSize            = 12,   // Get list element count (returns native i64)
    ListGetInt          = 13,   // Get int element from list by index (returns native i64)
    ListGetFloat        = 14,   // Get float element from list by index (returns native double)
    ListGetValue        = 15,   // Get any element from list by index (returns nanboxed QoreValue)
    ListSetInt          = 16,   // Set int element in list by index (for pre-sized typed map output)
    ListSetFloat        = 17,   // Set float element in list by index
    ListSetValue        = 18,   // Set any element in list by index

    // Arithmetic (19-44)
    AddInt              = 19,
    AddFloat            = 20,
    AddAny              = 21,
    AddString           = 22,   // Typed string concatenation (no runtime type checks)
    StringConcat        = 23,   // Multi-string concatenation (a + b + c + d in one pass)
    SubInt              = 24,
    SubFloat            = 25,
    SubAny              = 26,
    MulInt              = 27,
    MulFloat            = 28,
    MulAny              = 29,
    DivInt              = 30,
    DivFloat            = 31,
    DivAny              = 32,
    ModInt              = 33,
    ModAny              = 34,
    AndInt              = 35,
    AndAny              = 36,
    OrInt               = 37,
    OrAny               = 38,
    XorInt              = 39,
    XorAny              = 40,
    ShlInt              = 41,
    ShlAny              = 42,
    ShrInt              = 43,
    ShrAny              = 44,

    // Compound assignment (45-68)
    ShlAssignInt        = 45,
    ShlAssignAny        = 46,
    ShrAssignInt        = 47,
    ShrAssignAny        = 48,
    AddAssignInt        = 49,
    AddAssignFloat      = 50,
    AddAssignAny        = 51,
    SubAssignInt        = 52,
    SubAssignFloat      = 53,
    SubAssignAny        = 54,
    MulAssignInt        = 55,
    MulAssignFloat      = 56,
    MulAssignAny        = 57,
    DivAssignInt        = 58,
    DivAssignFloat      = 59,
    DivAssignAny        = 60,
    ModAssignInt        = 61,
    ModAssignAny        = 62,
    AndAssignInt        = 63,
    AndAssignAny        = 64,
    OrAssignInt         = 65,
    OrAssignAny         = 66,
    XorAssignInt        = 67,
    XorAssignAny        = 68,

    // LValue operations (69-89)
    LoadLValue          = 69,
    StoreLValue         = 70,
    PreIncLValue        = 71,
    PreDecLValue        = 72,
    PostIncLValue       = 73,
    PostDecLValue       = 74,
    AddAssignLValue     = 75,
    SubAssignLValue     = 76,
    MulAssignLValue     = 77,
    DivAssignLValue     = 78,
    ModAssignLValue     = 79,
    AndAssignLValue     = 80,
    OrAssignLValue      = 81,
    XorAssignLValue     = 82,
    ShlAssignLValue     = 83,
    ShrAssignLValue     = 84,
    ShiftLValue         = 85,
    UnshiftLValue       = 86,
    PopAny              = 87,
    PushAny             = 88,
    SpliceLValue        = 89,

    // Extract/Remove (90-99)
    ExtractAny          = 90,
    ExtractList         = 91,
    ExtractString       = 92,
    ExtractBinary       = 93,
    RemoveAny           = 94,
    RemoveList          = 95,
    RemoveHash          = 96,
    RemoveObject        = 97,
    RemoveString        = 98,
    RemoveBinary        = 99,

    // Collection utilities (100-122)
    KeysAny             = 100,
    KeysList            = 101,
    KeysHash            = 102,
    RegexMatchAny       = 103,
    RegexMatchBool      = 104,
    RegexNMatchBool     = 105,
    RegexExtractAny     = 106,
    RegexExtractList    = 107,
    RegexSubstAny       = 108,
    RegexSubstString    = 109,
    InstanceOfBool      = 110,
    TrimAny             = 111,
    TrimString          = 112,
    ChompAny            = 113,
    ChompString         = 114,
    TransliterateAny    = 115,
    TransliterateString = 116,
    BackgroundInt        = 117,
    ListAssignAny       = 118,
    ExistsAny           = 119,
    ExistsBool          = 120,
    ElementsAny         = 121,
    ElementsInt         = 122,

    // Dot-eval (123-130)
    DotEvalAny          = 123,
    DotEvalInt          = 124,
    DotEvalFloat        = 125,
    DotEvalString       = 126,
    DotEvalDate         = 127,
    DotEvalList         = 128,
    DotEvalHash         = 129,
    DotEvalObject       = 130,

    // Iterators and control (131-141)
    MapSelectList       = 131,
    HashMap             = 132,
    HashMapSelect       = 133,
    IteratorCreate      = 134,  // Create iterator from list/iterable
    IteratorNext        = 135,  // Advance iterator, branch if done, store value
    OnBlockExit         = 136,
    ScopeEnter          = 137,
    ScopeExit           = 138,
    ThreadExit          = 139,
    //! Create a Context frame from the context hash expression, where/sort
    //! modifiers, and optional name.  Result is an opaque Context* handle
    //! (as i64) pushed on the thread-local context stack, or 0 on failure
    //! (xsink set).  Evaluates the context expression and any where/sort
    //! filters internally via the runtime Context class.
    Context             = 140,
    //! \deprecated Only reached from AST-execution fallback.  Kept for
    //! backward-compatible IR serialization of the `summarize` statement;
    //! never emitted under %modern (which requires PO_NO_SUMMARIZE).
    Summarize           = 141,

    // Comparisons (142-171)
    EqInt               = 142,
    EqFloat             = 143,
    EqString            = 144,
    EqAny               = 145,
    NeInt               = 146,
    NeFloat             = 147,
    NeString            = 148,
    NeAny               = 149,
    EqHard              = 150,
    NeHard              = 151,
    LtInt               = 152,
    LtFloat             = 153,
    LtString            = 154,
    LtAny               = 155,
    LeInt               = 156,
    LeFloat             = 157,
    LeString            = 158,
    LeAny               = 159,
    GtInt               = 160,
    GtFloat             = 161,
    GtString            = 162,
    GtAny               = 163,
    GeInt               = 164,
    GeFloat             = 165,
    GeString            = 166,
    GeAny               = 167,
    CmpInt              = 168,
    CmpFloat            = 169,
    CmpString           = 170,
    CmpAny              = 171,

    // Type coercion and logic (172-179)
    ToBool              = 172,
    Not                 = 173,
    IsNullOrNothing     = 174,
    Phi                 = 175,
    UnaryPlusAny        = 176,
    UnaryMinusInt       = 177,
    UnaryMinusFloat     = 178,
    UnaryMinusAny       = 179,

    // Fold operations (180-205)
    FoldlAny            = 180,
    FoldlInt            = 181,
    FoldlFloat          = 182,
    FoldrAny            = 183,
    FoldrInt            = 184,
    FoldrFloat          = 185,
    // Optimized fold operations (native LLVM loops)
    FoldlSumInt         = 186,  // foldl $1 + $2, list, init
    FoldlSumFloat       = 187,
    FoldlProdInt        = 188,  // foldl $1 * $2, list, init
    FoldlProdFloat      = 189,
    FoldlDiffInt        = 190,  // foldl $1 - $2, list, init
    FoldlDiffFloat      = 191,
    FoldlMinInt         = 192,  // foldl min($1, $2), list, init
    FoldlMinFloat       = 193,
    FoldlMaxInt         = 194,  // foldl max($1, $2), list, init
    FoldlMaxFloat       = 195,
    // Optimized foldr operations (native LLVM loops)
    FoldrSumInt         = 196,  // foldr $1 + $2, list
    FoldrSumFloat       = 197,
    FoldrProdInt        = 198,  // foldr $1 * $2, list
    FoldrProdFloat      = 199,
    FoldrDiffInt        = 200,  // foldr $1 - $2, list (reverse iteration)
    FoldrDiffFloat      = 201,
    FoldrMinInt         = 202,  // foldr min($1, $2), list
    FoldrMinFloat       = 203,
    FoldrMaxInt         = 204,  // foldr max($1, $2), list
    FoldrMaxFloat       = 205,

    // Map operations (206-219)
    MapAny              = 206,
    MapInt              = 207,
    MapFloat            = 208,
    // Optimized map operations (native LLVM loops)
    MapScaleInt         = 209,  // map $1 * const, list
    MapScaleFloat       = 210,
    MapOffsetInt        = 211,  // map $1 + const, list
    MapOffsetFloat      = 212,
    MapSquareInt        = 213,  // map $1 * $1, list
    MapSquareFloat      = 214,
    // Fully specialized hash-key map operations (single C++ runtime call)
    MapHashKeyValue     = 215,  // map $1.key, list<hash> -> list<auto>; operands[1], if present: an empty list with
                                // the declared type of the values, which are checked as values of that list
    MapHashKeyInt       = 216,  // map $1.key, list<hash> -> list<int> or list<*int> (int values)
    MapHashKeyOffsetInt = 217,  // map ($1.key + N), list<hash> -> list<int>
    MapHashKeyScaleInt  = 218,  // map ($1.key * N), list<hash> -> list<int>
    HashMapTwoKeys      = 219,  // map {$1.k1: $1.k2}, list<hash> -> hash<auto>

    // Select operations (220-238)
    SelectAny           = 220,
    SelectInt           = 221,
    SelectFloat         = 222,
    // Optimized select operations (native LLVM loops)
    SelectPositiveInt   = 223,  // select $1 > 0, list
    SelectPositiveFloat = 224,
    SelectNonZeroInt    = 225,  // select $1 != 0, list
    SelectNonZeroFloat  = 226,
    // Fused map+select operations (single-pass, no intermediate list)
    FusedMapSelectScalePositiveInt      = 227,  // (map $1 * c, (select list, $1 > 0))
    FusedMapSelectScalePositiveFloat    = 228,
    FusedMapSelectOffsetPositiveInt     = 229,  // (map $1 + c, (select list, $1 > 0))
    FusedMapSelectOffsetPositiveFloat   = 230,
    FusedMapSelectSquarePositiveInt     = 231,  // (map $1 * $1, (select list, $1 > 0))
    FusedMapSelectSquarePositiveFloat   = 232,
    // Fused map+foldl operations (single-pass, no intermediate list)
    FusedMapFoldlSumScaleInt            = 233,  // foldl $1 + $2, (map $1 * c, list)
    FusedMapFoldlSumScaleFloat          = 234,
    FusedMapFoldlSumSquareInt           = 235,  // foldl $1 + $2, (map $1 * $1, list)
    FusedMapFoldlSumSquareFloat         = 236,
    FusedMapFoldlProdScaleInt           = 237,  // foldl $1 * $2, (map $1 * c, list)
    FusedMapFoldlProdScaleFloat         = 238,

    // AST-delegated functional operators (239-241)
    MapSelectAny        = 239,
    HashMapAny          = 240,
    HashMapSelectAny    = 241,

    // Range operations (242-248)
    RangeAny            = 242,
    RangeInt            = 243,
    RangeFloat          = 244,
    RangeDate           = 245,
    RangeSliceAny       = 246,
    RangeSliceInt       = 247,
    RangeSliceFloat     = 248,

    // Cast operations (249-254)
    CastAny             = 249,
    CastList            = 250,
    CastHash            = 251,  // Cast to bare hashdecl type or plain hash
    CastObject          = 252,
    CastEnum            = 253,
    CastComplexHash     = 254,  // Cast to complex hash type (hash<KeyType, ValueType>)

    // Control flow (255-260)
    Br                  = 255,
    BrIf                = 256,
    SwitchInt           = 257,  // Integer switch with LLVM switch instruction
    SwitchString        = 258,  // String switch with hash-table lookup
    Return              = 259,
    ReturnNothing       = 260,

    // Variable access (261-270)
    LoadLocal           = 261,
    StoreLocal          = 262,
    UninstantiateLocal  = 263,  // Uninstantiate a local variable at block scope exit
    LoadArg             = 264,
    LoadClosure         = 265,
    StoreClosure        = 266,
    LoadGlobal          = 267,
    StoreGlobal         = 268,
    LoadThreadLocal     = 269,
    StoreThreadLocal    = 270,

    // Implicit argument opcodes (271-278)
    LoadImplicitArg     = 271,  // Load $1, $2, etc. by offset (0 for $1, 1 for $2, etc.)
    LoadImplicitArgv    = 272,  // Load entire $argv list
    LoadImplicitElement = 273,  // Load $# (current element index in map/select)
    // Context setup/teardown for functional operators (map, select, foldl, etc.)
    PushImplicitArg     = 274,  // Push value as $1, result = old context for restoration
    SetImplicitArgv     = 275,  // Set list directly as implicit args; with two operands, the values of a fold's
                                // (accumulator, element) list, set in a spare list of the thread (qore#5809)
    PopImplicitArg      = 276,  // Restore previous $1 context (operand = old context)
    PushImplicitElement = 277,  // Push index as $#, result = old element for restoration
    // Restore previous $# context (operand = old element); with a second operand, the result of the
    // PushImplicitElement before a foreach statement's loop, it sets the index of the loop's next element
    // (operands[0]) and leaves the push open: the loop saves the enclosing element once (qore#7379)
    PopImplicitElement  = 278,

    // Direct access opcodes (279-282)
    HashKeyAccess       = 279,  // Load hash.key - direct hash member access
    HashKeyAccessInt    = 280,  // Load hash.key as native int64 (known int value type)
    LoadSelfMember      = 281,  // Load self.member_name - accesses current object's member
    LoadStaticVar       = 282,  // Load static class variable - accesses QoreVarInfo directly

    // Object instantiation (283)
    NewObject           = 283,  // Create new object - calls QoreClass::execConstructor directly

    // Constant and closure creation (284-288)
    LoadConstant        = 284,  // Load runtime constant - accesses ConstantEntry::saved_val
    CreateClosure       = 285,  // Create closure/lambda
    CreateCallRef       = 286,  // Create call reference - function/static method references
    CreateMethodRef     = 287,  // Create method reference - object method references
    CreateParseRef      = 288,  // Create parse reference - \var lvalue references

    // Typed container construction (289-292)
    NewHashDecl         = 289,  // Create new hashdecl instance
    NewComplexHash      = 290,  // Create new typed hash
    NewComplexList      = 291,  // Create new typed list
    VrnConstruct        = 292,  // Construct value for VarRefNewObjectNode (non-object types)

    // Hash building (293)
    HashSetKeyValue     = 293,  // Set key-value pair in hash (for hash map loops)

    // Reverse iteration (294)
    IteratorCreateReverse = 294, // Create reverse iterator from list/iterable (for foldr)

    // Function/method calls (295-306)
    Call                = 295,
    CallDirect          = 296,  // Direct function call - resolved at parse time
    CallIndirect        = 297,  //!< Reserved: never emitted; call references use CallClosureDirect
    CallMethod          = 298,
    CallMethodDirect    = 299,  // Direct method call - no dispatch needed
    InvokeMethodDirect  = 300,  // Direct method call with exception handling
    CallStatic          = 301,
    CallStaticDirect    = 302,  // Direct static method call - pre-evaluated args
    DotEvalMethodDirect = 303,  // Direct dot-eval method call - pre-evaluated base+args
    InvokeDotEvalMethodDirect = 304, // Direct dot-eval with exception handling
    CallClosureDirect   = 305,  // Direct closure/callref call
    Invoke              = 306,

    // Type guards (307-311)
    GuardInt            = 307,
    GetObjectClass      = 308,  // Get runtime class pointer from object value
    GuardFloat          = 309,
    GuardType           = 310,
    GuardNotNothing     = 311,

    // Exception handling (312-317)
    LandingPad          = 312,
    CatchException      = 313,
    CatchCleanup        = 314,
    Rethrow             = 315,
    Throw               = 316,
    InvokeSimError      = 317,

    // Reference management (318-320)
    Incref              = 318,
    Decref              = 319,
    DecrefNoThrow       = 320,

    // Regex switch (321)
    SwitchRegexMatch    = 321,  // Test switch regex case: (switch_val, regex_case_ptr) -> bool

    // Native list push (322)
    ListPush            = 322,  // Native list push: (list, value) -> list (in-place push)

    // Reference foreach opcodes (323-328)
    RefForeachInit      = 323,  // Init ref foreach state from ParseReferenceNode expr -> state handle
    RefForeachSize      = 324,  // Get iteration count from state handle -> int64
    RefForeachGetEntry  = 325,  // Get element at index: (state, index) -> value
    RefForeachRecord    = 326,  // Record modified value: (state, value) -> void
    RefForeachFinalize  = 327,  // Write back to reference and cleanup: (state) -> void
    RefForeachCleanup   = 328,  // Cleanup without write-back: (state) -> void

    // Number arithmetic (329-332) — typed QoreNumberNode operations
    // Both operands guaranteed NT_NUMBER; no tag-check branches needed.
    // Compile to direct qore_rt_number_* helper calls.
    AddNumber           = 329,
    SubNumber           = 330,
    MulNumber           = 331,
    DivNumber           = 332,

    // Hash element store (333) — write value to hash{const_key} with COW support
    // operands[0] = hash container, operands[1] = value to store
    HashKeyStore        = 333,

    // List element access (334) — load list[index] directly (no AST delegation)
    // operands[0] = list container, operands[1] = index
    ListIndexAccess     = 334,

    // List element store (335) — write value to list[index] with COW support
    // operands[0] = list container, operands[1] = value to store, operands[2] = index
    ListIndexStore      = 335,

    // Fused local int operations (336-338) — reduce dispatch overhead for tight loops
    // These fuse multiple instructions (load+op+store) into single opcodes.
    AddAssignLocalInt   = 336,  // target_local += source_local (both typed int)
    IncrementLocalInt   = 337,  // local += delta (typed int local, constant delta)
    BranchIfLtLocalInt  = 338,  // if (lhs_local < rhs_local) goto true else goto false
    ConstEnum           = 339,  // TAG_ENUM constant from QoreEnumMember*

    // Read-only list element access (343) — borrowed reference, no refSelf
    // operands[0] = list container, operands[1] = index
    // Safe when the list outlives the use of the returned element (e.g., map/select loops)
    ListGetValueNoRef   = 340,

    // Switch case match with enum unwrapping (344)
    // operands[0] = switch expression value
    // Uses CaseNode::matches() which unwraps TAG_ENUM before hard comparison
    SwitchCaseMatch     = 341,

    // Runtime type check (345) — returns native bool (1 if value is NT_LIST or NT_OBJECT, 0 otherwise)
    // Used by map and select to determine if the result should be returned as a list or unwrapped to a scalar
    // operands[0] = the source; operands[1], if given, marks a slice, for which a buffer is a collection
    IsCollectionType    = 342,

    //! Make a hash from constant string keys and value operands (avoids key boxing/conversion)
    MakeHashConstKeys   = 343,

    //! Convert any value to string (replaces builtin string() function call)
    ToString            = 344,

    //! Format a list as sprintf(fmt, args...) — used by assert failure messages
    Sprintf             = 345,

    //! Construct hashdecl from a hash operand — operands[0] = hash value
    //! Unlike NewHashDecl (which delegates to AST node eval), this takes a
    //! pre-lowered hash operand so each sub-expression is a proper IR instruction.
    //! This enables correct AOT serialization of hashdecl constructors with
    //! local variable references in the initializer hash.
    NewHashDeclFromHash = 346,

    //! Explicitly instantiate a closure-use local variable on the cvstack at block entry.
    //! Pairs with UninstantiateLocal at block exit to ensure proper lifecycle for
    //! closure-captured block-scoped variables.
    InstantiateLocal    = 347,

    //! Timeout arithmetic: int (milliseconds) +/- date → date
    //! Unlike AddAny/SubAny which treat int as seconds, these treat int as ms
    //! (matching the timeout type convention where values are stored as ms ints)
    AddTimeout          = 348,
    SubTimeout          = 349,

    //! Dynamic hash/object dereference with pre-evaluated key: operands[0]=base, operands[1]=key
    //! Used when key is not a constant string (h{var}, h{list} for slicing)
    HashDerefDynamic    = 350,
    //! Dynamic list/container index with pre-evaluated index: operands[0]=container, operands[1]=index
    ListIndexDynamic    = 351,
    //! Dynamic hash key store: operands[0]=hash, operands[1]=value, operands[2]=key
    //! Like HashKeyStore but key is a pre-evaluated IR value instead of constant string
    HashKeyStoreDynamic = 352,

    //! Lvalue path operations — structured path replaces AST EXPR_TREE for lvalue access
    //! All use LValueHelper::navigatePath() for correct locking/COW/DGC/deferred-deref
    LValuePathAssign    = 353,  //!< lvalue = val (simple assignment via path)
    LValuePathCompound  = 354,  //!< lvalue OP= val (compound assignment: +=, -=, *=, /=, etc.)
    LValuePathUnary     = 355,  //!< unary lvalue op: ++, --, remove, delete, shift, pop, trim, chomp
    LValuePathBinaryMut = 356,  //!< binary mutation: push, unshift, regex subst, transliterate
    LValuePathTernary   = 357,  //!< ternary: splice, extract

    //! Statement-scoped temp cleanup: marker + drain pair.
    //!
    //! `PushTempMark` pushes a sentinel (UINT32_MAX) onto the runtime cleanup
    //! vector.  `DiscardTemps` drains cleanup entries back to (and including)
    //! the nearest sentinel, so expression temps created during a statement
    //! are destructed at statement end — matching AST-mode ValueEvalRefHolder
    //! destructor timing.  Using a marker (rather than draining the entire
    //! cleanup vector) preserves OUTER-scope temps such as a `foreach` list
    //! expression's iterator temp, which must outlive the loop body.
    //!
    //! No operands, no result.  LLVM mode drains generated cleanup slots
    //! created since the nearest mark.
    DiscardTemps        = 358,  //!< drain cleanup back to nearest PushTempMark
    PushTempMark        = 359,  //!< push UINT32_MAX sentinel onto cleanup

    //! Call an AOT-emitted helper function by LLVM symbol name.
    //! Used by the init-expression outlining pass (Phase 1.5 of the
    //! Qorus AOT migration) to split a pathologically large init-expr
    //! LLVM function — e.g. a `public const` bound to a 100-element
    //! hash literal — into many small helper functions plus a thin
    //! outer init that stitches their results into the aggregate.
    //!
    //! Helper ABI matches the AOT function signature
    //! (`int64_t (ptr ctx, ptr xsink)`): result is a nan-boxed
    //! QoreValue, exception propagation via the passed-in xsink.
    //! No operands are consumed by the call itself — the helper is
    //! self-contained (its own IR function was lowered separately
    //! in the same module).  The result SSA id receives the helper's
    //! return value.
    //!
    //! Not expected in the IR interpreter path — outlining runs only
    //! during AOT `.qo`/`.qmod` compilation.  The interpreter handler
    //! raises a runtime error if ever encountered.
    CallAOTHelper       = 360,

    //! Context iteration helpers — paired with `Context` (140) for native
    //! IR-lowered `context` statements.  State handle is the Context*
    //! returned by `Context`.
    //!
    //! `ContextMaxPos(state) -> i64` — iteration count (max_pos).
    //! `ContextSetPos(state, index) -> void` — set current row before body.
    //! `ContextDestroy(state) -> void` — pop frame + release hash + free.
    //! Destroy is exception-safe: must be emitted on every exit path
    //! (normal, break, return, exception).
    ContextMaxPos       = 361,
    ContextSetPos       = 362,
    ContextDestroy      = 363,

    //! Execute a shell command from a backquote expression and return stdout as a string.
    //! This replaces the former generic Call/EXPR_TREE path for BackquoteNode.
    Backquote           = 364,

    //! Execute a `find EXP in SOURCE where COND` expression.
    //! Carries the three sub-expressions explicitly so the FindNode itself
    //! never has to be serialized as EXPR_TREE.
    Find                = 365,

    //! Evaluate context references without serializing ContextrefNode /
    //! ContextRowNode expression trees.
    ContextRef          = 366,
    ContextRow          = 367,

    //! Create an independently owned reference to an arbitrary Qore value.
    //! Used when a value must survive cleanup code emitted before its eventual
    //! consumer, such as return expressions evaluated before inlined on_exit
    //! handlers.
    RefSelf             = 368,
    DebugBlock          = 369,
    CheckException      = 370,
    NewComplexBuffer    = 371,  // Create new typed buffer

    //! Plugin operation dispatch opcodes.  These keep the core opcode-id space
    //! fixed while allowing module-registered operations to carry a descriptor
    //! (module/local operation id and resolved process-global operation id)
    //! in the instruction payload.
    PluginUnary         = 372,
    PluginBinary        = 373,
    PluginCall          = 374,
    PluginSubscript     = 375,
    PluginConstruct     = 376,
    PluginDenseBufferUnary  = 377,
    PluginDenseBufferBinary = 378,

    //! Create an iterator using the `iterate` operator's source semantics
    //! (hash pairs, binary bytes, int ranges, AbstractIterator delegation).
    IteratorCreateIterate = 379,

    //! Evaluate `iterate <source>` as an AbstractIterator object.
    IterateValue       = 380,

    //! Inline char constant.
    ConstChar          = 381,

    //! Convert a value to a native int.
    ToInt              = 382,

    //! Convert a value to a native float.
    ToFloat            = 383,

    //! Select hash elements whose constant-key value converts to a positive integer.
    SelectHashKeyPositiveInt = 384,

    //! Constant-key access on a value proven to be an assigned hash.
    HashKeyAccessHash = 385,

    //! Constant-key access on a typed hash value that may still be NOTHING.
    HashKeyAccessHashGuarded = 386,

    //! Advance a retained typed-list foreach source by native index.
    //! These terminators produce a native scalar and branch to the body, or
    //! branch to the done target at the captured or live list bound.
    TypedForeachNextInt = 387,
    TypedForeachNextFloat = 388,
    TypedForeachNextBool = 389,
    TypedForeachNextString = 390,

    //! Fuse map-by-constant-offset with a sum fold without materializing the mapped list.
    FusedMapFoldlSumOffsetInt = 391,
    FusedMapFoldlSumOffsetFloat = 392,

    //! Join an exact list<string> with a constant separator in one allocation-aware pass.
    FoldlStringJoin = 393,

    //! Start an owned string-join accumulator from the first two accepted pipeline values.
    StringJoinStart = 394,

    //! Append a separator and value to a compiler-owned string-join accumulator.
    StringJoinAppend = 395,

    //! Format an int with one compile-time-validated fixed %d conversion.
    SprintfIntFixed = 396,

    //! Append to a typed string using copy-on-write ownership checks.
    AppendStringCow = 397,

    //! Map a constant hash key plus an integer offset with dynamic addition semantics.
    MapHashKeyOffsetAny = 398,

    //! Set the logical length of a fresh scalar list after direct output stores.
    ListSetLength = 399,

    //! Load a boolean constant in the boxed QoreValue representation.
    ConstBoolBoxed = 400,

    //! Proven in-bounds borrowed boxed list read.  Emitted only when loop
    //! analysis proves a stable exact typed list, a nonnegative bounded index,
    //! and non-escaping uses of the result.
    ListGetValueNoRefUnchecked = 401,

    //! Join an assigned exact list<string> using the separator's encoding.
    ListStringJoin = 402,

    //! Reverse-fold an exact list<string> with a constant separator.
    FoldrStringJoin = 403,

    //! Join the dense result of an identity map over an exact list<string>.
    ListStringJoinIdentityMap = 404,

    //! Start a pseudo-method join accumulator in the separator's encoding.
    StringMethodJoinStart = 405,

    //! Format an exact list<int> with fixed sprintf metadata and join in one pass.
    ListIntSprintfJoin = 406,

    //! Close the temp scope of an expression whose value is used after other code has run, keeping the value.
    //!
    //! operands[0] = the value to keep; result = the same value, owned by the enclosing temp scope.
    //! Pairs with the `PushTempMark` emitted before the expression was lowered, like `DiscardTemps`: every
    //! other temp of the expression is released here, for example before an lvalue mutation that uses the
    //! value evaluates copy-on-write, or before a foreach body runs.  See design/lvalue-loads-in-ir.md.
    DiscardTempsKeep = 407,

    //! Release the temps of a temp scope that a `break` or `continue` leaves.
    //!
    //! No operands, no result.  `temp_scope_id` names the scope's `PushTempMark`.  The jump leaves the scope on
    //! this path only, so unlike `DiscardTemps` the scope stays open for the code laid out after this
    //! instruction.  The lowering emits one for each scope that the jump leaves, innermost first and interleaved
    //! with the cleanup of the blocks that it leaves; `unwind_inner_temp_scope_id` names the scope released just
    //! before (0: none), which bounds what native code releases here.  The IR interpreter drains the cleanup
    //! vector back to (and including) the mark.  See design/ir-loop-jump-temp-scope.md.
    UnwindTemps = 408,

    //! Check the value of a return statement against the declared return type, before the statement leaves its
    //! blocks.
    //!
    //! operands[0] = the value returned; no result.  `element_type` = the declared return type.  The AST interpreter
    //! checks the value in the return statement (ReturnStatement::execImpl()), so its error - "<return statement>
    //! expects type ..." for no value or a value of another type - is raised inside the blocks of the statement: a
    //! catch block around the return statement catches it, and the on_error handlers of the blocks it leaves run.  The
    //! check does not change the value, which the caller converts as before.  The lowering emits one for a return
    //! statement with a value in typed code that leaves something whose behaviour depends on the error (see
    //! QoreIRLowering::returnCleanupObservesError()); for any other, nothing runs between the statement and the Return,
    //! which checks the value for no value itself, and the caller checks its type.  qore_ir_optimize() removes the
    //! checks whose value facts prove the value is accepted as it is.
    CheckReturnValue = 409,

    //! Release the iterator of a foreach statement that a return or break leaves before the iterator is exhausted.
    //!
    //! operands[0] = the iterator handle of IteratorCreate; no result.  The AST interpreter destroys the iterator of
    //! a foreach statement, with the reference that it holds to the list, when the statement ends
    //! (ForEachStatement::execImpl()), so the list is released before the on_exit handlers of the blocks that a return
    //! statement leaves run, and before the statement after a break runs.  The instruction releases the iterator on
    //! the path that leaves the loop only and clears its handle, so an exhausted iterator, which IteratorNext has
    //! released, and the release at the end of the frame find nothing to release.  See design/temporary-lifetime.md.
    IteratorRelease = 410,

    //! Release on a path that a return statement takes the reference that the function holds to a temporary of an
    //! enclosing statement, such as the list of a foreach statement.
    //!
    //! operands[0] = the temporary; no result.  The AST interpreter releases the temporaries of each statement that a
    //! return statement leaves when that statement ends, before the on_exit handlers of the enclosing blocks run, while
    //! the compiled tiers release them at the end of their statement's temp scope, which a return does not reach, or at
    //! the end of the frame.  The instruction releases the reference only when the function holds it as a temporary
    //! that it owns, and only on the path that it is on: the slot of the temporary is cleared, so the release at the
    //! end of the frame finds nothing to release.  See design/temporary-lifetime.md.
    //! With element_type == objectTypeInfo, release a replaced pending return if releasing it can run an object
    //! destructor. Other data stays in the slot until the frame cleanup or a debugger path resumes that return.
    ReleaseOwnedTemp = 411,

    //! Fire the debugger's step event for the statement that follows (QoreIRDebugStatementInstruction).
    //!
    //! No operands and no result.  Emitted before each statement of a StatementBlock when the function can be
    //! debugged (QoreIRFunction::source_dpgm_addr is set), where the AST interpreter calls
    //! ThreadLocalProgramData::dbgStep() for the statement (StatementBlock::execImpl()), so that breakpoints and
    //! stepping stop at every statement as they do with the AST interpreter.  Executing it costs a check whether a
    //! debugger is attached.  Never emitted in code compiled ahead of time, which has no debug events.
    DebugStatement = 412,

    //! Set the type of the result list of a map or map/select operator as the AST interpreter does.
    //!
    //! operands[0] = the result list; operands[1] = the state of ListAppendElement after the last value; no result.
    //! `element_type` = the element type of the list that the AST interpreter creates for the operator
    //! (QoreMapOperatorNode::evalImpl(), QoreMapSelectOperatorNode::evalImpl()).  When the values had a common type,
    //! the list gets list<common type>; otherwise it gets the type of a list created with the element type.  The
    //! values are folded before they are stored, as the AST interpreter folds them before it pushes them, which can
    //! convert them to the element type.  Emitted after the loop that fills the list, unless every value must have
    //! the element type itself (see qore_ir_map_value_type_is_exact()).
    ListSetCommonType = 413,

    //! Set a key of the result hash of a hash map operator and fold the type of the value into the common value type.
    //!
    //! operands[0] = the result hash; operands[1] = the key; operands[2] = the value; operands[3] = the state from
    //! the previous value (0 before the first value); operands[4] = the index of the source element (native int);
    //! result = the new state (native int).  The key and value are set as HashSetKeyValue sets them.  The state
    //! encodes what the AST interpreter tracks in QoreHashMapOperatorNode::evalImpl() and
    //! QoreHashMapSelectOperatorNode::evalImpl(): no value yet, no common type, or the common type so far
    //! (QoreTypeInfo::matchCommonType() over the value types in order).  The value of the first source element starts
    //! the common type, so with a select expression that rejects the first element the values have no common type;
    //! values that replace the value of a key that is already set are folded as well.  The type folded is that of the
    //! value as it is stored, after a conversion to the value type of the hash.  The result hash keeps the declarations
    //! that the common type names until HashSetCommonType or its release (qore_hash_private::pinCommonType()).
    HashSetKeyValueFold = 414,

    //! Set the type of the result hash of a hash map operator from the state of HashSetKeyValueFold.
    //!
    //! operands[0] = the result hash; operands[1] = the state of HashSetKeyValueFold after the last value; no result.
    //! When the values had a common type, the hash gets hash<string, common type>; otherwise its type is not changed.
    HashSetCommonType = 415,

    //! Set the type of the result list of a select operator from the values stored in it, as the AST interpreter
    //! does.
    //!
    //! operands[0] = the result list; operands[1], if present = the source of the select operator; no result.  When
    //! the values of the list have a common type, the list gets list<common type>; otherwise it gets the type of a
    //! list created with the value type of the source, as the AST interpreter creates it
    //! (QoreSelectOperatorNode::evalImpl()), or, without operands[1], with `element_type`.  A select operator stores
    //! the values of its source, which have the value type of the source, so the stored values have the types that
    //! the AST interpreter folds.
    //!
    //! With operands[1], it also gives the empty list of a take, drop, takewhile or takeuntil operator, or of the
    //! source of foldr, the element type of an iterator object before any value is stored: the values are then checked
    //! for this type (see ListAppendElement).
    //!
    //! operands[2], a constant (native int), is present if the source has QoreIRListSourceFlag flags.
    ListSetScannedType = 416,

    //! Append a value to the result list of a map or map/select operator as the AST interpreter pushes it, and fold
    //! the type of the value into the common value type.
    //!
    //! operands[0] = the result list; operands[1] = the value; operands[2] = the state from the previous value (0
    //! before the first value); result = the new state (native int).  The value is converted to the element type of
    //! the list as QoreListNode::push() converts it (qore_list_private::checkVal()), which can raise
    //! RUNTIME-TYPE-ERROR, and the type of the list is not changed: the AST interpreter creates the list with the
    //! element type of the operator and keeps that type while it fills the list, and ListSetCommonType sets the
    //! final type after the loop.  The type of the value as it is stored, after the conversion, is folded as the AST
    //! interpreter folds it (QoreMapOperatorNode::evalImpl(), QoreMapSelectOperatorNode::evalImpl()): the first value
    //! starts the common type.
    //!
    //! When the declared type of the values is one that every value must have exactly (int, float, string, bool), or the
    //! list keeps the type that it was created with (the list of a take, drop, takewhile or takeuntil operator), no
    //! type is folded: operands[2] is then the constant 0 and the result is not used, and the instruction only checks
    //! and stores the value, as the declared type of an expression does not prove the type of its value.
    ListAppendElement = 417,

    //! Check for cancellation every 100 elements of an expression that the AST interpreter checks the same way
    //!
    //! operands[0] = the number of elements done so far (native int); operands[1] = the QoreIRCancelPoint of the
    //! check (native int); operands[2] = the limit of a drop operator, or 0 (native int); no result.  With a limit,
    //! the count is the number of elements skipped while it is below the limit and the number of elements after the
    //! skipped ones otherwise, as the AST interpreter counts them.  When the count is a positive multiple of 100,
    //! qore_check_cancel() is called with the label of the cancellation point, and an exception it raises goes to
    //! the instruction's exception target.  Used where the AST interpreter checks inside the evaluation of an
    //! expression and IR lowers the expression into a loop of its own: the string join of foldl and foldr
    //! (QoreFoldlOperatorNode, "string fold join") in a fused pipeline loop, and the streaming operators
    //! (QoreStreamingOperatorNode).
    CheckCancelEvery = 418,

    //! Raise RANGE-ERROR for the start of a range operator (..) that evaluated to NOTHING, before the end is
    //! evaluated
    //!
    //! operands[0] = the bound; operands[1] = the QoreIRRangeBound that it is (native int); no result.  The AST
    //! interpreter checks the start of a range for NOTHING before it evaluates the end
    //! (QoreRangeOperatorNode::getFunctionalIteratorImpl()), so an end expression with side effects does not run
    //! when the start is NOTHING.  The lowering emits one for the start of a range whose end can have side effects
    //! and whose start can be NOTHING; the operation that makes the range raises the same error for the end, and for
    //! a start that is not checked here.  An exception goes to the instruction's exception target (qore#5665).
    CheckRangeBound = 419,

    //! Apply selectors of a list of selectors with ranges (l[a..b, c]) to the sequence, as the AST interpreter does
    //! (QoreSquareBracketsOperatorNode::doSquareBracketsListRange())
    //!
    //! With QoreIRListSelectorFlag::Begin: operands[0] = the sequence; operands[1] = the QoreIRListSelectorFlag flags
    //! (native int); operands[2...] = selectors; the result is an empty list, string or binary object for a sequence
    //! of that type, with the selectors applied, and NOTHING for any other sequence, to which the AST interpreter
    //! applies no selector.  A Begin step without selectors comes before the selectors when the type of the sequence
    //! is not known, and the lowering branches past them when its result is NOTHING; when the sequence is known to be
    //! a list, a string or a binary object, the first step that applies selectors is the Begin step.  Every other
    //! step has no result: operands[0] = the result of the Begin step; operands[1] = the sequence; operands[2] = the
    //! flags; operands[3...] = the selectors; it adds what they select to the result of the Begin step, which it
    //! changes in place.  The selectors are given in order: an index, or the start and the end of a range (see
    //! QoreIRListSelectorFlag::RangeShift).  With QoreIRListSelectorFlag::Last a list result also gets the type of the
    //! values that it holds.  The result of the Begin step is the value of the expression, and it holds the only
    //! reference to it, which keeps it unshared.  The AST interpreter evaluates each selector only after it has
    //! applied the previous one, and stops at the first exception, so the lowering emits a step before each selector
    //! that can have side effects or raise; a step also applies the selectors after that one that cannot (constants
    //! and reads of int locals), since the order in which they are evaluated cannot be observed.  An exception goes
    //! to the instruction's exception target (qore#5665).  A list of selectors none of which can have side effects
    //! or raise is lowered as one ListIndexDynamic instruction instead.
    ListSelectorStep = 420,

    //! Create the iterator of a list of selectors with ranges (seq[a..b, c]) that a foreach statement or a functional
    //! or streaming operator uses as its source, as the AST interpreter iterates it
    //! (QoreSquareBracketsOperatorNode::getFunctionalIteratorImpl())
    //!
    //! A QoreIRIteratorCreateInstruction: iterable = the sequence; operands[0] = the QoreIRListSelectorFlag flags
    //! (native int: StringIndexChar, NegativeOffsets); operands[1] = the number of selectors (native int); result =
    //! the iterator handle, as with IteratorCreate, which IteratorNextSelectors, IteratorRelease and the cleanups of the
    //! frame use; no iterator (0) for a sequence that is not a list, a string or a binary object.  The AST interpreter iterates the selectors of a list
    //! sequence lazily (QoreFunctionalSquareBracketsComplexOperator): a selector is evaluated only when the elements
    //! of the previous ones have been given to the loop body or the operator's expression, and a range gives its
    //! indices one after the other, each normalized as an index of its own.  For a string or a binary sequence it
    //! evaluates every selector first and iterates the result as a single value, and for any other sequence it
    //! evaluates no selector and iterates nothing.  The lowering evaluates each selector in the loop when
    //! IteratorNextSelectors has no value and SelectorIteratorPending asks for it, and gives it to the iterator with
    //! SelectorIteratorFeed (qore#5675).  With QoreIRListSelectorFlag::Elements, the source of a streaming operator, the
    //! elements of that single value are iterated (qore#9904).
    //!
    //! With QoreIRListSelectorFlag::Segment, native code iterates the list with the selector-segment loop: the
    //! iterator only keeps the sequence, SelectorIteratorFeed computes the first index, the number of indices and the
    //! step of each selector, and IteratorNextSelectors reads each value from the list, in the frame of the function;
    //! the IR interpreter ignores the flag (qore#5711).
    IteratorCreateSelectors = 421,

    //! Return the index of the selector that the iterator of IteratorCreateSelectors needs before the next
    //! IteratorNext, or -1 if it needs none
    //!
    //! operands[0] = the iterator handle; result = the index (native int).  -1 means that the iterator has the next
    //! value or has no more values; IteratorNext then gives the value or ends the loop (qore#5675).
    SelectorIteratorPending = 422,

    //! Give the iterator of IteratorCreateSelectors the value of its next selector
    //!
    //! operands[0] = the iterator handle; operands[1] = the QoreIRListSelectorFlag flags (native int: Range);
    //! operands[2] = the index, or the start of a range; operands[3] = the end of a range; no result.  A range raises
    //! RANGE-ERROR for a bound that is NOTHING, as the range operator does; an exception goes to the instruction's
    //! exception target (qore#5675).
    SelectorIteratorFeed = 423,

    //! Set the exceptions raised aside, so that the code that follows runs as if none was raised
    //!
    //! No operands; result = the handle of the exceptions (native int), which ExceptionResume takes.  It runs on the
    //! path of an exception, for code that the AST interpreter runs while the exception is raised and that must not
    //! take the exception as its own: the removal of the elements that the selectors of a remove or delete
    //! expression evaluated before a later selector raised an exception (LValueRemoveHelper; qore#5675).
    ExceptionSuspend = 424,

    //! Raise again the exceptions that ExceptionSuspend set aside, before any exception raised since
    //!
    //! operands[0] = the handle of ExceptionSuspend; no result.  The instruction does not branch: the code that
    //! follows routes the exceptions, as a synthetic Rethrow does (qore#5675).
    ExceptionResume = 425,

    //! Give the next value of the iterator of IteratorCreateSelectors, or branch if it has none now
    //!
    //! A QoreIRIteratorNextInstruction, as IteratorNext, except that the iterator is not released when it has no
    //! value: it then needs the value of its next selector (SelectorIteratorPending), or it has given every value and
    //! the lowering releases it with IteratorRelease.  One instruction per value, as for the iterator of a list
    //! (qore#5675).
    IteratorNextSelectors = 426,

    //! string(), int() and float() with one argument whose value the builtin may not accept (issue #5660)
    /** The conversion of ToString, ToInt and ToFloat for the values that the builtin accepts (a string, an int, a
        float, a number, a boolean, a date and NOTHING, and NULL for int()); any other value raises the error of the
        builtin call (RUNTIME-OVERLOAD-ERROR).  Operand 0 is the value; the result is that of the unchecked opcode.
    */
    ToStringChecked = 427,
    ToIntChecked = 428,
    ToFloatChecked = 429,

    //! Create the iterator of a foreach statement whose list is an operator that the AST interpreter iterates lazily
    //!
    //! A QoreIRIteratorCreateInstruction whose iterable is the evaluated operand of the operator: the hash or object
    //! of keys, or the sequence of a slice or of a list of indices.  operands[0] = the QoreIRIteratorSourceKind
    //! (native int); operands[1] = the QoreIRListSelectorFlag flags (native int: StringIndexChar, NegativeOffsets, and
    //! Elements for the source of a streaming operator, which iterates the elements of a single value, qore#9904);
    //! operands[2] and operands[3] = the start and the end of a slice, or the list of indices and NOTHING.  The
    //! iterator is the one that the AST interpreter's ForEachStatement gets from the operator, and it keeps what the
    //! AST's keeps: the hash, or a list or binary sequence, for the whole loop, while the other temporaries of the
    //! list expression are released before the body runs (qore#5770).  The kind QoreIRIteratorSourceKind::Value is the
    //! source of map or select, which gives a buffer as one value; only operands[0] is used.
    IteratorCreateSource = 430,

    /** Checks the target of a call before its arguments are evaluated, as the AST interpreter does (issue #5784)
        operands[0] = the receiver of a method call or the callable of a call through a call reference; the
        instruction's expression is the call.  Raises the exception that the call raises for the target before it
        evaluates its arguments (an object that has been deleted, a value without the method), if any; lowered only
        when an argument can have side effects, so that the order cannot be seen otherwise.  No result.
    */
    CheckCallTarget = 431,

    /** Comparisons whose operands may hold a value of a plugin operation's type (qore#5911): EqAny, NeAny, LtAny,
        LeAny, GtAny and GeAny for operands that the parser found may hold such a value only for some of their values
        (an or-nothing or a union type that includes the plugin's type, auto, or no type).  They dispatch to the
        plugin operation for such a value, as the AST operator does, and compare as the Any opcode otherwise; the
        result need not be a boolean.  A switch case with an operator compares as the operator does in the condition
        of an if statement, plugins included (qore#6252).
    */
    EqPlugin = 432,
    NePlugin = 433,
    LtPlugin = 434,
    LePlugin = 435,
    GtPlugin = 436,
    GePlugin = 437,

    /** Hands the value of a return statement in a handler run out of line to the function that the handler runs for,
        as the AST interpreter runs a handler with a reference to the return value of its function (#6074)

        operands[0] = the value of the return, or no operand for a return without a value; no result.  Lowered only in
        the body of a handler compiled as a function of its own (QoreIROnBlockExitInstruction::handler_ir), where the
        return statement executes, before the handler's own handlers run, or where the outermost try statement of the
        handler that the return is in ends, as the AST interpreter's try statement gives the value of its return to
        the enclosing block when it ends.  While the handler runs during an unwind (an exception or a thread_exit),
        the value replaces the value of the return that the unwind interrupted, which is released then, and the value
        of an earlier hand-over; otherwise it is ignored, as the value that the handler function returns is.  A
        return without a value replaces it with no value.  The release of a replaced value can raise an exception (a
        destructor), which the IR interpreter takes to the instruction's exception target and native code to the target
        of the CheckException that the lowering emits after the instruction (the same target).  See
        qore_rt_handler_return().
    */
    HandlerReturn = 438,

    //! Sets the parse options that the code runs with from here on (qore#6293)
    /** Operands: the options as four 32-bit words, from the lowest (ConstInt), and a fifth (ConstInt 1) in the code of a
        function, method or closure.  Emitted when the statements of the code do not all have the same options, as when
        files with different options are parsed into one Program, or with a parse directive between two statements: the
        AST interpreter runs each statement with its own options.  The lowering emits it before each statement, and
        where a statement goes on with its own expressions after a block of it (QoreIRLowering::emitCodeParseOptions()).

        In top-level code, the options are those of the thread (its runtime parse options) and of its RuntimeConfig,
        which the caller of the code saves and restores; see qore_rt_set_code_parse_options().  In a function they are
        those of the thread, which the runtime's call of the function saves and restores, with the restrictions that the
        module of the code inherited when it was loaded; see qore_rt_set_function_parse_options().
    */
    SetCodeParseOptions = 439,

    //! Open two temp scopes, the second nested in the first: a `PushTempMark` for each, in one instruction.
    //!
    //! No operands, no result.  `temp_scope_id` names the outer scope, `unwind_inner_temp_scope_id` the inner
    //! one; each is closed as the scope of a `PushTempMark` is.  The lowering emits it for a return statement whose
    //! expression has a temp scope of its own (released by a `DiscardTempsKeep` before the block cleanups, qore#6003,
    //! qore#6309) in place of the mark of the statement's scope, which nothing comes between: the IR interpreter
    //! then dispatches one instruction for the two marks (qore#6444).  The AOT debug IR stores it as two
    //! `PushTempMark` instructions.
    PushTempMarkPair = 440,

    /** Gives the value of a return statement whose block cleanups ran handlers out of line past the inline cap with
        the value that the last of their return statements handed over, if any (#6137)

        operands[0] = the value of the return, or no operand for a return without a value; the result is a reference
        of its own to the value that a handler handed over to the frame's handed-over return (see
        QoreIRScopeExitInstruction::hand_over_return), which the instruction takes from it, if one did, or to the
        operand otherwise (no value without an operand).  As in the AST interpreter, where a return statement in a
        handler replaces the return value of the function (ReturnStatement::execImpl()).  The lowering releases the
        operand after it, as the value that the handler's return replaced, and checks the result against the declared
        return type.  See qore_rt_take_handed_over_return().
    */
    TakeHandedOverReturn = 441,

    /** Releases the value that the handlers run out of line past the inline cap handed over to the frame's
        handed-over return, if any (#6137)

        No operands, no result.  Emitted where a return statement in a handler lowered inline replaces the value of a
        return whose block cleanups have run such handlers, as that return replaces the value that they handed over.
        The release can raise an exception (a destructor).  See qore_rt_release_handed_over_return().  With an
        operand, the result of a ScopeExit past the cap, it releases nothing and only clears that result for the IR
        interpreter, as the first instruction of the return that the result branches to (#6552).
    */
    ReleaseHandedOverReturn = 442,
    //! Releases a value loaded from a local unless the load read it through a reference and its lifetime can be
    //! observed (QoreStatementTempScope::isObservable()), which keeps it a temporary of the statement, as the AST
    //! interpreter keeps it (qore#6638, qore#8702)
    ReleasePlainLocalRead = 443,
    //! Take an argument's own reference, copying a list or hash designated by a weak reference.
    /** With a second operand, the source again: the capture of the list that an indexed loop walks (qore#9670).  The
        statement keeps the source until the loop has ended, so that native code takes no reference to a source that
        something holds for the whole loop, and gives the source itself unless a weak reference designates it.
    */
    CopyCallArg = 444,
    //! Release the owned source of CopyCallArg. With a second operand (the argument), keep the original call
    //! temporary in the statement scope when the argument took a copy.
    ReleaseCallArgSource = 445,
    /** Reads the value of the lvalue that a reference names: the value of the typed assignment of a member or an
        element that holds a reference (QoreReadReferenceOperatorNode, qore#6662)
        One operand, the value of the member or element access; the result is the referenced value, with a reference of
        its own, or the operand's value itself, with a reference of its own, when it is not a reference.  Raises an
        exception if the referenced lvalue cannot be read (a member of a deleted object, for example).  See
        qore_rt_read_reference_local().
    */
    ReadReferenceThrough = 446,
    /** Releases what the run of a handler compiled as a function of its own has handed over to the function that it
        runs for (QoreIROpcode::HandlerReturn) when a debugger's break or continue request abandons the return of the
        block that it leaves, in the debug IR of AOT code (qore#7625)

        No result.  Emitted only on the paths of a debugger's requests (QoreIRBasicBlock::debug_flow) in the body of a
        handler (QoreIRFunction::handler_body) of a function with them (QoreIRFunction::hasDebugFlowPaths()), where the
        block that the request leaves decides it, when its handlers have run, as the AST interpreter's block releases
        the return at once (StatementBlock::requestTakenInFunction()): the end of the request of the last handler
        lowered inline at the exit of the block in the cleanups of a return statement, and the path of a ScopeExit
        past the inline cap in those cleanups.  With no operands, the function takes the request (a loop or a switch
        statement of the body): the return is abandoned.  With one operand, the request (RC_BREAK or RC_CONTINUE, an
        integer constant), it leaves the function: the run of the handler decides (QoreHandlerRunContext::takes_request),
        and the instruction gives the request to the frame that runs the handler (qore_ir_set_handler_flow()), as the
        path, which ends the handler with the scope's return path, is not the path of a return request.
        If the run has handed values over and the request abandons them, the run releases what they left in the
        function that takes them and rolls its count back (qore_handler_abandon_return()).  The release can raise an
        exception (a destructor), which the IR interpreter takes to the instruction's exception target.  Native code
        has no paths: the instruction does not occur there.
    */
    HandlerAbandonReturn = 447,

    // The implicit-argument context of a loop, set once for the loop and changed only in its element for each element
    // (qore#7917): the per-element PushImplicitElement, PushImplicitArg, PopImplicitArg and PopImplicitElement of a
    // map, select, map-select or streaming loop whose body needs the implicit arguments become one
    // SetImplicitLoopElement and one ClearImplicitLoopElement (see QoreImplicitLoopContext)

    //! Begins the implicit-argument context of a loop, in its preheader (thread_implicit_loop_begin())
    /** No operands.  The result is the handle of the context (the address of its QoreImplicitLoopContext, a raw value
        that is never released), which the other three opcodes take as operand 0.  The thread's implicit arguments and
        element are unchanged.  restore_on_exception_exit is BeforeHandlers: an exception that leaves the frame while
        the context is open ends it (PopImplicitLoopContext).
    */
    PushImplicitLoopContext = 448,

    //! Sets an element of a loop (thread_implicit_loop_set()): where PushImplicitElement and PushImplicitArg are for a
    //! loop without the context
    /** Operands: the handle, the element (taken over: the instruction takes a reference of its own, as
        PushImplicitArg does), and the index (an int).  No result.  restore_on_exception_exit is BeforeHandlers: an
        exception that leaves the frame while the element is set clears it (ClearImplicitLoopElement).
    */
    SetImplicitLoopElement = 449,

    //! Clears the element of a loop (thread_implicit_loop_clear()): where PopImplicitArg and PopImplicitElement are
    //! for a loop without the context
    /** Operand: the handle.  No result.  The value is released as PopImplicitArg releases it; a destructor's exception
        is raised.
    */
    ClearImplicitLoopElement = 450,

    //! Ends the implicit-argument context of a loop at each of its exits (thread_implicit_loop_end())
    /** Operand: the handle.  No result.  The element is cleared; the instruction runs no code.
    */
    PopImplicitLoopContext = 451,

    //! Pins the code that a call through a call reference to a member holding code (\\a.mc()) will call: reads the
    //! member before the arguments of the call are evaluated, as the AST interpreter does (qore#8409)
    /** One operand, the callee of the call, and a result: a new reference to the value that the call is made with.
        For a reference to a member holding code, it is a node that calls the code that the member holds now, which a
        later change of the member (an argument that removes or replaces it) does not change; any other value is its
        own result.  The result is called in place of the callee.  It can raise an exception (the sandbox refuses the
        read of the member), and is emitted only for a call whose arguments can have side effects.
    */
    PinCallTarget = 452,

    //! Pins the code that a direct call of a member holding code (\\a.mc(args)) will call: reads the member before the
    //! arguments of the call are evaluated, as the AST interpreter does (qore#8419)
    /** Two operands, the receiver of the call and the name of the method, and a result that the call uses as its base
        in place of the receiver: a new reference to a node that calls the code that the receiver's member of the name
        holds now (if the receiver is an object whose class has no method of the name and a member that the call can
        access holds code), which a later change of the member does not change, otherwise a new reference to the
        receiver, which the call handles by name as before.  The result is released when the call returns.  It can
        raise an exception (the sandbox refuses the read of the member), and is emitted only for a call whose
        arguments can have side effects.
    */
    PinMemberCallTarget = 453,

    //! Return the iterator's element type in the state representation of ListSetCommonType (qore#10175).
    //! operands[0] = a live iterator. The native int result is zero for an auto source, whose values determine
    //! the list type. Read it before the first IteratorNext, which may exhaust and delete the iterator.
    IteratorElementType = 454,

    //! Drop a variable receiver after the lookup only if its runtime value has no observable lifetime (#9234).
    ReleaseIndexReceiver = 455,

    /** == and != in the int, float or bool form that the target type of a reference gives (a reference<int>, for
        example), as the AST operator evaluates them: a buffer on either side gives the elementwise comparison and a
        value of a plugin operation's type is dispatched to the operation, as for EqPlugin and NePlugin; any other
        values are converted to the type of the form and compared.  The lvalue can hold a value of any type, so the
        result need not be a boolean.
    */
    EqReferenceInt = 456,
    EqReferenceFloat = 457,
    EqReferenceBool = 458,
    NeReferenceInt = 459,
    NeReferenceFloat = 460,
    NeReferenceBool = 461,

    // NOTE: When adding new opcodes, assign the next sequential ID (462, 463, ...)
    // QORE_IR_MAX_OPCODE is derived automatically from the last enum value below.
};

//! Maximum opcode ID supported by this build (derived from the last enum value)
//! NOTE: Both QoreIRInterpreter.cpp and QoreIRToLLVM.cpp have matching
//! static_assert guards that will break when this value changes, forcing
//! review of their dispatch switches.
constexpr uint16_t QORE_IR_MAX_OPCODE
    = static_cast<uint16_t>(QoreIROpcode::NeReferenceBool);
static_assert(QORE_IR_MAX_OPCODE == 461, "QORE_IR_MAX_OPCODE changed — update this assertion and "
    "verify binary format compatibility");

//! Returns the Any comparison of a plugin comparison opcode (QoreIROpcode::EqPlugin...GePlugin), or \a op itself
inline QoreIROpcode qore_ir_plugin_comparison_base_opcode(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::EqPlugin: return QoreIROpcode::EqAny;
        case QoreIROpcode::NePlugin: return QoreIROpcode::NeAny;
        case QoreIROpcode::LtPlugin: return QoreIROpcode::LtAny;
        case QoreIROpcode::LePlugin: return QoreIROpcode::LeAny;
        case QoreIROpcode::GtPlugin: return QoreIROpcode::GtAny;
        case QoreIROpcode::GePlugin: return QoreIROpcode::GeAny;
        default: return op;
    }
}

//! Returns the plugin comparison opcode of an Any comparison (QoreIROpcode::EqAny...GeAny), or \a op itself
inline QoreIROpcode qore_ir_plugin_comparison_opcode(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::EqAny: return QoreIROpcode::EqPlugin;
        case QoreIROpcode::NeAny: return QoreIROpcode::NePlugin;
        case QoreIROpcode::LtAny: return QoreIROpcode::LtPlugin;
        case QoreIROpcode::LeAny: return QoreIROpcode::LePlugin;
        case QoreIROpcode::GtAny: return QoreIROpcode::GtPlugin;
        case QoreIROpcode::GeAny: return QoreIROpcode::GePlugin;
        default: return op;
    }
}

//! Returns true for == or != in the form of a reference's target type (QoreIROpcode::EqReferenceInt...NeReferenceBool)
inline bool qore_ir_is_reference_comparison_opcode(QoreIROpcode op) {
    return op >= QoreIROpcode::EqReferenceInt && op <= QoreIROpcode::NeReferenceBool;
}

//! Returns true for a comparison that may dispatch to a plugin operation, whose result need not be a boolean
/** QoreIROpcode::EqPlugin...GePlugin and QoreIROpcode::EqReferenceInt...NeReferenceBool
*/
inline bool qore_ir_is_plugin_comparison_opcode(QoreIROpcode op) {
    return qore_ir_plugin_comparison_base_opcode(op) != op || qore_ir_is_reference_comparison_opcode(op);
}

//! Returns true for a comparison that a try block lowers as its plain instruction with an exception target
/** Instead of an invoke: every execution mode branches to the exception target when the instruction raises (the IR
    interpreter's binary operations, and the exception check of the native code of each comparison), so that the
    comparison keeps its inline paths and its native boolean result in a try block (qore#7904)
*/
inline bool qore_ir_comparison_takes_exception_target(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::EqInt:
        case QoreIROpcode::EqFloat:
        case QoreIROpcode::EqString:
        case QoreIROpcode::EqAny:
        case QoreIROpcode::NeInt:
        case QoreIROpcode::NeFloat:
        case QoreIROpcode::NeString:
        case QoreIROpcode::NeAny:
        case QoreIROpcode::EqHard:
        case QoreIROpcode::NeHard:
        case QoreIROpcode::LtInt:
        case QoreIROpcode::LtFloat:
        case QoreIROpcode::LtString:
        case QoreIROpcode::LtAny:
        case QoreIROpcode::LeInt:
        case QoreIROpcode::LeFloat:
        case QoreIROpcode::LeString:
        case QoreIROpcode::LeAny:
        case QoreIROpcode::GtInt:
        case QoreIROpcode::GtFloat:
        case QoreIROpcode::GtString:
        case QoreIROpcode::GtAny:
        case QoreIROpcode::GeInt:
        case QoreIROpcode::GeFloat:
        case QoreIROpcode::GeString:
        case QoreIROpcode::GeAny:
        case QoreIROpcode::CmpInt:
        case QoreIROpcode::CmpFloat:
        case QoreIROpcode::CmpString:
        case QoreIROpcode::CmpAny:
            return true;
        default:
            return qore_ir_is_plugin_comparison_opcode(op);
    }
}

//! The flags of QoreIROpcode::ListSelectorStep (operands[2])
enum class QoreIRListSelectorFlag : int64_t {
    //! the selector given to SelectorIteratorFeed is a range: operands[2] is its start and operands[3] its end;
    //! ListSelectorStep marks its ranges with the bits from RangeShift
    Range = 1 << 0,
    //! the step applies the last selectors: the result is finished
    Last = 1 << 1,
    //! an index of a string selects a character (the parse option no-string-index-char is not set)
    StringIndexChar = 1 << 2,
    //! the first step, which makes the result: the empty result for the sequence with the selectors of the step
    //! applied, or NOTHING if no selector applies to the sequence
    Begin = 1 << 3,
    //! bit RangeShift + i is set if the selector i of the step is a range, whose start and end are two operands
    RangeShift = 8,
    //! negative indices count from the end (the parse option negative-offsets); IteratorCreateSelectors only
    NegativeOffsets = 1 << 4,
    //! the sequence is a list whose values hold no reference (int, float or bool values); IteratorCreateSelectors
    //! only: native code iterates it with the selector-segment loop (qore#5711)
    Segment = 1 << 5,
    //! the source is that of a streaming operator, which processes the elements of a single value that is selected (a
    //! part of a string, for one); IteratorCreateSelectors and IteratorCreateSource only (qore#9904)
    Elements = 1 << 6,
};

//! The flags of the source of QoreIROpcode::ListSetScannedType (operands[2])
enum class QoreIRListSourceFlag : int64_t {
    //! a take, drop, takewhile or takeuntil operator reads the source: these operators iterate also a hash as its
    //! pairs, a string as its characters, a binary value as its bytes and an int as a range of ints, which are single
    //! values for the others
    Iterated = 1 << 0,
    //! the values are those that a list of selectors gives from the source, a sequence (see IteratorCreateSelectors):
    //! an index outside a list gives NOTHING
    Selectors = 1 << 1,
};

//! The operator, or the kind of source, of QoreIROpcode::IteratorCreateSource (operands[0])
enum class QoreIRIteratorSourceKind : int64_t {
    //! keys: QoreKeysOperatorNode::getKeysIterator()
    Keys = 0,
    //! a slice (seq[start..end]): QoreSquareBracketsRangeOperatorNode::getSliceIterator()
    Slice = 1,
    //! a list of indices without a range (seq[i, j]): QoreSquareBracketsOperatorNode::getIndexesIterator()
    Indexes = 2,
    //! the source of map or select, iterated as by QoreIROpcode::IteratorCreate but for a buffer, which is one value
    //! for these operators, as in the AST interpreter
    Value = 3,
};

//! The flags of QoreIROpcode::IteratorCreateSource with QoreIRIteratorSourceKind::Value (operands[1])
enum class QoreIRIteratorValueFlag : int64_t {
    //! each element that is a weak reference is given as its target, with a reference of its own, as
    //! QoreIROpcode::ListGetValue reads it: the source of map, select and the hash maps of a typed list whose body is
    //! not iterated with direct reads of the list's elements
    WeakTargets = 1 << 0,
};

//! The largest number of selectors of one QoreIROpcode::ListSelectorStep (QoreIRListSelectorFlag::RangeShift)
constexpr size_t QORE_IR_LIST_SELECTOR_STEP_MAX = 64 - static_cast<size_t>(QoreIRListSelectorFlag::RangeShift) - 1;

//! The bound of a range that QoreIROpcode::CheckRangeBound checks (operands[1])
enum class QoreIRRangeBound : int64_t {
    Start = 0,
    End = 1,
};

//! Include the central opcode registry (must come after QoreIROpcode enum definition)
#include "qore/intern/QoreOpcodeRegistry.h"
#include "qore/intern/QoreIRIntrinsic.h"

//! PHASE 4: Opcode Coverage Documentation
//!
//! OPCODE REGISTRY (NEW - Single Source of Truth):
//! ================================================
//! A centralized registry in QoreOpcodeRegistry.h now contains metadata for all opcodes.
//! When adding a new opcode, you MUST:
//!   1. Add enum entry to QoreIROpcode (assign next sequential ID after current max)
//!   2. Update QORE_IR_MAX_OPCODE value
//!   3. Add entry to OPCODE_REGISTRY in QoreOpcodeRegistry.h
//!   4. Compilation will fail if registry is incomplete (static_assert guards)
//!
//! The registry eliminates duplicated property switches across files. Query
//! functions delegate to the registry instead.
//!
//! Remaining opcode switches are intentional local dispatch tables:
//!   - lib/QoreIRInterpreter.cpp and lib/QoreIRToLLVM.cpp execute/lower each
//!     operation family and must branch to different code bodies.
//!   - lib/QoreAOTInstRegistry.cpp maps opcodes to binary instruction builders.
//!   - lib/QoreAOT.cpp maps opcodes to persisted AOT feature flags.
//!   - lib/QoreIRVerifier.cpp has verifier-only stack/local-safety
//!     classifications that are not general opcode semantics.
//!   - lib/QoreIRPrinter.cpp keeps stable lowercase/debug spellings that do not
//!     exactly match registry names.

//! Returns true if the opcode is a unary computation op (used by Invoke dispatch)
//! Delegates to OpcodeInfo::is_unary_invoke in the registry.
inline bool isUnaryInvokeOpcode(QoreIROpcode op) {
    return getOpcodeIsUnaryInvoke(static_cast<int>(op));
}

//! Returns true if the opcode is a binary computation op (used by Invoke dispatch)
//! Delegates to OpcodeInfo::is_binary_invoke in the registry.
inline bool isBinaryInvokeOpcode(QoreIROpcode op) {
    return getOpcodeIsBinaryInvoke(static_cast<int>(op));
}

//! Returns true if the opcode is a call-type op (used by Invoke dispatch)
//! Delegates to OpcodeInfo::property_flags in the registry.
inline bool isCallInvokeOpcode(QoreIROpcode op) {
    return getOpcodeIsCallInvoke(static_cast<int>(op));
}

//! Returns true if the opcode is a non-subst regex op (used by Invoke dispatch)
//! Delegates to OpcodeInfo::property_flags in the registry.
inline bool isRegexInvokeOpcode(QoreIROpcode op) {
    return getOpcodeIsRegexInvoke(static_cast<int>(op));
}

//! Returns true if the opcode is a DotEval-type op (method call on expression result)
//! Delegates to OpcodeInfo::property_flags in the registry.
inline bool isDotEvalInvokeOpcode(QoreIROpcode op) {
    return getOpcodeIsDotEvalInvoke(static_cast<int>(op));
}

//! Returns true if the opcode is a range-slice expression op.
//! Delegates to OpcodeInfo::property_flags in the registry.
inline bool isRangeSliceOpcode(QoreIROpcode op) {
    return getOpcodeIsRangeSlice(static_cast<int>(op));
}

inline bool isPluginDispatchOpcode(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::PluginUnary:
        case QoreIROpcode::PluginBinary:
        case QoreIROpcode::PluginCall:
        case QoreIROpcode::PluginSubscript:
        case QoreIROpcode::PluginConstruct:
        case QoreIROpcode::PluginDenseBufferUnary:
        case QoreIROpcode::PluginDenseBufferBinary:
            return true;
        default:
            return false;
    }
}

struct QoreIRValue {
    uint32_t id = 0;

    explicit QoreIRValue(uint32_t n_id = 0) : id(n_id) {
    }

    bool isValid() const {
        return id != 0;
    }
};

//! Assignment state at the program point where an SSA value was produced.
/** This is deliberately independent of the declared type: a typed lvalue is
    NOTHING before its first assignment and after remove/delete operations. */
enum class QoreIRAssignedState : uint8_t {
    Unknown,
    Unassigned,
    MaybeAssigned,
    Assigned,
};

//! Runtime representation known for an SSA value.
enum class QoreIRValueRepresentation : uint8_t {
    Unknown,
    Boxed,
    NativeInt,
    NativeFloat,
    NativeBool,
};

//! Known occupancy of list slots represented by an SSA value.
enum class QoreIRListDensity : uint8_t {
    Unknown,
    Dense,
};

//! Reference ownership known for an SSA value.
enum class QoreIRValueOwnership : uint8_t {
    Unknown,
    //! The SSA value owns a reference that must eventually be consumed.
    Owned,
    //! The SSA value aliases storage owned elsewhere and must not be consumed.
    Borrowed,
    //! Every possible runtime representation is non-reference-counted.
    ReferenceFree,
};

//! Parse- and IR-derived facts attached to an SSA value.
struct QoreIRValueFacts {
    const QoreTypeInfo* type_info = nullptr;
    //! a type that the value is known to have exactly, as the value of an lvalue of this declared type (qore#7856)
    /** Set for the value of a member of self whose declared type is one that an assignment leaves such a value
        unchanged with (see qore_ir_store_type_is_exact()): a store to a local of the identical type needs no
        conversion, but for a destroyed object or a freed container that the member holds, which the store checks for
        (qore_rt_exact_member_store_value(), qore#9601).  Unlike \c type_info, which the other optimizations read, it
        is read only by that store; it is not propagated through a phi.
    */
    const QoreTypeInfo* exact_lvalue_type = nullptr;
    QoreIRAssignedState assigned_state = QoreIRAssignedState::Unknown;
    QoreIRValueRepresentation representation = QoreIRValueRepresentation::Unknown;
    QoreIRListDensity list_density = QoreIRListDensity::Unknown;
    QoreIRValueOwnership ownership = QoreIRValueOwnership::Unknown;
    bool never_nothing = false;
    bool int_range_known = false;
    int64_t int_range_min = 0;
    int64_t int_range_max = 0;

    bool hasInlineIntRange() const {
        return int_range_known
            && int_range_min >= QoreValue::InlineIntMin
            && int_range_max <= QoreValue::InlineIntMax;
    }
};

struct QoreIRConstant {
    enum class Kind {
        Int,
        Float,
        Bool,
        Nothing,
        Null,
        String,
        Date,
        Enum,
        Char,
    };

    Kind kind = Kind::Nothing;
    int64_t int_value = 0;
    unsigned char_value = 0;
    double float_value = 0.0;
    bool bool_value = false;
    std::string string_value;
    //! true if \c string_value is ASCII text (no byte >= 0x80); set by setStringValue()
    /** A string made from the value has its ASCII prefix known (see qore_string_private::setOwnedAsciiText()), so
        that the operations on a literal do not scan it again at each evaluation (qore#6625)
    */
    bool string_ascii = false;
    int64_t date_microseconds = 0;
    bool date_is_relative = false;
    const AbstractQoreZoneInfo* date_zone = nullptr;  // Original timezone for absolute dates
    bool date_zone_set = false;  // true when date_zone was explicitly stored (nullptr = UTC)
    // Relative date components (years/months can't be converted to seconds losslessly)
    int rel_years = 0;
    int rel_months = 0;
    int rel_days = 0;
    int rel_hours = 0;
    int rel_minutes = 0;
    int rel_seconds = 0;
    int rel_us = 0;
    const QoreEnumMember* enum_member = nullptr;

    //! returns true if the text has no byte >= 0x80
    static bool isAsciiText(const std::string& str) {
        return std::all_of(str.begin(), str.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
    }

    //! sets \c string_value and \c string_ascii
    void setStringValue(const char* str, size_t len) {
        string_value.assign(str, len);
        string_ascii = isAsciiText(string_value);
    }

    //! sets \c string_value and \c string_ascii
    void setStringValue(const std::string& str) {
        setStringValue(str.data(), str.size());
    }
};

//! The loop statement whose iterations a block starts, for cancellation checks (see QoreIRBasicBlock::loop_cancel)
enum class QoreIRLoopCancel : uint8_t {
    None = 0,
    While = 1,
    DoWhile = 2,
    For = 3,
    Foreach = 4,
};

//! The largest QoreIRLoopCancel value
constexpr uint8_t QORE_IR_LOOP_CANCEL_MAX = static_cast<uint8_t>(QoreIRLoopCancel::Foreach);

//! Returns the operation that a cancellation raised at the start of an iteration of the loop names
/** The labels are those of the AST interpreter's loop statements (ex: WhileStatement::execImpl())
*/
inline const char* qore_ir_loop_cancel_operation(QoreIRLoopCancel kind) {
    switch (kind) {
        case QoreIRLoopCancel::While: return "while loop";
        case QoreIRLoopCancel::DoWhile: return "do-while loop";
        case QoreIRLoopCancel::For: return "for loop";
        case QoreIRLoopCancel::Foreach: return "foreach loop";
        case QoreIRLoopCancel::None: break;
    }
    return nullptr;
}

//! The cancellation points of QoreIROpcode::CheckCancelEvery: expressions that the AST interpreter checks every 100
//! elements, with its labels
enum class QoreIRCancelPoint : int64_t {
    //! the string join of foldl and foldr (QoreFoldlOperatorNode)
    StringFoldJoin = 0,
    //! the streaming operators (QoreStreamingOperatorNode::getOperatorName())
    First = 1,
    Any = 2,
    All = 3,
    Count = 4,
    Take = 5,
    Drop = 6,
    TakeWhile = 7,
    TakeUntil = 8,
    //! a drop operator inside a pipeline, which the AST interpreter checks only while it skips elements
    //! (QoreFunctionalStreamingOperator::skipDropPrefix()); operands[2] is its limit
    DropSkip = 9,
    //! the loops of map (also with a condition or with a hash result), select, foldl and foldr, which check only the
    //! limits of sandboxed code (qore_check_element_limits(), qore#10192); the count is that of the elements taken
    Map = 10,
    Select = 11,
    Fold = 12,
    //! a foldr over a list, whose index runs from the end; operands[2] is the index of the first element
    FoldReverse = 13,
    //! the streaming operators that take the elements of the source of a pipeline that another operator consumes; for a
    //! drop operator, operands[2] is its limit, and the elements that it skipped are not counted
    TakeElement = 14,
    DropElement = 15,
    TakeWhileElement = 16,
    TakeUntilElement = 17,
};

//! The largest QoreIRCancelPoint value
constexpr int64_t QORE_IR_CANCEL_POINT_MAX = static_cast<int64_t>(QoreIRCancelPoint::TakeUntilElement);

//! Returns true for the points that check the limits of sandboxed code only
constexpr bool qore_ir_cancel_point_is_element_limit(int64_t point) {
    return point >= static_cast<int64_t>(QoreIRCancelPoint::Map);
}

//! Returns the operation that a cancellation raised at a QoreIRCancelPoint names, as the AST interpreter names it
inline const char* qore_ir_cancel_point_operation(int64_t point) {
    switch (static_cast<QoreIRCancelPoint>(point)) {
        case QoreIRCancelPoint::StringFoldJoin: return "string fold join";
        case QoreIRCancelPoint::First: return "first operator expression";
        case QoreIRCancelPoint::Any: return "any operator expression";
        case QoreIRCancelPoint::All: return "all operator expression";
        case QoreIRCancelPoint::Count: return "count operator expression";
        case QoreIRCancelPoint::TakeElement:
        case QoreIRCancelPoint::Take: return "take operator expression";
        case QoreIRCancelPoint::Drop:
        case QoreIRCancelPoint::DropElement:
        case QoreIRCancelPoint::DropSkip: return "drop operator expression";
        case QoreIRCancelPoint::TakeWhileElement:
        case QoreIRCancelPoint::TakeWhile: return "takewhile operator expression";
        case QoreIRCancelPoint::TakeUntilElement:
        case QoreIRCancelPoint::TakeUntil: return "takeuntil operator expression";
        case QoreIRCancelPoint::Map: return "map operator expression";
        case QoreIRCancelPoint::Select: return "select operator expression";
        case QoreIRCancelPoint::Fold:
        case QoreIRCancelPoint::FoldReverse: return "fold operator expression";
    }
    return "operation";
}

class QoreIRBasicBlock;
struct QoreIRPhiIncoming;

//! QoreIRInstruction::interpreter_gives_call_args: the call gives the references of arguments that it consumes
static constexpr uint8_t QORE_IR_GIVES_CALL_ARGS = 1;
//! QoreIRInstruction::interpreter_gives_call_args: one of them can be taken over observably by a parameter (#5958)
static constexpr uint8_t QORE_IR_GIVES_CALL_TEMPS = 2;
//! QoreIRInstruction::interpreter_gives_call_args of a DiscardTempsKeep: its value is used only by the RefSelf
//! directly after it, which takes the reference of a return value; the IR interpreter gives that RefSelf the kept
//! reference and steps over it (qore#6444)
static constexpr uint8_t QORE_IR_KEEP_GIVES_REFSELF = 4;
//! QoreIRInstruction::interpreter_gives_call_args of an UninstantiateLocal: a CheckException with no operands follows
//! it in its block, which the IR interpreter steps over when the release leaves no exception pending, so that the check
//! after the release of the locals of a block costs no dispatch of its own on the normal path; the check runs as before
//! when an exception is pending (qore#6371)
static constexpr uint8_t QORE_IR_STEPS_OVER_CHECK = 8;
//! UninstantiateLocal releases a function body's local that may run a destructor in the caller's statement.
static constexpr uint8_t QORE_IR_BODY_LOCAL_CLEANUP = 16;
//! QoreIRInstruction::interpreter_gives_call_args of a Phi or AddInt: loop element counter used only by a fused
//! CheckCancelEvery (qore#10249); skipped by the IR interpreter
static constexpr uint8_t QORE_IR_SKIP_DEAD_COUNTER = 1;

//! Says if a generic += of an untyped local gives the value that the local holds after the store of its result
/** The store of the result can change it: a local of type any or auto! that held no list or hash takes one without its
    complex type, and a container that a weak reference designates and that another holder holds is stored as a copy
    (qore#7342).  The operation makes these changes itself, and the store takes its result as it is
    (qore_rt_add_assign_stored_value(), qore#9670): for a local of type any or auto!, as only the operation knows if the
    container is that of the local, which keeps its type, and for one of type auto when the value of the += is used.
*/
enum class QoreIRAddAssignValue : uint8_t {
    None,       //!< the value of a += of an auto local is not used, or the instruction is no such += or store
    Stored,     //!< the local has the type auto: only the copy of a weakly designated container
    Stripped,   //!< the local has the type any or auto!: the complex type of the container is removed, too
};

//! The check of a call's target made by the load of the target (QoreIRInstruction::fused_call_target_check)
enum class QoreIRFusedCallTargetCheck : uint8_t {
    None,           //!< no check
    MethodCall,     //!< a method call resolved at parse time: a valid object of the method's classes needs no other check
    CallReference,  //!< the call is a call through a call reference: a closure needs no other check
    Other,          //!< any other call: always the full check
};

//! The class of an IR instruction object, for checked downcasts that need no RTTI (see qore_ir_inst_cast())
/** Each instruction class passes its own tag to its base class constructor, so the tag names the most
    derived class of the object; a class with subclasses accepts their tags in its isInstClass().
*/
enum class QoreIRInstClass : uint8_t {
    Base,  //!< QoreIRInstruction itself
    Plugin,
    DebugStatement,
    Const,
    Branch,
    BranchIf,
    SwitchInt,
    SwitchString,
    Phi,
    Guard,
    Return,
    Throw,
    Local,
    Var,
    ImplicitArg,
    HashKeyAccess,
    HashKeyStore,
    HashKeyStoreDynamic,
    LValuePath,
    ListIndexAccess,
    ListIndexStore,
    AddAssignLocalInt,
    IncrementLocalInt,
    BranchIfLtLocalInt,
    MapHashKey,
    MakeList,
    MakeHash,
    MakeHashConstKeys,
    SelfMember,
    StaticVar,
    NewObject,
    LoadConstant,
    CreateClosure,
    CreateCallRef,
    CreateMethodRef,
    CreateParseRef,
    NewHashDecl,
    NewComplexHash,
    NewComplexList,
    NewComplexBuffer,
    VrnConstruct,
    NewHashDeclFromHash,
    LValue,
    Expr,
    Background,
    StringConsumerCall,
    CallDirect,
    CallMethodDirect,
    InvokeMethodDirect,
    CallStaticDirect,
    DotEvalMethodDirect,
    InvokeDotEvalMethodDirect,
    IteratorCreate,
    IteratorNext,
    OnBlockExit,
    ScopeEnter,
    ScopeExit,
    Context,
    Backquote,
    ContextRef,
    Find,
    Summarize,
    Invoke,
    LandingPad,
    SwitchRegexMatch,
    SwitchCaseMatch,
    RefForeachInit,
    CallAOTHelper,
};

//! Declares the instruction class tag of an IR instruction class without subclasses
#define QORE_IR_INST_CLASS(name) \
    static constexpr QoreIRInstClass inst_class_id = QoreIRInstClass::name; \
    static constexpr bool isInstClass(QoreIRInstClass c) { \
        return c == inst_class_id; \
    }

//! QoreIRInstruction::restore_on_exception_exit: whether and when the frame's exit on an exception restores an
//! implicit context (or releases an operator's iterator) that the instruction set
enum class QoreIRExceptionExitRestore : uint8_t {
    None,           //!< not restored by the frame's exit
    //! restored (or released) first, before the handlers and the temporaries of the frame: the implicit arguments and
    //! element of an operator in an expression and its iterator, which the AST interpreter restores and releases when
    //! the exception unwinds the operator (qore#5670)
    BeforeHandlers,
    //! restored after the handlers of the frame have run: the implicit element of a foreach statement, which the AST
    //! interpreter restores when the exception unwinds the statement, after the blocks of its body, whose handlers run
    //! with the loop's element (qore#7379).  The push is open at the frame's exit only on an exception that no handler
    //! of the function around the loop takes (see QoreIRLowering::beginForeachElementExceptionRestore()), so no handler
    //! of the frame outside of the loop's body runs before the restoration
    AfterHandlers,
};

//! The kind of a check of a release in the body of a functional loop (a CheckException; qore#6072)
/** The body of a map, select or fold expression keeps the values of an element until the next element replaces them;
    the release of one whose type can hold an object can run a destructor that raises an exception.  The lowering puts
    a CheckException after each container, at the start of each call's continuation, after the Phis of each block and
    at the loop's back-edge (QoreIRLowering::LoopBodyRegion), with the value whose release it checks as its operand
    (none at a back-edge).  qore_ir_prune_release_checks() removes those of the values that cannot hold an object and
    those that an append with the same handler follows, and clears the operands of the others.  The IR interpreter
    executes every CheckException alike.
*/
enum class QoreIRReleaseCheck : uint8_t {
    None,       //!< not a release check
    Pending,    //!< a release check that qore_ir_prune_release_checks() has not decided yet (it has its operand)
    Kept,       //!< a kept check of a container's value or at a back-edge: native code checks the sink after the
                //!< release itself (the container gets the handler) and emits nothing for it
    Native,     //!< a kept check of a call's or a Phi's value: native code releases the previous value at the start
                //!< of the call's continuation or of the Phi's block, where it checks the sink
    IndexedElement, //!< checks only the preceding indexed-map element release when that load owns its value
};

class QoreIRInstruction {
public:
    enum class AOTStringCaseComparisonKind : uint8_t {
        None,
        Eq,
        Ne,
        Lt,
        Le,
        Gt,
        Ge,
    };

    explicit QoreIRInstruction(QoreIROpcode op, QoreIRInstClass cls = QoreIRInstClass::Base) : opcode(op),
            inst_class(cls), cached_start_line(-1) {
    }

    virtual ~QoreIRInstruction() = default;

    //! Instructions are not copied: the class tag of an object must be that of its class (see qore_ir_inst_cast())
    QoreIRInstruction(const QoreIRInstruction&) = delete;
    QoreIRInstruction& operator=(const QoreIRInstruction&) = delete;

    QoreIROpcode opcode;
    //! The class of this object, set by the constructor of its class (see qore_ir_inst_cast())
    const QoreIRInstClass inst_class;
    // -1 = no loc, >=0 = loc->start_line (fills the padding after the opcode, so 32 bits are free here); must be
    // 32-bit to match QoreProgramLineLocation::start_line, or lines > 32767 wrap to negative values and the
    // debug line-change gate below reports the wrong line
    int32_t cached_start_line;
    QoreIRIntrinsic intrinsic = QoreIRIntrinsic::None;
    //! the value that the instruction defines; declared here, in the padding after the 16-bit intrinsic, so that the
    //! runtime location (stmt_loc) adds no size to the instruction: a larger instruction changed the sizes that the
    //! IR of every function allocates, and with them the state of the heap that the code allocates from afterwards
    //! (qore#6646)
    QoreIRValue result{};
    //! the source location of the instruction: of the expression or the statement that it was lowered from (the
    //! call site of a call, the line of the debugger's step events and of native debug information)
    const QoreProgramLocation* loc = nullptr;
    //! the runtime location of the instruction: the location of the innermost statement whose code it is, which the
    //! AST interpreter makes the thread's runtime location while the statement runs (AbstractStatement::exec()), and
    //! which exceptions take (see @ref exception_location "the location of an exception"); nullptr for code outside
    //! the statements of the function, which keeps the runtime location that it finds (qore#6646)
    /** Set by the IR builder from the statement being lowered (QoreIRBuilder::setStatementLocation()); an instruction
        that an analysis creates in place of another takes the location of the one it replaces.  The IR interpreter
        and native code store it when it changes, not when the line changes: a statement and the statement or block
        that contains it can start on the same line.  AOT images record it (QORE_AOT_STATEMENT_LOCATIONS_VERSION);
        the IR of an image of an earlier format takes it from the instruction's own location
        (qore_ir_set_deserialized_statement_locations()).
    */
    const QoreProgramLocation* stmt_loc = nullptr;
    std::vector<QoreIRValue> operands;
    QoreIRBasicBlock* exception_target = nullptr;
    // For list/hash creation instructions; for CheckReturnValue, the declared return type
    const QoreTypeInfo* element_type = nullptr;
    // Transient proof for literal elimination only. A surviving instruction still needs its handler.
    bool literal_allocation_only = false;
    bool hasNonAllocationHandler() const {
        return exception_target && !literal_allocation_only
            && opcode != QoreIROpcode::ConstString && opcode != QoreIROpcode::ConstDate;
    }
    bool list_push_in_place = false;  // Transient: assigned local list can be mutated without a store-back
    bool list_push_local_cow = false;  // Transient: paired local push can run CoW after compiler refs are cleared
    bool string_append_in_place = false;  // Transient: uniquely owned local string can be mutated without store-back
    // Transient: a load of an untyped local (auto, any or auto!) or the generic += paired with it, guarded by the
    // runtime type
    bool auto_local_string_append = false;
    // Transient: the StoreLocal of the result of a generic += of an untyped local back to the local, paired with its
    // load and operation (qore_ir_mark_auto_string_appends()); it stores nothing after an operation made through a
    // reference that the local holds (qore#7421), or if the operation changed the container that the local held in
    // place: the local holds it still, or the value that a destructor run by the operation assigned to it (qore#9670)
    bool paired_auto_add_store = false;
    // The StoreLocal paired with ListPush on the same local (qore#9614): when the push mutates the local's own
    // weakly-shared container in place and returns it, storing it back replaces the local's reference without copying
    bool paired_list_push_store = false;
    bool string_append_local_cow = false;  // Transient: instruction belongs to a paired local append with alias guard
    // Transient: a generic += of an untyped local, and the StoreLocal of its result to the local: the operation gives
    // the value that the local holds after the store, so that no other read of the local is made; set by the lowering,
    // and by qore_ir_mark_auto_string_appends() for the IR of an AOT image (qore#9670)
    QoreIRAddAssignValue add_assign_value = QoreIRAddAssignValue::None;
    //! returns true for the store of a += that has made the conversion of an any or auto! local itself (qore#9670)
    /** Not without the pairing: the operation is then not made through a reference that the local holds, and the store
        converts the value for the referenced lvalue
    */
    bool addAssignStoreTakesValue() const {
        return paired_auto_add_store && add_assign_value == QoreIRAddAssignValue::Stripped;
    }
    // Transient: AppendStringCow whose right operand the lowering proved to be a string with a value; only such an
    // append can be marked in place, as qore_rt_string_append_in_place() requires a string (issue #6266)
    bool string_append_string_operand = false;
    // Transient: LoadLocal directly followed by the CheckCallTarget of its value: the interpreter makes the check in
    // the load and steps over it (qore_ir_fuse_call_target_checks(); issue #5784)
    QoreIRFusedCallTargetCheck fused_call_target_check = QoreIRFusedCallTargetCheck::None;
    // Transient: the CheckCallTarget of a method call that the IR had directly before the call (after the arguments,
    // or for arguments without side effects), which the call makes itself: the IR interpreter and native code run it
    // before the call, with the check's own location and exception routing (qore_ir_fuse_call_target_checks();
    // issue #5824)
    std::unique_ptr<QoreIRInstruction> fused_call_check;
    bool borrowed_local_load = false;  // Transient: LoadLocal solely feeding an in-place mutation; the interpreter
                                       // borrows the local's slot-cache reference so the node stays unique at the
                                       // mutation site (native code borrows via alloca loads already)
    bool typed_value_prevalidated = false;  // Transient: a dominating typed store validated this scalar value
    // Transient: the value of the list whose size bounds the loop of an unchecked list read (ListGetInt, ListGetFloat,
    // ListGetValueNoRefUnchecked) that qore_ir_specialize_bounded_typed_list_reads() made, a load of the same local as
    // the read's own; native code reads the entries from the list that that size read read (UINT32_MAX: the read's
    // own operand)
    uint32_t bounded_list_source_id = UINT32_MAX;
    bool list_reserve_only = false;  // Transient: CreateSizedList capacity is not the final list length
    bool redundant_store = false;  // Transient: store-back paired with an in-place mutation
    bool aot_int_to_string_measure = false;  // Transient: ToString returns the native decimal width
    // PushImplicitArg / SetImplicitArgv / PushImplicitElement: the lowering restores the context on every path in the
    // function (see QoreIRLowering::lowerWithImplicitContext()), so native code registers it with its frame, whose
    // exception exits restore it; IteratorCreate*: the iterator of a functional operator in an expression, which the IR interpreter's
    // exception exit releases before the frame's temporaries, as the AST interpreter unwinds the operator (qore#5670);
    // see QoreIRExceptionExitRestore for when the exit restores a context.  One byte, as a bool: a second member here
    // would change the layout of the instruction classes, whose members use the tail padding of this class
    QoreIRExceptionExitRestore restore_on_exception_exit = QoreIRExceptionExitRestore::None;
    // Transient: ReleaseOwnedTemp in the exception cleanup of a functional operator, which only runs once the loop has
    // ended (see qore_ir_is_exception_only_release())
    bool exception_cleanup_release = false;
    //! CheckException only: whether it checks a release in the body of a functional loop (qore#6072); transient, not
    //! serialized: the IR interpreter executes it as any CheckException
    QoreIRReleaseCheck release_check = QoreIRReleaseCheck::None;
    // Transient: a call with an argument that the IR interpreter's analysis found it can consume, which gives the
    // references of its temporary arguments to the callee (see IRConsumedCallArgs in QoreIRInterpreter.cpp, issue
    // #5882): QORE_IR_GIVES_CALL_ARGS, with QORE_IR_GIVES_CALL_TEMPS if one of them is a value that a parameter of the
    // callee can take over observably (anything but a read of a plain local, which holds the value for the whole call;
    // issue #5958, see design/param-take-over.md); 0 for a call that gives nothing; set with the interpreter's analysis
    // of the function, before the function runs.  A byte with bits, not two bools: the next member follows it without
    // padding, so a second bool would change the layout of every instruction.  For a DiscardTempsKeep:
    // QORE_IR_KEEP_GIVES_REFSELF; for an UninstantiateLocal: QORE_IR_STEPS_OVER_CHECK / QORE_IR_BODY_LOCAL_CLEANUP;
    // for a Phi or AddInt: QORE_IR_SKIP_DEAD_COUNTER; for a CheckCancelEvery: 1-based index into
    // QoreIRFunction::interpreter_fused_element_limits (qore#10249)
    uint8_t interpreter_gives_call_args = 0;
    AOTStringCaseComparisonKind aot_string_case_comparison =
        AOTStringCaseComparisonKind::None;
    uint8_t aot_string_case_comparison_operand = 0;
    bool aot_string_case_comparison_upper = false;

    // Pairs a PushTempMark with its matching DiscardTemps (0 = unpaired).  Set
    // by the IR builder in correctly-nested call order during lowering, so the
    // LLVM emitter can match each DiscardTemps to the right mark independently
    // of the (possibly reordered) basic-block layout produced by short-circuit
    // operators.  Transient — used only during IR->LLVM lowering, not serialized.
    uint32_t temp_scope_id = 0;
    // UnwindTemps: the temp scope that the same jump released just before this one (0 = none).  Native code
    // releases the slots registered from this scope's mark up to that scope's mark.  Transient, like
    // temp_scope_id; see design/ir-loop-jump-temp-scope.md.
    // PushTempMarkPair: the inner temp scope that it opens (temp_scope_id is the outer one).
    uint32_t unwind_inner_temp_scope_id = 0;
};

struct QoreIRPluginOperationRef {
    //! Process-global operation id assigned when the registering module commits.
    //! 0 means unresolved; module_name/local_operation_id are then used for a
    //! late lookup by the runtime helper or AOT loader.
    uint32_t global_operation_id = 0;
    std::string module_name;
    uint16_t local_operation_id = 0;
    uint8_t canonical_signature_version = 1;
    uint64_t signature_hash = 0;
    bool fp_reassociation_enabled = false;

    bool isValid() const {
        return global_operation_id != 0 || !module_name.empty();
    }
};

class QoreIRPluginInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Plugin)

    QoreIRPluginInstruction(QoreIROpcode op, QoreIRPluginOperationRef n_operation = {})
            : QoreIRInstruction(op, inst_class_id), operation(std::move(n_operation)) {
    }

    QoreIRPluginOperationRef operation;
};

//! QoreIRDebugStatementInstruction::nest_flags: the nesting of the statement is known (#5816)
constexpr uint8_t QORE_IR_DEBUG_NEST_VALID = 0x01;
//! QoreIRDebugStatementInstruction::nest_flags: the statement is a try statement
constexpr uint8_t QORE_IR_DEBUG_NEST_TRY = 0x02;
//! QoreIRDebugStatementInstruction::nest_flags: the statement is a statement of the catch block of a try statement
constexpr uint8_t QORE_IR_DEBUG_NEST_IN_CATCH = 0x04;
//! QoreIRDebugStatementInstruction::nest_flags: the instruction marks the end of a statement at its depth, after which
//! the frame is in the statement that contains it, which an exception raised after it, as in the condition of a loop,
//! is reported for; it makes no event
constexpr uint8_t QORE_IR_DEBUG_NEST_END = 0x08;
//! QoreIRDebugStatementInstruction::nest_flags: the instruction starts the exception path of a block with an exception
//! path of its own, before its handlers run and its locals are released: it makes the exception events of the
//! statements of the block that the exception leaves (those at its depth and deeper), as the AST interpreter makes
//! them before the block releases its locals (#5954); it makes no event of its own
constexpr uint8_t QORE_IR_DEBUG_NEST_UNWIND = 0x10;
//! This step or statement end carries a function-local dismissal continuation number.
constexpr uint8_t QORE_IR_DEBUG_DISMISS_CONTINUATION = 0x20;
//! Dismissing an exception of this return statement returns NOTHING from the frame.
constexpr uint8_t QORE_IR_DEBUG_DISMISS_RETURN = 0x40;

//! The locals of a block, for the debugger's release of the locals of a block that an exception leaves (#5921)
struct QoreIRDebugBlockLocals {
    std::vector<LocalVar*> locals;
    //! the slots of the locals, embedded by QoreIRFunction::computeSlotIdsAndEmbed() (UINT32_MAX if one has none)
    std::vector<uint32_t> slots;
};

//! The paths of a break or a continue that a debugger requests at a step event (QoreIRDebugStatementInstruction::flow)
/** The AST interpreter takes a DebugFlowBreak or DebugFlowContinue request at a step event as if a \c break or
    \c continue statement were placed before the statement (StatementBlock::execIntern()): the statement does not
    run, the blocks that the request leaves run their handlers and release their locals, and the innermost enclosing
    loop ends or starts its next iteration (a switch statement ends at a break).  Each target is a block of the
    function of its own (QoreIRBasicBlock::debug_flow) that branches to the code of the same jump at the position of
    the step event, so that the control-flow edge from the step event to the jump has the state of the function at the
    event as its input in the analyses of the IR (design/debug-flow-edges.md, issue #6201).

    A request without a target, as a break outside any loop or switch statement, or a continue outside any loop, ends
    the function as a return without a value, as with the AST interpreter.
*/
struct QoreIRDebugFlowTargets {
    //! the path of a break request, or nullptr if the request returns
    QoreIRBasicBlock* break_target = nullptr;
    //! the path of a continue request, or nullptr if the request returns
    QoreIRBasicBlock* continue_target = nullptr;
    //! the path of a return request (DebugFlowReturn), or nullptr if the frame does not take it itself, as the frame
    //! of a handler, whose request the frame that runs it takes
    QoreIRBasicBlock* return_target = nullptr;

    //! returns the path of the request \a rc (RC_RETURN, RC_BREAK or RC_CONTINUE of AbstractStatement.h), or nullptr
    QoreIRBasicBlock* getTarget(int rc) const {
        // RC_RETURN = 1, RC_BREAK = 2, RC_CONTINUE = 3 (include/qore/intern/AbstractStatement.h)
        return rc == 1 ? return_target : (rc == 2 ? break_target : (rc == 3 ? continue_target : nullptr));
    }

    //! returns the entry blocks of the paths, each one once, some of which can be nullptr
    /** The requests of an event whose code is the same (a break or a continue that no loop or switch statement takes
        is a return) share an entry block: it is given for the first of them, and nullptr for the others
    */
    std::array<QoreIRBasicBlock*, 3> targets() const {
        return {break_target, continue_target != break_target ? continue_target : nullptr,
            return_target != break_target && return_target != continue_target ? return_target : nullptr};
    }

    //! returns true if the path of the request \a rc returns from the function: the return, and a break or a continue
    //! that no loop or switch statement of the function takes, whose entry block branches to the code of the return
    bool leavesFunction(int rc) const {
        QoreIRBasicBlock* target = getTarget(rc);
        if (!target || !return_target) {
            return false;
        }
        return target == return_target || qore_ir_debug_flow_entry_path(target) == qore_ir_debug_flow_entry_path(
            return_target) || qore_ir_debug_flow_same_branch(target, return_target)
            || qore_ir_debug_flow_path_leaves(qore_ir_debug_flow_entry_path(target));
    }

private:
    //! returns the block that the entry block of a request branches to
    DLLLOCAL static const QoreIRBasicBlock* qore_ir_debug_flow_entry_path(const QoreIRBasicBlock* entry);
    //! returns true if the code of a request, from \a path, leaves the function although it is not the path of a
    //! return request: the path of a break or a continue that leaves a handler compiled as a function of its own,
    //! whose code releases what the handler run handed over if the run takes the request (QoreIROpcode::
    //! HandlerAbandonReturn with the request as its operand, qore#7625)
    DLLLOCAL static bool qore_ir_debug_flow_path_leaves(const QoreIRBasicBlock* path);
    //! returns true if the entry blocks \a a and \a b are each one conditional branch on the same value to the same
    //! blocks: the entries of a ScopeExit past the inline cap whose handlers can hand a value over, for requests that
    //! go on alike (QoreIRLowering::setReplacingScopeExitFlowTargets(), qore#7625)
    DLLLOCAL static bool qore_ir_debug_flow_same_branch(const QoreIRBasicBlock* a, const QoreIRBasicBlock* b);
};

//! Records a debugger's request \a rc at a step event of a handler that ends the handler (RC_RETURN, RC_BREAK or
//! RC_CONTINUE), for the frame that runs the handler (qore_ir_take_handler_flow())
DLLLOCAL void qore_ir_set_handler_flow(int rc);
//! Returns and clears the request that the handler that has just run ended with (qore_ir_set_handler_flow()), or 0
DLLLOCAL int qore_ir_take_handler_flow();

//! The step event of the debugger for a statement (QoreIROpcode::DebugStatement)
class QoreIRDebugStatementInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(DebugStatement)

    explicit QoreIRDebugStatementInstruction(const AbstractStatement* n_statement)
            : QoreIRInstruction(QoreIROpcode::DebugStatement, inst_class_id), statement(n_statement) {
    }

    //! Creates a DebugStatement instruction, or a DebugBlock instruction for the given block
    DLLLOCAL QoreIRDebugStatementInstruction(QoreIROpcode op, const AbstractStatement* n_statement)
            : QoreIRInstruction(op, inst_class_id), statement(n_statement) {
        assert(op == QoreIROpcode::DebugStatement || op == QoreIROpcode::DebugBlock);
    }

    //! the statement that the step event is for, or the block of a DebugBlock instruction; it lives as long as the
    //! parse tree that the function was lowered from
    /** A DebugBlock instruction is also a plain QoreIRInstruction, as when it is read from the debug IR of AOT code,
        whose block is found from its location (qore_program_private::getBlockFromIndex())
    */
    const AbstractStatement* statement;

    //! the depth of the statement in its function: 0 for a statement of the function's block (#5816)
    /** For a DebugBlock with locals, if QORE_IR_DEBUG_NEST_VALID is set, the depth of the statement that contains the
        block, which its locals are recorded on (#5999); it is not set for a block at depth 0 (the inline body of an
        on_exit handler declared at function level), whose locals are recorded on the last statement entered.

        The debugger's exception events of the IR interpreter are made for each statement that an exception leaves,
        from the innermost, as with the AST interpreter: the statements that a frame is in are the statements of its
        last DebugStatement instructions at each depth up to that of the current statement
    */
    uint32_t dismiss_id = 0;
    uint16_t nest_depth = 0;
    //! QORE_IR_DEBUG_NEST_* flags; QORE_IR_DEBUG_NEST_VALID is not set if the nesting is not known (AOT debug IR
    //! before format version 26)
    uint8_t nest_flags = 0;
    //! for a DebugBlock with locals in code with debug statements: the locals of the block, which an exception that
    //! leaves the block releases before the debugger's exception event of the statement that contains it, with a
    //! debugger attached (#5921); a pointer, so that the instructions of other code are not larger
    std::unique_ptr<QoreIRDebugBlockLocals> block_locals;
    //! the paths of a break and a continue that a debugger requests at the event, or nullptr if the event is in no
    //! loop or switch statement of the function (a request then returns); a pointer, so that the instructions of other
    //! code are not larger (#6201)
    std::unique_ptr<QoreIRDebugFlowTargets> flow;
    //! the operation that keeps this step event (qore_ir_fold_debug_statements()), which owns it and runs after it,
    //! or nullptr for an instruction of its own
    QoreIRInstruction* folded_host = nullptr;
};

//! Returns the paths of the debugger's flow requests of \a inst: those of a step event (a QoreIROpcode::DebugStatement
//! or QoreIROpcode::DebugBlock instruction), or those of a QoreIROpcode::ScopeExit, which the handlers that it ran can
//! report (qore_ir_set_handler_flow()); nullptr if it has none
inline const QoreIRDebugFlowTargets* qore_ir_debug_flow_targets(const QoreIRInstruction* inst);

//! Returns true if the edges of the paths of the flow requests of \a inst leave its block after it, false if before it
/** The requests of a step event are made before its statement; those of a ScopeExit, by the handlers that it runs
*/
inline bool qore_ir_debug_flow_after(const QoreIRInstruction* inst) {
    return inst->opcode == QoreIROpcode::ScopeExit;
}

//! Returns the path of the flow request \a rc (RC_RETURN, RC_BREAK or RC_CONTINUE) of \a inst, or nullptr (see
//! QoreIRDebugFlowTargets)
inline QoreIRBasicBlock* qore_ir_debug_flow_target(const QoreIRInstruction* inst, int rc);

class QoreIRConstInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Const)

    QoreIRConstInstruction() : QoreIRInstruction(QoreIROpcode::ConstNothing, inst_class_id) {
    }

    QoreIRConstant constant;
};

class QoreIRBranchInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Branch)

    QoreIRBranchInstruction() : QoreIRInstruction(QoreIROpcode::Br, inst_class_id) {
    }

    QoreIRBasicBlock* target = nullptr;
};

class QoreIRBranchIfInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(BranchIf)

    QoreIRBranchIfInstruction() : QoreIRInstruction(QoreIROpcode::BrIf, inst_class_id) {
    }

    QoreIRValue condition{};
    QoreIRBasicBlock* true_target = nullptr;
    QoreIRBasicBlock* false_target = nullptr;
};

//! Integer switch case: value -> target block
struct QoreIRSwitchCase {
    int64_t value;
    QoreIRBasicBlock* target;
};

//! Integer switch instruction - maps to LLVM switch for efficient dispatch
class QoreIRSwitchIntInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(SwitchInt)

    QoreIRSwitchIntInstruction() : QoreIRInstruction(QoreIROpcode::SwitchInt, inst_class_id) {
    }

    QoreIRValue switch_val{};                       //!< Value being switched on
    QoreIRBasicBlock* default_target = nullptr;     //!< Default case target
    std::vector<QoreIRSwitchCase> cases;            //!< case value -> target block
};

//! String switch case: string value -> target block
struct QoreIRSwitchStringCase {
    std::string value;        //!< Case string value
    QoreIRBasicBlock* target; //!< Target block for this case
};

//! String switch instruction - uses hash-table lookup for efficient dispatch
class QoreIRSwitchStringInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(SwitchString)

    QoreIRSwitchStringInstruction() : QoreIRInstruction(QoreIROpcode::SwitchString, inst_class_id) {
    }

    QoreIRValue switch_val{};                           //!< Value being switched on (string)
    QoreIRBasicBlock* default_target = nullptr;         //!< Default case target
    std::vector<QoreIRSwitchStringCase> cases;          //!< case string -> target block
    bool aot_string_case_transform = false;             //!< Transient AOT stack case transform
    bool aot_string_case_transform_upper = false;       //!< Transient transform direction
};

struct QoreIRPhiIncoming {
    QoreIRValue value{};
    QoreIRBasicBlock* block = nullptr;
};

enum class QoreIRPhiValueKind : uint8_t {
    QoreValue = 0,
    NativeInt = 1,
    NativeFloat = 2,
    NativeBool = 3,
};

class QoreIRPhiInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Phi)

    QoreIRPhiInstruction() : QoreIRInstruction(QoreIROpcode::Phi, inst_class_id) {
    }

    QoreIRPhiValueKind value_kind = QoreIRPhiValueKind::QoreValue;
    std::vector<QoreIRPhiIncoming> incoming;
};

enum class QoreIRTypeProfileKind : uint8_t {
    None,
    BuiltinInt,
    BuiltinFloat,
    BuiltinString,
    BuiltinBool,
    BuiltinNothing,
    BuiltinOther,
    QoreClass,
    PluginType,
};

struct QoreIRTypeProfileKey {
    QoreIRTypeProfileKind kind = QoreIRTypeProfileKind::None;
    const QoreTypeInfo* type_info = nullptr;
    std::string plugin_module_name;
    uint16_t plugin_local_type_id = 0;

    bool isValid() const {
        return kind != QoreIRTypeProfileKind::None;
    }

    bool isBuiltin(qore_type_t type) const {
        switch (kind) {
            case QoreIRTypeProfileKind::BuiltinInt:
                return type == NT_INT;
            case QoreIRTypeProfileKind::BuiltinFloat:
                return type == NT_FLOAT;
            case QoreIRTypeProfileKind::BuiltinString:
                return type == NT_STRING;
            case QoreIRTypeProfileKind::BuiltinBool:
                return type == NT_BOOLEAN;
            case QoreIRTypeProfileKind::BuiltinNothing:
                return type == NT_NOTHING;
            default:
                return false;
        }
    }

    qore_type_t legacyBuiltinType() const {
        switch (kind) {
            case QoreIRTypeProfileKind::BuiltinInt:
                return NT_INT;
            case QoreIRTypeProfileKind::BuiltinFloat:
                return NT_FLOAT;
            case QoreIRTypeProfileKind::BuiltinString:
                return NT_STRING;
            case QoreIRTypeProfileKind::BuiltinBool:
                return NT_BOOLEAN;
            case QoreIRTypeProfileKind::BuiltinNothing:
                return NT_NOTHING;
            default:
                return NT_ALL;
        }
    }

    static QoreIRTypeProfileKey builtin(QoreIRTypeProfileKind kind) {
        return { kind, nullptr, {}, 0 };
    }

    static QoreIRTypeProfileKey qoreClass(const QoreTypeInfo* type_info) {
        return { QoreIRTypeProfileKind::QoreClass, type_info, {}, 0 };
    }

    static QoreIRTypeProfileKey pluginType(std::string module_name, uint16_t local_type_id,
            const QoreTypeInfo* type_info) {
        return { QoreIRTypeProfileKind::PluginType, type_info, std::move(module_name), local_type_id };
    }

    static QoreIRTypeProfileKey pluginType(const QoreTypeInfo* type_info) {
        return { QoreIRTypeProfileKind::PluginType, type_info, {}, 0 };
    }
};

struct QoreIRPluginTypeProfileId {
    std::string module_name;
    uint16_t local_type_id = 0;
    const QoreTypeInfo* type_info = nullptr;

    bool operator==(const QoreIRPluginTypeProfileId& other) const {
        return local_type_id == other.local_type_id && module_name == other.module_name;
    }
};

struct QoreIRPluginTypeProfileIdHash {
    size_t operator()(const QoreIRPluginTypeProfileId& id) const {
        return std::hash<std::string>()(id.module_name)
            ^ (std::hash<uint16_t>()(id.local_type_id) + 0x9e3779b9u);
    }
};

//! The identity of a type counted by a guard type profile: its address and its identity serial
/** The type of a class, hashdecl or enum is freed with its declaration, and a later type can have its address: the
    serial (qore_get_type_identity_serial()) tells them apart, as in the other caches keyed by types, and the entries
    of a destroyed type are evicted (QoreIRGuardProfileTypes) before its memory can be reused (issue #6421)
*/
struct TypeProfileTypeKey {
    const QoreTypeInfo* type_info = nullptr;
    uint64_t serial = 0;

    bool operator==(const TypeProfileTypeKey& other) const {
        return type_info == other.type_info && serial == other.serial;
    }
};

struct TypeProfileTypeKeyHash {
    size_t operator()(const TypeProfileTypeKey& k) const {
        return std::hash<const void*>()(k.type_info) ^ (std::hash<uint64_t>()(k.serial) * 0x9e3779b97f4a7c15ULL);
    }
};

//! Type profile for a single guard point: tracks observed runtime types
struct TypeProfile {
    std::atomic<uint32_t> int_count{0};
    std::atomic<uint32_t> float_count{0};
    std::atomic<uint32_t> string_count{0};
    std::atomic<uint32_t> bool_count{0};
    std::atomic<uint32_t> nothing_count{0};
    std::atomic<uint32_t> other_count{0};
    //! the lock of the extended counts: a stripe of a lock array that the fork handlers acquire before fork()
    /** See qore_cache_stripe_lock() (qore#7554); it is held only around a read or a change of the counts themselves
    */
    DLLLOCAL std::mutex& extendedMutex() const;
    //! the counts of the types of the values that are not of a builtin type, by type identity
    std::unique_ptr<std::unordered_map<TypeProfileTypeKey, uint32_t, TypeProfileTypeKeyHash>> extended_type_counts;
    //! the cache that evicts the types of this profile when they are destroyed (owned by the function), if any
    QoreGenericTypeCache* type_cache = nullptr;
    std::unique_ptr<std::unordered_map<QoreIRPluginTypeProfileId, uint32_t,
        QoreIRPluginTypeProfileIdHash>> plugin_type_counts;

    uint32_t total() const {
        return int_count.load(std::memory_order_relaxed)
            + float_count.load(std::memory_order_relaxed)
            + string_count.load(std::memory_order_relaxed)
            + bool_count.load(std::memory_order_relaxed)
            + nothing_count.load(std::memory_order_relaxed)
            + other_count.load(std::memory_order_relaxed);
    }

    //! counts a value of a type that is not builtin; defined in lib/QoreIRTypeProfile.h (see record())
    /** The count of a type that is already counted is incremented inline; a type counted for the first time is added
        by recordNewTypeInfo()
    */
    DLLLOCAL inline void recordTypeInfo(const QoreTypeInfo* type_info);

    //! adds a type that is counted for the first time
    /** A type that can be freed (one with an identity serial) is registered with the function's cache, so that its
        entry is evicted when the type is destroyed (issue #6421); the registration does not keep the type's
        declaration alive (qore_generic_cache_insert_weak()).  Defined in QoreIRInterpreter.cpp: it calls internal
        functions of the library.
    */
    DLLLOCAL void recordNewTypeInfo(const TypeProfileTypeKey& key);

    uint32_t getTypeInfoCount(const QoreTypeInfo* type_info) const {
        std::lock_guard<std::mutex> lock(extendedMutex());
        if (!extended_type_counts) {
            return 0;
        }
        auto i = extended_type_counts->find(TypeProfileTypeKey{type_info, qore_get_type_identity_serial(type_info)});
        return i == extended_type_counts->end() ? 0 : i->second;
    }

    //! removes the counts of the dead types; called by the function's cache with the registry locked
    void evictDeadTypes(const std::set<const QoreTypeInfo*>& dead) {
        std::lock_guard<std::mutex> lock(extendedMutex());
        if (!extended_type_counts) {
            return;
        }
        for (auto i = extended_type_counts->begin(); i != extended_type_counts->end();) {
            if (dead.count(i->first.type_info)) {
                i = extended_type_counts->erase(i);
            } else {
                ++i;
            }
        }
    }

    //! returns the number of types counted, for debug checks
    size_t getTypeCount() const {
        std::lock_guard<std::mutex> lock(extendedMutex());
        return extended_type_counts ? extended_type_counts->size() : 0;
    }

    void recordPluginTypeInfo(std::string module_name, uint16_t local_type_id, const QoreTypeInfo* type_info) {
        {
            std::lock_guard<std::mutex> lock(extendedMutex());
            if (!plugin_type_counts) {
                plugin_type_counts = std::make_unique<std::unordered_map<QoreIRPluginTypeProfileId, uint32_t,
                    QoreIRPluginTypeProfileIdHash>>();
            }
            QoreIRPluginTypeProfileId key{std::move(module_name), local_type_id, type_info};
            ++(*plugin_type_counts)[std::move(key)];
        }
        other_count.fetch_add(1, std::memory_order_relaxed);
    }

    uint32_t getPluginTypeCount(const std::string& module_name, uint16_t local_type_id) const {
        std::lock_guard<std::mutex> lock(extendedMutex());
        if (!plugin_type_counts) {
            return 0;
        }
        QoreIRPluginTypeProfileId key{module_name, local_type_id, nullptr};
        auto i = plugin_type_counts->find(key);
        return i == plugin_type_counts->end() ? 0 : i->second;
    }

    QoreIRTypeProfileKey dominantKey(float threshold = 0.95f) const {
        uint32_t t = total();
        if (t == 0) {
            return {};
        }
        float ft = (float)t;
        if ((float)int_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinInt);
        }
        if ((float)float_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinFloat);
        }
        if ((float)string_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinString);
        }
        if ((float)bool_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinBool);
        }
        if ((float)nothing_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinNothing);
        }

        const QoreTypeInfo* dominant_type_info = nullptr;
        uint32_t dominant_count = 0;
        {
            std::lock_guard<std::mutex> lock(extendedMutex());
            if (extended_type_counts) {
                for (const auto& i : *extended_type_counts) {
                    if (i.second > dominant_count) {
                        dominant_type_info = i.first.type_info;
                        dominant_count = i.second;
                    }
                }
            }
        }
        if (dominant_type_info && (float)dominant_count / ft >= threshold) {
            if (QoreTypeInfo::getUniqueReturnClass(dominant_type_info)) {
                return QoreIRTypeProfileKey::qoreClass(dominant_type_info);
            }
        }

        QoreIRPluginTypeProfileId dominant_plugin;
        uint32_t dominant_plugin_count = 0;
        {
            std::lock_guard<std::mutex> lock(extendedMutex());
            if (plugin_type_counts) {
                uint32_t n = 0;
                for (const auto& i : *plugin_type_counts) {
                    if (++n % 100 == 0 && qore_check_cancel(nullptr, "plugin TypeProfile dominant-key scan")) {
                        return {};
                    }
                    if (i.second > dominant_plugin_count) {
                        dominant_plugin = i.first;
                        dominant_plugin_count = i.second;
                    }
                }
            }
        }
        if (dominant_plugin_count && (float)dominant_plugin_count / ft >= threshold) {
            return QoreIRTypeProfileKey::pluginType(std::move(dominant_plugin.module_name),
                dominant_plugin.local_type_id, dominant_plugin.type_info);
        }

        if ((float)other_count.load(std::memory_order_relaxed) / ft >= threshold) {
            return QoreIRTypeProfileKey::builtin(QoreIRTypeProfileKind::BuiltinOther);
        }
        return {};
    }

    bool dominantBuiltin(qore_type_t type, float threshold = 0.95f) const {
        return dominantKey(threshold).isBuiltin(type);
    }

    //! Returns the dominant type if one type accounts for >= threshold of observations,
    //! or NT_ALL if no single type dominates
    qore_type_t dominantType(float threshold = 0.95f) const {
        return dominantKey(threshold).legacyBuiltinType();
    }

    //! records the type of a value at the guard point
    /** Defined in lib/QoreIRTypeProfile.h, which only the library includes: its slow path calls internal functions of
        the library, which code outside of it that includes this header (the AOT IR test programs) cannot link, and its
        fast path is inline in the IR interpreter
    */
    DLLLOCAL inline void record(const QoreValue& v);
};

class QoreIRGuardInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Guard)

    explicit QoreIRGuardInstruction(QoreIROpcode op) : QoreIRInstruction(op, inst_class_id) {
    }

    QoreIRBasicBlock* deopt_target = nullptr;
    const QoreTypeInfo* type_info = nullptr;
    uint32_t guard_id = 0;  //!< unique guard ID per function (for type profiling)
};

class QoreIRReturnInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Return)

    QoreIRReturnInstruction() : QoreIRInstruction(QoreIROpcode::ReturnNothing, inst_class_id) {
    }

    bool has_value = false;
    QoreIRValue value{};

    //! Transient (never serialized): the parse-time type of the returned expression, if known
    /** SSA facts do not describe every value, so this lets callers that decide whether the declared return type
        can change a returned value (such as call-site summaries) use the type the parser checked
    */
    const QoreTypeInfo* value_parse_type = nullptr;

    //! Transient (never serialized): qore_ir_optimize() proved that the declared return type accepts the value as it is
    /** so native code does not check the value for no value when it returns it; see CheckReturnValue
    */
    bool value_accepted = false;

    //! Transient (never serialized): the IR interpreter strips the complex type of the returned list or hash
    /** Set by the interpreter's analysis of the function (buildInterpreterAnalysis()) when its return type is `any`
        and the value's facts do not rule out a list or hash, as native code converts it
        (qore_ir_return_needs_coercion()); qore#6058
    */
    mutable bool interpreter_strips_any = false;

    //! Transient (never serialized): set by the AOT function-body outliner on
    //! returns moved into a helper.  The lowering emits
    //! qore_rt_outline_signal_return() immediately before the ret so the
    //! coordinator's CallAOTHelper can re-execute the return through its own
    //! epilogue (see design/aot-function-outlining.md).  Cleared by
    //! AOTFunctionOutliner::undo() before debug-IR serialization.
    bool outline_signal = false;
};

class QoreIRThrowInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Throw)

    QoreIRThrowInstruction(QoreIROpcode op = QoreIROpcode::Throw) : QoreIRInstruction(op, inst_class_id) {
    }

    QoreIRBasicBlock* exception_target = nullptr;
    //! Fallthrough of a source throw/rethrow when a debugger dismisses its exception.
    QoreIRBasicBlock* dismiss_target = nullptr;
    //! Number of active catch scopes to clean up (for Rethrow only)
    int catch_depth = 0;
    //! True for synthetic rethrows (e.g. foreach ref cleanup) that just propagate the
    //! exception already on xsink without accessing td->catchException
    bool synthetic = false;
};

class QoreIRLocalInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Local)

    QoreIRLocalInstruction(QoreIROpcode op, LocalVar* n_local, bool n_auto_ref = true)
            : QoreIRInstruction(op, inst_class_id), local(n_local), auto_ref(n_auto_ref) {
    }

    LocalVar* local = nullptr;
    bool auto_ref = true;  // For LoadLocal: if true, calls refSelf(); if false, loads without inflating refcount
    //! For StoreLocal: selects the representation the store uses (see AssignmentMode)
    AssignmentMode mode = AssignmentMode::Normal;
    bool initial_assignment = false; // For StoreLocal/StoreClosure: declaration initializer write
    //! For StoreLocal/StoreClosure: the assignment of an element to the variable of a foreach loop, whose type error
    //! the AST interpreter describes as "<foreach lvalue assignment>"; every path of the store gives that
    //! description to its own type check, never to code the store runs (a destructor of the value replaced)
    bool foreach_assignment = false;
    bool is_closure = false;       // Pre-computed from local->closureUse() during IR analysis
    bool is_ref = false;           // Pre-computed from local->isRef() during IR analysis
    //! The interpreter must not keep a second reference past the release of this size() receiver (qore#9053)
    bool uncached_size_read = false;
    //! Prepared by interpreter analysis. A paired mutation or iterator can borrow a cached plain source.
    enum class Borrow : uint8_t { None, Mutation, Iterator };
    Borrow interpreter_borrow = Borrow::None;
    bool is_block_exit = false;    // For UninstantiateLocal: true = block scope exit (clear CVV unconditionally)
    uint32_t slot_id = UINT32_MAX; // Pre-computed slot index into locals_slot_cache
};


class QoreIRVarInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Var)

    QoreIRVarInstruction(QoreIROpcode op, Var* n_var) : QoreIRInstruction(op, inst_class_id), var(n_var) {
    }

    Var* var = nullptr;
    //! For StoreGlobal/StoreThreadLocal: selects the representation the store uses
    AssignmentMode mode = AssignmentMode::Normal;
};

//! Implicit argument reference instruction - loads $1, $2, etc.
class QoreIRImplicitArgInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ImplicitArg)

    explicit QoreIRImplicitArgInstruction(int n_offset)
            : QoreIRInstruction(QoreIROpcode::LoadImplicitArg, inst_class_id), offset(n_offset) {
    }

    int offset = 0;  // 0 for $1, 1 for $2, etc.
};

//! Hash key access instruction - loads hash.key directly (no AST delegation)
class QoreIRHashKeyAccessInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(HashKeyAccess)

    explicit QoreIRHashKeyAccessInstruction(const char* n_key_name,
            QoreIROpcode op = QoreIROpcode::HashKeyAccess)
            : QoreIRInstruction(op, inst_class_id), key_name(n_key_name) {
    }

    std::string key_name;
};

//! Hash element store instruction — write hash{const_key} = value with COW support
class QoreIRHashKeyStoreInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(HashKeyStore)

    QoreIRHashKeyStoreInstruction(const VarRefNode* n_container, const char* n_key)
            : QoreIRInstruction(QoreIROpcode::HashKeyStore, inst_class_id),
              container(n_container), key_name(n_key) {
    }

    const VarRefNode* container;  //!< Container variable (for COW: get LocalVar* from ref.id)
    std::string key_name;
    uint32_t container_slot_id = UINT32_MAX; // Pre-computed slot index for container variable
    //! LocalVar* populated at AOT deserialization time from slot_to_local.
    //! The original `container` VarRefNode* is not serialized (only slot_id is),
    //! so deserialized instructions have `container == nullptr`. The interpreter
    //! prefers `container_lv` over `container->ref.id` when set — fresh IR
    //! lowering from AST leaves container_lv null and the COW path uses
    //! `container->ref.id` as before. `closureUse` is queried on the LocalVar
    //! at runtime rather than cached here because captured-var flags may be
    //! set after deser (by CLOSURE_CREATE processing that runs later).
    class LocalVar* container_lv = nullptr;
    // operands[0] = hash value (from LoadLocal on container)
    // operands[1] = new element value to store
};

//! Dynamic hash key store instruction - stores value at hash[key] where key is a pre-evaluated
//! IR operand. Like HashKeyStore but handles dynamic (non-constant) keys.
class QoreIRHashKeyStoreDynamicInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(HashKeyStoreDynamic)

    QoreIRHashKeyStoreDynamicInstruction(const VarRefNode* n_container)
            : QoreIRInstruction(QoreIROpcode::HashKeyStoreDynamic, inst_class_id),
              container(n_container) {
    }

    const VarRefNode* container;  //!< Container variable (for COW: get LocalVar* from ref.id)
    uint32_t container_slot_id = UINT32_MAX; // Pre-computed slot index for container variable
    //! LocalVar* populated at AOT deserialization time — see QoreIRHashKeyStoreInstruction.
    class LocalVar* container_lv = nullptr;
    // operands[0] = hash value (from LoadLocal on container)
    // operands[1] = new element value to store
    // operands[2] = key value (converted to string at runtime)
};

//! ============================================================================
//! Lvalue Path Types — structured encoding of lvalue navigation for IR
//! ============================================================================

//! Kind of step in an lvalue navigation path
enum class LVPathStepKind : uint8_t {
    LocalVar       = 0,  //!< Direct local variable (no lock for simple locals)
    ClosureVar     = 1,  //!< Closure-captured variable (needs rml write lock)
    GlobalVar      = 2,  //!< Global variable (needs rwl write lock)
    ThreadLocalVar = 3,  //!< Thread-local global variable (no lock)
    SelfMember     = 4,  //!< Object member via self (needs object lock + handoff)
    StaticVar      = 5,  //!< Static class variable (needs rwl write lock)
    HashKeyConst   = 6,  //!< Navigate hash by constant string key
    HashKey        = 7,  //!< Navigate hash by dynamic key (IR operand)
    ListIndex      = 8,  //!< Navigate list by index (IR operand)
    HashKeySlice   = 9,  //!< Multi-key hash slice h{"a","b",...} — terminal step only
    ListIndexSlice = 10, //!< Multi-index list/string/binary slice l[1,3,5,...] — terminal step only
    ListRangeSlice = 11, //!< Range list/string/binary slice l[1..3] — terminal step only
    Cast           = 12, //!< cast<T>(lvalue): checks the value navigated to so far against the cast's type
};

//! A single step in an lvalue navigation path
struct LVPathStep {
    LVPathStepKind kind;

    // Root step references (used for LocalVar/ClosureVar/GlobalVar/ThreadLocalVar/StaticVar)
    const void* ref_ptr = nullptr;  //!< LocalVar*/Var*/QoreVarInfo* (JIT mode, null for AOT)
    uint32_t slot_id = UINT32_MAX;  //!< AOT slot index for this variable

    //! StaticVar steps: the class static resolved when an AOT image was loaded
    /** An AOT image cannot carry \a ref_ptr, so a StaticVar step is normally resolved by name in the program
        running the code.  That cannot find a class which is private to its module, because such a class never
        appears in the namespace of the program that loaded the module, so the static is also resolved when the
        image is loaded - in the program that owns the code - and kept here.  It is used only when the by-name
        lookup fails, so that a public module class merged into an importing program still resolves to that
        program's static.
    */
    QoreVarInfo* aot_static_var_info = nullptr;

    // Name for named steps (SelfMember, HashKeyConst, ClosureVar name, GlobalVar name, etc.)
    std::string name;

    // Operand index for dynamic navigation (HashKey, ListIndex)
    // References an operand in the instruction's operands vector
    uint32_t operand_idx = UINT32_MAX;

    // Runtime value for ListIndex steps. Keep this separate from slot_id,
    // which is an unsigned variable/AOT slot id and cannot represent negative
    // list or buffer indexes.
    int64_t index = 0;

    // For HashKeySlice / ListIndexSlice / ListRangeSlice: SSA ids (compile time) of the N
    // sub-expressions that form the slice selector list.  Consumed by the
    // LLVM emitter / JIT runtime in declared order to read from the boxed
    // dynamic-operand array.  For non-slice steps this vector is empty.
    std::vector<uint32_t> slice_operand_ids;

    // For slice steps at runtime (populated by patchLVPath in JIT/AOT or
    // directly by the IR interpreter): resolved values ready for use.
    // HashKeySlice: each QoreValue converts to a string key; list values expand
    // to multiple keys.  HashKey dynamic steps also keep their evaluated operand
    // here so remove/delete can detect runtime list-key slice semantics.
    // ListIndexSlice: each QoreValue is either an integer index or a list
    // (produced by a range operator) that expands to a sequence of indexes.
    // ListRangeSlice: exactly two QoreValues: start and stop (either can be NOTHING).
    std::vector<QoreValue> slice_values;

    // Type info for type checking at this step
    const QoreTypeInfo* type_info = nullptr;

    //! Cast steps: the cast operator whose type the value navigated to so far must have
    /** The value is checked as the AST checks a cast in an lvalue (QoreCastOperatorNode::checkValue() with
        \a lvalue = true); the position in the lvalue does not change.  The node belongs to the parsed code, to
        the AOT context (an expression slot) or to the instruction (QoreIRLValuePathInstruction::owned_cast_nodes).
    */
    const QoreCastOperatorNode* cast_node = nullptr;
};

//! Returns true if a step of an lvalue path depends on an operand (a dynamic hash key or list index, a slice)
inline bool qore_lv_path_has_dynamic_steps(const std::vector<LVPathStep>& path) {
    for (const LVPathStep& step : path) {
        if ((step.operand_idx != UINT32_MAX
                && (step.kind == LVPathStepKind::HashKey || step.kind == LVPathStepKind::ListIndex))
                || step.kind == LVPathStepKind::HashKeySlice
                || step.kind == LVPathStepKind::ListIndexSlice
                || step.kind == LVPathStepKind::ListRangeSlice) {
            return true;
        }
    }
    return false;
}

//! Returns true if the only step of an lvalue path that depends on an operand is its last step, a list index
/** Such a path is read in place, with the value of the index given separately (IRLVPath::setSharedLastIndex())
*/
inline bool qore_lv_path_dynamic_last_index_only(const std::vector<LVPathStep>& path) {
    if (path.size() < 2) {
        return false;
    }
    const LVPathStep& last = path.back();
    if (last.kind != LVPathStepKind::ListIndex || last.operand_idx == UINT32_MAX) {
        return false;
    }
    for (size_t i = 0, e = path.size() - 1; i < e; ++i) {
        const LVPathStep& step = path[i];
        if ((step.operand_idx != UINT32_MAX
                && (step.kind == LVPathStepKind::HashKey || step.kind == LVPathStepKind::ListIndex))
                || step.kind == LVPathStepKind::HashKeySlice
                || step.kind == LVPathStepKind::ListIndexSlice
                || step.kind == LVPathStepKind::ListRangeSlice) {
            return false;
        }
    }
    return true;
}

//! The steps of an lvalue path for one execution of an LValuePath instruction
/** The instruction is shared by concurrent executions of the function, so the steps that depend on operands
    (dynamic hash keys and list indexes, slices) are resolved in a private copy; a path with none is read in place.
    A path whose only dynamic step is its last step, a list index, can also be read in place with the value of the
    index kept here (setSharedLastIndex()); such a path is navigated only with navigate(), which gives the value to
    LValueHelper::navigatePath().
*/
class IRLVPath {
public:
    //! reads the instruction's path in place
    void setShared(const std::vector<LVPathStep>& path) {
        steps = path.data();
        num = path.size();
    }

    //! reads the instruction's path in place, with the value of its last step, a dynamic list index, given here
    /** @param path a path for which qore_lv_path_dynamic_last_index_only() is true
        @param index the value of the index, borrowed: it must stay valid as long as the path is used
    */
    void setSharedLastIndex(const std::vector<LVPathStep>& path, QoreValue index) {
        assert(qore_lv_path_dynamic_last_index_only(path));
        steps = path.data();
        num = path.size();
        last_index = index;
        has_last_index = true;
    }

    //! makes a private copy of the path, which the caller resolves
    std::vector<LVPathStep>& makeCopy(const std::vector<LVPathStep>& path) {
        copy = path;
        steps = copy.data();
        num = copy.size();
        return copy;
    }

    //! navigates the path with the given helper (LValueHelper::navigatePath()), with the value of the last index
    /** @param lvh the helper
        @param for_remove as with LValueHelper::navigatePath()

        @return 0 on success, -1 on error (exception raised in the helper's exception sink)
    */
    template <typename Helper>
    int navigate(Helper& lvh, bool for_remove, bool initial_assignment = false) const {
        return lvh.navigatePath(steps, num, for_remove, false, has_last_index ? &last_index : nullptr,
            initial_assignment);
    }

    //! the steps; not for a path read in place with the value of its last index (see navigate())
    const LVPathStep* data() const {
        assert(!has_last_index);
        return steps;
    }

    size_t size() const {
        return num;
    }

    const LVPathStep& operator[](size_t i) const {
        assert(i < num);
        return steps[i];
    }

    const LVPathStep& back() const {
        assert(num);
        return steps[num - 1];
    }

private:
    std::vector<LVPathStep> copy;
    const LVPathStep* steps = nullptr;
    size_t num = 0;
    //! the value of the last step, a dynamic list index, of a path read in place (setSharedLastIndex()), borrowed
    QoreValue last_index;
    bool has_last_index = false;
};


//! Sub-operation type for LValuePathCompound
enum class LVCompoundOp : uint8_t {
    AddAssign = 0, SubAssign, MulAssign, DivAssign, ModAssign,
    AndAssign, OrAssign, XorAssign, ShlAssign, ShrAssign,
    // The right operand is a timeout. Only a date lvalue interprets its integer value as milliseconds.
    AddAssignTimeout, SubAssignTimeout,
    //! integer arithmetic whatever value the lvalue holds, as QoreIntPlusEqualsOperatorNode and
    //! QoreIntMinusEqualsOperatorNode make it: for an lvalue whose int type is only that of a reference
    AddAssignInt, SubAssignInt,
};

//! The last value of LVCompoundOp
constexpr LVCompoundOp LVCompoundOpLast = LVCompoundOp::SubAssignInt;

//! Sub-operation type for LValuePathUnary
enum class LVUnaryOp : uint8_t {
    PreInc = 0, PreDec, PostInc, PostDec,
    Remove, Delete, Shift, Pop, Trim, Chomp,
    //! makes the container of the lvalue unique (copy on write if it is shared) and changes nothing else; emitted
    //! before the weak assignment of a variable, so that the weak reference designates the owner's own container
    //! (qore#5756); appended last so that the values of the other operations do not change
    EnsureUnique,
    //! integer arithmetic whatever value the lvalue holds, as the int forms of the operators in the AST interpreter
    //! make it (ex: QoreIntPreIncrementOperatorNode); in the order of PreInc to PostDec
    PreIncInt, PreDecInt, PostIncInt, PostDecInt,
};

//! Sub-operation type for LValuePathBinaryMut
enum class LVBinaryMutOp : uint8_t {
    Push = 0, Unshift, RegexSubst, Transliterate,
};

//! Sub-operation type for LValuePathTernary
enum class LVTernaryOp : uint8_t {
    Splice = 0, Extract,
};

//! Lvalue path instruction — replaces AST-based StoreLValue/AddAssignLValue/etc.
//! The path encodes the lvalue navigation as structured steps instead of an AST
//! expression tree, enabling compact AOT serialization (no EXPR_TREE blob).
//! At runtime, LValueHelper::navigatePath() walks the steps to acquire locks,
//! handle COW, and set up the lvalue target using the same protocol as doLValue().
//! flag for the consuming lvalue assignment helpers (qore_rt_lv_path_assign_consume() and
//! qore_rt_self_member_assign_consume()): the caller does not use the result of the assignment
#define QORE_RT_ASSIGN_RESULT_UNUSED 1

//! returns the container that a weak reference to a local with IR storage designates, as a unique value (qore#5847)
/** The unique step of a weak assignment from an untyped local: a hash or a list that the local shares with another
    owner (a literal of the program, another variable) is copied, so that the weak reference designates the local's
    own container and sees its later changes, as for a variable on the runtime stack (LValueHelper::ensureUnique()); a
    container that weak references made from a variable that held it alone designate continuously is not copied
    (qore#9615, LValueHelper::pinWeakSource()).  A value of another type (an object, a scalar, NOTHING, a reference, a
    weak reference that the local holds) is not touched.
    @param value the value in the local's storage, which the caller still owns
    @param copied set to true if the value returned is a new copy; the caller then releases the value it passed and
    stores the copy in its place
    @param hold the count of the weak references of the container returned (a list or a hash), which the caller
    releases after it has made the weak reference of the assignment to it (see QoreWeakSourceHold), or at once if it
    makes none
*/
static inline QoreValue qore_ir_unique_container(const QoreValue& value, bool& copied, QoreWeakSourceHold& hold) {
    copied = false;
    qore_type_t t = value.getType();
    if (t != NT_HASH && t != NT_LIST) {
        return value;
    }
    const AbstractQoreNode* node = value.getInternalNode();
    if (!node) {
        return value;
    }
    // the count of its weak references is held before the mark and the reference count are read, as in
    // LValueHelper::pinWeakSource(); the local belongs to the thread, so no lock is needed
    if (hold.take(node)) {
        // designated: the other references to it are held by its readers, and a copy would leave the weak references
        // made to it with a container that a reader holds (qore#9615)
#ifdef DEBUG
        qore_dbg_weak_source_designated_point(node);
#endif
        return value;
    }
    // the window of the designation, opened before the reference count is read (QoreWeakSourceWord)
    hold.open();
    if (node->is_unique()) {
#ifdef DEBUG
        qore_dbg_weak_source_unique_point(node);
#endif
        // known before it is pinned; see qore_weak_behind_opaque
        if (value.isOpaque()) [[unlikely]] {
            qore_weak_set_behind_opaque();
        }
        // the weak reference designates it: it is pinned (qore#7318), before it is marked; the variable is its only
        // holder
        qore_weak_target_pin(value);
        hold.close(true);
        return value;
    }
    // another owner or a reader holds it: not designated
    hold.close(false);
    QoreValue rv(node->realCopy());
    copied = true;
    // a new container that only the local holds once the caller stores it: its count is taken before, and replaces
    // the count held for the original, which the local holds until the caller replaces it
    QoreWeakSourceHold copy_hold;
    bool designated = copy_hold.take(rv.getInternalNode());
    assert(!designated);
    (void)designated;
    hold = std::move(copy_hold);
    qore_weak_target_pin(rv);
    hold.designateCopy();
    return rv;
}

class QoreIRLValuePathInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(LValuePath)

    QoreIRLValuePathInstruction(QoreIROpcode op)
            : QoreIRInstruction(op, inst_class_id) {
    }

    ~QoreIRLValuePathInstruction() override {
        if (owns_pattern_expr) {
            const_cast<QoreValue&>(pattern_expr).discard(nullptr);
        }
        for (auto* node : owned_static_var_refs) {
            node->deref(nullptr);
        }
        for (auto* node : owned_cast_nodes) {
            node->deref(nullptr);
        }
    }

    std::vector<LVPathStep> path;  //!< Root step + navigation steps

    //! A path ending with a ListIndexSlice step: for each of its selectors, true if it is a range
    /** A range's value is the list of the indexes it selects; any other selector is one index, even if its value is
        a list (getAsBigInt()), as in the AST interpreter (LValueRemoveHelper::doRemove(), qore#5736).  It is kept
        here and not in the step, so that the steps that a dynamic path copies for each execution (patchLVPath())
        stay as small as they were.
    */
    std::vector<bool> slice_ranges;

    //! For LValuePathAssign: the representation the store uses
    AssignmentMode mode = AssignmentMode::Normal;

    //! For LValuePathCompound
    LVCompoundOp compound_op = LVCompoundOp::AddAssign;

    //! For LValuePathUnary
    LVUnaryOp unary_op = LVUnaryOp::PreInc;

    //! For LValuePathBinaryMut
    LVBinaryMutOp binary_mut_op = LVBinaryMutOp::Push;

    //! For LValuePathTernary
    LVTernaryOp ternary_op = LVTernaryOp::Splice;

    //! For LValuePathTernary: true if the code gives a length or substitution that can have no value when it runs
    /** An operand that is not given is passed as no value as well: without a length, all elements up to the end are
        removed, while a length without a value is 0.  The flags are not set for a literal, whose value tells it: a
        literal NOTHING is handled as no operand is.  So AOT modules need a new feature only for the other operands
        (qore#9944)
    */
    bool ternary_length = false, ternary_substitution = false;

    //! The bits of ternary_length and ternary_substitution in the byte of the operation in AOT modules
    /** An image with one of them requires the feature QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN
    */
    static constexpr uint8_t TernaryLengthGiven = 0x40, TernarySubstitutionGiven = 0x80;
    static constexpr uint8_t TernaryGivenMask = TernaryLengthGiven | TernarySubstitutionGiven;

    //! Returns true if the operation has a length, whose value is \a length
    DLLLOCAL bool hasTernaryLength(const QoreValue& length) const {
        return ternary_length || !length.isNothing();
    }

    //! Returns true if the operation has a substitution, whose value is \a substitution
    DLLLOCAL bool hasTernarySubstitution(const QoreValue& substitution) const {
        return ternary_substitution || !substitution.isNothing();
    }

    //! Returns the operation and the operands given as one byte, as it is stored in AOT modules
    DLLLOCAL uint8_t getTernaryByte() const {
        return static_cast<uint8_t>(ternary_op) | (ternary_length ? TernaryLengthGiven : 0)
            | (ternary_substitution ? TernarySubstitutionGiven : 0);
    }

    //! Sets the operation and the operands given from the byte that getTernaryByte() returned
    DLLLOCAL void setTernaryByte(uint8_t code) {
        ternary_op = static_cast<LVTernaryOp>(code & ~TernaryGivenMask);
        ternary_length = code & TernaryLengthGiven;
        ternary_substitution = code & TernarySubstitutionGiven;
    }

    //! For RegexSubst/Transliterate — pattern info
    const QoreValue pattern_expr;   //!< Regex/transliteration pattern (for runtime eval)
    bool owns_pattern_expr = false; //!< True for AOT-deserialized pattern_expr values.

    //! StaticClassVarRefNode objects reconstructed while deserializing AOT LValuePath roots.
    std::vector<AbstractQoreNode*> owned_static_var_refs;

    //! Cast operator nodes of Cast steps reconstructed while deserializing serialized IR
    std::vector<AbstractQoreNode*> owned_cast_nodes;

    //! Whether the return value of the operation is used (from QoreOperatorNode::ref_rv)
    bool ref_rv = true;

    //! True when this lvalue-path op is the defining (declaration-initializer) write of a read-only local.
    /** Mirrors QoreIRLocalInstruction::initial_assignment and the runtime's \c initial_assignment flag
        (LocalVar::tryGetLValue()): the first, defining write to a read-only local (a typed local \c const whose
        initializer needs runtime construction, e.g. a softlist/list coercion) is legal; only later writes are
        rejected.  Set by the IR lowering for the const declaration's initializer store; the verifier skips its
        read-only-local rejection, and the interpreter/JIT pass it through to tryGetLValue() (qore#9952).
    */
    bool initial_assignment = false;

    //! For LValuePathCompound: true if the operand's value stays a temporary of the statement
    /** Set for a change to a variable of a type without references (qore_mutation_operand_has_own_scope()): += does
        not take its operand over then, so the value is released when the statement ends, as in the AST interpreter
        and as with the other compound assignments (qore#10035).
    */
    bool operand_held = false;

    //! Returns true if the operation is a += that can take the value of its operand over
    DLLLOCAL bool takesOperandOver() const {
        return compound_op == LVCompoundOp::AddAssign && !operand_held;
    }

    //! The bits of ref_rv and operand_held in the byte of ref_rv in AOT modules
    static constexpr uint8_t RefRvUsed = 1, OperandHeld = 2;

    //! Returns ref_rv and operand_held as one byte, as they are stored in AOT modules
    DLLLOCAL uint8_t getValueUseByte() const {
        return (ref_rv ? RefRvUsed : 0) | (operand_held ? OperandHeld : 0);
    }

    //! Sets ref_rv and operand_held from the byte that getValueUseByte() returned
    DLLLOCAL void setValueUseByte(uint8_t code) {
        ref_rv = code & RefRvUsed;
        operand_held = code & OperandHeld;
    }

    //! Slot ID of the root local variable (for targeted cache invalidation after the operation).
    //! Set by the IR verifier. UINT32_MAX if root is not a local variable.
    static constexpr uint32_t LVALUE_NON_LOCAL = UINT32_MAX;
    bool hasLocalTarget() const { return lvalue_slot_id < LVALUE_NON_LOCAL; }
    uint32_t lvalue_slot_id = UINT32_MAX;

    // Operands layout depends on opcode:
    // LValuePathAssign:    operands[0] = RHS value; dynamic key/index operands follow
    // LValuePathCompound:  operands[0] = RHS value; dynamic key/index operands follow
    // LValuePathUnary:     dynamic key/index operands only (no RHS)
    // LValuePathBinaryMut: operands[0] = RHS value; dynamic key/index operands follow
    // LValuePathTernary:   operands[0..2] = offset, length, replacement; dynamic key/index follow
};

//! Returns true if an lvalue path operation is += or -= on an element of a local variable (qore#5578)
/** <tt>local[index] += value</tt> or <tt>local[index] -= value</tt>: the shape that native code makes with
    qore_rt_lv_path_int_list_compound() when the local is declared \c list<int> (see design/qore-ir-spec.md, "In-place
    integer list element compound assignment").
*/
DLLLOCAL inline bool qore_ir_is_int_list_compound_shape(const QoreIRLValuePathInstruction& inst) {
    return inst.opcode == QoreIROpcode::LValuePathCompound
        && (inst.compound_op == LVCompoundOp::AddAssign || inst.compound_op == LVCompoundOp::SubAssign)
        && inst.path.size() == 2 && inst.path[0].kind == LVPathStepKind::LocalVar
        && inst.path[1].kind == LVPathStepKind::ListIndex;
}

//! Shared LValuePathUnary slice-terminal-step executors, called from both
//! the IR interpreter (QoreIRInterpreter.cpp) and the JIT runtime helper
//! (qore_rt_lv_path_unary in JITRuntime.cpp).  Precondition: `lvh` is
//! already navigated to the parent container at path[..size-1].
//! Returns the aggregated removed-content value (hash for HashKeySlice,
//! list/string/binary for ListIndexSlice/ListRangeSlice) on Remove, or NOTHING on Delete.
class LValueHelper;  // forward
DLLLOCAL QoreValue executeLVHashKeySliceRemove(LValueHelper& lvh, qore_type_t ct,
        const LVPathStep& last_step, LVUnaryOp unary_op,
        ExceptionSink* xsink);
//! (\a slice_ranges: QoreIRLValuePathInstruction::slice_ranges, for a ListIndexSlice step)
DLLLOCAL QoreValue executeLVListIndexSliceRemove(LValueHelper& lvh, qore_type_t ct,
        const LVPathStep& last_step, const std::vector<bool>& slice_ranges, LVUnaryOp unary_op,
        ExceptionSink* xsink);
DLLLOCAL QoreValue executeLVListRangeSliceRemove(LValueHelper& lvh, qore_type_t ct,
        const LVPathStep& last_step, LVUnaryOp unary_op,
        ExceptionSink* xsink);

//! List index access instruction - loads list[index] directly (no AST delegation)
class QoreIRListIndexAccessInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ListIndexAccess)

    explicit QoreIRListIndexAccessInstruction()
            : QoreIRInstruction(QoreIROpcode::ListIndexAccess, inst_class_id) {
    }
    // operands[0] = list container
    // operands[1] = index expression
};

//! List index store instruction - write value to list[index] with COW support
class QoreIRListIndexStoreInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ListIndexStore)

    explicit QoreIRListIndexStoreInstruction(const VarRefNode* n_container)
            : QoreIRInstruction(QoreIROpcode::ListIndexStore, inst_class_id),
              container(n_container) {
    }

    const VarRefNode* container;  //!< Container variable (for COW: get LocalVar* from ref.id)
    uint32_t container_slot_id = UINT32_MAX; // Pre-computed slot index for container variable
    //! Pre-resolved container LocalVar* for the COW branch.  Mirrors
    //! HashKeyStore: the COW path prefers `container_lv` over `container->ref.id`
    //! when set; fresh IR lowering from AST leaves container_lv null and the COW
    //! path uses container->ref.id, but the `container` VarRefNode is not
    //! serialized, so AOT-deserialized instructions have container==nullptr and
    //! MUST use container_lv (resolved from container_slot_id at deser time).
    class LocalVar* container_lv = nullptr;
    // operands[0] = list value (from LoadLocal on container)
    // operands[1] = new element value to store
    // operands[2] = index expression
};

//! Fused add-assign for two typed int locals: target += source
/** Replaces LoadLocal(target) + LoadLocal(source) + AddAssignInt + StoreLocal(target); the target's type stores the
    integer as it is (int or softint, never an enum, which takes the lvalue path).  The instruction has the handler of
    an enclosing try block as its exception target when it can raise an exception: when the source can hold a
    reference, whose read raises one if the referenced lvalue is gone, or when the target's type is not int or softint
    (with or without "*"), as the change, made by a runtime helper for a variable on the runtime stack, raises one if
    the type refuses the result (qore_ir_fused_int_change_may_raise() in QoreIRLowering.cpp)
*/
class QoreIRAddAssignLocalIntInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(AddAssignLocalInt)

    QoreIRAddAssignLocalIntInstruction(LocalVar* n_target, LocalVar* n_source)
            : QoreIRInstruction(QoreIROpcode::AddAssignLocalInt, inst_class_id),
              target(n_target), source(n_source) {
    }

    LocalVar* target;
    LocalVar* source;
    uint32_t target_slot_id = UINT32_MAX;  //!< Pre-computed slot index for target
    uint32_t source_slot_id = UINT32_MAX;  //!< Pre-computed slot index for source
    bool target_ir_only = false;  //!< True if target is IR-only (skip write-through)
    //! the debugger's step event of the statement of the instruction, which runs before it; see
    //! qore_ir_fold_debug_statements()
    std::unique_ptr<QoreIRDebugStatementInstruction> folded_debug_step;
};

//! Fused increment for typed int local: local += delta (constant int)
/** Replaces LoadLocal + ConstInt(delta) + AddAssignInt + StoreLocal; the local's type stores the integer as it is
    (int or softint, never an enum, which takes the lvalue path).  The instruction has the handler of an enclosing
    try block as its exception target when the local's type is not int or softint (with or without "*"): the change,
    made by a runtime helper for a variable on the runtime stack or a closure-bound variable, raises an exception if
    the type refuses the result (qore_ir_fused_int_change_may_raise() in QoreIRLowering.cpp)
*/
class QoreIRIncrementLocalIntInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(IncrementLocalInt)

    QoreIRIncrementLocalIntInstruction(LocalVar* n_local, int64_t n_delta)
            : QoreIRInstruction(QoreIROpcode::IncrementLocalInt, inst_class_id),
              local(n_local), delta(n_delta) {
    }

    LocalVar* local;
    int64_t delta;
    uint32_t slot_id = UINT32_MAX;  //!< Pre-computed slot index for local
    bool ir_only = false;  //!< True if local is IR-only (skip write-through)
    //! the debugger's step event of the statement of the instruction, which runs before it; see
    //! qore_ir_fold_debug_statements()
    std::unique_ptr<QoreIRDebugStatementInstruction> folded_debug_step;
};

//! Returns the debugger's step event that runs before \a inst, as the QoreIROpcode::DebugStatement instruction that
//! preceded it, or nullptr if none; see qore_ir_fold_debug_statements()
inline QoreIRDebugStatementInstruction* qore_ir_folded_debug_step(const QoreIRInstruction* inst) {
    switch (inst->opcode) {
        case QoreIROpcode::AddAssignLocalInt:
            return static_cast<const QoreIRAddAssignLocalIntInstruction*>(inst)->folded_debug_step.get();
        case QoreIROpcode::IncrementLocalInt:
            return static_cast<const QoreIRIncrementLocalIntInstruction*>(inst)->folded_debug_step.get();
        default:
            return nullptr;
    }
}

//! Fused compare-and-branch for two typed int locals: if (lhs < rhs) goto true else goto false
//! Replaces LoadLocal(lhs) + LoadLocal(rhs) + LtInt + BranchIf
class QoreIRBranchIfLtLocalIntInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(BranchIfLtLocalInt)

    QoreIRBranchIfLtLocalIntInstruction(LocalVar* n_lhs, LocalVar* n_rhs,
            QoreIRBasicBlock* n_true_target, QoreIRBasicBlock* n_false_target)
            : QoreIRInstruction(QoreIROpcode::BranchIfLtLocalInt, inst_class_id),
              lhs(n_lhs), rhs(n_rhs),
              true_target(n_true_target), false_target(n_false_target) {
    }

    LocalVar* lhs;
    LocalVar* rhs;
    uint32_t lhs_slot_id = UINT32_MAX;   //!< Pre-computed slot index for lhs
    uint32_t rhs_slot_id = UINT32_MAX;   //!< Pre-computed slot index for rhs
    QoreIRBasicBlock* true_target;
    QoreIRBasicBlock* false_target;
};

//! Map hash key instruction - fully specialized map over hash key access
class QoreIRMapHashKeyInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(MapHashKey)

    QoreIRMapHashKeyInstruction(QoreIROpcode op, const char* n_key1, const char* n_key2 = nullptr)
            : QoreIRInstruction(op, inst_class_id), key1(n_key1), key2(n_key2 ? n_key2 : "") {
    }

    std::string key1;  //!< primary key name
    std::string key2;  //!< secondary key (HashMapTwoKeys only)
};

//! The constant container that a MakeList or MakeHash rebuilds from its entries (qore#5977)
/** QoreIRLowering::lowerConstant() rebuilds a small constant container from one operand per entry, so that the
    fixed-aggregate scalar replacement can remove it; it records the constant here when the container could be loaded
    by reference instead (QoreIRLowering::constantContainerLoadsByReference()).  An instruction that the scalar
    replacement leaves in place is then turned into a LoadConstant of the value when all its uses only read it
    (qore_ir_optimize()).  The holder owns a reference to the value; a fully concrete constant holds no object, so
    releasing it runs no code.
*/
class QoreIRRebuiltConstant {
public:
    DLLLOCAL QoreIRRebuiltConstant() = default;
    QoreIRRebuiltConstant(const QoreIRRebuiltConstant&) = delete;
    QoreIRRebuiltConstant& operator=(const QoreIRRebuiltConstant&) = delete;

    DLLLOCAL ~QoreIRRebuiltConstant() {
        clear();
    }

    //! Records \a value, which must be a concrete list or hash
    DLLLOCAL void set(const QoreValue& value) {
        clear();
        value_ = value.refSelf();
    }

    DLLLOCAL void clear() {
        if (value_.hasNode()) {
            ExceptionSink xsink;
            value_.discard(&xsink);
            value_ = QoreValue();
        }
    }

    DLLLOCAL bool isSet() const {
        return value_.hasNode();
    }

    DLLLOCAL const QoreValue& get() const {
        return value_;
    }

private:
    QoreValue value_;
};

//! Make list instruction with optional parse-time type info
class QoreIRMakeListInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(MakeList)

    explicit QoreIRMakeListInstruction() : QoreIRInstruction(QoreIROpcode::MakeList, inst_class_id) {
    }

    const QoreTypeInfo* typeInfo = nullptr;  //!< parse-time type info (may be nullptr for auto)
    QoreIRRebuiltConstant rebuilt_constant;  //!< the constant this instruction rebuilds, if any
};

//! Make hash instruction with optional parse-time type info.
//! Operands normally alternate key/value pairs. An odd final operand is a
//! native integer capacity hint used only for initially empty map results.
class QoreIRMakeHashInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(MakeHash)

    explicit QoreIRMakeHashInstruction() : QoreIRInstruction(QoreIROpcode::MakeHash, inst_class_id) {
    }

    const QoreTypeInfo* typeInfo = nullptr;  //!< parse-time type info (may be nullptr for auto)
    QoreIRRebuiltConstant rebuilt_constant;  //!< the constant this instruction rebuilds, if any
};

//! Make hash with constant string keys - operands are values only, keys are pre-stored
class QoreIRMakeHashConstKeysInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(MakeHashConstKeys)

    QoreIRMakeHashConstKeysInstruction(std::vector<std::string>&& n_keys)
            : QoreIRInstruction(QoreIROpcode::MakeHashConstKeys, inst_class_id), keys(std::move(n_keys)) {
        if (keys.size() > 100) {
            unique_keys = false;
            return;
        }
        std::unordered_set<std::string_view> seen;
        seen.reserve(keys.size());
        for (const std::string& key : keys) {
            if (!seen.insert(key).second) {
                unique_keys = false;
                break;
            }
        }
    }

    std::vector<std::string> keys;  //!< constant key names (one per value operand)
    bool unique_keys = true;  //!< true when every key can be inserted without a lookup
    const QoreTypeInfo* typeInfo = nullptr;  //!< parse-time type info (may be nullptr for auto)
};

//! Self member access instruction - loads self.member_name
class QoreIRSelfMemberInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(SelfMember)

    explicit QoreIRSelfMemberInstruction(const char* n_member_name)
            : QoreIRInstruction(QoreIROpcode::LoadSelfMember, inst_class_id), member_name(n_member_name) {
    }

    std::string member_name;
};

//! Static class variable access instruction - loads a static class variable
class QoreIRStaticVarInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(StaticVar)

    QoreIRStaticVarInstruction(QoreVarInfo* n_vi, const char* n_var_name, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::LoadStaticVar, inst_class_id), vi(n_vi), var_name(n_var_name),
              expr(n_expr) {
        expr.ref();
    }

    ~QoreIRStaticVarInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    QoreVarInfo* vi;
    std::string var_name;
    QoreValue expr;     //!< Original StaticClassVarRefNode AST expression (for AOT)
};

//! Object instantiation instruction - calls constructor directly
class QoreIRNewObjectInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewObject)

    QoreIRNewObjectInstruction(const QoreClass* n_qc, const AbstractQoreFunctionVariant* n_variant,
            const QoreValue& n_expr = QoreValue(), const QoreTypeInfo* n_object_type_info = nullptr,
            const char* n_class_path = nullptr, const char* n_variant_sig = nullptr)
            : QoreIRInstruction(QoreIROpcode::NewObject, inst_class_id), qc(n_qc), variant(n_variant),
              expr(n_expr), object_type_info(n_object_type_info),
              class_path(n_class_path ? n_class_path : ""), variant_sig(n_variant_sig ? n_variant_sig : "") {
        expr.ref();
    }

    ~QoreIRNewObjectInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const QoreClass* qc;
    const AbstractQoreFunctionVariant* variant;
    const QoreTypeInfo* object_type_info;
    // Runtime fallback metadata for AOT-deserialized IR.  Class resolution can
    // be delayed until aggregate metadata is available, so unresolved
    // deserialization must not discard the serialized constructor target.
    std::string class_path;
    std::string variant_sig;
    //! True if the class is a build-group class deferred at parse time
    /** Such a class is resolved by \c class_path every time the instruction runs, and the construction was never
        checked against the Program's sandboxing restrictions when parsed, so it is checked then instead; \c qc and
        \c variant are never set for it.
    */
    bool dynamic_class = false;
    // Compile-time-only metadata: the original AST node (NewObjectCallNode,
    // ScopedObjectCallNode, or VarRefNewObjectNode).  Used ONLY by the AOT
    // compiler to serialize class_path/variant_sig as slot metadata so the
    // runtime can re-resolve qc/variant.  Runtime execution uses qc/variant
    // fields and `operands` (inherited), NEVER `expr`.
    QoreValue expr;
    // Constructor arguments come from the inherited `operands` field (IR values
    // computed by separate IR instructions). No AST fallback.
};

//! Runtime constant load instruction - loads ConstantEntry::saved_val
class QoreIRLoadConstantInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(LoadConstant)

    QoreIRLoadConstantInstruction(const RuntimeConstantRefNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::LoadConstant, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRLoadConstantInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const RuntimeConstantRefNode* node;  //!< The constant ref node (for JIT access to ConstantEntry)
    QoreValue expr;                      //!< Original AST expression (for AOT)
};

//! Closure creation instruction - creates QoreClosureNode or QoreObjectClosureNode
class QoreIRCreateClosureInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(CreateClosure)

    QoreIRCreateClosureInstruction(const QoreClosureParseNode* n_closure_node,
            const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::CreateClosure, inst_class_id), closure_node(n_closure_node),
              expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCreateClosureInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const QoreClosureParseNode* closure_node;
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Call reference creation instruction - creates function/static method call references
class QoreIRCreateCallRefInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(CreateCallRef)

    QoreIRCreateCallRefInstruction(const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::CreateCallRef, inst_class_id), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCreateCallRefInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    QoreValue expr;  //!< Original AST expression (for AOT and JIT eval)
};

//! Method reference creation instruction - creates object method call references
class QoreIRCreateMethodRefInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(CreateMethodRef)

    QoreIRCreateMethodRefInstruction(const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::CreateMethodRef, inst_class_id), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCreateMethodRefInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    QoreValue expr;  //!< Original AST expression (for AOT and JIT eval)
};

//! Parse reference creation instruction - creates \var lvalue references
class QoreIRCreateParseRefInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(CreateParseRef)

    QoreIRCreateParseRefInstruction(const ParseReferenceNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::CreateParseRef, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCreateParseRefInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const ParseReferenceNode* node;
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Hashdecl construction instruction
class QoreIRNewHashDeclInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewHashDecl)

    QoreIRNewHashDeclInstruction(const NewHashDeclNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::NewHashDecl, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRNewHashDeclInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const NewHashDeclNode* node;  //!< AST node (for eval)
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Complex hash construction instruction
class QoreIRNewComplexHashInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewComplexHash)

    QoreIRNewComplexHashInstruction(const NewComplexHashNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::NewComplexHash, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRNewComplexHashInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const NewComplexHashNode* node;  //!< AST node (for eval)
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Complex list construction instruction
class QoreIRNewComplexListInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewComplexList)

    QoreIRNewComplexListInstruction(const NewComplexListNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::NewComplexList, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRNewComplexListInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const NewComplexListNode* node;  //!< AST node (for eval)
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Complex buffer construction instruction
class QoreIRNewComplexBufferInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewComplexBuffer)

    QoreIRNewComplexBufferInstruction(const NewComplexBufferNode* n_node, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::NewComplexBuffer, inst_class_id), node(n_node), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRNewComplexBufferInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const NewComplexBufferNode* node;  //!< AST node (for eval)
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! VarRefNewObjectNode construction instruction - constructs value for typed variable declarations
class QoreIRVrnConstructInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(VrnConstruct)

    QoreIRVrnConstructInstruction(const VarRefNewObjectNode* n_vrn, const QoreValue& n_expr)
            : QoreIRInstruction(QoreIROpcode::VrnConstruct, inst_class_id), vrn(n_vrn), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRVrnConstructInstruction() {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const VarRefNewObjectNode* vrn;  //!< The VarRefNewObjectNode (for construction)
    QoreValue expr;  //!< Original AST expression (for AOT)
};

//! Hashdecl construction from a pre-lowered hash operand
//! Unlike QoreIRVrnConstructInstruction which stores the full AST, this instruction
//! takes the hash value as an operand (operands[0]), allowing each sub-expression
//! (including local variable references) to be properly lowered as individual IR
//! instructions. This enables correct AOT serialization.
class QoreIRNewHashDeclFromHashInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(NewHashDeclFromHash)

    QoreIRNewHashDeclFromHashInstruction(const TypedHashDecl* n_hd, bool n_runtime_check)
            : QoreIRInstruction(QoreIROpcode::NewHashDeclFromHash, inst_class_id), hd(n_hd),
              runtime_check(n_runtime_check) {
    }

    QoreIRNewHashDeclFromHashInstruction(const char* n_hd_path, const TypedHashDecl* n_hd,
            bool n_runtime_check)
            : QoreIRInstruction(QoreIROpcode::NewHashDeclFromHash, inst_class_id), hd(n_hd),
              hd_path(n_hd_path ? n_hd_path : ""),
              runtime_check(n_runtime_check) {
    }

    const TypedHashDecl* hd;    //!< Target hashdecl type
    std::string hd_path;        //!< Target hashdecl path for source-stripped AOT/runtime resolution
    bool runtime_check;         //!< Whether to validate keys at runtime
};

class QoreIRLValueInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(LValue)

    QoreIRLValueInstruction(QoreIROpcode op, const QoreValue& n_lvalue,
            AssignmentMode n_mode = AssignmentMode::Normal)
            : QoreIRInstruction(op, inst_class_id), lvalue(n_lvalue), mode(n_mode) {
        lvalue.ref();
    }

    ~QoreIRLValueInstruction() override {
        lvalue.discard(nullptr);
    }

    //! Sentinel value indicating the lvalue target is a known non-local variable
    //! (member via SelfVarrefNode, static class var, global). No local cache
    //! invalidation is needed for these targets.
    static constexpr uint32_t LVALUE_NON_LOCAL = UINT32_MAX - 1;

    //! Returns true if the lvalue target is a known local variable with a valid slot_id.
    bool hasLocalTarget() const { return lvalue_slot_id < LVALUE_NON_LOCAL; }

    QoreValue lvalue;
    AssignmentMode mode = AssignmentMode::Normal;  //!< the representation the store uses
    //! Pre-computed slot_id for the lvalue target variable.
    //! Valid slot_id (< LVALUE_NON_LOCAL): target is a local variable at this slot index.
    //! LVALUE_NON_LOCAL: target is a known non-local (member, static, global) — skip local cache invalidation.
    //! UINT32_MAX: unresolved target — full local cache wipe for safety.
    uint32_t lvalue_slot_id = UINT32_MAX;
};

class QoreIRExprInstruction : public QoreIRInstruction {
public:
    static constexpr QoreIRInstClass inst_class_id = QoreIRInstClass::Expr;
    static constexpr bool isInstClass(QoreIRInstClass c) {
        return c == QoreIRInstClass::Expr || c == QoreIRInstClass::Background;
    }

    QoreIRExprInstruction(QoreIROpcode op, const QoreValue& n_expr, QoreIRInstClass cls = inst_class_id)
            : QoreIRInstruction(op, cls), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRExprInstruction() override {
        expr.discard(nullptr);
    }

    QoreValue expr;
    //! CheckCallTarget only (transient: set by the lowering): the class of the method resolved at parse time and the
    //! method's class; an object of either is called with that method, and needs no other check than that it has not
    //! been deleted (AbstractMethodCallNode::exec()); null if the call has no such method (issue #5824)
    const QoreClass* check_class = nullptr;
    const QoreClass* check_method_class = nullptr;
    //! CheckCallTarget only (transient: set by the lowering): the call is made with its method on an object of any
    //! class, which needs no other check than that it has not been deleted (a qualified self call, which is not
    //! virtual: SelfFunctionCallNode::evalImpl())
    bool check_any_class = false;
    //! CheckCallTarget only (transient: set by the lowering): the check made after the arguments of a call that can
    //! have side effects, which can delete the object: the AST interpreter raises its error when the method's code is
    //! entered (CodeContextHelper: qore_object_private::startCall() or checkCurrentObjectCall()), naming the method's
    //! class (issue #5824)
    bool check_after_args = false;
    //! CheckCallTarget only (transient: set by the builder): the cache of the call site
    //! (AbstractMethodCallNode::check_cache), which the IR interpreter tests inline (issue #5824)
    const QoreCallTargetCheckCache* check_cache = nullptr;
    bool has_ref_args = false;  //!< True if any operand is a reference type (may be modified by callee)
    //! ListIndexDynamic only: selector kinds for native list/string/binary slices
    //! with range entries. 0 = single index (one operand), 1 = range (start+stop operands).
    std::vector<uint8_t> list_selector_kinds;
};

enum class QoreIRBackgroundKind : uint8_t {
    DotEval = 1,  //!< background obj.method(args), receiver in operand 0
    StaticMethod = 2,  //!< background Class::method(args), args in operands
    //! the whole expression is evaluated by a helper function in the new thread; see QoreIRBackgroundInstruction
    Helper = 3,
};

//! Deletes a local variable that an IR instruction owns
/** Defined where LocalVar is complete, so that QoreIR.h does not need its definition.
*/
struct QoreIROwnedLocalVarDeleter {
    void operator()(LocalVar* lv) const;
};

//! Creates a compiler-owned local without requiring the definition of LocalVar at the call site
std::unique_ptr<LocalVar, QoreIROwnedLocalVarDeleter> qore_ir_make_local(const char* name, const QoreTypeInfo* ti);

//! Native background-call instruction metadata.
/** With QoreIRBackgroundKind::Helper, the expression given to \c background is evaluated in the new thread by
    \a helper_ir, a compiler-private IR function lowered from the expression.  The values that the expression takes
    when the thread starts - the local variables, implicit arguments, member reads, find expressions, closures and
    references it uses - are the instruction's operands, evaluated by the starting code; operand \a i is the value of
    \a helper_params[i], a local variable of the helper that the new thread instantiates before calling it, as a
    call instantiates its parameters.  \c self is its own parameter; any other value, each occurrence of a variable
    included, is held by one of \a owned_params, in the order in which the values are evaluated (issue #9669).
*/
class QoreIRBackgroundInstruction : public QoreIRExprInstruction {
public:
    QORE_IR_INST_CLASS(Background)

    QoreIRBackgroundInstruction(QoreIRBackgroundKind n_kind, std::string n_name,
            const QoreValue& n_expr = QoreValue())
            : QoreIRExprInstruction(QoreIROpcode::BackgroundInt, n_expr, inst_class_id),
              kind(n_kind),
              name(std::move(n_name)) {
    }

    DLLLOCAL ~QoreIRBackgroundInstruction() override;

    QoreIRBackgroundKind kind;
    std::string name;

    //! Helper only: the expression that \a helper_ir was lowered from
    /** A copy in which the values taken when the thread starts are references to \a owned_params (issue #9669)
    */
    QoreValue helper_expr;
    //! Helper only: the function that evaluates the expression in the new thread
    std::unique_ptr<QoreIRFunction> helper_ir;
    //! Helper only: the local variables of the helper that the new thread instantiates with the operands
    std::vector<LocalVar*> helper_params;
    //! Helper only: the parameters that hold the values other than \c self
    std::vector<std::unique_ptr<LocalVar, QoreIROwnedLocalVarDeleter>> owned_params;
    //! Helper only: how the new thread uses the object of the starting code, for calls of its methods
    /** The object is held for the thread's duration, as with a background call of a method of the object; it is
        checked when the thread starts only when the expression is such a call (qore#5973).
    */
    QoreBackgroundHelperSelf helper_uses_self = static_cast<QoreBackgroundHelperSelf>(0);
    //! Helper only: the index in \a helper_params of the callee of the expression, set by the lowering (qore#7087)
    /** The parameter that holds the closure or call reference that the expression calls, or the object whose method
        it calls; -2 (QBH_CHECK_IN_THREAD) for any other expression, whose callee the new thread computes (a call of a
        function, a static method or a method of the object of the starting code, which may dispatch to an override, or
        a callable that an operator, an index, a call or a global variable gives): the code that it calls is checked
        when it is called; -1 (QBH_CALLEE_UNKNOWN), the default, for an instruction that does not record it:
        every closure, call reference and object of the operands is checked when the thread starts
    */
    int helper_callee = -1;
};

//! @name Inline call-state cache publication
/** Several direct-call instructions memoize resolved call state (the callee IR, its
    UserVariantBase, its return type and, for object-method calls, the receiver class,
    class context and method) directly into the instruction, which every thread executing
    the enclosing function shares.  Those payload fields are ordinary non-atomic members,
    so they are governed by a single publication protocol:

    - A thread may write the payload only while it holds the claim, which it takes by
      winning a CAS from QORE_IR_INLINE_UNCHECKED to QORE_IR_INLINE_CLAIMED.  That makes
      the payload single-writer.
    - A thread may read the payload only after an acquire load of the state returns a
      value > 0, or a suspended state (QORE_IR_INLINE_SUSPENDED_DIRECT_PARAMS,
      QORE_IR_INLINE_SUSPENDED_BOXED_PARAMS), which only an eligible state becomes and which
      only becomes eligible again or ineligible, so that the payload is never written again.
      That load is the only edge ordering the writer's stores against the reader; a plain read
      at any other state is a data race and can observe a half-published cache.
    - While a debugger is attached to the callee's Program, an eligible state is suspended
      (qore_ir_suspend_inline_states()), and the call is made by the generic call path, which
      runs the callee with the debugger; the next call after the debugger is removed resumes
      it (qore_ir_resume_inline_state()).  A thread that loaded the eligible state before the
      suspension still makes that one call inline.
    - A claim holder writes the payload only immediately before publishing its verdict, so
      a holder that bails out early leaves the payload untouched and can safely return the
      state to QORE_IR_INLINE_UNCHECKED for a later attempt.

    Threads that fail to take the claim fall back to the generic call path for that pass;
    the cache is a pure optimization, so losing a race only costs one non-inlined call.
*/
//@{
//! No call state has been resolved yet; the payload is not readable.
constexpr int8_t QORE_IR_INLINE_UNCHECKED = 0;
//! This call site can never be inlined; the payload is not readable.
constexpr int8_t QORE_IR_INLINE_INELIGIBLE = -1;
//! A thread is filling the payload; no other thread may read or write it.
constexpr int8_t QORE_IR_INLINE_CLAIMED = -2;
//! Eligible for inlining with direct (unboxed) parameter passing.
constexpr int8_t QORE_IR_INLINE_DIRECT_PARAMS = 1;
//! Eligible for inlining with parameters instantiated on the local variable stack.
constexpr int8_t QORE_IR_INLINE_BOXED_PARAMS = 2;
//! QORE_IR_INLINE_DIRECT_PARAMS suspended while a debugger is attached to the callee's Program; the payload is readable
constexpr int8_t QORE_IR_INLINE_SUSPENDED_DIRECT_PARAMS = -3;
//! QORE_IR_INLINE_BOXED_PARAMS suspended while a debugger is attached to the callee's Program; the payload is readable
constexpr int8_t QORE_IR_INLINE_SUSPENDED_BOXED_PARAMS = -4;

//! Publishes an eligible inline call state, unless a debugger is attached to the callee's Program
/** Called by the holder of the state's claim after it wrote the payload.  A call site whose callee can be debugged is
    recorded, so that qore_ir_suspend_inline_states() can suspend it when a debugger attaches; \a recorded is then
    set, and the instruction's destructor removes it with qore_ir_forget_inline_state().

    @return the state published, or QORE_IR_INLINE_UNCHECKED if none was (the claim is then released by its holder)
*/
DLLLOCAL int8_t qore_ir_publish_inline_state(std::atomic<int8_t>& state, std::atomic<bool>& recorded,
        int8_t eligible, const QoreIRFunction* callee);

//! Removes a call site recorded by qore_ir_publish_inline_state(); called when the instruction is destroyed
DLLLOCAL void qore_ir_forget_inline_state(std::atomic<int8_t>& state);

//! Resumes a suspended inline call state if no debugger is attached to the callee's Program any more
/** @return QORE_IR_INLINE_UNCHECKED: the call is made by the generic call path this time
*/
DLLLOCAL int8_t qore_ir_resume_inline_state(std::atomic<int8_t>& state, const QoreIRFunction* callee);

//! Suspends the eligible inline call states of the call sites whose callees belong to the Program given
/** Called when a debugger attaches to it: the inlined call of a callee gives it no frame and skips the debugger's
    requests, so the calls of the frames that already run in the IR interpreter are made by the call path, which
    starts them on the AST interpreter (issue #6473)

    @param dpgm_addr the address of the Program's attached debug program (QoreIRFunction::source_dpgm_addr)
*/
DLLLOCAL void qore_ir_suspend_inline_states(const void* dpgm_addr);

//! Scoped claim on an instruction's inline call-state cache payload.
/** Construct one before writing any payload field.  If held() is false another thread owns
    the cache (or has already resolved it) and this thread must not touch the payload.

    If the holder never publishes a verdict — including when it returns early or the stack
    unwinds — the destructor returns the state to QORE_IR_INLINE_UNCHECKED so the call site
    can be resolved on a later call.  The release is itself a CAS from
    QORE_IR_INLINE_CLAIMED, so it can never undo a verdict the holder did publish.
*/
class QoreIRInlineStateClaim {
public:
    //! Attempts to claim @p state
    /** @param state the instruction's inline call-state flag
        @param already_held true when an enclosing scope already holds the claim, in which
        case this object neither takes nor releases it
    */
    DLLLOCAL QoreIRInlineStateClaim(std::atomic<int8_t>& state, bool already_held = false)
            : state(state), owned(false), held_flag(already_held) {
        if (already_held) {
            return;
        }
        int8_t expected = QORE_IR_INLINE_UNCHECKED;
        owned = state.compare_exchange_strong(expected, QORE_IR_INLINE_CLAIMED,
            std::memory_order_acq_rel, std::memory_order_acquire);
        held_flag = owned;
    }

    DLLLOCAL ~QoreIRInlineStateClaim() {
        release();
    }

    //! Releases the claim before the end of the scope, if this object took it
    /** For a call that the resolution makes itself, which can run any code, such as the call site again
        (qore#8395); the caller may not write the payload afterwards
    */
    DLLLOCAL void release() {
        if (owned) {
            owned = false;
            held_flag = false;
            int8_t expected = QORE_IR_INLINE_CLAIMED;
            state.compare_exchange_strong(expected, QORE_IR_INLINE_UNCHECKED,
                std::memory_order_release, std::memory_order_relaxed);
        }
    }

    QoreIRInlineStateClaim(const QoreIRInlineStateClaim&) = delete;
    QoreIRInlineStateClaim& operator=(const QoreIRInlineStateClaim&) = delete;

    //! Returns true if the caller may write the payload fields
    DLLLOCAL bool held() const {
        return held_flag;
    }

private:
    std::atomic<int8_t>& state;
    bool owned;      //!< true if this object took the claim and must release it
    bool held_flag;  //!< true if the caller may write the payload
};
//@}

//! Common metadata for exact calls whose string result is consumed in AOT lowering.
class QoreIRStringConsumerCallInstruction : public QoreIRInstruction {
public:
    static constexpr QoreIRInstClass inst_class_id = QoreIRInstClass::StringConsumerCall;
    static constexpr bool isInstClass(QoreIRInstClass c) {
        return c == QoreIRInstClass::StringConsumerCall || c == QoreIRInstClass::CallDirect
            || c == QoreIRInstClass::CallMethodDirect || c == QoreIRInstClass::CallStaticDirect;
    }

    enum class AOTStringConsumerKind : uint8_t {
        None,
        Size,
        Length,
        StartsWith,
        EndsWith,
        Contains,
        Find,
        RFind,
        Substr,
    };

    explicit QoreIRStringConsumerCallInstruction(QoreIROpcode opcode, QoreIRInstClass cls = inst_class_id)
            : QoreIRInstruction(opcode, cls) {
    }

    AOTStringConsumerKind aot_string_consumer = AOTStringConsumerKind::None;
    //! Producer operand reused as the pattern by a fused search consumer.
    int16_t aot_string_consumer_pattern_operand = -1;
    //! Producer operands reused as dynamic offset/start and optional length.
    int16_t aot_string_consumer_arg0_operand = -1;
    int16_t aot_string_consumer_arg1_operand = -1;
    //! Constant offset/start and optional length when no operand is recorded.
    int64_t aot_string_consumer_arg0 = 0;
    int64_t aot_string_consumer_arg1 = 0;
    bool aot_string_consumer_has_arg1 = false;
    uint8_t aot_string_consumer_extra_operands = 0;
    //! Apply lwr()/upr() before the fused search consumer.
    bool aot_string_consumer_case_transform = false;
    bool aot_string_consumer_case_transform_upper = false;
    //! Leading operands borrowed by a cloned AOT consumer call.
    size_t aot_borrow_call_operand_count = 0;
};

//! Direct function call instruction - bypasses AST round-trip for resolved function calls
//! Stores function/variant/program pointers resolved at parse time
class QoreIRCallDirectInstruction : public QoreIRStringConsumerCallInstruction {
public:
    QORE_IR_INST_CLASS(CallDirect)

    using AOTStringConsumerKind =
        QoreIRStringConsumerCallInstruction::AOTStringConsumerKind;

    enum class AOTCollectionConsumerKind : uint8_t {
        None,
        EqInt,
        NeInt,
    };

    enum class AOTAggregateProjectionKind : uint8_t {
        None,
        Size,
        NativeInt,
        NativeFloat,
        BoxedInt,
        BoxedFloat,
        BoxedBool,
        NativeIntConstant,
        NativeFloatConstant,
        BoxedValue,
        BoxedIntConstant,
        BoxedFloatConstant,
        BoxedBoolConstant,
        BoxedNothingConstant,
        NativeIntAddConstant,
        NativeFloatAddConstant,
        BoxedIntAddConstant,
        BoxedFloatAddConstant,
        NativeIntSelect,
        NativeFloatSelect,
        BoxedIntSelect,
        BoxedFloatSelect,
        BoxedBoolSelect,
        NativeIntBinary,
        BoxedIntBinary,
        NativeIntMulConstant,
        BoxedIntMulConstant,
        BoxedBoolIntCompare,
        BoxedValueMaybeNothing,
        NativeIntConstantSelect,
        BoxedIntConstantSelect,
        BoxedBoolConstantSelect,
        NativeIntExpressionSelect,
        NativeFloatExpressionSelect,
        BoxedExpressionSelect,
    };

    struct AOTAggregateProjectionDescriptor {
        AOTAggregateProjectionKind kind = AOTAggregateProjectionKind::None;
        int16_t operand = -1;
        int64_t int_constant = 0;
        double float_constant = 0.0;
    };

    enum class NativeLeafKind : uint8_t {
        IntBinary,
        FloatBinary,
        DynamicBinary,
        StringSize,
        StringLength,
        IntProgram,
        ClosureIntIncrement,
        ClosureIntBinary,
        ClosureFloatBinary,
        ClosureStringSize,
        ClosureStringLength,
    };

    QoreIRCallDirectInstruction(const QoreFunction* n_func, const AbstractQoreFunctionVariant* n_variant,
            QoreProgram* n_pgm, const QoreValue& n_expr)
            : QoreIRStringConsumerCallInstruction(QoreIROpcode::CallDirect, inst_class_id),
              func(n_func), variant(n_variant), pgm(n_pgm), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCallDirectInstruction() override {
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    //! Returns the variant that the interpreter's direct call paths make the call with: \a variant, else
    //! \a runtime_variant, which they are given only for a call whose arguments it takes (qore#9525)
    DLLLOCAL const AbstractQoreFunctionVariant* callVariant() const {
        return variant ? variant : runtime_variant;
    }

    const QoreFunction* func = nullptr;     //!< The resolved function pointer
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant (may be null)
    //! The only variant of a user function that parsing left the call without a variant for, as the type of an
    //! argument was not known (the implicit argument of map over an untyped list or an iterator, an \c auto local), or
    //! nullptr (qore#9525)
    /** The IR interpreter makes the call with it, as a call with \a variant, when each argument is a value of the
        exact type of its parameter (runtime_variant_arg_types), which the run-time match takes for the variant without
        a conversion; any other call is matched at run time, as before.  \a variant stays null, so the other tiers make
        the call as before.  Set by the lowering only; not serialized.
    */
    const AbstractQoreFunctionVariant* runtime_variant = nullptr;
    //! The type of each parameter of runtime_variant: a plain type (int, float, string, bool, number, date, binary)
    std::vector<qore_type_t> runtime_variant_arg_types;
    QoreProgram* pgm = nullptr;             //!< The program context
    QoreValue expr;                         //!< Original AST expression (for AOT)
    const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr;
    bool has_ref_args = false;              //!< True if any operand is a reference type (may be modified by callee)
    bool is_self_recursive = false;         //!< True if this calls the exact source variant
    //! Direct projection from a fresh fixed aggregate returned by this call.
    AOTAggregateProjectionKind aot_aggregate_projection =
        AOTAggregateProjectionKind::None;
    int16_t aot_aggregate_projection_operand = -1;
    int64_t aot_aggregate_projection_size = 0;
    int64_t aot_aggregate_projection_int = 0;
    double aot_aggregate_projection_float = 0.0;
    //! A final projection-only operand supplies a proven native-int list index.
    bool aot_aggregate_projection_guarded_index = false;
    //! The projection-only operand is an assigned boxed string hash key.
    bool aot_aggregate_projection_guarded_hash_key = false;
    bool aot_aggregate_projection_negative_offsets = false;
    //! Heterogeneous native-scalar elements selected by a guarded list index.
    std::vector<AOTAggregateProjectionDescriptor>
        aot_aggregate_projection_guarded_descriptors;
    //! Fixed hash keys corresponding to guarded projection descriptors.
    std::vector<std::string> aot_aggregate_projection_guarded_keys;
    //! Optional typed collection projection consumed directly as a native predicate.
    AOTCollectionConsumerKind aot_collection_consumer =
        AOTCollectionConsumerKind::None;
    int16_t aot_collection_consumer_operand = -1;
    int64_t aot_collection_consumer_constant = 0;
    bool aot_collection_consumer_has_constant = false;
    uint8_t aot_collection_consumer_extra_operands = 0;
    //!< operands[0..n-1] are the function arguments

    // Cached inline IR call state (computed on first execution, avoids repeated lookups)
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< 0=unchecked, 1=eligible, -1=ineligible
    mutable const QoreIRFunction* cached_callee_ir = nullptr;
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    //! True if the inlined callee's body runs in a context other than the caller's: the caller can run with an object
    //! or a class (it is not a plain function) and the callee's body can observe it (see
    //! qore_ir_body_is_context_free())
    mutable bool cached_switches_context = true;

    // Cached native leaf-call state. The release/acquire state publishes the
    // descriptor fields below: 0=unchecked, -2=analyzing, -1=ineligible, 1=eligible.
    mutable std::atomic<int8_t> native_leaf_state{0};
    mutable NativeLeafKind native_leaf_kind = NativeLeafKind::IntBinary;
    mutable QoreIROpcode native_leaf_opcode = QoreIROpcode::AddInt;
    mutable int8_t native_leaf_lhs_param = -1;
    mutable int8_t native_leaf_rhs_param = -1;
    mutable int64_t native_leaf_lhs_int = 0;
    mutable int64_t native_leaf_rhs_int = 0;
    mutable double native_leaf_lhs_float = 0.0;
    mutable double native_leaf_rhs_float = 0.0;
    mutable LocalVar* native_leaf_local = nullptr;
    mutable int64_t native_leaf_delta = 0;
};

//! The state that the IR interpreter derived for the calls of a function through a reference, kept with the function's
//! IR (QoreIRFunction::interpreter_ref_call_template, qore#9524)
/** A thread keeps the descriptors of its calls through references to a few functions (QoreIRFunctionRefInlineCache in
    QoreIRInterpreter.cpp), and fills one again when its calls go to more functions in turn: a descriptor filled again
    copies the state from here, rather than deriving it again from the IR (the analysis of the context that the body
    observes, qore_ir_body_is_context_free(), and that of its native leaf), which costs more than the call.  The state
    is that of a call with \a nargs arguments that can be inlined; it depends only on the function, its IR and the
    number of arguments, not on the call.  Immutable once published (QoreIRRefCallTemplateSlot::publish()).
*/
struct QoreIRRefCallTemplate {
    DLLLOCAL explicit QoreIRRefCallTemplate(int n_nargs)
            : nargs(n_nargs), call(nullptr, nullptr, nullptr, QoreValue()) {
    }

    //! the number of arguments of the calls that the state is for
    int nargs;
    //! the instruction with the state: its inline call state, the payload that it publishes, and the native leaf state
    //! with its payload
    QoreIRCallDirectInstruction call;
};

//! Holds the QoreIRRefCallTemplate of a function, which is published once and freed with the function
class QoreIRRefCallTemplateSlot {
public:
    DLLLOCAL QoreIRRefCallTemplateSlot() = default;

    DLLLOCAL ~QoreIRRefCallTemplateSlot() {
        delete tmpl.load(std::memory_order_acquire);
    }

    QoreIRRefCallTemplateSlot(const QoreIRRefCallTemplateSlot&) = delete;
    QoreIRRefCallTemplateSlot& operator=(const QoreIRRefCallTemplateSlot&) = delete;

    //! returns the template published, or nullptr if none is; the acquire load publishes its state to the caller
    DLLLOCAL const QoreIRRefCallTemplate* get() const {
        return tmpl.load(std::memory_order_acquire);
    }

    //! publishes \a t, unless a template is published already, in which case \a t is freed
    DLLLOCAL void publish(std::unique_ptr<QoreIRRefCallTemplate> t) const {
        QoreIRRefCallTemplate* expected = nullptr;
        if (tmpl.compare_exchange_strong(expected, t.get(), std::memory_order_acq_rel, std::memory_order_acquire)) {
            t.release();
        }
    }

private:
    mutable std::atomic<QoreIRRefCallTemplate*> tmpl{nullptr};
};

//! Direct method call instruction - bypasses virtual dispatch for final classes/methods
//! The method pointer is resolved at compile time and stored directly in the instruction
class QoreIRCallMethodDirectInstruction : public QoreIRStringConsumerCallInstruction {
public:
    QORE_IR_INST_CLASS(CallMethodDirect)

    using AOTStringConsumerKind =
        QoreIRStringConsumerCallInstruction::AOTStringConsumerKind;

    QoreIRCallMethodDirectInstruction(const QoreMethod* n_method, const QoreClass* n_qc,
            const AbstractQoreFunctionVariant* n_variant = nullptr, const QoreValue& n_expr = QoreValue())
            : QoreIRStringConsumerCallInstruction(QoreIROpcode::CallMethodDirect, inst_class_id),
              method(n_method),
              qc(n_qc),
              variant(n_variant),
              expr(n_expr) {
        if (expr) expr.ref();
    }

    ~QoreIRCallMethodDirectInstruction() override {
        // a debugger attaching later must not find the freed call site
        if (inline_ir_recorded.load(std::memory_order_acquire)) {
            qore_ir_forget_inline_state(inline_ir_state);
        }
        if (expr) {
            ExceptionSink xsink;
            expr.discard(&xsink);
        }
    }

    const QoreMethod* method = nullptr;     //!< The resolved method pointer
    const QoreClass* qc = nullptr;          //!< The class containing the method
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant (for fast call path)
    QoreValue expr;                         //!< Original AST expression (for AOT)
    bool has_ref_args = false;              //!< True if any operand is a reference type (may be modified by callee)

    // Phase 3: Aggressive inlining fields
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< a QORE_IR_INLINE_* state
    //! true if the call site is recorded for qore_ir_suspend_inline_states() (see qore_ir_publish_inline_state())
    mutable std::atomic<bool> inline_ir_recorded{false};
    mutable const QoreIRFunction* cached_callee_ir = nullptr; //!< Cached callee IR for inlining
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    //!< operands[0..n-1] are the method arguments (self is obtained from runtime)
};

//! Direct method call with exception handling - bypasses virtual dispatch for final classes
//! in try/catch blocks. Combines the devirtualization of CallMethodDirect with the exception
//! routing of Invoke, avoiding AST evaluation overhead.
class QoreIRInvokeMethodDirectInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(InvokeMethodDirect)

    QoreIRInvokeMethodDirectInstruction(const QoreMethod* n_method, const QoreClass* n_qc,
            const AbstractQoreFunctionVariant* n_variant,
            QoreIRBasicBlock* n_normal, QoreIRBasicBlock* n_exception, const QoreValue& n_expr = QoreValue())
            : QoreIRInstruction(QoreIROpcode::InvokeMethodDirect, inst_class_id),
              method(n_method), qc(n_qc), variant(n_variant),
              normal_target(n_normal),
              expr(n_expr) {
        exception_target = n_exception;
        if (expr) expr.ref();
    }

    ~QoreIRInvokeMethodDirectInstruction() override {
        // a debugger attaching later must not find the freed call site
        if (inline_ir_recorded.load(std::memory_order_acquire)) {
            qore_ir_forget_inline_state(inline_ir_state);
        }
        if (expr) {
            ExceptionSink xsink;
            expr.discard(&xsink);
        }
    }

    const QoreMethod* method = nullptr;         //!< The resolved method pointer
    const QoreClass* qc = nullptr;              //!< The class containing the method
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant (for fast call path)
    QoreIRBasicBlock* normal_target = nullptr;  //!< Target block on success
    QoreValue expr;                             //!< Original AST expression (for AOT)
    bool has_ref_args = false;                  //!< True if any operand is a reference type (may be modified by callee)

    // Cached inline IR call state (computed on first execution, avoids repeated lookups)
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< a QORE_IR_INLINE_* state
    //! true if the call site is recorded for qore_ir_suspend_inline_states() (see qore_ir_publish_inline_state())
    mutable std::atomic<bool> inline_ir_recorded{false};
    mutable const QoreIRFunction* cached_callee_ir = nullptr;
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    //!< operands[0..n-1] are the method arguments (self is obtained from runtime)
};

//! Direct static method call instruction - pre-evaluates arguments to bypass AST round-trip.
//! Uses the Invoke + invoke_opcode pattern for try/catch (like CallDirect).
class QoreIRCallStaticDirectInstruction : public QoreIRStringConsumerCallInstruction {
public:
    QORE_IR_INST_CLASS(CallStaticDirect)

    using AOTStringConsumerKind =
        QoreIRStringConsumerCallInstruction::AOTStringConsumerKind;

    QoreIRCallStaticDirectInstruction(const QoreMethod* n_method,
            const AbstractQoreFunctionVariant* n_variant, const QoreValue& n_expr)
            : QoreIRStringConsumerCallInstruction(QoreIROpcode::CallStaticDirect, inst_class_id),
              method(n_method), variant(n_variant), expr(n_expr) {
        expr.ref();
    }

    ~QoreIRCallStaticDirectInstruction() override {
        // a debugger attaching later must not find the freed call site
        if (inline_ir_recorded.load(std::memory_order_acquire)) {
            qore_ir_forget_inline_state(inline_ir_state);
        }
        ExceptionSink xsink;
        expr.discard(&xsink);
    }

    const QoreMethod* method = nullptr;     //!< The resolved static method pointer
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant
    QoreValue expr;                         //!< Original AST expression (for AOT)
    const QoreTypeInfo* receiver_type_info = nullptr;
    const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr;
    bool has_ref_args = false;              //!< True if any operand is a reference type (may be modified by callee)

    // Phase 3: Aggressive inlining fields
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< a QORE_IR_INLINE_* state
    //! true if the call site is recorded for qore_ir_suspend_inline_states() (see qore_ir_publish_inline_state())
    mutable std::atomic<bool> inline_ir_recorded{false};
    mutable const QoreIRFunction* cached_callee_ir = nullptr; //!< Cached callee IR for inlining
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    //!< operands[0..n-1] are the pre-evaluated method arguments
};

//! Direct dot-eval method call instruction - pre-evaluates base object and arguments
//! for obj.method(args) calls where the method is resolved at parse time.
class QoreIRDotEvalMethodDirectInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(DotEvalMethodDirect)

    using AOTAggregateProjectionKind =
        QoreIRCallDirectInstruction::AOTAggregateProjectionKind;

    enum class AOTStringTransformConsumerKind : uint8_t {
        None,
        Size,
        Length,
        StartsWith,
        EndsWith,
        Contains,
        Find,
        RFind,
    };

    QoreIRDotEvalMethodDirectInstruction(const QoreMethod* n_method, const QoreClass* n_qc,
            const AbstractQoreFunctionVariant* n_variant, const QoreValue& n_expr, bool n_pseudo)
            : QoreIRInstruction(QoreIROpcode::DotEvalMethodDirect, inst_class_id),
              method(n_method), qc(n_qc), variant(n_variant), expr(n_expr), pseudo(n_pseudo) {
        expr.ref();
    }

    ~QoreIRDotEvalMethodDirectInstruction() override {
        // a debugger attaching later must not find the freed call site
        if (inline_ir_recorded.load(std::memory_order_acquire)) {
            qore_ir_forget_inline_state(inline_ir_state);
        }
        qore_ir_delete_method_dispatch_cache(object_pseudo_cache.load(std::memory_order_relaxed));
        ExceptionSink xsink;
        expr.discard(&xsink);
        free(const_cast<char*>(fallback_method_name));
    }

    const QoreMethod* method = nullptr;     //!< The resolved method pointer
    const QoreClass* qc = nullptr;          //!< The class containing the method
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant
    //! the method and its class that the parser found for a call whose variant it did not resolve (method, qc and
    //! variant are then null, and the call dispatches by name); only the JIT reads them, to call the single variant of
    //! the method through its fast entry when the arguments fit (qore#8255)
    const QoreMethod* parse_method = nullptr;
    const QoreClass* parse_qc = nullptr;
    QoreValue expr;                         //!< Original AST expression (for AOT)
    bool pseudo = false;                    //!< True if this is a pseudo-method call
    bool has_ref_args = false;              //!< True if any operand is a reference type (may be modified by callee)
    bool pseudo_base_known_string = false;  //!< True if pseudo base is statically known as string/NOTHING
    bool pseudo_base_known_assigned_string = false; //!< True if pseudo base is proven assigned/non-NOTHING string
    bool pseudo_arg0_known_string = false;  //!< True if pseudo argument 0 is statically known as string/NOTHING
    bool pseudo_arg0_known_assigned_string = false; //!< True if pseudo argument 0 is proven assigned/non-NOTHING string
    bool pseudo_arg0_known_assigned_int = false; //!< True if pseudo argument 0 is proven assigned/non-NOTHING int
    bool pseudo_arg1_known_assigned_int = false; //!< True if pseudo argument 1 is proven assigned/non-NOTHING int
    bool pseudo_base_safe_value_dispatch = false; //!< True if pseudo base cannot require object/hash name dispatch
    bool pseudo_base_known_assigned_collection = false; //!< True if pseudo base is a proven assigned list or binary
    const char* fallback_method_name = nullptr; //!< Method name for dynamic dispatch when method ptr is null (AOT)
    const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr;
    //! owns explicit_type_param_inst for an instruction read from serialized IR, which has no AST node to hold it
    std::unique_ptr<QoreTypeParamInstantiation> aot_explicit_type_param_inst;

    //! Transient AOT-only scalar projection from a pure fixed aggregate.
    AOTAggregateProjectionKind aot_aggregate_projection =
        AOTAggregateProjectionKind::None;
    int16_t aot_aggregate_projection_operand = -1;
    //! Transient scalar source for a proven nonescaping object getter.
    QoreIRValue aot_object_scalar_projection_source;
    bool aot_object_scalar_receiver_valid = false;
    //! Transient parameter index for an exact receiver-independent
    //! string(int-param).size()/length() composition.
    int8_t aot_object_int_string_measure_param = -1;
    //! Transient AOT-only scalar consumer of an exact case transformation.
    AOTStringTransformConsumerKind aot_string_transform_consumer =
        AOTStringTransformConsumerKind::None;
    bool aot_string_transform_upper = false;

    // Cached inline IR call state for direct object-method calls.
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< a QORE_IR_INLINE_* state
    //! true if the call site is recorded for qore_ir_suspend_inline_states() (see qore_ir_publish_inline_state())
    mutable std::atomic<bool> inline_ir_recorded{false};
    //! Method lookup or overload selection depends on the caller's class context.
    mutable bool cached_needs_class_ctx = false;
    mutable const QoreIRFunction* cached_callee_ir = nullptr;
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    mutable const QoreClass* cached_object_class = nullptr;
    mutable const qore_class_private* cached_class_ctx = nullptr;
    mutable const QoreMethod* cached_method = nullptr;
    //! qore_class_private::getInstanceSerial() of cached_object_class: the cached class and method may be freed
    //! with their Program and their addresses reused by another class, so the pointer alone does not identify them
    mutable uint64_t cached_object_class_serial = 0;
    //! qore_class_private::getInstanceSerial() of cached_class_ctx, or 0 if there is no class context
    mutable uint64_t cached_class_ctx_serial = 0;
    //! the dispatch cache of a pseudo-method call, or of a call by name, of an object (qore#8160, qore#8163): the
    //! method that the lookup found for the object's class, or the pseudo-method that the call reaches, or that the
    //! call is made by name (qore_rt_dot_eval_object_pseudo_site()); allocated at the first such call, and read by the
    //! IR interpreter and by the native code of this instruction
    mutable std::atomic<QoreAOTMethodDispatchCache*> object_pseudo_cache{nullptr};
    //!< operands[0] is the base expression, operands[1..n-1] are arguments
};

//! Direct dot-eval method call with exception handling - for try/catch blocks.
//! Pre-evaluates base object and arguments like DotEvalMethodDirect but routes
//! exceptions to the exception target block.
class QoreIRInvokeDotEvalMethodDirectInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(InvokeDotEvalMethodDirect)

    QoreIRInvokeDotEvalMethodDirectInstruction(const QoreMethod* n_method, const QoreClass* n_qc,
            const AbstractQoreFunctionVariant* n_variant, const QoreValue& n_expr, bool n_pseudo,
            QoreIRBasicBlock* n_normal, QoreIRBasicBlock* n_exception)
            : QoreIRInstruction(QoreIROpcode::InvokeDotEvalMethodDirect, inst_class_id),
              method(n_method), qc(n_qc), variant(n_variant), expr(n_expr), pseudo(n_pseudo),
              normal_target(n_normal) {
        exception_target = n_exception;
        expr.ref();
    }

    ~QoreIRInvokeDotEvalMethodDirectInstruction() override {
        // a debugger attaching later must not find the freed call site
        if (inline_ir_recorded.load(std::memory_order_acquire)) {
            qore_ir_forget_inline_state(inline_ir_state);
        }
        qore_ir_delete_method_dispatch_cache(object_pseudo_cache.load(std::memory_order_relaxed));
        ExceptionSink xsink;
        expr.discard(&xsink);
        free(const_cast<char*>(fallback_method_name));
    }

    const QoreMethod* method = nullptr;         //!< The resolved method pointer
    const QoreClass* qc = nullptr;              //!< The class containing the method
    const AbstractQoreFunctionVariant* variant = nullptr; //!< The resolved variant
    //! the method and its class that the parser found for a call whose variant it did not resolve (method, qc and
    //! variant are then null, and the call dispatches by name); only the JIT reads them, to call the single variant of
    //! the method through its fast entry when the arguments fit (qore#8255)
    const QoreMethod* parse_method = nullptr;
    const QoreClass* parse_qc = nullptr;
    QoreValue expr;                             //!< Original AST expression (for AOT)
    bool pseudo = false;                        //!< True if this is a pseudo-method call
    bool has_ref_args = false;                  //!< True if any operand is a reference type (may be modified by callee)
    bool pseudo_base_known_string = false;      //!< True if pseudo base is statically known as string/NOTHING
    bool pseudo_base_known_assigned_string = false; //!< True if pseudo base is proven assigned/non-NOTHING string
    bool pseudo_arg0_known_string = false;      //!< True if pseudo argument 0 is statically known as string/NOTHING
    bool pseudo_arg0_known_assigned_string = false; //!< True if pseudo argument 0 is proven assigned/non-NOTHING string
    bool pseudo_arg0_known_assigned_int = false; //!< True if pseudo argument 0 is proven assigned/non-NOTHING int
    bool pseudo_arg1_known_assigned_int = false; //!< True if pseudo argument 1 is proven assigned/non-NOTHING int
    bool pseudo_base_safe_value_dispatch = false; //!< True if pseudo base cannot require object/hash name dispatch
    bool pseudo_base_known_assigned_collection = false; //!< True if pseudo base is a proven assigned list or binary
    const char* fallback_method_name = nullptr;           //!< Method name for dynamic dispatch when method ptr is null (AOT)
    const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr;
    //! owns explicit_type_param_inst for an instruction read from serialized IR, which has no AST node to hold it
    std::unique_ptr<QoreTypeParamInstantiation> aot_explicit_type_param_inst;
    QoreIRBasicBlock* normal_target = nullptr;  //!< Target block on success

    // Cached inline IR call state for direct object-method calls.
    mutable std::atomic<int8_t> inline_ir_state{0};  //!< a QORE_IR_INLINE_* state
    //! true if the call site is recorded for qore_ir_suspend_inline_states() (see qore_ir_publish_inline_state())
    mutable std::atomic<bool> inline_ir_recorded{false};
    //! Method lookup or overload selection depends on the caller's class context.
    mutable bool cached_needs_class_ctx = false;
    mutable const QoreIRFunction* cached_callee_ir = nullptr;
    mutable const UserVariantBase* cached_uvb = nullptr;
    mutable const QoreTypeInfo* cached_return_type = nullptr;
    mutable const QoreClass* cached_object_class = nullptr;
    mutable const qore_class_private* cached_class_ctx = nullptr;
    mutable const QoreMethod* cached_method = nullptr;
    //! qore_class_private::getInstanceSerial() of cached_object_class: the cached class and method may be freed
    //! with their Program and their addresses reused by another class, so the pointer alone does not identify them
    mutable uint64_t cached_object_class_serial = 0;
    //! qore_class_private::getInstanceSerial() of cached_class_ctx, or 0 if there is no class context
    mutable uint64_t cached_class_ctx_serial = 0;
    //! see QoreIRDotEvalMethodDirectInstruction::object_pseudo_cache (qore#8160, qore#8163)
    mutable std::atomic<QoreAOTMethodDispatchCache*> object_pseudo_cache{nullptr};
    //!< operands[0] is the base expression, operands[1..n-1] are arguments
};

#ifdef DEBUG
//! Debug-only: runs the inline-cache lookup of a dot-eval method call site with no arguments
/** For the C++ unit tests (lib/ql_debug.cpp), which publish a cache entry by hand to model one made for a destroyed
    class whose address a live class reuses.

    @return true if the call was executed (or raised an exception) through the inline cache; false if the caller
    must use the generic call path
*/
DLLLOCAL bool qore_ir_dbg_try_inline_dot_eval_method(QoreIRDotEvalMethodDirectInstruction* inst, QoreValue base,
        const char* method_name, QoreProgram* caller_pgm, QoreValue& result, ExceptionSink* xsink);

//! Debug-only: as above, for the call site in a try block
DLLLOCAL bool qore_ir_dbg_try_inline_dot_eval_method(QoreIRInvokeDotEvalMethodDirectInstruction* inst,
        QoreValue base, const char* method_name, QoreProgram* caller_pgm, QoreValue& result, ExceptionSink* xsink);

//! Debug-only: counts the recorded inline call sites whose callees can be debugged, by state
/** @param eligible the number of the sites that inline their calls
    @param suspended the number of the sites suspended while a debugger is attached to the callee's Program (see
    qore_ir_suspend_inline_states())
*/
DLLLOCAL void qore_ir_dbg_inline_site_states(int64& eligible, int64& suspended);
#endif

//! Creates a FunctionalOperatorInterface from a list or iterable expression
//! result contains a pointer to the iterator (as int64_t)
/** The reverse iterator of a foldr (QoreIROpcode::IteratorCreateReverse) is one too, so that it has the exit lists of
    a fold (qore#8076): its iterable is its only operand, and its iterable member is invalid.
*/
class QoreIRIteratorCreateInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(IteratorCreate)

    QoreIRIteratorCreateInstruction(QoreIRValue n_iterable, FunctionalOperator* n_iterator_func = nullptr)
            : QoreIRInstruction(QoreIROpcode::IteratorCreate, inst_class_id),
              iterable(n_iterable),
              iterator_func(n_iterator_func) {
    }

    //! List value or iterable expression result; invalid for QoreIROpcode::IteratorCreateReverse, whose iterable is
    //! its operand
    QoreIRValue iterable;
    FunctionalOperator* iterator_func;  //!< Optional functional operator for lazy evaluation
    //! Interpreter-only: a plain source borrow ends here, at the adjacent ReleasePlainLocalRead.
    bool interpreter_ends_source_borrow = false;
    //! Values that the frame's exit on an exception releases, in this order, before the iterator while it is active
    //! (restore_on_exception_exit is QoreIRExceptionExitRestore::BeforeHandlers): the accumulator of a fold (its Phi
    //! and the Phi's incoming values) and then its element, as the AST interpreter's fold releases its argument list
    //! before its functional iterator when the exception unwinds it (qore#7930); the element of a fold over a fused
    //! pipeline, the value of its last stage, is the last value (qore#7974)
    /** They are not operands: the loop defines them after this instruction, so the exit releases the reference that
        the frame holds in their slots, if any, as ReleaseOwnedTemp releases a temporary.  Only a fold with no
        exception cleanup of its own has them: with a handler of the function around it, its cleanup releases them.
    */
    std::vector<QoreIRValue> exit_release_values;
    //! The temporaries of a fold's expression, which the frame's exit on an exception releases before the
    //! exit_release_values, while the iterator is active: the values that the instructions of the fold's body define,
    //! in their order, when the expression has a temp scope of its own (QoreIRLowering::lowerElementExpression()), as
    //! the AST interpreter's fold releases the temporaries of the element (the source of an inner fold, a temporary
    //! that a method is called on) while the exception unwinds its expression, before its argument list (qore#7976)
    /** The values of each temp scope of the body are given in their order, the scopes last opened first, separated
        by an invalid value (id 0), as the AST interpreter releases the temporaries of an inner scope first.  They are
        released as the exit_release_values are, the values of each scope in the order that
        qore_ir_order_exception_release() gives for them in this order, as the frame's exit orders the temporaries of a
        statement; a value whose slot holds no reference of the frame is left out.  Only a fold with no exception cleanup of its own has them, as the
        exit_release_values.

        A fold over a fused pipeline gives the inputs of its stages after the temporaries of its expression, each in a
        scope of its own: the iterator's element and the values of the map stages that a later stage gets, as the
        AST interpreter's functional iterator of a stage that raises an exception releases its input before the
        fold's argument list (qore#7974).
    */
    std::vector<QoreIRValue> exit_release_temps;
};

//! Advances iterator and branches based on done status
//! If not done, stores current value in result and branches to continue_target
//! If done, branches to done_target
class QoreIRIteratorNextInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(IteratorNext)

    QoreIRIteratorNextInstruction(QoreIRValue n_iterator, QoreIRBasicBlock* n_done_target,
            QoreIRBasicBlock* n_continue_target)
            : QoreIRInstruction(QoreIROpcode::IteratorNext, inst_class_id),
              iterator(n_iterator),
              done_target(n_done_target),
              continue_target(n_continue_target) {
    }

    QoreIRIteratorNextInstruction(QoreIROpcode op, QoreIRValue n_list, QoreIRValue n_index,
            QoreIRValue n_limit, QoreIRBasicBlock* n_done_target, QoreIRBasicBlock* n_continue_target)
            : QoreIRInstruction(op, inst_class_id), iterator(n_list), index(n_index), limit(n_limit),
              done_target(n_done_target), continue_target(n_continue_target) {
        operands.push_back(n_list);
        operands.push_back(n_index);
        operands.push_back(n_limit);
    }

    QoreIRValue iterator;                       //!< Iterator handle from IteratorCreate
    QoreIRValue index;                          //!< Native index for typed-list foreach
    QoreIRValue limit;                          //!< Source size captured at loop entry
    QoreIRBasicBlock* done_target = nullptr;    //!< Target block when iterator is exhausted
    QoreIRBasicBlock* continue_target = nullptr; //!< Target block with next value
    //! Values that the loop derived from the previous element (the values of a fused pipeline's map stages that can
    //! hold an object), released in this order after the previous element and before the iterator is asked for the
    //! next one, as the AST interpreter's functional iterators release them
    /** They are not operands: the loop's body defines them after this instruction, so this instruction releases the
        reference that the frame holds in their slots, if any (an exhausted or skipped stage left none), as
        ReleaseOwnedTemp releases a temporary.
    */
    std::vector<QoreIRValue> release_values;
};

//! Returns true if the value defined by \a def is the element of a functional loop whose IteratorNext releases the
//! Phi \a phi_id with it (QoreIRIteratorNextInstruction::release_values)
/** Such a Phi (<tt>($2 ?? $1).n</tt>) does not take the element's reference over from the slot of the IteratorNext:
    the slot keeps the element until the loop takes the next one, and the Phi holds a reference of its own, which the
    temp scope of the loop's code can release when it ends; the element is then released when the AST interpreter
    releases it, after the accumulator of a fold that the expression's value replaced (qore#8258)
*/
DLLLOCAL inline bool qore_ir_phi_released_with_element(const QoreIRInstruction* def, uint32_t phi_id) {
    if (!def || def->opcode != QoreIROpcode::IteratorNext) {
        return false;
    }
    const auto* next = static_cast<const QoreIRIteratorNextInstruction*>(def);
    for (const QoreIRValue& v : next->release_values) {
        if (v.id == phi_id) {
            return true;
        }
    }
    return false;
}

class QoreIROnBlockExitInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(OnBlockExit)

    explicit QoreIROnBlockExitInstruction(const OnBlockExitStatement* n_stmt,
            uint32_t n_owner_scope_id = 0)
            : QoreIRInstruction(QoreIROpcode::OnBlockExit, inst_class_id), stmt(n_stmt),
              owner_scope_id(n_owner_scope_id) {
    }

    //! Constructor for deserialized case (no AST statement available)
    QoreIROnBlockExitInstruction(obe_type_e n_obe_type, std::shared_ptr<QoreIRFunction> n_handler_ir)
            : QoreIRInstruction(QoreIROpcode::OnBlockExit, inst_class_id), obe_type(n_obe_type),
              handler_ir(std::move(n_handler_ir)) {
    }

    const OnBlockExitStatement* stmt = nullptr;
    //! Handler type for deserialized case (when stmt is null)
    obe_type_e obe_type = OBE_Unconditional;
    //! Compiled handler body; required for IR/JIT/AOT execution.
    //! Missing handler IR is a lowering/metadata error, not an AST fallback.
    /** Shared: the instructions of the copies of a handler's statement that its enclosing handlers' bodies give
        when they are lowered both inline and out of line have one handler function, as its code is the same
        (QoreIRLowering::compileBlockHandlerIRs(), #6087).  A walk of the handlers of a function that visits each
        handler function once must therefore remember the ones it has visited, or it takes time exponential in the
        nesting of the handlers.
    */
    std::shared_ptr<QoreIRFunction> handler_ir;
    //! Transient scope ownership used by transforms that may split a function.
    /** A zero value means that ownership metadata is unavailable. This field
     *  is intentionally not part of the persistent IR format.
     */
    uint32_t owner_scope_id = 0;
    //! true if the registration checks the stack left for the handler (qore_exit_block_check_stack())
    /** False if another exit block checks it for this one (OnBlockExitStatement::checksStack()), and for the handlers
        of an AOT image without QORE_AOT_FEAT2_EXIT_BLOCK_STACK, whose registration was compiled without the check
    */
    bool checks_stack = true;
};

//! Marks the entry into a new scope that may have on_exit/on_success/on_error handlers
class QoreIRScopeEnterInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ScopeEnter)

    explicit QoreIRScopeEnterInstruction(uint32_t n_scope_id)
            : QoreIRInstruction(QoreIROpcode::ScopeEnter, inst_class_id), scope_id(n_scope_id) {
    }

    uint32_t scope_id = 0;  //!< unique scope ID within function
    //! the locals of the block, which an exception that leaves the scope releases after the handlers of the block
    //! and before the events of the statements that contain it, as the AST interpreter does (#5867)
    /** only for a block without an exception path of its own, whose exception leaves the frame through
        QoreIRInterpreter's unwind path; a block with one releases its locals in its own exception cleanup.  Read only
        on the unwind path, so that the exit of a block costs nothing more.
    */
    std::vector<LocalVar*> locals;
    //! the slots of the locals, embedded by QoreIRFunction::computeSlotIdsAndEmbed() (UINT32_MAX if a local has none)
    std::vector<uint32_t> local_slots;
};

//! Marks the exit from a scope - triggers execution of on_exit handlers registered since matching ScopeEnter
class QoreIRScopeExitInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ScopeExit)

    explicit QoreIRScopeExitInstruction(uint32_t n_scope_id, bool n_is_error = false, bool n_inline_lowered = false)
            : QoreIRInstruction(QoreIROpcode::ScopeExit, inst_class_id), scope_id(n_scope_id), is_error(n_is_error),
            inline_lowered(n_inline_lowered) {
    }

    uint32_t scope_id = 0;  //!< scope ID from matching ScopeEnter
    bool is_error = false;  //!< true if exiting due to an exception
    bool inline_lowered = false;  //!< true if handlers were already inlined; just flush runtime vector
    //! true if the instruction only drops handlers of the scope without running them; the scope stays open
    /** Emitted before each handler that is lowered inline: the handler and those registered after it are dropped,
        and the handlers registered before it (the first @ref keep_handlers handlers of the scope) stay registered.
        If the inlined handler raises an exception, the exception path of the scope (a non-inline ScopeExit, a
        landing pad or the function exit) then runs the remaining handlers, with the exception, as the AST
        interpreter does (StatementBlock::execIntern()).  A trim never runs handler code and never shrinks the
        scope below its handler count at ScopeEnter.  It also records that an exit block runs, until the next trim or
        the end of the scope (QoreExitBlockRunning, qore_rt_start_inline_exit_block()).
    */
    bool trim = false;
    uint32_t keep_handlers = 0;  //!< the number of handlers of the scope that a trim keeps registered
    //! true if the scope is left by the block cleanups of a return statement past the inline cap of handlers (#6137)
    /** The handlers of the scope run out of line, as with inline_lowered false, and the values of their return
        statements (QoreIROpcode::HandlerReturn, also of the handlers of their blocks) replace the frame's handed-over
        return, releasing the value before, as the AST interpreter's handlers replace the return value of the function
        (ReturnStatement::execImpl()); the return statement takes it with QoreIROpcode::TakeHandedOverReturn.  The
        operands are the value of the return and the value that it took a reference of its own to, if any (none for a
        return without a value), which the first hand-over of a run releases in their slots, as the AST interpreter
        releases the value that a return replaces.  Without it, a handler's return replaces a value only while an
        exception or a thread_exit unwinds the scope.

        Outside the block cleanups of a return statement (at the end of a block, a break or a continue in the body of a
        handler lowered inline), the instruction has a result: a bool that is true if a value was handed over in this
        run, on which the lowering branches to the return of the value (QoreIRLowering::lowerHandedOverReturn(),
        #6552), as the AST interpreter's handler's return ends the code around it as a return statement there would.
    */
    bool hand_over_return = false;
    //! the paths of a debugger's request that the last handler that the instruction ran ended with (#6201): the
    //! request becomes that of the block, as with the AST interpreter (StatementBlock::execIntern()); nullptr if the
    //! code has no step events
    std::unique_ptr<QoreIRDebugFlowTargets> flow;
};

// documented above
inline const QoreIRDebugFlowTargets* qore_ir_debug_flow_targets(const QoreIRInstruction* inst) {
    switch (inst->opcode) {
        case QoreIROpcode::DebugStatement:
        case QoreIROpcode::DebugBlock:
            // a DebugBlock instruction read from the debug IR of AOT code can be a plain instruction
            if (!QoreIRDebugStatementInstruction::isInstClass(inst->inst_class)) {
                return nullptr;
            }
            return static_cast<const QoreIRDebugStatementInstruction*>(inst)->flow.get();
        case QoreIROpcode::ScopeExit:
            return static_cast<const QoreIRScopeExitInstruction*>(inst)->flow.get();
        default:
            return nullptr;
    }
}

//! Returns the paths of the debugger's flow requests of \a inst for a pass that changes them, or nullptr
inline QoreIRDebugFlowTargets* qore_ir_debug_flow_targets(QoreIRInstruction* inst) {
    switch (inst->opcode) {
        case QoreIROpcode::DebugStatement:
        case QoreIROpcode::DebugBlock:
            if (!QoreIRDebugStatementInstruction::isInstClass(inst->inst_class)) {
                return nullptr;
            }
            return static_cast<QoreIRDebugStatementInstruction*>(inst)->flow.get();
        case QoreIROpcode::ScopeExit:
            return static_cast<QoreIRScopeExitInstruction*>(inst)->flow.get();
        default:
            return nullptr;
    }
}

// documented above
inline QoreIRBasicBlock* qore_ir_debug_flow_target(const QoreIRInstruction* inst, int rc) {
    const QoreIRDebugFlowTargets* flow = qore_ir_debug_flow_targets(inst);
    return flow ? flow->getTarget(rc) : nullptr;
}

//! ContextInit — create a Context frame for a `context` statement.
//!
//! Carries the context name plus the context-data / where / sort AST
//! expressions portably (round-trippable via AOT writeExpr).  The loop,
//! body, and cleanup are emitted inline as IR basic blocks around this
//! instruction (see `QoreIRLowering::lowerStatement`'s ContextStatement
//! case — mirrors the non-ref foreach shape).
//!
//! The runtime helper (`qore_rt_context_init` for LLVM,
//! `QoreIRInterpreter::execContextInit` for the interpreter) constructs
//! a `Context` object, evaluates the where/sort filters per row internally
//! against the thread-local context stack, and returns the Context*
//! reinterpreted as i64.  0 means failure (xsink set).
class QoreIRContextInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Context)

    QoreIRContextInstruction(std::string n_name, const QoreValue& n_exp,
            const QoreValue& n_where, const QoreValue& n_sort, int n_sort_type)
            : QoreIRInstruction(QoreIROpcode::Context, inst_class_id),
              name(std::move(n_name)),
              exp(n_exp),
              where_exp(n_where),
              sort_exp(n_sort),
              sort_type(n_sort_type) {
        exp.ref();
        where_exp.ref();
        sort_exp.ref();
    }

    ~QoreIRContextInstruction() override {
        exp.discard(nullptr);
        where_exp.discard(nullptr);
        sort_exp.discard(nullptr);
    }

    std::string name;        //!< context name (may be empty for anonymous contexts)
    QoreValue exp;           //!< context data expression (AST tree)
    QoreValue where_exp;     //!< optional `where` filter expression (empty = no filter)
    QoreValue sort_exp;      //!< optional sort expression (empty = no sort)
    int sort_type = -1;      //!< CM_SORT_ASCENDING, CM_SORT_DESCENDING, or -1 for none
    //! the expressions read the implicit index (\c $#) from the thread at run time (qore#6341)
    bool reads_implicit_element = false;
};

//! Backquote expression instruction — execute command and return stdout as string.
class QoreIRBackquoteInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Backquote)

    explicit QoreIRBackquoteInstruction(std::string n_command)
            : QoreIRInstruction(QoreIROpcode::Backquote, inst_class_id),
              command(std::move(n_command)) {
    }

    std::string command;
};

//! Context reference expression instruction: `%field` or `name:field`.
class QoreIRContextRefInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(ContextRef)

    QoreIRContextRefInstruction(std::string n_key, int32_t n_stack_offset)
            : QoreIRInstruction(QoreIROpcode::ContextRef, inst_class_id),
              key(std::move(n_key)),
              stack_offset(n_stack_offset) {
    }

    std::string key;
    int32_t stack_offset = 0;
};

//! Find expression instruction — wraps find/source/where subexpressions.
class QoreIRFindInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Find)

    QoreIRFindInstruction(const QoreValue& n_exp, const QoreValue& n_find_exp,
            const QoreValue& n_where, int32_t n_mode = 0)
            : QoreIRInstruction(QoreIROpcode::Find, inst_class_id),
              exp(n_exp),
              find_exp(n_find_exp),
              where(n_where),
              mode(n_mode) {
        exp.ref();
        find_exp.ref();
        where.ref();
    }

    ~QoreIRFindInstruction() override {
        exp.discard(nullptr);
        find_exp.discard(nullptr);
        where.discard(nullptr);
    }

    QoreValue exp;
    QoreValue find_exp;
    QoreValue where;
    int32_t mode = 0;
    //! the expressions read the implicit index (\c $#) from the thread at run time (qore#6341)
    bool reads_implicit_element = false;
};

class QoreIRSummarizeInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Summarize)

    explicit QoreIRSummarizeInstruction(const SummarizeStatement* n_stmt)
            : QoreIRInstruction(QoreIROpcode::Summarize, inst_class_id), stmt(n_stmt) {
    }

    const SummarizeStatement* stmt = nullptr;
};

class QoreIRInvokeInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(Invoke)

    QoreIRInvokeInstruction(const QoreValue& n_expr, QoreIRBasicBlock* n_normal, QoreIRBasicBlock* n_exception)
            : QoreIRInstruction(QoreIROpcode::Invoke, inst_class_id),
            expr(n_expr),
            normal_target(n_normal) {
        exception_target = n_exception;
        expr.ref();
    }

    ~QoreIRInvokeInstruction() override {
        expr.discard(nullptr);
    }

    QoreValue expr;
    QoreIROpcode invoke_opcode = QoreIROpcode::Invoke;
    QoreIRBasicBlock* normal_target = nullptr;
    //! Key name for the HashKeyAccess invoke path
    /** For a NewObject invoke, the path of a build-group class deferred at parse time: the class is resolved by
        this name every time the instruction runs, and the construction is checked against the Program's
        sandboxing restrictions then, because it was not checked when parsed.  Empty for a class bound at parse
        time.
    */
    std::string invoke_key_name;
    //! the representation the store uses in the StoreLValue invoke path
    AssignmentMode mode = AssignmentMode::Normal;
    bool has_ref_args = false;    //!< True if any operand can pass a reference modified by the callee
    //! Resolved function for invoke_opcode == CallDirect, captured at IR-lowering time.
    //! Codegen MUST use this rather than re-reading getFunction() on the AST node: for
    //! runtime-created closures the node's resolved-function pointer can be cleared between
    //! lowering and codegen, which would otherwise bake a null func into the direct call.
    const QoreFunction* func = nullptr;
    const QoreTypeInfo* receiver_type_info = nullptr;
    const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr;
};

//! Returns the index of the first argument operand of a call instruction, or -1 if the instruction is no call
/** The operands before it are the receiver of a method call or the value called; an Invoke instruction has the
    operands of its invoke opcode.  A temporary argument that the call consumes is released when the call returns,
    as the AST interpreter releases the argument list of a call (the IR interpreter's releaseConsumedCallArgs(),
    QoreIRToLLVM::releaseConsumedCallArgs())
*/
inline int qore_ir_call_arg_start(const QoreIRInstruction* inst) {
    QoreIROpcode op = inst->opcode;
    if (op == QoreIROpcode::Invoke) {
        op = static_cast<const QoreIRInvokeInstruction*>(inst)->invoke_opcode;
        if (isDotEvalInvokeOpcode(op)) {
            return 1;
        }
    }
    switch (op) {
        case QoreIROpcode::DotEvalMethodDirect:
        case QoreIROpcode::InvokeDotEvalMethodDirect:
        case QoreIROpcode::CallIndirect:
        case QoreIROpcode::CallClosureDirect:
            return 1;
        case QoreIROpcode::CallDirect:
        case QoreIROpcode::CallMethod:
        case QoreIROpcode::CallStatic:
        case QoreIROpcode::CallStaticDirect:
        case QoreIROpcode::CallMethodDirect:
        case QoreIROpcode::InvokeMethodDirect:
        case QoreIROpcode::NewObject:
            return 0;
        default:
            return -1;
    }
}

//! Returns the id of the receiver of a dot-eval call (a method call through an expression) or of the called value of
//! a call through a call reference or closure, or 0
inline uint32_t qore_ir_call_receiver_id(const QoreIRInstruction* inst) {
    if (inst->operands.empty()) {
        return 0;
    }
    QoreIROpcode op = inst->opcode;
    if (op == QoreIROpcode::Invoke) {
        op = static_cast<const QoreIRInvokeInstruction*>(inst)->invoke_opcode;
        if (isDotEvalInvokeOpcode(op)) {
            return inst->operands[0].id;
        }
    }
    switch (op) {
        case QoreIROpcode::DotEvalAny:
        case QoreIROpcode::DotEvalInt:
        case QoreIROpcode::DotEvalFloat:
        case QoreIROpcode::DotEvalString:
        case QoreIROpcode::DotEvalDate:
        case QoreIROpcode::DotEvalList:
        case QoreIROpcode::DotEvalHash:
        case QoreIROpcode::DotEvalObject:
        case QoreIROpcode::DotEvalMethodDirect:
        case QoreIROpcode::InvokeDotEvalMethodDirect:
        case QoreIROpcode::CallIndirect:
        case QoreIROpcode::CallClosureDirect:
            return inst->operands[0].id;
        default:
            return 0;
    }
}

//! LandingPad instruction - marks the entry point of an exception handler (catch block)
//! Stores the scope stack depth at the try-catch entry so the IR interpreter can
//! execute on_error/on_exit handlers for scopes entered within the try body.
class QoreIRLandingPadInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(LandingPad)

    explicit QoreIRLandingPadInstruction(size_t n_scope_depth, uint32_t n_try_scope_id = 0)
            : QoreIRInstruction(QoreIROpcode::LandingPad, inst_class_id), scope_depth(n_scope_depth),
              try_scope_id(n_try_scope_id) {
    }

    //! Scope stack depth at the try-catch entry point
    size_t scope_depth = 0;

    //! Scope ID for the try-level ScopeEnter that saves the OBE count at try entry.
    //! Used by LLVM lowering to call qore_rt_exec_on_block_exit() with the saved count.
    uint32_t try_scope_id = 0;
};

//! Switch regex case match instruction - tests if switch value matches a regex case
//! operands[0] is the switch value to test
//! result is a bool indicating match
class QoreIRSwitchRegexMatchInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(SwitchRegexMatch)

    explicit QoreIRSwitchRegexMatchInstruction(const CaseNodeRegex* n_regex_case)
            : QoreIRInstruction(QoreIROpcode::SwitchRegexMatch, inst_class_id), regex_case(n_regex_case) {
    }

    ~QoreIRSwitchRegexMatchInstruction() override;

    const CaseNodeRegex* regex_case = nullptr;  //!< The regex case node containing the regex
    bool owns_regex_case = false;  //!< true when deserialized (we own the CaseNodeRegex)
};

//! Switch case match instruction - tests if switch value matches a case value with switch matching semantics
//! Uses CaseNode::matches() which unwraps TAG_ENUM and supports char/single-character string compatibility
//! operands[0] is the switch value to test
//! result is a bool indicating match
class QoreIRSwitchCaseMatchInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(SwitchCaseMatch)

    explicit QoreIRSwitchCaseMatchInstruction(const CaseNode* n_case_node)
            : QoreIRInstruction(QoreIROpcode::SwitchCaseMatch, inst_class_id), case_node(n_case_node) {
    }

    ~QoreIRSwitchCaseMatchInstruction() override;

    const CaseNode* case_node = nullptr;  //!< The case node for match evaluation
    bool owns_case_node = false;  //!< True when case_node was created during deserialization
};

//! Reference foreach init instruction — stores the ParseReferenceNode expression
//! for AOT serialization (expr slot). Result is an opaque state handle.
class QoreIRRefForeachInitInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(RefForeachInit)

    explicit QoreIRRefForeachInitInstruction(const QoreValue& parse_ref_expr)
            : QoreIRInstruction(QoreIROpcode::RefForeachInit, inst_class_id), expr(parse_ref_expr) {
        expr.ref();
    }

    ~QoreIRRefForeachInitInstruction() override {
        expr.discard(nullptr);
    }

    QoreValue expr;  //!< ParseReferenceNode expression
};

//! Call an AOT-emitted helper function by LLVM symbol name.
/** Produced by the init-expression outlining pass to split a large
    init-function body across multiple LLVM functions.  Helper fns
    have the AOT ABI (ptr ctx, ptr xsink) → int64_t nan-boxed value.
    The call instruction carries only the symbol name; no operands
    are consumed because the helper is self-contained.
*/
class QoreIRCallAOTHelperInstruction : public QoreIRInstruction {
public:
    QORE_IR_INST_CLASS(CallAOTHelper)

    explicit QoreIRCallAOTHelperInstruction(std::string n_helper_name)
            : QoreIRInstruction(QoreIROpcode::CallAOTHelper, inst_class_id),
              helper_name(std::move(n_helper_name)) {
    }

    std::string helper_name;  //!< LLVM symbol name of the target helper fn

    //! Transient (never serialized): when set, the outlined helper may signal
    //! an in-region `return` via qore_rt_outline_signal_return(); after the
    //! call the lowering consumes the flag with qore_rt_outline_take_return().
    //! If the exception check succeeds and the flag was set, it branches here — a synthesized
    //! coordinator block returning the helper's result value through the
    //! coordinator's own epilogue (see design/aot-function-outlining.md).
    QoreIRBasicBlock* return_target = nullptr;

    //! Transient (never serialized): the locals of the coordinator that the
    //! outlined function-body helper also references (its shared locals; empty
    //! for an init-expression helper)
    /** The coordinator releases its own references to their values before the
        call and reloads them after it, so that a value that the helper
        replaces is released at its assignment in the helper (qore#6300; see
        QoreIRToLLVM::recordHelperSite())
    */
    std::vector<const LocalVar*> shared_locals;
    //! The shared locals that the helper can assign or remove: the release before the call and the reload after it
    //! are made only for these, as a local that the helper only reads keeps its value across the call (qore#6314)
    /** A shared local is in it if an instruction of the helper writes it (anything but a load and the read operands
        of the fused int operations), if an on_exit, on_error or on_success handler declared in the helper references it
        (qore#6545), or if a reference, a closure or code evaluated through the AST can reach it
    */
    std::vector<const LocalVar*> written_shared_locals;
    //! Transient (never serialized): true for the call of an outlined function-body helper, false for an
    //! init-expression helper
    /** On an exception, the result of the call of a function-body helper is the value of a return or of a handler's
        return of the helper that the exception interrupted, which the coordinator holds as the value of its own
        return until after its locals (see QoreIRToLLVM::outline_held_return, qore#6650)
    */
    bool function_body = false;
    //! The extracted helper takes the saved caller statement of the owning function for root-local cleanup.
    bool takes_body_entry_location = false;
};

//! Returns the instruction as the given instruction class pointer type if it is one, otherwise nullptr
/** The same result as dynamic_cast<P>(), from the instruction's class tag: a dynamic_cast searches the class
    hierarchy with string comparisons of the type names, which is too slow for the passes run on every function
    and for the interpreter.

    @tparam P a pointer to an instruction class, which may be const
*/
template <typename P, typename I>
inline P qore_ir_inst_cast(I* inst) {
    using T = std::remove_cv_t<std::remove_pointer_t<P>>;
    static_assert(std::is_pointer_v<P> && std::is_base_of_v<QoreIRInstruction, T>);
    P rv = (inst && T::isInstClass(inst->inst_class)) ? static_cast<P>(inst) : nullptr;
    assert(rv == dynamic_cast<P>(inst));
    return rv;
}

//! returns the result of \a inst if it is a weak or opaque store, or UINT32_MAX
/** The value of a weak or opaque assignment is held by the statement until its end, and a store that takes it does not
    take its reference, so that the store copies the container that a weak reference designates as a share (qore#7342)
*/
inline uint32_t qore_ir_weak_store_result(const QoreIRInstruction* inst) {
    if (!inst || !inst->result.isValid()) {
        return UINT32_MAX;
    }
    AssignmentMode mode;
    if (auto* l = qore_ir_inst_cast<const QoreIRLocalInstruction*>(inst)) {
        mode = l->mode;
    } else if (auto* v = qore_ir_inst_cast<const QoreIRVarInstruction*>(inst)) {
        mode = v->mode;
    } else if (auto* p = qore_ir_inst_cast<const QoreIRLValuePathInstruction*>(inst)) {
        mode = p->mode;
    } else if (auto* lv = qore_ir_inst_cast<const QoreIRLValueInstruction*>(inst)) {
        mode = lv->mode;
    } else if (auto* iv = qore_ir_inst_cast<const QoreIRInvokeInstruction*>(inst)) {
        mode = iv->mode;
    } else {
        return UINT32_MAX;
    }
    return mode == AssignmentMode::Weak || mode == AssignmentMode::Opaque ? inst->result.id : UINT32_MAX;
}

class QoreIRBasicBlock {
public:
    explicit QoreIRBasicBlock(std::string n_name) : name(std::move(n_name)) {
    }

    template <typename T, typename... Args>
    T* appendInstruction(Args&&... args) {
        auto inst = std::make_unique<T>(std::forward<Args>(args)...);
        T* ptr = inst.get();
        instructions.push_back(std::move(inst));
        return ptr;
    }

    //! Insert instruction at the beginning of the block
    void prependInstruction(std::unique_ptr<QoreIRInstruction> inst) {
        instructions.insert(instructions.begin(), std::move(inst));
    }

    //! Returns the temp scope in which the code of this block runs as the handler of an exception
    /** The scope that the block's first instruction recorded (QoreIRInstruction::temp_scope_id), other than an
        instruction that opens or closes a temp scope and records its own; 0 if none is known.  An exception that
        branches to the block leaves every temp scope opened after this one, and releases their temporaries before
        the block runs (see design/ir-exception-branch-temp-scope.md).

        A block whose first instruction opens a temp scope of its own (PushTempMark) is skipped over to the
        instructions in that scope, which is not open when an exception branches to the block: the scope returned is
        then found on no stack of open scopes, and the exception drains the raising instruction's own scope, as before
        the rule for nested scopes.  The handlers that the lowering creates record their scope first (a landing pad, a
        cleanup block's releases), so this does not arise for them.
    */
    uint32_t getHandlerTempScopeId() const {
        for (const auto& inst : instructions) {
            switch (inst->opcode) {
                case QoreIROpcode::PushTempMark:
                case QoreIROpcode::PushTempMarkPair:
                case QoreIROpcode::DiscardTemps:
                case QoreIROpcode::DiscardTempsKeep:
                case QoreIROpcode::UnwindTemps:
                    continue;
                default:
                    return inst->temp_scope_id;
            }
        }
        return 0;
    }

    std::string name;
    std::vector<std::unique_ptr<QoreIRInstruction>> instructions;

    //! True if this block is a loop header (condition block for while/for/do-while).
    //! Used by the IR interpreter for loop-aware JIT promotion (OSR).
    bool is_loop_header = false;

    //! Transient (never serialized): true for a block of a loop that the lowering proved runs no code that can change
    //! a list or a hash (StableLoopBlocks in QoreIRLowering.cpp); only the header of such a loop lets the optimizer
    //! keep a list's size or address, or a hash's value, across iterations (LICM of the queries, bounded and borrowed
    //! reads)
    bool list_state_stable = false;

    //! The loop statement whose iterations start in this block, which checks for cancellation when entered
    /** Set only for the loop statements, which the AST interpreter checks at the start of every iteration
        (design/cooperative-cancellation.md, "Loop Statements"); the loops that expressions such as map, select or
        foldl make are not cancellation points.  Only unconditional branches (Br) enter such a block, and the IR
        interpreter and native code check on them with the label of the statement, as the AST interpreter does.
    */
    QoreIRLoopCancel loop_cancel = QoreIRLoopCancel::None;

    //! True for a block of the paths of a debugger's flow requests at step events (QoreIRDebugFlowTargets), which
    //! only runs when a debugger requests a break or a continue; not counted in the size of the function
    //! (QoreIRFunction::getInstructionCount())
    bool debug_flow = false;
    //! Transient (never serialized): true for the shared end of the return paths of a debugger's requests (see
    //! QoreIRLowering::debug_flow_return_tails), whose paths release the temporaries of their temp scopes before
    //! they branch to it in native code (#6201)
    bool debug_flow_return_tail = false;

    //! True if this block contains phi nodes at the beginning.
    //! Set during computeSlotIdsAndEmbed() to optimize phi loop skipping.
    bool has_phi_nodes = false;
};

//! A parameter with IR storage that takes its argument over (QoreIRFunction::interpreter_take_over_param_moves)
struct IRTakeOverParam {
    //! the parameter's local slot
    uint32_t slot_id;
    //! the parameter's variable
    const LocalVar* var;
};


//! An immutable set of locals in an open-addressing table, for lookups on the hot path of the IR interpreter
//! (qore#6627), keyed by the locals' declaration numbers (LocalVar::getDeclarationSeq()), so that where a member lies
//! in the table, and so what a lookup costs, does not depend on the addresses of the locals (qore#7924)
/** The table holds pointers and never dereferences them: build() takes each member with its key, and contains() takes
    the key of the pointer that it looks up, so the table is usable without LocalVar, which this header only declares.

    The slot of a key \c k is <tt>(k * mult) >> shift</tt> (Fibonacci hashing) in a table of
    <tt>2^(64 - shift)</tt> slots.  For \c n members, build() tries the table sizes \c m, \c 2m and \c 4m, where \c m
    is the smallest power of 2 that is at least <tt>max(8, 2n)</tt>, each with the multipliers of Multipliers in
    order, and keeps the first combination in which no two members share a slot: the table is then perfect, and a
    lookup is one load and one compare, for a member as for a non-member.  When no combination is perfect (very large
    or sparse sets of keys, or two members with the same key, as LocalVar's copy constructor copies it), the members
    are placed by linear probing in the order of their keys, in the table of size \c m with the first multiplier, and
    a lookup probes until it finds the pointer or an empty slot (the table is at most half full).  Either way, the
    table depends only on the keys, except for the order of members whose keys are equal, which is that of their
    addresses.

    Membership is decided by comparing pointers: a pointer that is not a member is not found, even with a member's key.
*/
class QoreIRLocalProbeSet {
public:
    //! A member of the set and its key
    struct Member {
        //! the member, skipped by build() if null
        const void* ptr;
        //! the key of the member (for a local: LocalVar::getDeclarationSeq())
        uint64_t key;
    };

    //! The number of multipliers that build() tries for each table size
    static constexpr unsigned NumMultipliers = 4;
    //! The multipliers that build() tries, in order: odd 64-bit constants, the first 2^64 divided by the golden ratio
    static constexpr uint64_t Multipliers[NumMultipliers] = {
        0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full, 0x165667b19e3779f9ull, 0xd6e8feb86659fd93ull,
    };
    //! The number of times that build() doubles the base table size \c m at most: it tries \c m, \c 2m and \c 4m
    static constexpr unsigned MaxGrowthShift = 2;
    //! The smallest table size of a set with members
    static constexpr size_t MinSize = 8;

    QoreIRLocalProbeSet() = default;
    // the set owns its table; it is only built, swapped and cleared
    QoreIRLocalProbeSet(const QoreIRLocalProbeSet&) = delete;
    QoreIRLocalProbeSet& operator=(const QoreIRLocalProbeSet&) = delete;

    //! Builds the table from \a count members at \a members, replacing what it held; null members are skipped, and a
    //! member given more than once is a member once
    /** Strong guarantee: if an allocation fails, std::bad_alloc is thrown and the table is unchanged

        @param members the members with their keys; a member must always be given with the same key
        @param count the number of members at \a members
    */
    DLLLOCAL void build(const Member* members, size_t count) {
        std::vector<Member> sorted;
        sorted.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (members[i].ptr) {
                sorted.push_back(members[i]);
            }
        }
        // the order of the keys, for a placement that does not depend on the order of the members given; members
        // with equal keys are ordered by their addresses
        std::sort(sorted.begin(), sorted.end(), [](const Member& a, const Member& b) -> bool {
            if (a.key != b.key) {
                return a.key < b.key;
            }
            return std::less<const void*>()(a.ptr, b.ptr);
        });
        sorted.erase(std::unique(sorted.begin(), sorted.end(), [](const Member& a, const Member& b) -> bool {
            return a.ptr == b.ptr;
        }), sorted.end());
#ifdef DEBUG
        // a member is given with one key only
        {
            std::vector<const void*> ptrs;
            ptrs.reserve(sorted.size());
            for (const Member& m : sorted) {
                ptrs.push_back(m.ptr);
            }
            std::sort(ptrs.begin(), ptrs.end(), std::less<const void*>());
            assert(std::adjacent_find(ptrs.begin(), ptrs.end()) == ptrs.end());
        }
#endif

        size_t n = sorted.size();
        if (!n) {
            clear();
            return;
        }
        // a table of more than 2^(bits + MaxGrowthShift) slots cannot be allocated
        if (n > (static_cast<size_t>(1) << (sizeof(size_t) * 8 - 3 - MaxGrowthShift))) {
            throw std::bad_alloc();
        }
        unsigned base_bits = 3;
        while ((static_cast<size_t>(1) << base_bits) < n * 2) {
            ++base_bits;
        }
        assert((static_cast<size_t>(1) << base_bits) >= MinSize);

        QoreIRLocalProbeSet result;
        for (unsigned g = 0; g <= MaxGrowthShift; ++g) {
            unsigned bits = base_bits + g;
            size_t size = static_cast<size_t>(1) << bits;
            std::unique_ptr<const void*[]> table(new const void*[size]);
            for (unsigned mi = 0; mi < NumMultipliers; ++mi) {
                std::fill(table.get(), table.get() + size, nullptr);
                uint8_t shift = static_cast<uint8_t>(64 - bits);
                bool perfect = true;
                for (const Member& m : sorted) {
                    size_t i = static_cast<size_t>((m.key * Multipliers[mi]) >> shift);
                    if (table[i]) {
                        perfect = false;
                        break;
                    }
                    table[i] = m.ptr;
                }
                if (perfect) {
                    result.set(std::move(table), bits, mi, true, n);
                    swap(result);
                    return;
                }
            }
        }

        // no perfect combination: linear probing in the order of the keys in the base size with the first multiplier
        size_t size = static_cast<size_t>(1) << base_bits;
        std::unique_ptr<const void*[]> table(new const void*[size]());
        uint8_t shift = static_cast<uint8_t>(64 - base_bits);
        size_t mask = size - 1;
        for (const Member& m : sorted) {
            size_t i = static_cast<size_t>((m.key * Multipliers[0]) >> shift);
            while (table[i]) {
                assert(table[i] != m.ptr);
                i = (i + 1) & mask;
            }
            table[i] = m.ptr;
        }
        result.set(std::move(table), base_bits, 0, false, n);
        swap(result);
    }

    //! Builds the table from \a members, replacing what it held; see build(const Member*, size_t)
    DLLLOCAL void build(const std::vector<Member>& members) {
        build(members.data(), members.size());
    }

    //! Replaces the set that \a owned_set points to (which is deleted) with \a set, and the table \a probe built
    //! from it with one built from \a set, with the key of each member given by \a key_of
    /** Strong guarantee: the new table is built before anything is replaced, so if an allocation fails,
        std::bad_alloc is thrown, \a set is deleted, and \a owned_set and \a probe are unchanged; null members of
        \a set are not in the table.  QoreIRFunction::setCachedPreInstantiated() replaces its set of locals with it.

        @param owned_set the set that is replaced, owned by the caller: deleted and replaced by \a set
        @param probe the table built from \a owned_set: replaced by one built from \a set
        @param set the new set, owned from now on (also if an exception is thrown); may be null for no set
        @param key_of a function returning the key (a uint64_t) of a non-null member of \a set
    */
    template <typename T, typename KeyOf>
    DLLLOCAL static void replaceSet(const std::unordered_set<const T*>*& owned_set, QoreIRLocalProbeSet& probe,
            std::unordered_set<const T*>* set, KeyOf key_of) {
        // a set cannot replace itself: it would be deleted
        assert(!set || set != owned_set);
        // owned from now on: deleted if the table cannot be built
        std::unique_ptr<std::unordered_set<const T*>> new_set(set);
        QoreIRLocalProbeSet new_probe;
        if (set) {
            std::vector<Member> members;
            members.reserve(set->size());
            for (const T* p : *set) {
                if (p) {
                    members.push_back({p, key_of(p)});
                }
            }
            new_probe.build(members);
        }
        // nothing below throws: the set and its table are replaced together
        probe.swap(new_probe);
        delete owned_set;
        owned_set = new_set.release();
    }

    //! Empties the set
    DLLLOCAL void clear() noexcept {
        QoreIRLocalProbeSet empty;
        swap(empty);
    }

    //! Exchanges the contents of this set with those of \a other
    DLLLOCAL void swap(QoreIRLocalProbeSet& other) noexcept {
        storage.swap(other.storage);
        std::swap(slots, other.slots);
        std::swap(mult, other.mult);
        std::swap(mask, other.mask);
        std::swap(members, other.members);
        std::swap(shift, other.shift);
        std::swap(mult_index, other.mult_index);
        std::swap(perfect, other.perfect);
    }

    //! Returns true if \a p is in the set
    /** @param p the pointer to look up; may not be null
        @param key the key of \a p (for a local: LocalVar::getDeclarationSeq())
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool contains(const void* p, uint64_t key) const {
        assert(p);
        size_t i = slotIndex(key);
        if (perfect) {
            return slots[i] == p;
        }
        return probe(p, i);
    }

    //! Returns the number of members
    DLLLOCAL size_t size() const {
        return members;
    }

    //! Returns the number of slots of the table (for tests)
    DLLLOCAL size_t tableSize() const {
        return mask + 1;
    }

    //! Returns true if each member is in the slot of its key, so that a lookup reads one slot (for tests)
    DLLLOCAL bool isPerfect() const {
        return perfect;
    }

    //! Returns the index in Multipliers of the multiplier of the table (for tests)
    DLLLOCAL unsigned multiplierIndex() const {
        return mult_index;
    }

    //! Returns the slot of \a p, or tableSize() if it is not a member (for tests)
    DLLLOCAL size_t slotOf(const void* p, uint64_t key) const {
        assert(p);
        size_t i = slotIndex(key);
        if (perfect) {
            return slots[i] == p ? i : tableSize();
        }
        for (; slots[i]; i = (i + 1) & mask) {
            if (slots[i] == p) {
                return i;
            }
        }
        return tableSize();
    }

    //! Returns the number of slots that contains() reads to look up \a p (for tests)
    DLLLOCAL size_t probeCount(const void* p, uint64_t key) const {
        assert(p);
        size_t i = slotIndex(key);
        if (perfect) {
            return 1;
        }
        size_t rv = 1;
        for (; slots[i] && slots[i] != p; i = (i + 1) & mask) {
            ++rv;
        }
        return rv;
    }

private:
    //! The table of a set without members: one empty slot, which every key maps to (mult is 0)
    static constexpr const void* EmptySlots[1] = { nullptr };

    //! the table, if the set has members
    std::unique_ptr<const void*[]> storage;
    //! the table: storage, or EmptySlots
    const void* const* slots = EmptySlots;
    //! the multiplier of the keys
    uint64_t mult = 0;
    //! the number of slots - 1
    size_t mask = 0;
    //! the number of members
    size_t members = 0;
    //! 64 - log2 of the number of slots
    uint8_t shift = 63;
    //! the index of mult in Multipliers
    uint8_t mult_index = 0;
    //! true if each member is in the slot of its key
    bool perfect = true;

    //! sets the table of a set built by build()
    DLLLOCAL void set(std::unique_ptr<const void*[]>&& table, unsigned bits, unsigned mi, bool n_perfect,
            size_t n) noexcept {
        assert(bits >= 3 && bits < 64);
        assert(mi < NumMultipliers);
        storage = std::move(table);
        slots = storage.get();
        mult = Multipliers[mi];
        mask = (static_cast<size_t>(1) << bits) - 1;
        members = n;
        shift = static_cast<uint8_t>(64 - bits);
        mult_index = static_cast<uint8_t>(mi);
        perfect = n_perfect;
    }

    //! returns the slot of \a key
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE size_t slotIndex(uint64_t key) const {
        return static_cast<size_t>((key * mult) >> shift);
    }

    //! looks up \a p in a table that is not perfect, from slot \a i
    DLLLOCAL bool probe(const void* p, size_t i) const {
        for (; slots[i]; i = (i + 1) & mask) {
            if (slots[i] == p) {
                return true;
            }
        }
        return false;
    }
};

#ifdef DEBUG
//! Debug builds: asserts that no AOT function outliner holds the IR function \a func that is being freed
/** An outliner's undo reads the function (AOTFunctionOutliner in QoreAOT.cpp), so its function must outlive the
    outliner's hold on it (qore#8318, qore#8332); called by ~QoreIRFunction()
*/
DLLLOCAL void qore_aot_dbg_assert_not_outlined(const QoreIRFunction* func);
#endif

class QoreIRFunction;

//! Returns true if the code of \a callee can run natively in a call that does not set its parse options
/** Code runs with the parse options of its source.  The runtime sets them for the calls that it makes
    (enter_compiled_body_options()); a direct native call, and code of the called body that is compiled into the calling
    code, leave the ones of the caller in effect.  So both must be known and the same, all of them: a program can read
    each one (get_parse_options()), and the ones that only select language behavior are read at run time too
    (QoreParseOptions::NEGATIVE_OFFSETS, for example).  Otherwise the call is made through the runtime.

    Every fact about a function that relies on one of its calls being a direct one asks this too.

    @param caller the code that makes the call
    @param callee the variant called, not one of another module: its entry sets the options
    (qore_rt_enter_cross_module_call())
*/
DLLLOCAL bool qore_ir_call_keeps_parse_options(const QoreIRFunction& caller, const AbstractQoreFunctionVariant* callee);

class QoreIRFunction {
public:
    explicit QoreIRFunction(std::string n_name, std::string n_display_name = {})
            : name(std::move(n_name)),
            display_name(n_display_name.empty() ? deriveDisplayName(name) : std::move(n_display_name)) {
    }

    //! Destroys the function
    /** Defined in QoreIRInterpreter.cpp, as it unregisters the guard profile type cache with an internal function of
        the library; code outside of the library that includes this header (the AOT IR test programs) calls this
        destructor, so it cannot be inline
    */
    ~QoreIRFunction();

    //! Returns the total number of IR instructions in all of the function's basic blocks
    /** Used to keep exceptionally large functions off the native tier; see
        QoreJIT::getMaxJITIRInstructions().

        Only called once the function is fully lowered, and memoized: a function kept on the IR tier
        is re-offered to the compiler on every call through QoreJIT::executeWithFallback(), and
        rescanning every block there would cost more than executing a body that returns early.
        Two threads racing here compute the same total from the same blocks.

        This loop is deliberately not a cancellation point: it only sums sizes of already-allocated
        vectors, so it is bounded by the function's own IR size (well under a millisecond even for
        pathologically large functions), and a size accessor has no channel to report a cancellation
        without returning a wrong count to a caller that would then act on it.
    */
    size_t getInstructionCount() const {
        size_t instruction_count = cached_instruction_count.load(std::memory_order_relaxed);
        if (!instruction_count) {
            for (const auto& block : blocks) {
                // the paths of a debugger's flow requests run only when a debugger requests one (#6201)
                if (!block->debug_flow) {
                    instruction_count += block->instructions.size();
                }
            }
            cached_instruction_count.store(instruction_count, std::memory_order_relaxed);
        }
        return instruction_count;
    }

    //! Returns the estimated number of LLVM instructions of the code that runs the on_block_exit handlers of the function
    /** The code that runs the pending handlers at each exit that can leave a scope with a handler publishes every local
        of the function to the runtime and reloads it afterwards, so its inline size is the product of the handlers
        and of the locals: a function with 200 try statements whose catch blocks have a local and a handler took tens
        of minutes to compile with the JIT, though it has fewer IR instructions than the limit of
        QoreJIT::getMaxJITIRInstructions() (qore#6104).  A function over a size calls helpers with tables of the
        locals instead (QoreIRToLLVM::obe_table_mode, qore#6110), which takes a number of instructions for each place
        that does not depend on the locals, so the estimate is the smaller of the two.  Used with
        QoreJIT::getMaxJITHandlerCost() to keep a function that is expensive in spite of that on the IR tier.
        Memoized like getInstructionCount().
    */
    size_t getHandlerCostEstimate() const {
        size_t cost = cached_handler_cost.load(std::memory_order_relaxed);
        if (!cost) {
            size_t handlers = 0;
            for (const auto& block : blocks) {
                for (const auto& inst : block->instructions) {
                    if (inst && inst->opcode == QoreIROpcode::OnBlockExit) {
                        ++handlers;
                    }
                }
            }
            // the inline code of a handler run takes about 18 instructions for each local, and a handler is run at
            // about two places (measured: 83 runs for 40 handlers of 41 locals, 62k of the 93k instructions of the
            // function); a table-driven run takes about 64 instructions, and the function 16 for each local
            size_t inline_cost = handlers * 2 * 18 * (static_cast<size_t>(total_local_count) + 1);
            size_t table_cost = handlers * 2 * 64 + static_cast<size_t>(total_local_count) * 16;
            cost = std::min(inline_cost, table_cost);
            // zero marks "not computed"
            cached_handler_cost.store(cost ? cost : 1, std::memory_order_relaxed);
            return cost;
        }
        return cost == 1 ? 0 : cost;
    }

    //! Forgets the sizes that getInstructionCount() and getHandlerCostEstimate() memoized
    /** For a function whose blocks a transform changed, which no other thread reads: the private copy of a function's
        IR that the JIT splits (qore_jit_split_function())
    */
    void resetSizeCaches() {
        cached_instruction_count.store(0, std::memory_order_relaxed);
        cached_handler_cost.store(0, std::memory_order_relaxed);
    }

    QoreIRBasicBlock* createBlock(const std::string& block_name) {
        auto block = std::make_unique<QoreIRBasicBlock>(block_name);
        QoreIRBasicBlock* ptr = block.get();
        blocks.push_back(std::move(block));
        return ptr;
    }

    //! Move an existing block to the end of the block list.
    //! This ensures it is processed after all subsequently-created blocks
    //! during LLVM lowering (which processes blocks in list order).
    void moveBlockToEnd(QoreIRBasicBlock* block) {
        auto it = std::find_if(blocks.begin(), blocks.end(),
                [block](const std::unique_ptr<QoreIRBasicBlock>& p) { return p.get() == block; });
        if (it != blocks.end()) {
            auto ptr = std::move(*it);
            blocks.erase(it);
            blocks.push_back(std::move(ptr));
        }
    }

    //! Move an existing block right after another block in the block list.
    //! LLVM lowering processes blocks in list order, so a block whose values the blocks after \a after use is
    //! placed before them; nothing happens if either block is not in the list.
    void moveBlockAfter(QoreIRBasicBlock* block, QoreIRBasicBlock* after) {
        assert(block != after);
        auto it = std::find_if(blocks.begin(), blocks.end(),
                [block](const std::unique_ptr<QoreIRBasicBlock>& p) { return p.get() == block; });
        if (it == blocks.end()) {
            return;
        }
        auto ptr = std::move(*it);
        blocks.erase(it);
        auto pos = std::find_if(blocks.begin(), blocks.end(),
                [after](const std::unique_ptr<QoreIRBasicBlock>& p) { return p.get() == after; });
        if (pos == blocks.end()) {
            blocks.push_back(std::move(ptr));
            return;
        }
        blocks.insert(pos + 1, std::move(ptr));
    }

    QoreIRValue createValue() {
        QoreIRValue value(next_value_id++);
        if (value_facts.size() <= value.id) {
            value_facts.resize(static_cast<size_t>(value.id) + 1);
        }
        return value;
    }

    //! Attach facts to an SSA value.
    //! @param value SSA value to annotate
    //! @param facts facts valid at the value's definition point
    void setValueFacts(QoreIRValue value, const QoreIRValueFacts& facts) {
        if (!value.isValid()) {
            return;
        }
        if (value_facts.size() <= value.id) {
            value_facts.resize(static_cast<size_t>(value.id) + 1);
        }
        value_facts[value.id] = facts;
    }

    //! Return facts attached to an SSA value.
    //! @param value SSA value to query
    //! @return facts for @p value, or nullptr when no fact slot exists
    const QoreIRValueFacts* getValueFacts(QoreIRValue value) const {
        // an outlined helper's instructions keep the values of its coordinator, and their facts
        const std::vector<QoreIRValueFacts>& facts = value_facts_owner ? value_facts_owner->value_facts : value_facts;
        return value.isValid() && value.id < facts.size() ? &facts[value.id] : nullptr;
    }

    const std::string& getDisplayName() const {
        return display_name;
    }

    static std::string deriveDisplayName(const std::string& n_name) {
        size_t pos = n_name.find('@');
        return pos == std::string::npos ? n_name : n_name.substr(0, pos);
    }

    //! @return true if direct parameter passing is enabled and no parameter local is closure-captured
    bool isDirectParamsRuntimeSafe() const;

    //! Returns the LLVM symbol of the AOT-compiled body that owns this function's expression slots
    /** An AOT outlined helper (function-body regions and init-expression operands, see
        design/aot-function-outlining.md) runs with its owner's slot map and context, so the per-slot symbols that its
        code references, such as the dispatch functions of the closures that it creates and calls, are named after
        and defined with the owner (compileAOTClosureBodiesForOwner()), not after the helper.
    */
    const std::string& getAOTSymbolOwner() const {
        return aot_symbol_owner.empty() ? name : aot_symbol_owner;
    }

    std::string name;
    std::string display_name;
    //! the LLVM symbol of the AOT body whose slot map this function uses, when it is an outlined helper
    /** Empty for every other function; see getAOTSymbolOwner().
    */
    std::string aot_symbol_owner;
    //! Transient native helper signature, set only when the helper releases one of its owner's root locals.
    bool takes_body_entry_location = false;
    //! the helpers of a function split before its JIT compilation (qore_jit_split_function(), qore#6379)
    /** Owned by the coordinator, the private copy of the function's IR, as long as the native code compiled from them
        exists (see UserVariantBase::jit_owned_ir)
    */
    std::vector<std::unique_ptr<QoreIRFunction>> jit_split_helpers;
    //! the locals that the JIT code of the coordinator of a split function instantiates at its entry and uninstantiates
    //! at its exits, in their declaration order (qore#6379)
    /** The IR-only locals that a helper shares with its coordinator are on the runtime stack in both, and the wrapper of
        the native code (UserVariantBase::evalTiered(), execJITWithDeopt()) instantiates only the body locals that the
        published IR keeps there: the coordinator instantiates these itself, and the coordinator and the helpers read
        them as pre-instantiated locals
    */
    std::vector<LocalVar*> jit_entry_runtime_locals;
    //! the body locals that the wrapper of the native code of a function split before its JIT compilation
    //! instantiates: the published IR's ast_visible_body_locals, copied to the private copy that the split transforms
    //! (qore#7994)
    /** qore_jit_split_function() takes the coordinator's entry locals from it, so that the locals that the split code
        reads on the runtime stack are instantiated by exactly one of the two whatever the private copy's own
        classification of its locals is (the private copy is optimized apart from the published IR)
    */
    std::vector<LocalVar*> jit_wrapper_body_locals;
    //! the count of the on_block_exit handlers lowered for this function; numbers their names deterministically
    uint32_t handler_name_seq = 0;
    //! Source QoreFunction this IR was lowered from; for the thread that lowers or runs the function's code only
    /** The function object of a closure is freed with the code that parsed it, also while its Program lives (the code
        of an Expression, for example), while a queued background compile keeps only the variant and this IR: the
        compile thread must not read it.  What the compile needs of it is recorded here by setSource().
    */
    const QoreFunction* source_qf = nullptr;
    //! Exact source variant this IR was lowered from. Direct-call
    //! self-recursion detection must compare this value, not only
    //! source_qf, because overloads in the same QoreFunction family
    //! share source_qf but are different callable targets.
    const AbstractQoreFunctionVariant* source_variant = nullptr;
    //! The class context of the code of \a source_qf, recorded by setSource(); see qore_ir_function_class_context()
    const qore_class_private* source_class_ctx = nullptr;
    //! The top-level StatementBlock this IR was lowered from (issue #5352).
    //! Baked into the JIT debug-step hook as the `blockStatement` context passed
    //! to the debugger onStep callback.  Only valid/used for in-process JIT
    //! lowering (the program is fixed); AOT does not emit the hook.
    const StatementBlock* source_statement_block = nullptr;
    //! The parse options that all of the code runs with, if known (\c run_parse_options_known)
    /** Recorded by the lowering of the body or of the top-level code, so that a background compile does not read the
        statements; code whose options change inside has none.  See qore_ir_call_keeps_parse_options()
    */
    QoreParseOptions run_parse_options;
    //! True if \c run_parse_options is known
    bool run_parse_options_known = false;
    //! Address of the owning program's attached-debugger pointer slot
    //! (qore_program_private::getAttachedDebugProgramAddr()), used as the inline
    //! gate for the JIT debug-step hook.  Null in AOT mode / when unavailable.
    void* source_dpgm_addr = nullptr;
    //! True if the lowering emits a QoreIROpcode::DebugStatement before every statement although no
    //! debugger gate address is available (#5558)
    /** Set for AOT lowering of a Program that can be debugged: AOT native code has no step hooks (see
        QoreIRToLLVM::emitDebugStepHook()), but the IR is also serialized as the function's source-stripped debug IR,
        which the IR interpreter runs once a debugger is attached (UserVariantBase::materializeAOTDebugIR()).  The
        serialized instructions carry no statement pointer and are resolved from their source locations against the
        Program's statement index at runtime.
    */
    bool emit_debug_statements = false;
    //! AOT native variant lowering leaves out edges that only a debugger can take.
    bool native_throw_terminates = false;
    //! The interpreter graph has a source throw with a dismissal-only fallthrough.
    bool has_throw_dismissal = false;
    //! Source functions with that fallthrough own a separately lowered graph for native compilation.
    std::unique_ptr<QoreIRFunction> native_throw_body;
    const QoreIRFunction& nativeBody() const { return native_throw_body ? *native_throw_body : *this; }
    //! Last number assigned to a statement and its fallthrough point during lowering.
    uint32_t next_dismiss_id = 0;
    //! True if the lowering keeps the calls of the functions that it otherwise makes pseudo-method instructions of
    //! (substr(), index(), rindex() and the one-argument string functions; qore#7733)
    /** Set for the separately lowered debug IR of AOT code (see aotLowerUnrewrittenDebugIR() in QoreAOT.cpp): such an
        instruction holds the function call as its expression, which the serialized IR does not keep, so the IR
        interpreter would run the pseudo-method and its exceptions would have the pseudo-method's frame.
    */
    bool lower_call_forms_for_debug_ir = false;
    //! True if serialized IR needs different call forms or the debugger fallthrough of a source throw.
    /** The AOT compiler then lowers the function's debug IR separately (qore#7733).
    */
    bool needs_separate_debug_ir = false;
    //! Returns true if the step events of the function get the paths of a debugger's flow requests (#6201)
    /** Only the debug IR of AOT code has them (QoreIRDebugFlowTargets): new calls of it run that IR in the IR
        interpreter while a debugger is attached (UserVariantBase::materializeAOTDebugIR()).  Code lowered from the
        parse tree has step events without paths: its new calls run on the AST interpreter while a debugger is
        attached (UserVariantBase::evalTiered()), so only frames that were already running when the debugger
        attached run it under a debugger; the IR interpreter takes a return request there through the runtime unwind
        and ignores a break or a continue, and native code ignores all three (see design/debug-flow-edges.md)
    */
    bool hasDebugFlowPaths() const {
        return emit_debug_statements;
    }
    //! true for the body of an on_exit, on_success or on_error handler lowered to an IR function of its own
    /** A debugger's request at a step event of the handler whose path leaves the function ends the handler and is
        reported to the frame that runs it (QoreIRDebugFlowTargets::leavesFunction(), qore_ir_set_handler_flow()), as
        the AST interpreter's block takes the request of its last handler run (StatementBlock::execIntern());
        not serialized: the IR of a handler is known to the frame that runs it
    */
    bool handler_body = false;
    //! the code of the handler if this is the body of one lowered from the source, otherwise nullptr
    /** Only compared, never read: it is the same for every IR function of the handler (the function is lowered again
        for the JIT compiler and for the debugger) and in the AST interpreter, see getHandlerIdentity(); not serialized
    */
    const void* handler_code = nullptr;

    //! Returns what identifies the handler that this function is the body of (see QoreExitBlockStackHelper)
    const void* getHandlerIdentity() const {
        return handler_code ? handler_code : this;
    }

    //! true while qore_ir_optimize() is still to run on the function: computeSlotIdsAndEmbed() leaves the release
    //! checks to it, which prunes them with the facts that it refines (qore#6072, qore_ir_prune_release_checks());
    //! the pruning gives handlers and converts checks, which a later run cannot undo
    bool defer_release_check_prune = false;
    bool has_generic_add_assign = false;  //!< Collected during slot setup for the final local append analysis.
    //! the values of the += of a plain int or float local with an int or float operand in a loop that keeps its
    //! state (QoreIRLowering::loopPlusEqualsByType()): the result of its general operation (LValuePathCompound,
    //! AddAssignAny or its Invoke form), which runs no code on these values; and the element reads (ListGetValue) of
    //! such loops of functional operators whose element type cannot hold an object; read only by the debug check of
    //! such loops
    std::unordered_set<uint32_t> stable_loop_changes;
    //! Owning program of this lowered IR function. Used by the per-Program background
    //! JIT-compile drain (QoreJIT::waitForBgCompileQueue(QoreProgram*)) to cancel/await
    //! only the compiles referencing a Program being torn down. Set unconditionally at
    //! lowering (independent of the #5352 debug context above). Null for AOT.
    QoreProgram* pgm = nullptr;
    //! true if the code of the function always runs with the class context \a static_class_ctx and with \a pgm as
    //! the current Program of its thread (issue #5824)
    /** Known for top-level code (no class context), plain functions (none) and normal and static methods and
        destructors (the class of the method), and for the functions lowered as part of one of them; not for
        constructors and copy methods (an imported class runs them in its own class context), closures (a closure
        created in a method runs in the Program of its object) and code compiled ahead of time, which the
        call-target cache test then reads from the thread (QoreCallTargetCheckCache)
    */
    bool static_call_context = false;
    //! the class context of the code of the function, if \a static_call_context
    const qore_class_private* static_class_ctx = nullptr;
    //! the ID of \a pgm, taken when it is set: a background compile checks that the Program with this ID is still
    //! the one at \a pgm, as a deleted Program's address can be reused (see QoreJIT::enqueueBgCompile())
    qore_program_id_t pgm_id = 0;
    //! the owner of the native code compiled from this function when it is not \a pgm: the generic specialization
    //! (QoreSpecializedIR) whose code is removed when the specialization is freed; the code of a function with
    //! neither stays in the JIT for the life of the process (see QoreJIT::releaseCodeOwner())
    const void* jit_owner = nullptr;
    std::vector<std::unique_ptr<QoreIRBasicBlock>> blocks;

    //! Transient SSA facts used by IR optimization and native lowering.
    /** AOT persists the optimized instruction stream; deserialized functions
        can conservatively operate without these facts. */
    std::vector<QoreIRValueFacts> value_facts{1};
    //! the function whose value facts are those of this one: the coordinator of an outlined helper
    /** The facts carry the semantics of the values, not only optimizations: a value with a native representation has
        no owner in the statement that reads it, and the IR forwards it to later statements (qore#7372); without the
        facts, the helper's native code read such a value from a local as a value borrowed from it, which a later write
        to the local released before its use.  The coordinator outlives the lowering of its helpers (AOT and JIT,
        qore#6379)
    */
    const QoreIRFunction* value_facts_owner = nullptr;

    //! LoadLocal values positively proven assigned and exact boxed by CFG analysis.
    /** This is intentionally separate from value_facts: parse-derived facts can
        reflect a declared type without proving that an lvalue is currently
        assigned. Transient AOT shortcuts that omit NOTHING guards require this
        stronger proof. */
    std::unordered_set<uint32_t> exact_assigned_boxed_local_loads;
    //! Plain local reads (LoadLocal values) whose values a map-select's or a hash map-select's predicate borrows
    /** The read itself, or the operand of an object cast or an incoming value of a Phi that gives the predicate's value
        (o, cast<*Obj>(o), o ?? o); the operator releases such a read right after the predicate's conversion to a bool,
        and releasePlainLocalReadsBeforeWrites() removes that release when it cannot be observed (qore#8093,
        qore#8125) */
    std::unordered_set<uint32_t> elidable_predicate_reads;
    //! Enforced declared value type for each exact assigned boxed local load.
    std::unordered_map<uint32_t, const QoreTypeInfo*>
        exact_assigned_boxed_local_types;

    // Maximum value ID assigned in this function (used to right-size value vector in interpreter)
    uint32_t max_value_id = 0;

    // Maximum local variable slot ID (used to right-size locals array in interpreter)
    // Maps LocalVar* pointers to their slot IDs for flat array access instead of hash maps
    uint32_t max_local_slot_id = 0;

    // For handler IR functions: number of slots inherited from parent function
    // Slot IDs 0..parent_slot_count-1 come from the parent, rest are handler-own
    // At runtime, parent's local values are copied into these inherited slots
    uint32_t parent_slot_count = 0;

    //! For handler IR functions: the parent-slot locals that the handler declares itself
    /** The lowering of a handler records the locals of the handler code (including those of its nested handlers),
        which it does not mark pre-instantiated (closure-bound ones since qore#5653, the others since #6002), and the
        IR serialization writes their slots (from QORE_AOT_HANDLER_OWN_LOCALS_VERSION), so that a handler read from
        serialized IR gets the same pre-instantiated locals (see restoreHandlerPreInstantiatedLocals()).
    */
    std::unordered_set<const LocalVar*> handler_own_locals;

    //! True if handler_own_locals is the set that the lowering gave (lowered IR, or IR read from an artifact that
    //! records it)
    bool handler_own_locals_known = false;

    //! For an AOT coordinator: the closure-bound locals whose scope instructions are in its outlined helpers
    /** A local that several outlined regions share stays in the coordinator's all_body_locals, whose exit cleanup pops
        its closure variable if it is still on the stack; the helpers push and pop it where its scope begins and ends,
        so the coordinator does not push it at its entry as a closure-bound local without a scope of its own
        (QoreIRToLLVM::emitLocalInstantiation(); qore#8607)
    */
    std::unordered_set<const void*> outlined_scoped_locals;

    // Mapping of LocalVar* pointers to their slot IDs (computed during IR analysis)
    // Used by the IR interpreter to convert unordered_map lookups to direct array access
    std::unordered_map<const LocalVar*, uint32_t> local_var_slots;

    //! The self local resolved by computeSlotIdsAndEmbed(), including the name fallback of deserialized IR.
    /** Immutable with the published slot map; nullptr also caches the absence of self, so calls of ordinary
        closures do not scan every local name on every invocation.  Recomputed when slot IDs are rebuilt. */
    LocalVar* self_local = nullptr;

    //! Reserve a stable local slot before full IR lowering is complete.
    /** Block-level on_exit handler compilation can compute and inherit parent
        slot IDs while the parent function is still being lowered.  Signature
        locals and other pre-instantiated locals must therefore have stable
        slots before nested block lowering can trigger handler compilation.
        @param lv the local variable to reserve a slot for; ignored if null or
        already reserved */
    void reserveLocalSlot(const LocalVar* lv) {
        if (!lv || local_var_slots.find(lv) != local_var_slots.end()) {
            return;
        }
        uint32_t next_slot = local_var_slots.empty() ? 0 : max_local_slot_id + 1;
        local_var_slots[lv] = next_slot;
        max_local_slot_id = next_slot;
    }

    // Mapping of param index → slot_id (built during IR lowering).
    // Used by IRDirectParams to pre-populate the slot cache from caller-provided
    // values, bypassing TLS instantiate/eval/uninstantiate round-trip.
    std::unordered_map<int, uint32_t> param_slot_ids;

    // Mapping of param index → LocalVar* (built during IR lowering).
    // Used to access parameter type information during direct param processing.
    std::unordered_map<int, const LocalVar*> param_local_vars;

    //! True when all params are IR-only (not accessed by AST expression trees,
    //! not closure-captured, not reference-typed) AND no argvid is needed.
    //! When true, callers can use IRDirectParams to skip TLS entirely.
    bool direct_params_eligible = false;
    //! True if a parameter of the function takes its argument over (qore_ir_compute_param_take_over())
    /** The storage of such a parameter is as for any other parameter (IR-only, a fast entry): a call that gives none
        of its arguments is made as before.  The IR interpreter does not inline a call of such a function from a call
        that can give it a temporary argument (QoreIRInstruction::interpreter_gives_call_args; the code instantiated
        for GIVEN for closures): the call path makes it, whose binding of the parameters takes the given references
        over (issue #5958; see design/param-take-over.md).  Declared after direct_params_eligible, in the padding
        before the next member, so that the layout of the function does not change
    */
    bool param_take_over = false;
    //! Whether a parameter of the function takes its argument over, also for IR made from an AOT image, which does not
    //! set param_take_over: 0 if not computed yet, 1 if none does, 2 if one does; set before the IR is published for
    //! its variant (qore_ir_compute_param_take_over(), UserVariantBase::setCachedIR()) and read by the code generation
    //! of the calls of the function (see qore_ir_fast_entry_refuses_given_args() in QoreIRToLLVM.cpp); reset to 0 by
    //! every change of the write inventories that it is computed from (computeIROnlyLocals(), the scalar replacement
    //! of containers), which is made only before the IR is published, in the padding after param_take_over
    std::atomic<int8_t> take_over_params_state{0};

    // Set of LocalVar* pointers that are already instantiated by the caller
    // (tiered compilation: params from setupCall(), argvid/selfid from evalTiered(),
    // and AST-visible body locals from the statement tree).  IR-only body locals
    // are intentionally excluded so the JIT can keep them in LLVM allocas
    // without runtime local-stack traffic.
    std::unordered_set<const void*> pre_instantiated_locals;

    // Cached LocalVar* set for fast iteration in evalTiered() without per-call allocation.
    // Populated in attemptIRLowering() with the same sources as pre_instantiated_locals.
    std::unordered_set<const LocalVar*> pre_instantiated_cache;

    // Cached pre-instantiated set (params + argvid + ast_visible_body_locals)
    // This is built once during IR lowering and reused on every call.
    // selfid is handled separately since it's conditional on (self && selfid).
    // Set only with setCachedPreInstantiated(), which builds cached_pre_instantiated_probe from it (qore#6627); the
    // set is not changed afterwards, only replaced
    const std::unordered_set<const LocalVar*>* cached_pre_instantiated = nullptr;

    //! The locals of cached_pre_instantiated in an open-addressing table keyed by their declaration numbers, which the
    //! IR interpreter probes for each local of a call instead of hashing into the std::unordered_set (qore#6627,
    //! qore#7924); built with the set, by setCachedPreInstantiated(), and so always holding the same locals
    QoreIRLocalProbeSet cached_pre_instantiated_probe;

    //! Replaces cached_pre_instantiated (which is deleted) with \a set, owned by the function from now on, and builds
    //! cached_pre_instantiated_probe from it, keyed by the locals' declaration numbers (qore#7924)
    /** Strong guarantee (QoreIRLocalProbeSet::replaceSet()): the table is built before anything is replaced, so if an
        allocation fails, std::bad_alloc is thrown, \a set is deleted, and the previous set and its table are
        unchanged.

        Defined in QoreIRInterpreter.cpp, as it reads the locals' declaration numbers and this header only declares
        LocalVar
    */
    DLLLOCAL void setCachedPreInstantiated(std::unordered_set<const LocalVar*>* set);

    //! Sets the function and the variant that the IR is lowered from, and records the class context of their code
    /** Called by the thread that lowers the function, before the lowering, while the function object exists: the class
        context is read later by the background compile, when the function object of a closure can be freed already.

        Defined in QoreIRAnalysis.cpp, as this header only declares the types
    */
    DLLLOCAL void setSource(const QoreFunction* qf, const AbstractQoreFunctionVariant* variant);

    //! The locals whose values the native code of the AOT-compiled function keeps in native storage, with their
    //! QORE_AOT_LOCAL_SLOT_NATIVE_* flags (see QoreAOTBinary.h)
    /** Set when the standard entry of the function is lowered in AOT mode (QoreIRToLLVM::lowerFunction()), from the
        locals that the lowering keeps out of the stack of local variables, and written to the function's local slot
        records (extractAOTSlotIdentities()), so that get_local_vars() and set_local_var_value() can refuse them
        (issue #5890); empty otherwise.
    */
    mutable std::unordered_map<const void*, uint8_t> aot_native_local_flags;
    //! Locals whose value the standard AOT entry owns. The availability flags above also describe optimized-away
    //! writes and locals that the code caches while continuing to assign their runtime variable.
    mutable std::unordered_set<const void*> aot_private_body_locals;
    //! The root declarations of a body compiled with private AOT storage. A null list keeps the original
    //! runtime storage for code with access to debugger functions and for entries without scope information.
    const LVList* aot_private_root_scope = nullptr;

    // Return type info for the function (populated in attemptIRLowering()).
    // Used by Return opcode lowering in QoreIRToLLVM to apply type coercion.
    const QoreTypeInfo* return_type_info = nullptr;

    //! Concrete receiver type used when this IR function is specialized for a generic class instantiation
    const QoreTypeInfo* specialization_receiver_type_info = nullptr;

    //! Concrete method/function type arguments used when this IR function is specialized for a generic call
    QoreTypeParamInstantiation specialization_type_param_instantiation;

    bool hasTypeSpecialization() const {
        return specialization_receiver_type_info || !specialization_type_param_instantiation.empty();
    }

    const QoreTypeInfo* specializeType(const QoreTypeInfo* ti) const {
        return hasTypeSpecialization()
            ? qore_substitute_type_params_if_needed(ti, specialization_receiver_type_info,
                specialization_type_param_instantiation.empty() ? nullptr : &specialization_type_param_instantiation)
            : ti;
    }

    // Owned source location objects for AOT-deserialized instructions.
    // In JIT mode, inst->loc points into the parse tree (owned elsewhere).
    // In AOT mode, the parse tree doesn't exist, so these are allocated here
    // and inst->loc is set to point into this vector.
    // Uses raw pointers because QoreProgramLocation is forward-declared here.
    std::vector<QoreProgramLocation*> owned_locations;

    // All body locals from the statement tree (top-level + all nested blocks
    // from fully-lowered statements: if/for/while/try/switch).
    // Used by evalTiered() to instantiate/uninstantiate all locals before/after
    // IR or JIT execution, so that AST Invoke callbacks can find them on the
    // thread-local variable stack.
    std::vector<LocalVar*> all_body_locals;

    //! Enclosing statement for a local's destruction on unwinding. A function-body local uses the caller's statement.
    std::unordered_map<const LocalVar*, const QoreProgramLocation*> local_unwind_locations;

    //! True for a mapped function-root local that finalizes at the saved caller statement.
    bool releasesLocalAtCaller(const LocalVar* var) const {
        auto it = local_unwind_locations.find(var);
        return it != local_unwind_locations.end() && !it->second;
    }

    // Subset of all_body_locals that are NOT IR-only: must be pre-instantiated by
    // evalTiered() so AST Invoke callbacks can find them on the thread-local stack.
    // Populated by computeIROnlyLocals() after ir_only_locals is determined.
    std::vector<LocalVar*> ast_visible_body_locals;

    //! True if every call of the function needs a frame of its own on the thread-local variable stack
    /** Set when the function is lowered for a Program that allows the debugger (PO_ALLOW_DEBUGGER), whose code can
        call get_local_vars() and set_local_var_value(), which find the local variables of a call by the frames on
        that stack also while no debugger is attached; a call of the function is then neither inlined nor made
        through a fast entry that pushes no frame, and its frame has \c argv and \c self also when the code does not
        use them (UserVariantBase::getIRContextFlags()).  The decision is made when the function is lowered and when a
        call site is compiled or first made, so that no call pays for it.
    */
    bool needs_call_frame = false;

    //! true if the code of the function runs in a Program that allows the debugger, so that the code that it calls
    //! (a callee, or a destructor that a release runs) can replace its locals and parameters by name with
    //! set_local_var_value()
    /** The execution tiers then read the variables again after such code, as they read them again after a debugger's
        step event: the JIT creates the reload epoch of the function at its entry, and the IR interpreter and the JIT
        reload the locals after a release that can run a destructor (qore#7646)
    */
    bool reflective_frame = false;

    // Set of LocalVar* (as void*) that are only accessed by LoadLocal/StoreLocal
    // in fully-lowered IR code — never referenced by Invoke expression subtrees,
    // delegate-to-AST statements, or closure captures.  For these locals, the LLVM
    // lowering can skip qore_rt_assign_local (runtime sync) and reloadLocalFromRuntime
    // (reload after calls), since no AST callback will ever look them up.
    std::unordered_set<const void*> ir_only_locals;

    // Locals kept AST-visible because a direct hash/list element store can
    // perform COW assign-back through the runtime local stack. Optimizations
    // that eliminate every such store can combine this with the AST-reference
    // inventory to identify otherwise IR-only containers.
    std::unordered_set<const void*> cow_container_locals;

    // Locals kept AST-visible because structured lvalue paths access the
    // runtime local stack. Scalar replacement can eliminate simple exact
    // aggregate paths after proving that every path operation is local.
    std::unordered_set<const void*> lvalue_path_locals;

    // Locals kept AST-visible because a weak (":=") or an opaque ("@=") store assigns them through
    // LValueHelper, which resolves the variable on the runtime local stack.
    // LocalVar::getLValue() fails for a local that was never instantiated
    // there, so an IR-only weak store target would abort execution.
    std::unordered_set<const void*> weak_store_locals;

    // Locals assigned in AssignmentMode::Element: the variables of foreach loops, which are assigned each element as
    // it is, so that a weak reference stays a weak reference.  Such a local can be IR-only: its value cache then
    // holds the weak reference, and a read of the cache gives its target (see IRLocalSlotCache in
    // QoreIRInterpreter.cpp and QoreIRToLLVM::loadLocalCacheValue()).
    std::unordered_set<const void*> element_store_locals;

    // Locals assigned by a StoreLocal instruction anywhere in the IR.  Together with the
    // lvalue/COW/weak inventories above this is the complete write set: every other mutation
    // form reaches a local through the runtime local stack, which already keeps it
    // AST-visible.  Needed because only a *write* to a reference-capable local is unsafe on
    // the private (runtime-stack-free) path — a read yields the dereferenced value either way.
    std::unordered_set<const void*> stored_locals;

    //! Locals assigned a value that can be a reference (see computeReferenceStoreLocals())
    /** A reference reaches a local of no reference type not only from <tt>\var</tt> in the same function: it can
        be the element of a container (<tt>auto r = h.r</tt> where \c h.r holds a reference), the value a call
        returns, or the operand of a phi of such values; such a local then reads and writes the referenced lvalue,
        and localMayHoldReference() is true for it.  The assignments in the on_block_exit handlers of the function
        count as those of the function (qore#9848).
    */
    std::unordered_set<const void*> reference_store_locals;

    //! The values known never to be a reference, indexed by value id (1 if known; see computeReferenceStoreLocals())
    /** A value not marked here can be a reference (or is not known, as the value of a parameter); the engines use it
        to skip checking a value stored to a local that can hold a reference
    */
    std::vector<uint8_t> non_reference_values;

    //! Returns true if a value is known never to be a reference (see non_reference_values)
    bool valueNeverReference(QoreIRValue value) const {
        return value.isValid() && value.id < non_reference_values.size() && non_reference_values[value.id];
    }

    //! Locals in reference_store_locals that keep their value in IR storage, as IR-only locals do
    /** A body local that would be IR-only but for a store of a value that can be a reference: the reference it holds,
        if one arrives, is the value in its storage (the slot of the IR interpreter, the native cache), and a read
        reads the referenced lvalue (qore_local_reference_eval()) and a store that is not its declaration assigns it,
        as a variable on the runtime stack holding the reference reads and assigns it.  These locals are not in
        ir_only_locals, so that the IR optimizations keyed on that set, which take an IR-only local's storage to be
        its value, leave them alone; the engines store them as IR-only locals (see hasIRStorage()).  Objects held in
        reference_slot_locals do not take a QoreObject::realRef() (unlike real_reference_locals), so objects in a
        reference cycle are collected once the cycle leaves scope.
    */
    std::unordered_set<const void*> reference_slot_locals;

    //! Body locals whose type names a class that keep their value in IR storage, marked with a real reference
    /** A local variable on the runtime stack marks the object it holds with a real reference
        (check_lvalue_object_in_out()): the collector takes an object with real references to be reachable from a
        stack and makes no collection decision when another reference to it is released.  IR storage (the slot of the
        IR interpreter, the native cache) holds a plain reference, so an object in a recursive graph held only by IR
        storage made the collector decide at every release of a reference to it (a loop pushing objects that refer to a
        Queue to the Queue held by such a local ran 1.5 times the instructions).  The engines give the object held by
        one of these locals a real reference of its own (QoreObject::realRef()), taken when the local is assigned the
        object and released when it is assigned another value, when its scope ends and when the function is left, so
        that the object has a real reference exactly while the local holds it, as for a variable on the runtime stack
        (see qore_ir_real_slot_set()).  These locals are not in ir_only_locals, so that the IR optimizations keyed on
        that set, which take an IR-only local's storage to be its value, leave them alone; the engines store them as
        IR-only locals (see hasIRStorage()).  Parameters stay on the runtime stack.
    */
    std::unordered_set<const void*> real_reference_locals;

    //! IR-only body locals of no type (auto, any, no type declared) whose object, when they hold one, has a real
    //! reference from their IR storage
    /** As for real_reference_locals, the object such a local holds is marked with a real reference while the local
        holds it, so that releasing another reference to an object in a recursive graph that the local holds needs no
        collection decision.  These locals stay in ir_only_locals, so the IR optimizations keyed on that set keep
        applying to them: the value is checked at run time, and only an object is marked (a store releases the value
        it replaces with its mark, as a release of the storage does; see qore_rt_object_slot_replace() and
        qore_rt_element_local_replace_real()).  Every write to the storage of such a local goes through those helpers
        (or IRLocalSlotCache::set()/release() in the IR interpreter); the writes that bypass the store of a value
        (fused int updates, in-place string appends and list pushes, typed foreach) never replace an object: they apply
        to int and string locals, and to a local holding a list.  Parameters are not marked.
    */
    std::unordered_set<const void*> real_reference_ir_only_locals;

    //! Body locals that would be IR-only but for a remove of the local itself, which keep their value in IR storage
    /** The remove of a body local itself (\c remove x) is an lvalue path operation, which the engines make on the
        local's IR storage: they move the value out of the storage and leave it without a value, as the AST interpreter
        moves it out of the variable (qore_ir_remove_storage_value(), qore#7791).  These locals are not in
        ir_only_locals, so that the IR optimizations keyed on that set, which take an IR-only local to be read and
        written only by the instructions of locals (LoadLocal, StoreLocal), leave them alone; the engines store them as
        IR-only locals (see hasIRStorage()).  Such a local of no type is in real_reference_ir_only_locals too.
    */
    std::unordered_set<const void*> remove_slot_locals;

    //! Returns true if the object a local holds has a real reference from its IR storage (see real_reference_locals
    //! and real_reference_ir_only_locals)
    bool hasRealReferenceStorage(const void* key) const {
        return real_reference_locals.count(key) || real_reference_ir_only_locals.count(key);
    }

    //! Returns true if a local keeps its value in IR storage only and has none on the runtime stack
    bool hasIRStorage(const void* key) const {
        return ir_only_locals.count(key) || reference_slot_locals.count(key) || real_reference_locals.count(key)
            || remove_slot_locals.count(key);
    }

    // Locals referenced by AST expression subtrees retained in otherwise
    // lowered IR. This metadata lets native fast-entry eligibility distinguish
    // an unused synthetic method self local from one that still requires TLS.
    std::unordered_set<const void*> ast_referenced_locals;

    //! The locals of this function that its on_block_exit handlers reach only through the IR instructions of locals
    /** Such a local can be IR-only: a handler that runs inline on a normal exit uses the function's own storage, the
        IR interpreter's handler frame inherits the slots of the function and writes back those that it changes, and the
        native code publishes the local on the runtime stack only while handlers run out of line (on an exception, a
        thread_exit or a return from a handler) (#5951).  A local that a handler reaches through an AST expression, or
        that a handler delegating a statement to the AST or without IR references, is in ast_referenced_locals instead,
        and so is one that a handler assigns on the runtime stack, such as the container of an element store (qore#9848).
        Computed by computeIROnlyLocals().
    */
    std::unordered_set<const void*> handler_ir_locals;

    // AST-visible locals excluding structured COW stores and lvalue paths.
    // Fixed aggregate scalar replacement uses this narrower inventory to prove
    // that eliminating all structured operations removes runtime-stack access.
    std::unordered_set<const void*> non_structured_ast_referenced_locals;

    //! Returns true when a local requires visibility through the runtime stack.
    //! The split inventories let scalar replacement reason about structured
    //! container operations without weakening general fast-entry safety.
    //! @param key local variable identity
    //! @return true if the local is visible to retained AST execution
    bool isAstVisibleLocal(const void* key) const {
        return ast_referenced_locals.count(key)
            || cow_container_locals.count(key)
            || lvalue_path_locals.count(key);
    }

    // True when delegate-to-AST statements or an unknown AST node prevent an
    // exact local-reference inventory.
    bool has_opaque_ast_local_access = false;

    // True when lowered IR reads or writes the synthetic method `self` local
    // as a value rather than only accessing members through self helpers.
    bool has_explicit_self_local_access = false;

    //! Runtime call-context requirements derived from final IR.
    struct ContextUsage {
        bool argv = false;
        bool self = false;
    };

    // Total number of unique locals referenced by LoadLocal/StoreLocal/UninstantiateLocal.
    // Used with ir_only_locals.size() to determine if ALL locals are IR-only
    // (enabling reloadAllLocalsFromRuntime to be skipped entirely).
    size_t total_local_count = 0;

    //! the parameters of the function (LocalVar*, as void*) that nothing in it can reach (qore#8015)
    /** No IR instruction, AST expression, handler (on_exit, on_error, on_success) or closure reads, writes or takes a
        reference to the parameter, and the function delegates no statement to the AST interpreter, has no AST node
        that the walks do not know and creates no reference (\var): the parameter's value is never observed in the
        body, so a caller can pass a value of a narrower container type than the parameter's, which a body that
        reads it could observe (a store into a no-narrow local compiled without the strip of the value's type).
        Filled by computeIROnlyLocals(); meaningful only once unreferenced_params_computed is true
    */
    std::unordered_set<const void*> unreferenced_param_locals;

    //! true once computeIROnlyLocals() has filled unreferenced_param_locals
    bool unreferenced_params_computed = false;

    //! the parameters of the type hash<auto> or list<auto> (LocalVar*, as void*) whose every use is a read that cannot
    //! tell a container with a complex type from a plain one (qore#8015, step 2b)
    /** Binding a hash<auto> or list<auto> parameter converts nothing, so a call can pass a narrower container
        (hash<string, int>) as it is when the body only reads it: every use of every value loaded from the parameter is
        one of a short list (qore_ir_collect_insensitive_read_params()), the parameter is not stored, written through
        an lvalue path, captured, referenced, seen by a handler or the AST, or weakly assigned, and no Phi, call,
        return, copy or other use takes the value.  Filled by computeIROnlyLocals() with unreferenced_param_locals
    */
    std::unordered_set<const void*> insensitive_read_param_locals;

    // Map from call instruction pointer → set of LocalVar* live immediately after
    // Used by liveness analysis to determine which locals need reloading after each call
    std::unordered_map<const QoreIRInstruction*, std::unordered_set<const LocalVar*>>
        live_locals_after_call;

    //! Compute slot IDs for local variables and embed them into instructions.
    //! Also computes max_value_id for right-sizing the interpreter value vector.
    //! Must be called after IR lowering and verification, before execution.
    void computeSlotIdsAndEmbed();

    //! Embeds QoreIRLocalInstruction::is_closure into the instructions that access locals
    /** computeSlotIdsAndEmbed() embeds it with the slot IDs; the AOT top-level code, whose local slots are those that
        buildAOTSlotMap() gives it, as when the runtime rebuilds its context, embeds it alone: the LLVM lowering pops a
        closure-bound block local by this flag, and treats a local without it as a plain one (#5869)
    */
    void embedLocalClosureFlags();

    //! Analyze all instructions to classify locals as IR-only vs AST-visible.
    //! Must be called after IR lowering completes but before LLVM lowering/execution.
    void computeIROnlyLocals(bool aot_method = false);

    //! Collects the locals that the on_exit, on_error and on_success handlers of the function reference
    /** as computeIROnlyLocals() does to keep them on the runtime stack: the handlers' statements and their IR

        @return false if a handler has code whose locals cannot be collected, in which case any local can be
        referenced
    */
    bool collectHandlerLocals(std::unordered_set<const void*>& locals) const;

    //! Collects the locals that the handler of an on_exit, on_error or on_success instruction references
    /** its statements and its IR, as collectHandlerLocals() does for every handler of a function

        @return false if the handler has code whose locals cannot be collected, in which case any local can be
        referenced
    */
    static bool collectOnBlockExitLocals(const QoreIROnBlockExitInstruction& obe,
        std::unordered_set<const void*>& locals);
    //! Collects the locals of this compiled handler and its statement tree, including nested handlers.
    /** @return false when part of the handler can access unknown locals */
    bool collectHandlerBodyLocals(const StatementBlock* code, std::unordered_set<const void*>& locals) const;

    //! Releases a read of a local after its last use when the statement writes the local later
    /** A read of a plain local (qore_ir_is_plain_local_read(), in a function that creates no reference; its storage
        can be IR-only or AST-visible) holds a reference of the frame until the statement's DiscardTemps, while the
        AST interpreter borrows the value from the variable; the difference can be observed only if the statement
        writes the variable after the read, which then destroys
        the value in the AST interpreter: f((o,)) + (o = NOTHING) + mark(), o.n + (o = NOTHING) + mark().  For such
        a read whose uses are all later in its block and only take values from it (MakeList, MakeHash,
        MakeHashConstKeys, HashKeyAccess, AddAny; not a slice, which the AST interpreter iterates from the
        sequence as the source of a functional operator), ReleaseOwnedTemp is inserted after its last use when the
        statement can write the local later, in the read's block or in a block the statement continues in (a try
        block, &&, || and ?: split a statement into blocks); a read used as a call argument is
        released when the call returns instead (see the IR interpreter's buildValueUseCounts()).  The pass can run
        again on the same function (qore#5712).

        A read of a local that can hold a reference (the load's \c is_ref: an untyped parameter, which the caller can
        pass a reference for, or a local assigned a value that can be one, such as the value of a call) is selected in
        the same way, and released with ReleasePlainLocalRead, which decides when it runs: a read of the value that
        the local holds is released as a plain read is, while a read through a reference is released only if its
        value's lifetime cannot be observed (QoreStatementTempScope::isObservable(): a string, a binary, ...), as the
        AST interpreter keeps an observable value read through a reference in the statement's temp scope until the
        statement ends (QoreStatementTempScope::holdRead(), qore#5638) and does not keep the others (qore#8702).  A
        read of a closure-bound local or of a local of a reference type is not released.

        The receiver of a method call can also be used by the checks of the call's target (CheckCallTarget) and by
        the pin of the code of a member that the call can call (PinMemberCallTarget, qore#8419), which a call whose
        arguments can have side effects makes; the read is then released after the call that the pin's result is the
        base of, as the AST interpreter holds a receiver borrowed from a variable while the call runs, and these uses
        can be in later blocks of the statement: where a ?:, ??, && or || in the call's arguments merges, or where a
        call made as an Invoke continues (qore#8730).  The read is released there only if its block dominates the
        release and the blocks of the statement after it have no cycle (see design/temporary-lifetime.md); otherwise
        it is kept until the statement ends.

        In a function that creates no reference, the release that a map-select or a hash map-select makes of such a
        read whose value its predicate borrows (the predicate itself, or under an object cast or a Phi) right after
        the predicate's conversion to a bool (elidable_predicate_reads) is removed when the statement does not write
        the local after the read: the frame's slot releases the read at the next element's read or at the end of the
        statement, and the variable keeps the value until then, so the release cannot be observed and only costs an
        instruction for each element (qore#8093, qore#8125).

        A read whose release cannot be observed (qore_ir_value_may_be_observable()) of a local that can hold a string
        or a binary, also of top-level code, is released after its last use as well when the statement changes the
        local in place later (qore_ir_get_local_changed_in_place(): splice, extract, += through the lvalue path, ...):
        its reference would otherwise make the change copy the whole value, as in <tt>splice s, s.size() - 2</tt>,
        while the AST interpreter changes the value that the variable holds alone (qore#8695).  The same applies to a
        read of a top-level list whose elements hold no other values (list<int>, list<string>, ...), whose release
        cannot be observed either; and the size of a list (ListSize, as in <tt>splice l, l.size(), 0, x</tt>) is a use
        that only takes a value from the read (qore#5578).  For a top-level list with other element types, the
        read can also be released if its only use is the immediately following size query, including a call by
        name on an untyped local: the list remains in the local during the query (qore#9053).

        Must run after computeIROnlyLocals(), except for top-level code (\a top_level), whose locals are all on the
        thread-local stack and for which only the reads of the last paragraph are released; there, the read of a
        local whose type can hold only a string, a binary or no value (such as \c *string or \c data) cannot be
        observed either.
    */
    void releasePlainLocalReadsBeforeWrites(bool top_level = false);

    //! Derives the handler's own closure-bound parent-slot locals from its IR, for an artifact without them
    /** These are the closure-bound parent-slot locals that the handler instantiates or uninstantiates itself.  This is
        only an approximation of the set that the lowering gives (handler_own_locals): a catch variable of a catch
        block that ends in a throw or rethrow has no UninstantiateLocal, and the locals of a nested handler that is not
        lowered inline appear only in the nested handler's IR; it is used only for handlers read from an artifact older
        than QORE_AOT_HANDLER_OWN_LOCALS_VERSION.

        @return the handler's own closure-bound parent-slot locals as its IR gives them; empty if this is not a handler
    */
    std::unordered_set<const LocalVar*> deriveHandlerOwnClosureLocalsFromIR() const;

    //! Marks the parent-slot locals of an on_block_exit handler read from serialized IR pre-instantiated
    /** The lowering of a handler marks every parent slot pre-instantiated except the locals that the handler declares
        (handler_own_locals), and the IR interpreter reads and writes back the values of the parent's variables only
        for the pre-instantiated ones.  Serialized IR has no pre-instantiated locals, so a handler read
        from it (an AOT closure run from its IR, or lazy debugger IR) has to restore them from the handler's own locals
        that the artifact records (or, for an older artifact, that its IR gives; see
        deriveHandlerOwnClosureLocalsFromIR()): without them, the handler took every closure-bound variable of the
        function it belongs to for one of its own, which started with no value, and its updates were lost.
    */
    void restoreHandlerPreInstantiatedLocals();

    //! Computes reference_store_locals: the locals of a StoreLocal whose operand can be a reference
    /** An operand can be a reference unless the instruction that produces it is known never to give one (a
        constant, a load of a variable, which dereferences a reference it holds, an arithmetic, comparison or string
        operation, a new container, ...); a phi can give one if any of its incoming values can, and a guard gives
        its operand
    */
    void computeReferenceStoreLocals();

    //! Re-derives reference_store_locals with the value facts known now, after facts were added late (ex: the
    //! projection of the elements of a list returned by a function of the same batch); a reference slot local that no
    //! store can give a reference any longer becomes an IR-only local, so that the late specializations apply to it
    /** @return the number of locals that are no longer reference-store locals
    */
    size_t refineReferenceLocalsFromFacts();

    //! Returns true if this function can create a reference (\c "\\var") anywhere
    /** Conservative: also true when the IR contains a construct whose AST body this analysis
        cannot see through.  An untyped local of a function that creates no reference can never
        hold one, because reading a variable that holds a reference dereferences it.  Recomputed
        rather than cached so that it does not depend on the order in which
        computeSlotIdsAndEmbed() and computeIROnlyLocals() run.
    */
    bool detectCreatesReference() const;

    //! Returns the keys of all_body_locals as a set for O(1) membership tests
    std::unordered_set<const void*> buildBodyLocalKeys() const;

    //! Returns true if \a lv can actually hold a reference in this function
    /** Narrows qore_ir_local_may_hold_reference() with detectCreatesReference(): a *body*
        local only ever receives a reference created in the same function, while a parameter
        receives whatever the caller passes.  \a creates_reference and \a body_local_keys are
        the cached results of detectCreatesReference() and buildBodyLocalKeys() so that a
        caller in a loop computes each only once.
    */
    bool localMayHoldReference(const LocalVar* lv, bool creates_reference,
            const std::unordered_set<const void*>& body_local_keys) const;

    //! Return the implicit argv/self contexts required by this function.
    //! Opaque AST callbacks and closure captures are handled conservatively.
    /** @param visited_handlers the handler functions already walked, which are skipped (handler functions can be
        shared, #6087); null for a walk of its own
    */
    ContextUsage getContextUsage(const LocalVar* argvid, const LocalVar* selfid,
            std::unordered_set<const QoreIRFunction*>* visited_handlers = nullptr) const;

    //! Returns true if all body locals are IR-only (managed by LLVM allocas,
    //! never accessed via thread-local stack).  When true, callers can skip
    //! instantiating/uninstantiating body locals on the thread-local stack.
    bool areAllBodyLocalsIROnly() const {
        return !all_body_locals.empty() && (!ir_only_locals.empty() || !reference_slot_locals.empty()
                || !real_reference_locals.empty() || !remove_slot_locals.empty())
            && std::all_of(all_body_locals.begin(), all_body_locals.end(),
                [this](const LocalVar* lv) {
                    return hasIRStorage(reinterpret_cast<const void*>(lv));
                });
    }

    //! Type profiles for guards — indexed by guard_id
    //! Populated during IR interpretation; read during JIT compilation for specialization
    //! mutable: written during const IR execution (type recording is a side-channel)
    //! Uses unique_ptr<[]> because TypeProfile contains std::atomic members (non-movable)
    mutable std::unique_ptr<TypeProfile[]> guard_profiles;
    mutable uint32_t guard_profile_count = 0;

    //! Number of guards in this function
    uint32_t num_guards = 0;

    //! Evicts the types that are destroyed from the function's guard type profiles (issue #6421)
    class QoreIRGuardProfileTypes : public QoreGenericTypeCache {
    public:
        DLLLOCAL QoreIRGuardProfileTypes(const QoreIRFunction& f) : f(f) {
        }

        DLLLOCAL virtual bool evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
                qore_generic_cache_release_list_t& release) {
            // the counts are erased in place: nothing is released, and nothing allocated
            for (uint32_t i = 0; i < f.guard_profile_count; ++i) {
                f.guard_profiles[i].evictDeadTypes(dead);
            }
            return true;
        }

    private:
        const QoreIRFunction& f;
    };

    //! the cache that evicts destroyed types from the guard profiles; unregistered before they are freed
    mutable std::unique_ptr<QoreIRGuardProfileTypes> guard_profile_types;

    //! Allocate guard profiles array to match num_guards
    /** Defined in QoreIRInterpreter.cpp: it calls internal functions of the library
    */
    DLLLOCAL void initGuardProfiles();

    //! Returns the number of types counted by the guard type profiles, for debug checks
    size_t getGuardProfileTypeCount() const {
        size_t rv = 0;
        for (uint32_t i = 0; i < guard_profile_count; ++i) {
            rv += guard_profiles[i].getTypeCount();
        }
        return rv;
    }

    //! OSR flag: set by the IR interpreter when a hot loop is detected.
    //! Checked by evalTiered() after IR execution to trigger JIT compilation.
    //! mutable: written during const IR execution.  Atomic because every thread executing the function reads and
    //! writes it; a plain bool was a data race.  Relaxed ordering: it is only a hint, and the compilation it
    //! requests synchronizes on its own.
    mutable std::atomic_bool osr_jit_requested{false};

    //! The number of calls of a generic specialization (UserVariantBase::evalSpecializedIR()): in tiered mode, a
    //! specialization runs on the IR tier until it reaches the JIT threshold, as the variant it specializes does
    mutable std::atomic<uint64_t> specialization_exec_count{0};

    //! The generic specialization whose IR contains this function, if it is the helper of a background expression in
    //! it (issue #5765)
    /** Set when the specialization is created (qore_mark_specialization_helpers()); a thread that runs the helper takes
        a reference to the specialization, so the helper outlives the cache entry and the call that started the thread
    */
    struct QoreSpecializedIR* specialization_owner = nullptr;

    //! The variant whose code contains this function, if it is the helper of a background expression in it
    /** The helper, its parameters and the code that it refers to are deleted with the variant, which can be freed while
        its Program lives (a closure in the code of an Expression): a thread that runs the helper holds a reference to
        the variant (QoreBackgroundCodeRef).  nullptr for top-level code, which belongs to its Program, whose deletion
        waits for the thread.  Set by qore_ir_set_helper_variant().
    */
    const AbstractQoreFunctionVariant* helper_variant = nullptr;
    //! true once \a helper_variant has been set for the helper of a background expression, also to nullptr
    bool helper_variant_set = false;

    // Cached interpreter metadata.  These vectors are structural properties of
    // the IR function, so compute them once and reuse them across recursive and
    // hot call paths instead of rescanning the instruction stream per execute().
    mutable std::mutex interpreter_analysis_mutex;
    mutable std::atomic<bool> interpreter_analysis_ready{false};
    mutable std::vector<uint32_t> interpreter_value_use_counts;
    //! nonzero for the values that are the results of weak or opaque stores (qore_ir_weak_store_result()), which a
    //! store does not take (qore#7342)
    mutable std::vector<uint8_t> interpreter_weak_store_results;
    mutable std::vector<uint8_t> interpreter_dot_eval_only_bases;
    //! call arguments that the call consumes: their only use is a call in the block that defines them, so the value
    //! cannot be needed again (a later execution of the block recomputes it first)
    mutable std::vector<uint8_t> interpreter_consumed_call_args;
    //! Non-zero for an incoming value of a Phi that is a temporary used by the Phi once (and otherwise only before it
    //! in its own block): the Phi's slot takes its reference over; every Phi is a temporary that a call consumes
    mutable std::vector<uint8_t> interpreter_phi_takes_incoming;
    //! The class of each value for the order of the release of a statement's temporaries by an exception (see
    //! qore_ir_build_exception_release_groups())
    mutable std::vector<uint32_t> interpreter_exception_release_groups;
    //! the PushImplicitArg / SetImplicitArgv / PushImplicitElement instructions
    //! (QoreIRInstruction::restore_on_exception_exit) open
    //! at each instruction that leaves the function on an exception, outermost first; the interpreter's frame exit
    //! restores them (see qore_ir_find_open_implicit_contexts())
    mutable std::unordered_map<const QoreIRInstruction*, std::vector<const QoreIRInstruction*>>
        interpreter_open_implicit_contexts;
    struct StatementEnd {
        uint32_t id;
        uint16_t depth;
    };
    //! In source IR, statement ends run before their host only when a debugger is attached.
    std::unordered_map<const QoreIRInstruction*, std::vector<StatementEnd>> source_statement_ends;
    //! Position of each statement end that can be reached by dismissing a debugger exception event.
    mutable std::unordered_map<uint32_t, std::pair<QoreIRBasicBlock*, size_t>> interpreter_dismiss_targets;
    mutable std::vector<int32_t> interpreter_operand_use_counts;
    //! Non-zero for a value loaded from a local (LoadLocal, LoadClosure) that is the receiver of a call
    //! (qore_ir_call_receiver_id()) and is used only as the base of dot-eval calls (interpreter_dot_eval_only_bases):
    //! a load that borrows the object of a weak reference keeps it until the call returns (qore#6590); empty if the
    //! function has none
    mutable std::vector<uint8_t> interpreter_local_call_receivers;
    mutable std::vector<uint32_t> interpreter_param_slot_ids;
    mutable std::vector<const LocalVar*> interpreter_param_local_vars;
    mutable std::vector<uint8_t> interpreter_locals_ir_only;
    //! The parameters with IR storage that take their arguments over (qore_ir_collect_take_over_params()): a frame
    //! bound from the runtime stack moves the value of each one's variable into its slot (issue #5958)
    mutable std::vector<IRTakeOverParam> interpreter_take_over_param_moves;
    //! The parameters that a load reads from their slots (not closure-bound, not in
    //! interpreter_take_over_param_moves): a frame bound from the runtime stack fills each one's slot from its variable
    //! when it starts, as the first load of the parameter would, so that no load misses (qore#8274)
    mutable std::vector<IRTakeOverParam> interpreter_seed_param_slots;
    //! Parameters in reference_slot_locals: seeded unconditionally with their raw runtime value (preserving
    //! NT_REFERENCE) on every non-direct_params entry, independent of take-over or QORE_DISABLE_IR_SEED_PARAM_SLOTS
    mutable std::vector<IRTakeOverParam> interpreter_reference_param_seeds;
    //! Non-zero for the local slots of reference_slot_locals, whose slot can hold a reference that a store writes
    //! through
    mutable std::vector<uint8_t> interpreter_reference_slots;
    //! Non-zero for the local slots of real_reference_locals, whose object has a real reference from the slot
    mutable std::vector<uint8_t> interpreter_real_slots;
    //! The local of each local slot (null for a slot of no local), for the release of the locals at the exit
    mutable std::vector<const LocalVar*> interpreter_slot_locals;
    //! The place among the local slots of the iterator that each instruction creating the iterator of a foreach
    //! statement creates (computeSlotIdsAndEmbed()): the iterator is released, when the frame is left with the
    //! statement still running, after the slots from this one on and before the slot before it, as the AST
    //! interpreter releases the value a foreach statement iterates after the locals of the loop's body and before the
    //! loop variable and the locals declared before the statement (see IRActiveIterator in QoreIRInterpreter.cpp)
    std::unordered_map<const QoreIRInstruction*, uint32_t> interpreter_iterator_slot_boundary;
    //! The locals the function owns (QoreIRFunction::pre_instantiated_locals and every body local), which the
    //! interpreter tells from the variables of an enclosing scope; keyed by the locals' declaration numbers
    //! (qore#7924)
    mutable QoreIRLocalProbeSet interpreter_function_own_locals;
    //! Non-zero for the values of LoadLocal instructions that borrow their IR-only local's value if it is an object:
    //! the only use is the base of a method call in the same block with no write to the local before it
    mutable std::vector<uint8_t> interpreter_borrowed_bases;
    //! Non-zero for ConstString value IDs used only as the method name operand of PinMemberCallTarget (qore#8536)
    mutable std::vector<uint8_t> interpreter_pin_name_constants;
    //! Original receiver value ID + 1 for value IDs defined by PinMemberCallTarget (borrowed no-pin fallback, qore#8536)
    mutable std::vector<uint32_t> interpreter_pin_fallback_base;
    //! Constant method name string for each PinMemberCallTarget whose name operand is in interpreter_pin_name_constants
    mutable std::unordered_map<const QoreIRInstruction*, const std::string*> interpreter_pin_const_names;
    //! Paired CheckCallTarget -> (PinMemberCallTarget result ID, instructions to skip on cache hit) (qore#8536)
    struct InterpreterCheckPinSkip {
        uint32_t pin_result_id;
        uint32_t skip_steps;
    };
    mutable std::unordered_map<const QoreIRInstruction*, InterpreterCheckPinSkip> interpreter_check_pin_skip;
    //! Transient IR interpreter fusion descriptor for a QoreIROpcode::CheckCancelEvery element-limit check (qore#10249)
    struct InterpreterFusedElementLimit {
        enum class Kind : uint8_t {
            //! CheckCancelEvery immediately before IteratorNext or IteratorNextSelectors:
            //! arms FunctionalOperatorInterface::setElementLimitCheck() once and steps directly into IteratorNext
            IteratorNext = 0,
            //! CheckCancelEvery immediately before single-use GeInt/LtInt and BrIf:
            //! checks the element limit and branches in a single interpreter dispatch
            ListLoopBranch = 1,
        };
        Kind kind = Kind::IteratorNext;
        bool cmp_is_lt = false;
        bool is_fold_reverse = false;
        bool is_drop_element = false;
        uint8_t initial_taken = 0;
        const char* operation = nullptr;
        QoreIRIteratorNextInstruction* iter_inst = nullptr;
        QoreIRBasicBlock* true_target = nullptr;
        QoreIRBasicBlock* false_target = nullptr;
        uint32_t idx_id = UINT32_MAX;
        uint32_t bound_id = UINT32_MAX;
        uint32_t limit_id = UINT32_MAX;
    };
    mutable std::vector<InterpreterFusedElementLimit> interpreter_fused_element_limits;
    mutable std::vector<uint8_t> interpreter_return_protected_slots;
    //! Slots whose definition and uses are not all in the same basic block.
    /** The interpreter's scope-exit cleanup decides whether a value slot is
        still live with a forward scan of the current basic block only.  That
        scan cannot see a use in another block, and in particular cannot see a
        use that is reached again through a loop back edge, so a value defined
        outside a loop and consumed inside it would be destroyed on the first
        iteration and read as NOTHING on every later one.  Slots marked here are
        excluded from that block-local kill and are released by the normal
        end-of-function value cleanup instead. A separate nonzero value identifies invoke results
        that can move into a store in the unique normal continuation. */
    mutable std::vector<uint8_t> interpreter_cross_block_slots;
    //! Slots of native scalars (NativeInt or NativeFloat facts), which own their value in the interpreter.
    /** Native code keeps such values in registers, so the optimizer forwards them from one statement to the
        next and around loops; in the interpreter an integer outside the inline range or a double whose bits
        collide with a value tag is a boxed node, which the slot owns until the value is overwritten or the
        function's values are cleaned up instead of the temp scope of the statement that computed it (see
        IRCleanupSlots in QoreIRInterpreter.cpp). */
    mutable std::vector<uint8_t> interpreter_slot_owned_values;
    mutable std::vector<uint32_t> interpreter_return_value_slot_ids;
    //! the values of the Return instructions in the try block of each try statement, by its CatchException
    /** Set by the lowering and read by the LLVM lowering, which releases them when the try statement catches the
        exception that interrupted such a return, as the AST interpreter does (TryStatement::execImpl()); not
        serialized: IR read back keeps them until the end of the try statement (qore#5941)
    */
    std::unordered_map<const QoreIRInstruction*, std::vector<uint32_t>> catch_interrupted_returns;
    //! the value of the CatchException of the catch block that each CatchCleanup of a break, continue or return
    //! closes
    /** Set by the lowering and read by the LLVM lowering and the IR interpreter, which release the value (the
        exception's information, which holds its argument) when the jump leaves the catch block, as the AST
        interpreter releases it with the catch block: native code does not release the temporaries of the scopes that
        a jump leaves (UnwindTemps), and kept it until the value was overwritten or the function ended, and the IR
        interpreter released it with the try statement's temp scope, which a return leaves only when the frame ends;
        not serialized: IR read back keeps it until then (#6079)
    */
    std::unordered_map<const QoreIRInstruction*, uint32_t> catch_cleanup_results;
    //! the number of the frame's catch blocks that enclose the try statement of each CatchCleanup of a catch block's
    //! exit block
    /** Set by the lowering and read by the IR interpreter and the LLVM lowering: the exit block closes every catch
        block of the frame opened after them, its own and any nested one that a call raising an exception left open
        (a catch block without an exit block, closed at runtime only where the exception lands), not the innermost
        one only; not serialized: IR read back closes the innermost one (#5968)
    */
    std::unordered_map<const QoreIRInstruction*, uint32_t> catch_exit_depths;
    //! true for IR read from an image of a format that does not carry the temp scopes of its instructions
    //! (QORE_AOT_TEMP_SCOPES_VERSION): their ids are all 0, and the verification does not follow the temp scopes on
    //! the paths of exceptions (qore#6742)
    bool temp_scope_ids_unknown = false;
    //! true if the function has a catch block without an exit block whose statements can raise an exception (or
    //! run a thread_exit) that leaves the frame without closing it
    /** Set by the lowering and read by the LLVM lowering, whose exception exits of the frame then close the catch
        blocks still open before the frame's handlers and locals; not serialized: IR read back closes them at the
        frame's end (#5968)
    */
    bool catch_exit_unwind = false;
    mutable std::vector<uint32_t> interpreter_return_preserve_slot_ids;
    mutable std::vector<const QoreIRCallDirectInstruction*> interpreter_direct_calls;
    mutable bool interpreter_needs_slot_cache_tls = false;
    mutable bool interpreter_has_non_ir_only_locals = false;
    //! if the function has a top-level local and user code can run in it, which can change the local (see
    //! qore_ir_function_may_run_user_code())
    mutable bool interpreter_checks_user_code = false;
    mutable bool interpreter_local_may_invalidate_external_caches = true;
    mutable std::atomic<bool> interpreter_may_invalidate_external_caches{true};
    mutable std::atomic<bool> interpreter_effect_summary_ready{false};

private:
    uint32_t next_value_id = 1;
    //! Memoized getInstructionCount() result; 0 = not yet computed
    mutable std::atomic<size_t> cached_instruction_count{0};
    mutable std::atomic<size_t> cached_handler_cost{0};

public:
    //! The variables of foreach loops (AssignmentMode::Element) that an element that can be a reference can be
    //! assigned to (see computeReferenceStoreLocals()): only their reads can read through a reference that they hold,
    //! which native code holds and gives to calls (issue #6441); the variable of a loop over a list of ints is not one
    /** The last member, so that the layout of the members before it, which the IR interpreter reads, is as without it
    */
    std::unordered_set<const void*> reference_element_locals;
    //! The state of the calls of the function through references that the IR interpreter makes as direct calls (see
    //! QoreIRRefCallTemplate, qore#9524); after reference_element_locals, so that the layout of the members before it
    //! is as without it
    QoreIRRefCallTemplateSlot interpreter_ref_call_template;
};

//! The code of a function without the paths of a debugger's flow requests (QoreIRBasicBlock::debug_flow, #6201)
/** Every step event of code with step events (the default) has the paths of a debugger's break, continue and return
    requests, which run only when a debugger makes one: a summary, pattern or projection analysis whose result is for
    the code that runs without a request (the facts of a function's returns, the shape of its code, whether a call can
    be replaced or projected) takes the blocks of a function, the incomings of its Phis and the successors of its blocks
    through this view, so that it gives code with step events the result that it gives the same code without them
    (\%no-debugging).

    That is sound for AOT native code, which has no paths (a debugger runs the debug IR of AOT code in the IR
    interpreter).  The IR interpreter and native JIT code take the paths: a frame that takes the return path of a
    function whose return facts a native caller relies on reports it (qore_ir_set_debug_flow_return_taken()), and the
    native caller falls back at the call (design/debug-flow-edges.md, "Analyses of the code").
*/
class QoreIRCodeBlocks {
public:
    using const_iterator = std::vector<QoreIRBasicBlock*>::const_iterator;

    //! Creates an empty view
    QoreIRCodeBlocks() = default;

    //! Takes the blocks of the code of \a func, in the order of its blocks
    explicit QoreIRCodeBlocks(const QoreIRFunction& func) {
        blocks.reserve(func.blocks.size());
        for (const auto& block : func.blocks) {
            if (isCodeBlock(block.get())) {
                blocks.push_back(block.get());
            }
        }
        has_paths = blocks.size() != func.blocks.size();
    }

    //! Returns true if \a block is a block of the code, false for a block of a path or a null block
    static bool isCodeBlock(const QoreIRBasicBlock* block) {
        return block && !block->debug_flow;
    }

    const_iterator begin() const {
        return blocks.begin();
    }

    const_iterator end() const {
        return blocks.end();
    }

    //! Returns the number of blocks of the code
    size_t size() const {
        return blocks.size();
    }

    bool empty() const {
        return blocks.empty();
    }

    //! Returns the first block of the code, the entry block of the function
    QoreIRBasicBlock* front() const {
        assert(!blocks.empty());
        return blocks.front();
    }

    //! Returns the last block of the code
    QoreIRBasicBlock* back() const {
        assert(!blocks.empty());
        return blocks.back();
    }

    //! Returns the block \a i of the code (not the block \a i of the function, if the function has paths)
    QoreIRBasicBlock* operator[](size_t i) const {
        assert(i < blocks.size());
        return blocks[i];
    }

    //! Returns true if the function has blocks of paths
    bool hasPaths() const {
        return has_paths;
    }

    //! Returns the only block of the code of \a func, or nullptr if its code has no block or more than one
    static QoreIRBasicBlock* getSingleBlock(const QoreIRFunction& func) {
        QoreIRBasicBlock* only = nullptr;
        for (const auto& block : func.blocks) {
            if (isCodeBlock(block.get())) {
                if (only) {
                    return nullptr;
                }
                only = block.get();
            }
        }
        return only;
    }

    //! Returns the number of incomings of \a phi from blocks of the code
    static size_t countIncomings(const QoreIRPhiInstruction& phi) {
        size_t count = 0;
        for (const QoreIRPhiIncoming& incoming : phi.incoming) {
            if (isCodeBlock(incoming.block)) {
                ++count;
            }
        }
        return count;
    }

    //! Calls \a visitor with each incoming of \a phi from a block of the code, in order
    template <typename F>
    static void visitIncomings(const QoreIRPhiInstruction& phi, F&& visitor) {
        for (const QoreIRPhiIncoming& incoming : phi.incoming) {
            if (isCodeBlock(incoming.block)) {
                visitor(incoming);
            }
        }
    }

    //! Returns the incomings of \a phi from blocks of the code, in order
    static std::vector<QoreIRPhiIncoming> getIncomings(const QoreIRPhiInstruction& phi) {
        std::vector<QoreIRPhiIncoming> rv;
        rv.reserve(phi.incoming.size());
        visitIncomings(phi, [&rv](const QoreIRPhiIncoming& incoming) {
            rv.push_back(incoming);
        });
        return rv;
    }

private:
    std::vector<QoreIRBasicBlock*> blocks;
    bool has_paths = false;
};

//! Returns the blocks of the code of \a func, without the paths of a debugger's flow requests (see QoreIRCodeBlocks)
inline QoreIRCodeBlocks qore_ir_code_blocks(const QoreIRFunction& func) {
    return QoreIRCodeBlocks(func);
}

//! Check if an opcode is a block terminator (transfers control flow)
inline bool isTerminator(QoreIROpcode op) {
    return getOpcodeIsTerminator(static_cast<int>(op));
}

//! true if a pseudo-method call instruction is the call of a function that the lowering made as the call of a <string>
//! pseudo-method (substr(), index() or rindex() of a string, see QoreIRLowering): its expression is the function call
/** An exception of the call has the frame of the function, not of the pseudo-method (qore#7711): the code generator and
    the IR interpreter make its fast path with the function's ordinary call for an exception, and no summary or fusion
    whose runtime function makes the pseudo-method's takes it.  An instruction read from serialized IR has no
    expression (qore#7733).
*/
template <typename Instruction>
inline bool qore_ir_is_string_function_form(const Instruction& inst) {
    // the functions that the lowering makes as calls of other pseudo-methods, such as strlen(), raise nothing
    if (!inst.pseudo || !inst.fallback_method_name || !inst.expr.hasNode()
            || (inst.intrinsic != QoreIRIntrinsic::StringFind && inst.intrinsic != QoreIRIntrinsic::StringRFind
                && inst.intrinsic != QoreIRIntrinsic::StringSubstr)) {
        return false;
    }
    qore_type_t t = inst.expr.getInternalNode()->getType();
    return t == NT_FUNCTION_CALL || t == NT_PROGRAM_FUNC_CALL;
}

//! returns true if \a inst, list.string.join or list.string.join.identity-map, is a call of join() rather than of
//! <list>::join(), so that an exception has the frame of the function (qore#7731)
/** The form is known from the expression of the instruction, which an IR function serialized for debugging does not
    keep (qore#7733).
*/
inline bool qore_ir_is_list_join_function_form(const QoreIRInstruction* inst) {
    const QoreValue* expr = nullptr;
    if (auto* e = qore_ir_inst_cast<const QoreIRExprInstruction*>(inst)) {
        expr = &e->expr;
    } else if (auto* i = qore_ir_inst_cast<const QoreIRInvokeInstruction*>(inst)) {
        expr = &i->expr;
    }
    if (!expr || !expr->hasNode()) {
        return false;
    }
    qore_type_t t = expr->getInternalNode()->getType();
    return t == NT_FUNCTION_CALL || t == NT_PROGRAM_FUNC_CALL;
}

//! Returns true if \a value is proven to be a scalar-only value in \a ir_func (using \a defs when value facts alone
//! do not establish it)
DLLLOCAL bool qore_aot_value_is_scalar_only(const QoreIRFunction& ir_func, QoreIRValue value,
        const std::unordered_map<uint32_t, const QoreIRInstruction*>& defs);

#endif
