/*
    SwitchStatement.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreStatementTemps.h"
#include <qore/QoreEnumDecl.h>
#include "qore/intern/SwitchStatement.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/CaseNodeWithOperator.h"
#include "qore/intern/QoreLogicalGreaterThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOperatorNode.h"
#include "qore/intern/QoreLogicalGreaterThanOperatorNode.h"
#include "qore/intern/CaseNodeRegex.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreAmbientDateLiteral.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>

CaseNode::~CaseNode() {
    if (value_pgm) {
        value_pgm->removePendingCaseValue(this);
    }
    val.discard(nullptr);
    qore_delete_statement(code);
}

void CaseNode::takeValues(std::vector<QoreValue>& values) {
    has_ascii_str = false;
    values.push_back(val);
    val.clear();
}

bool CaseNode::isCaseNodeImpl() const {
    return !def;
}

//! returns true if two case values are the same date literal without a zone that qcc keeps for the zone of the process
//! that runs the code (QoreAmbientDateLiteral): they are equal in any zone (qore#8045)
static bool qore_switch_ambient_case_equal(QoreValue lhs_value, QoreValue rhs_value) {
    if (lhs_value.getType() != NT_DATE || rhs_value.getType() != NT_DATE) {
        return false;
    }
    const QoreAmbientDateLiteral* l = dynamic_cast<const QoreAmbientDateLiteral*>(lhs_value.getInternalNode());
    const QoreAmbientDateLiteral* r = dynamic_cast<const QoreAmbientDateLiteral*>(rhs_value.getInternalNode());
    return l && r && l->year == r->year && l->month == r->month && l->day == r->day && l->hour == r->hour
        && l->minute == r->minute && l->second == r->second && l->us == r->us;
}

bool qore_switch_case_equal(QoreValue lhs_value, QoreValue rhs_value, ExceptionSink* xsink) {
    // Unwrap TAG_ENUM for switch/case comparison so enum constants match base type values
    QoreValue lhs = lhs_value.isEnum() ? lhs_value.getEnumMember()->getValue() : lhs_value;
    QoreValue rhs = rhs_value.isEnum() ? rhs_value.getEnumMember()->getValue() : rhs_value;

    // the sink is null when case values are compared at parse time
    if (xsink ? lhs.isEqualHard(rhs, xsink) : lhs.isEqualHard(rhs)) {
        return true;
    }
    if (xsink && *xsink) {
        return false;
    }

    qore_type_t lt = lhs.getType();
    qore_type_t rt = rhs.getType();
    if ((lt == NT_CHAR && rt == NT_STRING) || (lt == NT_STRING && rt == NT_CHAR)) {
        ExceptionSink local_xsink;
        ExceptionSink* eq_xsink = xsink ? xsink : &local_xsink;
        bool rv = QoreLogicalEqualsOperatorNode::softEqual(lhs, rhs, eq_xsink);
        if (!xsink && local_xsink) {
            local_xsink.clear();
        }
        return rv;
    }

    return false;
}

QoreSwitchStringValue::QoreSwitchStringValue(QoreValue v) {
    // an enum value is compared with its base value, as qore_switch_case_equal() compares it
    if (v.isEnum()) {
        v = v.getEnumBaseValue();
    }
    if (v.isShortString()) {
        // an inline short string is in UTF-8
        v.getShortString(short_buf);
        buf = short_buf;
        len = v.shortStringLen();
        ascii_identical = true;
        return;
    }
    if (v.getType() == NT_STRING) {
        setString(*v.get<const QoreStringNode>());
    }
}

QoreSwitchStringValue::QoreSwitchStringValue(const QoreString& value) {
    setString(value);
}

void QoreSwitchStringValue::setString(const QoreString& value) {
    // the data of the value, read directly, as a lookup does for each switch
    const qore_string_private* p = qore_string_private::get(value);
    str = &value;
    buf = p->effective_buf();
    len = p->len;
    ascii_identical = qore_encoding_private::get(*p->getEncoding())->isKnownAsciiIdentical();
}

bool QoreSwitchStringValue::equalsConverted(const char* case_str, size_t case_len) const {
    assert(str);
    // determines the encoding's property, so that the next lookup can compare bytes if it has it
    qore_encoding_private::get(*str->getEncoding())->isAsciiIdentical();
    // compared as the AST interpreter compares the strings (QoreValue::isEqualHard()), for which an encoding conversion
    // error means that they are not equal; the case is ASCII, and in UTF-8 whatever the default encoding is
    QoreString case_string(case_str, case_len, QCS_UTF8);
    ExceptionSink xsink;
    bool rv = str->equalSoft(case_string, &xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

bool CaseNode::matches(QoreValue lhs_value, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder case_val(val, xsink);
    if (xsink && *xsink) {
        return false;
    }
    QoreValue eval_case_val = case_val.takeReferencedValue();
    bool rv = qore_switch_case_equal(lhs_value, eval_case_val, xsink);
    eval_case_val.discard(xsink);
    return rv;
}

bool CaseNode::isCaseNode() const {
    return isCaseNodeImpl();
}

static const QoreDeferredCaseValueNode* get_deferred_case_value(const QoreValue& val) {
    return val.hasNode() ? dynamic_cast<const QoreDeferredCaseValueNode*>(val.getInternalNode()) : nullptr;
}

const QoreValue& CaseNode::getValue() const {
    const QoreDeferredCaseValueNode* n = get_deferred_case_value(val);
    return n ? n->getValueOrExp() : val;
}

bool CaseNode::hasPendingValue() const {
    const QoreDeferredCaseValueNode* n = get_deferred_case_value(val);
    return n && !n->hasValue();
}

bool CaseNode::isValueReleasedByProgram() const {
    const QoreDeferredCaseValueNode* n = get_deferred_case_value(val);
    return n && n->hasValue() && QoreDeferredCaseValueNode::canHoldObject(n->getValueOrExp());
}

// start and end line are set later
SwitchStatement::SwitchStatement(CaseNode *f) : AbstractStatement(-1, -1), head(f), tail(f),
    deflt(f->isDefault() ? f : nullptr) {
}

SwitchStatement::~SwitchStatement() {
    if (commit_deleted) {
        *commit_deleted = true;
    }
    if (commit_pgm) {
        // the parse is rolled back, or its Program is deleted before the commit
        qore_program_private::get(*commit_pgm)->removeDeferredSwitch(commit_key);
    }
    while (head) {
        CaseNode *w = head->next;
        delete head;
        head = w;
    }
    sexp.discard(nullptr);
    delete lvars;
}

void SwitchStatement::setSwitch(QoreValue s) {
    sexp = s;
}

void SwitchStatement::addCase(CaseNode *c) {
    if (tail)
        tail->next = c;
    else
        head = c;
    tail = c;
    if (c->isDefault()) {
        if (deflt)
            parse_error(*c->loc, "multiple defaults in switch statement");
        deflt = c;
    }
}

//! Extracts an ASCII string without embedded NUL bytes in an ASCII-identical encoding from a constant case value
static bool extractAsciiStringCase(QoreValue val, const char*& data, size_t& len,
        char short_buf[QoreValue::SHORTSTR_MAX_BYTES + 1]) {
    if (!val.isValue()) {
        return false;
    }
    QoreValue cv = val.isEnum() ? val.getEnumBaseValue() : val;
    if (cv.isShortString()) {
        cv.getShortString(short_buf);
        data = short_buf;
        len = cv.shortStringLen();
        // short strings are always UTF-8 (ASCII-identical); verify ASCII-only and no embedded NUL
        for (size_t i = 0; i < len; ++i) {
            unsigned char c = static_cast<unsigned char>(data[i]);
            if (c == 0 || c > 127) {
                return false;
            }
        }
        return true;
    }
    if (cv.getType() != NT_STRING) {
        return false;
    }
    const QoreStringNode* s = cv.get<const QoreStringNode>();
    const qore_string_private* sp = qore_string_private::get(*s);
    if (!qore_encoding_private::get(*sp->getEncoding())->isAsciiIdentical() || !sp->isDataAscii()) {
        return false;
    }
    const char* b = sp->effective_buf();
    if (sp->len && std::memchr(b, '\0', sp->len)) {
        return false;
    }
    data = b;
    len = sp->len;
    return true;
}

void SwitchStatement::buildStringCaseTable() {
    string_case_arena.clear();
    string_cases.clear();
    all_ascii_string_cases = false;
    has_ascii_string_cases = false;

    bool all_ascii = true;
    size_t ascii_count = 0;
    size_t total_bytes = 0;
    constexpr size_t max_u32 = std::numeric_limits<uint32_t>::max();
    char short_buf[QoreValue::SHORTSTR_MAX_BYTES + 1];

    for (CaseNode* w = head; w; w = w->next) {
        w->has_ascii_str = false;
        w->ascii_str_offset = 0;
        w->ascii_str_len = 0;
        if (w->isDefault()) {
            continue;
        }
        const char* data = nullptr;
        size_t len = 0;
        if (w->isCaseNode() && extractAsciiStringCase(w->val, data, len, short_buf)
                && len <= max_u32 && total_bytes <= max_u32 - len) {
            ++ascii_count;
            total_bytes += len;
        } else {
            all_ascii = false;
        }
    }

    if (!ascii_count) {
        return;
    }

    string_case_arena.reserve(total_bytes);
    if (all_ascii) {
        string_cases.reserve(ascii_count);
    }

    for (CaseNode* w = head; w; w = w->next) {
        if (w->isDefault() || !w->isCaseNode()) {
            continue;
        }
        const char* data = nullptr;
        size_t len = 0;
        if (extractAsciiStringCase(w->val, data, len, short_buf)
                && len <= max_u32 && string_case_arena.size() <= max_u32 - len) {
            uint32_t off = static_cast<uint32_t>(string_case_arena.size());
            uint32_t ulen = static_cast<uint32_t>(len);
            if (len) {
                string_case_arena.append(data, len);
            }
            w->ascii_str_offset = off;
            w->ascii_str_len = ulen;
            w->has_ascii_str = true;
            if (all_ascii) {
                string_cases.push_back({off, ulen, w});
            }
        }
    }

    has_ascii_string_cases = true;
    all_ascii_string_cases = all_ascii && !string_cases.empty();
}

CaseNode* SwitchStatement::matchCase(QoreValue switch_val, ExceptionSink* xsink) const {
    if (all_ascii_string_cases) {
        QoreValue v = switch_val.isEnum() ? switch_val.getEnumBaseValue() : switch_val;
        if (v.getType() == NT_STRING) {
            QoreSwitchStringValue sv(v);
            const char* arena = string_case_arena.data();
            if (sv.isAsciiIdentical()) {
                for (const auto& c : string_cases) {
                    if (sv.equalsAscii(arena + c.offset, c.len)) {
                        return c.target;
                    }
                }
            } else {
                for (const auto& c : string_cases) {
                    if (sv.equals(arena + c.offset, c.len)) {
                        return c.target;
                    }
                }
            }
            return deflt;
        }
        // a char value matches a single-character ASCII string case via soft equality in qore_switch_case_equal();
        // any other non-string value cannot hard-equal a plain string case
        if (v.getType() != NT_CHAR) {
            return deflt;
        }
    } else if (has_ascii_string_cases) {
        QoreValue v = switch_val.isEnum() ? switch_val.getEnumBaseValue() : switch_val;
        qore_type_t vt = v.getType();
        if (vt == NT_STRING) {
            QoreSwitchStringValue sv(v);
            const char* arena = string_case_arena.data();
            if (sv.isAsciiIdentical()) {
                for (CaseNode* w = head; w; w = w->next) {
                    if (w->has_ascii_str) {
                        if (sv.equalsAscii(arena + w->ascii_str_offset, w->ascii_str_len)) {
                            return w;
                        }
                    } else if (w != deflt) {
                        if (w->matches(switch_val, xsink)) {
                            return w;
                        }
                        if (xsink && *xsink) {
                            return nullptr;
                        }
                    }
                }
            } else {
                for (CaseNode* w = head; w; w = w->next) {
                    if (w->has_ascii_str) {
                        if (sv.equals(arena + w->ascii_str_offset, w->ascii_str_len)) {
                            return w;
                        }
                    } else if (w != deflt) {
                        if (w->matches(switch_val, xsink)) {
                            return w;
                        }
                        if (xsink && *xsink) {
                            return nullptr;
                        }
                    }
                }
            }
            return deflt;
        }
        if (vt != NT_CHAR) {
            for (CaseNode* w = head; w; w = w->next) {
                if (w->has_ascii_str || w == deflt) {
                    continue;
                }
                if (w->matches(switch_val, xsink)) {
                    return w;
                }
                if (xsink && *xsink) {
                    return nullptr;
                }
            }
            return deflt;
        }
    }

    for (CaseNode* w = head; w; w = w->next) {
        if (w == deflt) {
            continue;
        }
        if (w->matches(switch_val, xsink)) {
            return w;
        }
        if (xsink && *xsink) {
            return nullptr;
        }
    }
    return deflt;
}

int SwitchStatement::execImpl(QoreValue& return_value, ExceptionSink *xsink) {
    int rc = 0;

    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    // the value is kept while the cases run, but the temporaries created by its expression are released first
    ValueEvalOptimizedRefHolder se(xsink);
    {
        QoreStatementTempScope temps(xsink);
        se.eval(sexp);
    }

    if (!*xsink) {
        // find match
        CaseNode* w = matchCase(*se, xsink);

        while (w && !rc && !*xsink) {
            if (w->code) {
                rc = w->code->execLoopBody(return_value, xsink, semantic_policy.brokenLoop());
            }

            w = w->next;
        }

        if (rc == RC_BREAK
            || (semantic_policy.brokenLoop() && rc == RC_CONTINUE)) {
            rc = 0;
        }
    }

    return rc;
}

int SwitchStatement::execImpl(RuntimeConfig& rc, QoreValue& return_value, ExceptionSink* xsink) {
    int rc_state = 0;

    // instantiate local variables
    LVListInstantiator lvi(xsink, lvars);

    // the value is kept while the cases run, but the temporaries created by its expression are released first
    ValueEvalRefHolder se(xsink);
    {
        QoreStatementTempScope temps(xsink);
        qore_value_eval_ref_holder_ops(se).eval(rc, sexp);
    }

    if (!*xsink) {
        // find match
        CaseNode* w = matchCase(*se, xsink);

        while (w && !rc_state && !*xsink) {
            if (w->code) {
                rc_state = w->code->execLoopBody(rc, return_value, xsink, semantic_policy.brokenLoop());
            }

            w = w->next;
        }

        if (rc_state == RC_BREAK
            || (semantic_policy.brokenLoop() && rc_state == RC_CONTINUE)) {
            rc_state = 0;
        }
    }

    return rc_state;
}

//! clears the exception and returns true if qcc evaluates a case whose value needs a constant that another source file
//! of the build initializes: the case is evaluated when it is matched
static bool clear_aot_pending_constant(ExceptionSink& xsink) {
    if (!qore_aot_source_parse_active()) {
        return false;
    }
    QoreValue ex_err = xsink.getExceptionErr();
    // note: the data helper reads an inline short string without allocating
    if (ex_err.getType() != NT_STRING || QoreStringDataHelper(ex_err) != "AOT-PENDING-CONSTANT") {
        return false;
    }
    xsink.clear();
    return true;
}

// raises a warning if the switch operand has an enum type, there is no default case, and one or
// more enum members are not handled by a simple (non-relational) case value; helps human and AI
// coders catch unhandled cases when an enum gains a new member
static void warnNonExhaustiveSwitch(QoreProgram* pgm, const QoreProgramLocation* loc,
        const QoreTypeInfo* switch_type_info, const CaseNode* head) {
    const QoreEnumDecl* ed = QoreTypeInfo::getReturnEnum(switch_type_info);
    if (!ed) {
        return;
    }

    // if any case uses a relational or regex match (not a simple value), coverage cannot be
    // determined reliably, so do not warn
    for (const CaseNode* w = head; w; w = w->next) {
        if (!w->isDefault() && !w->isCaseNode()) {
            return;
        }
    }

    // collect the enum members not covered by any simple case value
    ExceptionSink xsink;
    QoreString missing;
    unsigned missing_count = 0;
    QoreEnumMemberIterator mi(*ed);
    while (mi.next()) {
        const QoreValue mval = mi.getValue();
        bool covered = false;
        for (const CaseNode* w = head; w; w = w->next) {
            if (w->isDefault() || !w->isCaseNode()) {
                continue;
            }
            if (qore_switch_case_equal(mval, w->getValue(), &xsink)) {
                covered = true;
                break;
            }
            // ignore any comparison error; such case values simply do not match this member
            if (xsink) {
                xsink.clear();
            }
        }
        if (!covered) {
            if (missing_count++) {
                missing.concat(", ");
            }
            missing.concat(mi.getName());
        }
    }

    if (missing_count) {
        QoreStringNode* desc = new QoreStringNodeMaker(
            "switch over enum '%s' does not handle %d of its values (%s); add the missing "
            "case%s or a default: label", ed->getName(), missing_count, missing.c_str(),
            missing_count == 1 ? "" : "s");
        QoreDiagnosticMetadata metadata("NON-EXHAUSTIVE-SWITCH",
            "add the missing enum cases or an explicit default: label");
        metadata.addFact("enum", ed->getName());
        metadata.addFact("missingValues", missing.c_str());
        metadata.addFact("missingCount", std::to_string(missing_count).c_str());
        qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_NONEXHAUSTIVE_SWITCH,
            "NON-EXHAUSTIVE-SWITCH", desc, metadata);
    }
}

int SwitchStatement::parseInitImpl(QoreParseContext& parse_context) {
    // turn off top-level flag for statement vars
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_TOP_LEVEL);

    // saves local variables after parsing
    QoreParseContextLvarHelper lh(parse_context, lvars);

    parse_context.typeInfo = nullptr;
    int err = parse_init_value(sexp, parse_context);

    // save the type of the switch operand for enum-exhaustiveness analysis below; the case loop
    // overwrites parse_context.typeInfo
    const QoreTypeInfo* switch_type_info = parse_context.typeInfo;

    // a variable cannot be declared in the head; one that was declared stays declared while the cases are parsed, so
    // that its uses there raise no errors of their own, and is removed with the statement (QoreParseContextLvarHelper)
    const int head_lvids = parse_context.lvids;
    if (head_lvids) {
        // at the head's expression, which can be on another line than the statement
        const ParseNode* head_exp = sexp.hasNode() ? dynamic_cast<const ParseNode*>(sexp.getInternalNode()) : nullptr;
        parse_error(head_exp && head_exp->loc ? *head_exp->loc : *loc, "illegal local variable declaration in the head "
            "of a switch statement; declare the variable before the switch statement");
        if (!err) {
            err = -1;
        }
    }

    // Track parse facts across switch branches
    NarrowedTypeHelper nth;
    AssignedStateHelper ash;
    nth.saveState();
    ash.saveState();

    CaseNode* w = head;
    ExceptionSink xsink;
    // if the value of a case is computed when the parse is committed
    bool deferred = false;
    while (w) {
        // if the parse initialization of the case expression met a date literal without a zone
        bool has_ambient_date = false;
        {
            QoreParseContextFlagHelper fh0(parse_context);
            fh0.setFlags(PF_CONST_EXPRESSION);

            parse_context.typeInfo = nullptr;
            QoreParseAmbientDateScope ambient_dates;
            if (parse_init_value(w->val, parse_context) && !err) {
                err = -1;
            }
            has_ambient_date = ambient_dates.met();
        }
        // only the variables that the case expression declared are removed here
        if (parse_context.lvids > head_lvids) {
            parse_error(*w->loc, "illegal local variable declaration in assignment expression for case block");
            for (; parse_context.lvids > head_lvids; --parse_context.lvids) {
                pop_local_var();
            }
            if (!err) {
                err = -1;
            }

            w = w->next;
            continue;
        }

        // evaluate case expression if necessary and no parse expressions have been raised; in qcc, a case expression
        // with no effect that has a date literal without a zone, which qcc keeps for the zone of the process that runs
        // the code (QoreAmbientDateLiteral), is evaluated when the case is matched, as an evaluation here would use the
        // zone of the compiler (qore#8045); any other case expression is evaluated by the commit of the parse, or here
        // if no commit follows, also in qcc, where its errors are errors of the parse
        if (!w->val.isValue() && !(has_ambient_date && qore_aot_is_compiler_process() && !w->val.hasEffect())) {
            if (err || qore_program_ops(parse_context.pgm).parseExceptionRaised()) {
                w = w->next;
                continue;
            }

            // a default case, a case with a regular expression and "case NOTHING" have no expression to compute
            if (!w->val.isNothing() && qore_program_private::get(*parse_context.pgm)->defersCaseValues()) {
                // the expression can use a constant of this parse: the commit computes the value after the constants
                // (commitCaseValues())
                QoreDeferredCaseValueNode* n = new QoreDeferredCaseValueNode(w->loc, w->val, parse_context.pgm);
                w->val = n;
                n->setParseInfo(parse_context);
                deferred = true;
            } else {
                ValueEvalOptimizedRefHolder se(w->val, &xsink);
                if (!xsink) {
                    QoreValue nv = se.takeReferencedValue();
                    if (QoreDeferredCaseValueNode::canHoldObject(nv)) {
                        // the Program releases the value while its code can still run
                        QoreDeferredCaseValueNode* n = new QoreDeferredCaseValueNode(w->loc, w->val, parse_context.pgm);
                        w->val = n;
                        n->setParseInfo(parse_context);
                        n->setValue(nv, &xsink);
                    } else {
                        w->val.discard(nullptr);
                        w->val = nv;
                    }
                    qore_program_private::get(*parse_context.pgm)->addPendingCaseValue(w);
                } else if (!clear_aot_pending_constant(xsink)) {
                    qore_program_private::addParseException(parse_context.pgm, xsink);
                }
            }
        }
        //printd(5, "SwitchStatement::parseInit() this=%p case exp: %p %s\n", this, w->val, get_type_name(w->val));

        // a case with an operator compares the value of the switch statement with the case value as the operator
        // does in the condition of an if statement, with the type of the switch expression (qore#6252)
        if (auto* op_case = dynamic_cast<CaseNodeWithOperator*>(w)) {
            if (op_case->parseInitComparison(switch_type_info, ParseNode::valueHasNarrowedType(sexp),
                    ParseNode::valueHasInferredType(sexp), parse_context) && !err) {
                err = -1;
            }
        }

        // check for duplicate values
        CaseNode* cw = head;
        while (cw != w) {
            // Check only the simple case blocks (case 1: ...),
            // not those with relational operators. Could be changed later to provide more checking.
            // note that no exception can be raised here as the case node values are parse values
            // a case value that qcc evaluates when the case is matched, as it has a date literal without a zone (see
            // above), is not a value; two that are the same such literal are a duplicate in any zone, as the
            // interpreter, which evaluates them here, reports it (qore#8045)
            if (w->isCaseNode() && cw->isCaseNode() && w->getValue().isValue()
                    && cw->getValue().isValue()) {
                bool duplicate = qore_switch_case_equal(w->getValue(), cw->getValue(), &xsink);
                if (xsink) {
                    qore_program_private::addParseException(parse_context.pgm, xsink);
                    if (!err) {
                        err = -1;
                    }
                } else if (duplicate) {
                    parse_error(*w->loc, "duplicate case values in switch");
                    if (!err) {
                        err = -1;
                    }
                }
            } else if (w->isCaseNode() && cw->isCaseNode() && qore_switch_ambient_case_equal(w->val, cw->val)) {
                parse_error(*w->loc, "duplicate case values in switch");
                if (!err) {
                    err = -1;
                }
            }
            assert(!xsink);
            cw = cw->next;
        }

        if (w->code) {
            QoreParseContextFlagHelper fh0(parse_context);
            // with %broken-loop-statement, the switch statement takes a continue as well (execImpl()), which a
            // debugger's request in a handler of the case's code sees in the targets of its blocks (qore#7606); a
            // continue statement in the case's code is then allowed also where %correct-loop-statement is in effect
            // for it, as the switch statement takes it at run time
            fh0.setFlags(semantic_policy.brokenLoop() ? (PF_BREAK_OK | PF_CONTINUE_OK) : PF_BREAK_OK);

            if (w->code->parseInitImpl(parse_context) && !err) {
                err = -1;
            }
            // Record facts after this case block and restore for next case
            nth.recordBranchAndRestore();
            ash.recordBranchAndRestore();
            // the next case block can follow this one when it falls through (qore#5937, qore#10455)
            ash.applyChangesSinceSave();
            ash.dropNarrowedLValuesSinceSave();
        }
        w = w->next;
    }

    // If there's no default case, the implicit "no match" path preserves original types
    if (!deflt) {
        nth.recordSavedAsImplicitBranch();
        ash.recordSavedAsImplicitBranch();
    }

    // Merge facts from all branches
    nth.mergeAndApply();
    ash.mergeAndApply();
    // an assignment before an early break in a case leaves the variable changed after switch (qore#10455)
    ash.dropNarrowedLValuesSinceSave();

    // a value of the switch expression can certainly match no case if there is no default case, every case compares
    // a value, and the type of the expression has more values than the cases: an enum or a boolean value can be
    // matched by every case (issue #5940)
    if (!deflt && QoreTypeInfo::hasType(switch_type_info) && !QoreTypeInfo::getReturnEnum(switch_type_info)
            && QoreTypeInfo::parseReturns(switch_type_info, NT_BOOLEAN) == QTI_NOT_EQUAL) {
        no_match_possible = true;
        for (const CaseNode* c = head; c; c = c->next) {
            if (!c->isCaseNode()) {
                no_match_possible = false;
                break;
            }
        }
    }

    // warn if the switch is over an enum value, has no default case, and does not handle all
    // enum members (only when the switch parsed cleanly, to avoid noise on broken code)
    if (!err && !deflt && !deferred && !qore_program_ops(parse_context.pgm).parseExceptionRaised()) {
        warnNonExhaustiveSwitch(parse_context.pgm, loc, switch_type_info, head);
    }

    if (!err && !qore_program_ops(parse_context.pgm).parseExceptionRaised()) {
        buildStringCaseTable();
        if (deferred) {
            commit_type_info = switch_type_info;
            commit_pgm = parse_context.pgm;
            commit_class = parse_get_class_priv();
            commit_ns = parse_get_ns();
            commit_key = qore_program_private::get(*commit_pgm)->deferSwitch(this);
        }
    }

    return err;
}

void SwitchStatement::commitCaseValues(QoreProgram* pgm) {
    assert(commit_pgm == pgm);
    // the statement is no longer in the list of the Program
    commit_pgm = nullptr;

    // the cases whose values are computed here; code that the commit ran can have computed some of them already
    std::vector<const CaseNode*> deferred;
    bool err = false;
    // a case that qcc leaves to the run (see clear_aot_pending_constant())
    bool pending = false;
    ExceptionSink xsink;
    // the code of an evaluation can release the code that the statement is in (ex: a closure that only the initializer
    // of a constant holds)
    bool deleted = false;
    {
        struct DeletedHelper {
            SwitchStatement& s;
            const bool& deleted;
            DeletedHelper(SwitchStatement& s, bool& deleted) : s(s), deleted(deleted) {
                s.commit_deleted = &deleted;
            }
            ~DeletedHelper() {
                if (!deleted) {
                    s.commit_deleted = nullptr;
                }
            }
        } deleted_helper(*this, deleted);
        // the expressions are evaluated with the parse options of the statement, as the initializer of a constant is
        // with those of the code that declares it (ConstantEntry::parseCommitRuntimeInit())
        SourceValueInitParseOptionsHelper init_po(pwo.parse_options);
        // and with the private access of the class that the statement is in, not with that of the code that parses it;
        // an open update scope records the class, as it does for a call of a method of the class (qore#7795)
        ClassOnlySubstitutionHelper class_helper(commit_class);
        NamespaceParseContextHelper ns_helper(commit_ns);
        for (const CaseNode* w = head; w; w = w->next) {
            if (!get_deferred_case_value(w->val)) {
                continue;
            }
            deferred.push_back(w);
            const QoreProgramLocation* case_loc = w->loc;
            {
                // the node is kept while it evaluates its expression
                ValueHolder node(w->val.refSelf(), &xsink);
                ValueEvalOptimizedRefHolder v(*node, &xsink);
            }
            if (deleted) {
                if (xsink) {
                    qore_program_private::addParseException(pgm, xsink, case_loc);
                }
                return;
            }
            if (!xsink) {
                continue;
            }
            if (clear_aot_pending_constant(xsink)) {
                pending = true;
                continue;
            }
            qore_module_load_mark_user_code_ran();
            qore_program_private::addParseException(pgm, xsink, case_loc);
            err = true;
        }
    }

    // the duplicate check of parseInitImpl() for each pair with a value that is computed here
    for (const CaseNode* w = head; w; w = w->next) {
        if (!w->isCaseNode() || !w->getValue().isValue()) {
            continue;
        }
        const bool w_deferred = std::find(deferred.begin(), deferred.end(), w) != deferred.end();
        for (const CaseNode* cw = head; cw != w; cw = cw->next) {
            if (!cw->isCaseNode() || !cw->getValue().isValue()
                    || (!w_deferred && std::find(deferred.begin(), deferred.end(), cw) == deferred.end())) {
                continue;
            }
            bool duplicate = qore_switch_case_equal(w->getValue(), cw->getValue(), &xsink);
            if (xsink) {
                qore_program_private::addParseException(pgm, xsink, w->loc);
                err = true;
            } else if (duplicate) {
                parse_error(*w->loc, "duplicate case values in switch");
                err = true;
            }
        }
    }

    if (!err && !pending && !deflt && !qore_program_ops(pgm).parseExceptionRaised()) {
        // with the warning options of the statement
        ParseWarnHelper pwh(pwo);
        warnNonExhaustiveSwitch(pgm, loc, commit_type_info, head);
    }
}

void SwitchStatement::parseCommit(QoreProgram* pgm) {
    AbstractStatement::parseCommit(pgm);
    CaseNode* w = head;
    while (w) {
        if (w->code) {
            w->code->parseCommit(pgm);
        }
        w = w->next;
    }
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreSwitchValueOperatorNode_op_str_storage("switch value");
QoreString& QoreSwitchValueOperatorNode::op_str = QoreSwitchValueOperatorNode_op_str_storage.value;

namespace {
//! the value of the switch statement whose case is being matched (QoreSwitchCaseValueScope)
thread_local const QoreValue* qore_switch_case_value = nullptr;
}

QoreSwitchCaseValueScope::QoreSwitchCaseValueScope(const QoreValue& value) : old(qore_switch_case_value) {
    qore_switch_case_value = &value;
}

QoreSwitchCaseValueScope::~QoreSwitchCaseValueScope() {
    qore_switch_case_value = old;
}

QoreValue QoreSwitchValueOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    // the node is only evaluated in the comparison of a switch case, in the scope of the value being matched
    assert(qore_switch_case_value);
    // the switch statement holds the value while its cases are matched
    needs_deref = false;
    return qore_switch_case_value ? *qore_switch_case_value : QoreValue();
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreDeferredCaseValueNode_op_str_storage("switch case value");
QoreString& QoreDeferredCaseValueNode::op_str = QoreDeferredCaseValueNode_op_str_storage.value;

namespace {
//! a case value that this thread is computing
struct QoreCaseValueEvaluation {
    const QoreDeferredCaseValueNode* node;
    const QoreCaseValueEvaluation* prev;

    static thread_local constinit const QoreCaseValueEvaluation* top;

    QoreCaseValueEvaluation(const QoreDeferredCaseValueNode* node) : node(node), prev(top) {
        top = this;
    }

    ~QoreCaseValueEvaluation() {
        top = prev;
    }
};

thread_local constinit const QoreCaseValueEvaluation* QoreCaseValueEvaluation::top = nullptr;
}

QoreValue QoreDeferredCaseValueNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    needs_deref = false;
    if (const QoreValue* v = value.load(std::memory_order_acquire)) {
        return *v;
    }
    // the evaluation runs code (ex: the initializer of a constant or of a hashdecl member), which can match the case
    for (const QoreCaseValueEvaluation* e = QoreCaseValueEvaluation::top; e; e = e->prev) {
        if (e->node == this) {
            xsink->raiseException("RECURSIVE-CASE-REFERENCE", "recursive reference detected while computing the value "
                "of a switch case");
            return QoreValue();
        }
    }
    std::unique_ptr<QoreValue> nv;
    {
        QoreCaseValueEvaluation evaluation(this);
        ValueEvalOptimizedRefHolder v(exp, xsink);
        if (*xsink) {
            return QoreValue();
        }
        // recorded before the value is published; once the Program has released its case values, nothing could release
        // the value while a destructor can run: it is the caller's then
        if (canHoldObject(*v) && !qore_program_private::get(*pgm)->addCaseValue(this)) {
            needs_deref = true;
            return v.takeReferencedValue();
        }
        nv.reset(new QoreValue(v.takeReferencedValue()));
    }
    QoreValue* published = nullptr;
    if (value.compare_exchange_strong(published, nv.get(), std::memory_order_acq_rel, std::memory_order_acquire)) {
        return *nv.release();
    }
    // the code of the evaluation or another thread has published a value: the case has one value
    nv->discard(xsink);
    return *published;
}

bool QoreDeferredCaseValueNode::canHoldObject(const QoreValue& v) {
    if (!v.needsRef()) {
        return false;
    }
    switch (v.getType()) {
        case NT_STRING:
        case NT_NUMBER:
        case NT_DATE:
        case NT_BINARY:
            return false;
        default:
            return true;
    }
}

void QoreDeferredCaseValueNode::setValue(QoreValue v, ExceptionSink* xsink) {
    assert(!hasValue());
    if (!qore_program_private::get(*pgm)->addCaseValue(this)) {
        // the Program has released its case values: the expression is evaluated when the case is matched
        v.discard(xsink);
        return;
    }
    value.store(new QoreValue(v), std::memory_order_release);
}

QoreValue QoreDeferredCaseValueNode::takeValue() const {
    QoreValue rv;
    if (QoreValue* v = value.load(std::memory_order_acquire)) {
        std::swap(rv, *v);
    }
    return rv;
}

void QoreDeferredCaseValueNode::discardValue(ExceptionSink* xsink) {
    if (value_key) {
        qore_program_private::get(*pgm)->removeCaseValue(this);
    }
    if (QoreValue* v = value.exchange(nullptr, std::memory_order_acq_rel)) {
        // the code of the case can be deleted while the Program runs (ex: with an expression that is evaluated once):
        // the destructor of an object that only the value holds runs then, and its exception is reported here
        ExceptionSink own_xsink;
        v->discard(xsink ? xsink : &own_xsink);
        delete v;
    }
}

CaseNodeWithOperator::~CaseNodeWithOperator() {
    cmp.discard(nullptr);
}

void CaseNodeWithOperator::takeValues(std::vector<QoreValue>& values) {
    CaseNode::takeValues(values);
    // matchesSlow() matches nothing without a comparison
    cmp_op = nullptr;
    cmp_scalar = nullptr;
    values.push_back(cmp);
    cmp.clear();
}

bool CaseNodeWithOperator::isCaseNodeImpl() const {
    return false;
}

int CaseNodeWithOperator::parseInitComparison(const QoreTypeInfo* switch_type_info, bool narrowed_switch_type,
        bool inferred_switch_type, QoreParseContext& parse_context) {
    assert(!cmp);
    QoreValue left(new QoreSwitchValueOperatorNode(loc, switch_type_info));
    ParseNode::bindSemanticPolicy(left, policy);
    if (narrowed_switch_type) {
        ParseNode::markNarrowedType(left, inferred_switch_type);
    }
    QoreValue right = val.refSelf();
    QoreOperatorNode* node = nullptr;
    switch (op) {
        case QoreSwitchCaseOperator::GreaterThanOrEquals:
            node = new QoreLogicalGreaterThanOrEqualsOperatorNode(loc, left, right);
            break;
        case QoreSwitchCaseOperator::LessThanOrEquals:
            node = new QoreLogicalLessThanOrEqualsOperatorNode(loc, left, right);
            break;
        case QoreSwitchCaseOperator::Equals:
            node = QoreLogicalEqualsOperatorNode::create(policy, loc, left, right);
            break;
        case QoreSwitchCaseOperator::LessThan:
            node = new QoreLogicalLessThanOperatorNode(loc, left, right);
            break;
        case QoreSwitchCaseOperator::GreaterThan:
            node = new QoreLogicalGreaterThanOperatorNode(loc, left, right);
            break;
    }
    cmp = node;
    ParseNode::bindSemanticPolicy(cmp, policy);
    parse_context.typeInfo = nullptr;
    int rc = parse_init_value(cmp, parse_context);
    if (!rc && cmp.hasNode()) {
        // the comparison operator whose evalValues() the case calls with the switch value; parse initialization
        // keeps the operator, whose left operand is not a constant
        const AbstractQoreNode* n = cmp.getInternalNode();
        bool is_op = false;
        switch (op) {
            case QoreSwitchCaseOperator::GreaterThanOrEquals:
                is_op = dynamic_cast<const QoreLogicalGreaterThanOrEqualsOperatorNode*>(n);
                break;
            case QoreSwitchCaseOperator::LessThanOrEquals:
                is_op = dynamic_cast<const QoreLogicalLessThanOrEqualsOperatorNode*>(n);
                break;
            case QoreSwitchCaseOperator::Equals:
                is_op = dynamic_cast<const QoreLogicalEqualsOperatorNode*>(n);
                break;
            case QoreSwitchCaseOperator::LessThan:
                is_op = dynamic_cast<const QoreLogicalLessThanOperatorNode*>(n);
                break;
            case QoreSwitchCaseOperator::GreaterThan:
                is_op = dynamic_cast<const QoreLogicalGreaterThanOperatorNode*>(n);
                break;
        }
        auto* binop = is_op ? dynamic_cast<const QoreBinaryOperatorNode<>*>(n) : nullptr;
        if (binop && binop->getLeft().hasNode()
                && dynamic_cast<const QoreSwitchValueOperatorNode*>(binop->getLeft().getInternalNode())) {
            cmp_op = binop;
            cmp_right_needs_eval = binop->getRight().needsEval();
            // the comparison for a switch value that is not a node, with an inline constant: as evalValues() does
            // for two such values, the scalar comparison, or for == soft equality, unless parse initialization
            // selected a specialization for the types of the operands or the case has strict boolean semantics
            if (!cmp_right_needs_eval && !binop->getRight().isPointer()) {
                switch (op) {
                    case QoreSwitchCaseOperator::GreaterThanOrEquals: {
                        auto* n_op = static_cast<const QoreLogicalGreaterThanOrEqualsOperatorNode*>(binop);
                        if (!n_op->hasSpecialization()) {
                            cmp_scalar = &QoreLogicalGreaterThanOrEqualsOperatorNode::doGreaterThanOrEquals;
                        }
                        break;
                    }
                    case QoreSwitchCaseOperator::LessThanOrEquals: {
                        auto* n_op = static_cast<const QoreLogicalLessThanOrEqualsOperatorNode*>(binop);
                        if (!n_op->hasSpecialization()) {
                            cmp_scalar = &QoreLogicalLessThanOrEqualsOperatorNode::doLessThanOrEquals;
                        }
                        break;
                    }
                    case QoreSwitchCaseOperator::Equals:
                        if (!policy.strictBoolean()
                                && !static_cast<const QoreLogicalEqualsOperatorNode*>(binop)->hasSpecialization()) {
                            cmp_scalar = &QoreLogicalEqualsOperatorNode::softEqual;
                        }
                        break;
                    case QoreSwitchCaseOperator::LessThan:
                        if (!static_cast<const QoreLogicalLessThanOperatorNode*>(binop)->hasSpecialization()) {
                            cmp_scalar = &QoreLogicalLessThanOperatorNode::doLessThan;
                        }
                        break;
                    case QoreSwitchCaseOperator::GreaterThan:
                        if (!static_cast<const QoreLogicalGreaterThanOperatorNode*>(binop)->hasSpecialization()) {
                            cmp_scalar = &QoreLogicalGreaterThanOperatorNode::doGreaterThan;
                        }
                        break;
                }
            }
        }
    }
    return rc;
}

QORE_INTERN_ALWAYS_INLINE QoreValue CaseNodeWithOperator::compareValues(const QoreValue& lhs_value,
        const QoreValue& rhs_value, ExceptionSink* xsink) const {
    switch (op) {
        case QoreSwitchCaseOperator::GreaterThanOrEquals:
            return static_cast<const QoreLogicalGreaterThanOrEqualsOperatorNode*>(cmp_op)->evalValues(lhs_value,
                rhs_value, xsink);
        case QoreSwitchCaseOperator::LessThanOrEquals:
            return static_cast<const QoreLogicalLessThanOrEqualsOperatorNode*>(cmp_op)->evalValues(lhs_value,
                rhs_value, xsink);
        case QoreSwitchCaseOperator::Equals:
            return static_cast<const QoreLogicalEqualsOperatorNode*>(cmp_op)->evalValues(lhs_value, rhs_value,
                policy.strictBoolean(), xsink);
        case QoreSwitchCaseOperator::LessThan:
            return static_cast<const QoreLogicalLessThanOperatorNode*>(cmp_op)->evalValues(lhs_value, rhs_value,
                xsink);
        case QoreSwitchCaseOperator::GreaterThan:
            return static_cast<const QoreLogicalGreaterThanOperatorNode*>(cmp_op)->evalValues(lhs_value,
                rhs_value, xsink);
    }
    assert(false);
    return QoreValue();
}

bool CaseNodeWithOperator::matches(QoreValue lhs_value, ExceptionSink* xsink) const {
    // the case matches when value OP x is true as the condition of an if statement (qore#6252)
    // the common case: the operator compares the switch value with a constant as it compares the values of its
    // operands; the other cases and the conversion of a result that is not a bool are in functions of their own, so
    // that this one needs no stack frame of its own for them
    // a switch value that is not a node compared with an inline constant without a specialization: the scalar
    // comparison of the operator
    if (cmp_scalar && !lhs_value.isPointer()) {
        return cmp_scalar(lhs_value, cmp_op->getRight(), xsink);
    }
    if (cmp_op && !cmp_right_needs_eval) {
        QoreValue result = compareValues(lhs_value, cmp_op->getRight(), xsink);
        // a comparison of scalars gives a bool
        if (result.isBool()) {
            return result.isTrue();
        }
        return matchesResult(result, xsink);
    }
    return matchesSlow(lhs_value, xsink);
}

bool CaseNodeWithOperator::matchesResult(QoreValue& result, ExceptionSink* xsink) const {
    // a buffer compared elementwise or the result of a plugin operation, as the condition of an if statement
    bool b = !*xsink && (policy.strictBoolean() ? LexicalSemanticPolicy::getAsBoolStrict(result)
        : LexicalSemanticPolicy::getAsBoolDefault(result));
    result.discard(xsink);
    return b && !*xsink;
}

bool CaseNodeWithOperator::matchesSlow(const QoreValue& lhs_value, ExceptionSink* xsink) const {
    // the comparison is created when the switch statement is parse-initialized; a program with a parse error in a
    // case value is not run
    if (!cmp) {
        return false;
    }
    // unlike the condition of an if statement (qore_eval_condition()), the comparison needs no temp scope of its own:
    // its operands are the value of the switch statement, which the statement holds, and the case value, a
    // constant, so it creates no temporary but its result, which is released here
    if (!cmp_op) {
        QoreSwitchCaseValueScope scope(lhs_value);
        ValueEvalOptimizedRefHolder rv(cmp, xsink);
        if (*xsink) {
            return false;
        }
        return policy.strictBoolean() ? LexicalSemanticPolicy::getAsBoolStrict(*rv)
            : LexicalSemanticPolicy::getAsBoolDefault(*rv);
    }
    // a case value that is evaluated at run time (a constant whose value an AOT build gives then)
    assert(cmp_right_needs_eval);
    ValueEvalOptimizedRefHolder right(cmp_op->getRight(), xsink);
    if (*xsink) {
        return false;
    }
    QoreValue result = compareValues(lhs_value, *right, xsink);
    if (result.isBool()) {
        return result.isTrue();
    }
    return matchesResult(result, xsink);
}


CaseNodeRegex::CaseNodeRegex(const QoreProgramLocation* loc, QoreRegex* m_re, StatementBlock* blk)
        : CaseNode(loc, QoreValue(), blk), re(m_re) {
}

bool CaseNodeRegex::matches(QoreValue lhs_value, ExceptionSink* xsink) const {
    QoreStringValueHelper str(lhs_value);

    return re->exec(*str, xsink);
}

bool CaseNodeNegRegex::matches(QoreValue lhs_value, ExceptionSink* xsink) const {
    QoreStringValueHelper str(lhs_value);

    return !re->exec(*str, xsink);
}
