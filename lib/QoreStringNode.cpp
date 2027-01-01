/*
    QoreStringNode.cpp

    QoreStringNode Class Definition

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
#include "qore/intern/LexicalSemanticPolicy.h"
#include <qore/QoreEnumDecl.h>

#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/QoreFormatBounds.h"

#include <cstdarg>

QoreStringNodeMaker::QoreStringNodeMaker(const char* fmt, ...) {
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = vsprintf(fmt, args);
        va_end(args);
        if (!rc) {
            break;
        }
    }
}

QoreStringNode::QoreStringNode() : SimpleValueQoreNode(NT_STRING) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::~QoreStringNode() {
}

QoreStringNode::QoreStringNode(const char* str, const QoreEncoding* enc) : SimpleValueQoreNode(NT_STRING),
        QoreString(str, enc) {
    qore_string_private::get(*this)->owning_node = this;
}

// copies str
QoreStringNode::QoreStringNode(const QoreString &str) : SimpleValueQoreNode(NT_STRING), QoreString(str) {
    qore_string_private::get(*this)->owning_node = this;
}

// copies str
QoreStringNode::QoreStringNode(const QoreStringNode &str) : SimpleValueQoreNode(NT_STRING), QoreString(str) {
    qore_string_private::get(*this)->owning_node = this;
}

// copies str
QoreStringNode::QoreStringNode(const std::string &str, const QoreEncoding* enc) : SimpleValueQoreNode(NT_STRING),
        QoreString(str, enc) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(char c) : SimpleValueQoreNode(NT_STRING), QoreString(c) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(const BinaryNode* b) : SimpleValueQoreNode(NT_STRING), QoreString(b) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(const BinaryNode* b, size_t maxlinelen) : SimpleValueQoreNode(NT_STRING),
        QoreString(b, maxlinelen) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(struct qore_string_private *p) : SimpleValueQoreNode(NT_STRING), QoreString() {
    qore_string_private::adopt(*this, p);
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(char* nbuf, size_t nlen, size_t nallocated, const QoreEncoding* enc)
        : SimpleValueQoreNode(NT_STRING), QoreString(nbuf, nlen, nallocated, enc) {
    qore_string_private::get(*this)->owning_node = this;
}

QoreStringNode::QoreStringNode(const char* str, size_t len, const QoreEncoding* new_qore_encoding)
        : SimpleValueQoreNode(NT_STRING), QoreString(str, len, new_qore_encoding) {
    qore_string_private::get(*this)->owning_node = this;
}

// virtual function
int QoreStringNode::getAsIntImpl() const {
    return QoreAsciiCompatStringHelper::withText(*this, [] (const char* p, size_t) -> int {
        return (int)strtoll(p, nullptr, 10);
    });
}

int64 QoreStringNode::getAsBigIntImpl() const {
    return QoreAsciiCompatStringHelper::withText(*this, [] (const char* p, size_t) -> int64 {
        return strtoll(p, nullptr, 10);
    });
}

double QoreStringNode::getAsFloatImpl() const {
    return QoreAsciiCompatStringHelper::withText(*this, [] (const char* p, size_t) -> double {
        return q_strtod(p);
    });
}

QoreString* QoreStringNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    TempString str;
    // the YAML formats also escape control characters (qore#301)
    if (q_yaml_format(foff)) {
        if (q_concat_yaml_quoted(**str, *this, '"', xsink)) {
            return nullptr;
        }
        return str.release();
    }
    str->concat('"');
    str->concatEscape(this, '\"', '\\', xsink);
    if (xsink && *xsink) {
        return 0;
    }
    str->concat('"');
    return str.release();
}

int QoreStringNode::getAsString(QoreString &str, int foff, ExceptionSink* xsink) const {
    assert(str.getEncoding()->isAsciiCompat());
    // a string longer than the remaining output budget is truncated when format bounds are active in this thread
    QoreFormatBoundsContext* fb = thread_get_format_bounds();
    if (fb) {
        int rc = fb->renderString(str, this, foff, xsink);
        if (rc) {
            return rc < 0 ? -1 : 0;
        }
    }
    // the YAML formats also escape control characters (qore#301)
    if (q_yaml_format(foff)) {
        return q_concat_yaml_quoted(str, *this, '"', xsink);
    }
    str.concat('"');
    str.concatEscape(this, '\"', '\\', xsink);
    if (xsink && *xsink) {
        return -1;
    }
    str.concat('"');
    return 0;
}

bool qore_string_get_as_bool(const char* str, size_t len) {
    // check if we should do perl-style boolean evaluation
    if (qore_get_native_semantic_policy().strictBoolean()) {
        return q_strtod(str);
    }
    if (len == 1 && str[0] == '0') {
        return false;
    }
    return len > 0;
}

// returns the ASCII lower-case form of the given character; other characters are returned unchanged
static char q_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// returns true if the given character is an ASCII letter
static bool q_ascii_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// returns true if the string starts with the given lower-case word (compared without regard to ASCII case) and, if
// any_letters is true, continues with ASCII letters only, or, if not, ends after the word
static bool q_bool_word_match(const char* str, size_t len, const char* word, bool any_letters) {
    size_t wlen = strlen(word);
    if (len < wlen || (!any_letters && len != wlen)) {
        return false;
    }
    for (size_t i = 0; i < wlen; ++i) {
        assert(word[i] == q_ascii_lower(word[i]));
        if (q_ascii_lower(str[i]) != word[i]) {
            return false;
        }
    }
    for (size_t i = wlen; i < len; ++i) {
        if (!q_ascii_alpha(str[i])) {
            return false;
        }
    }
    return true;
}

int qore_string_parse_bool_strict(const char* str, size_t len, bool& rv) {
    assert(str || !len);
    if (!len) {
        return -1;
    }
    for (const char* w : {"true", "on", "yes", "y"}) {
        if (q_bool_word_match(str, len, w, false)) {
            rv = true;
            return 0;
        }
    }
    if (q_bool_word_match(str, len, "enable", true)) {
        rv = true;
        return 0;
    }
    for (const char* w : {"false", "off", "no", "n"}) {
        if (q_bool_word_match(str, len, w, false)) {
            rv = false;
            return 0;
        }
    }
    if (q_bool_word_match(str, len, "disable", true)) {
        rv = false;
        return 0;
    }
    // a decimal integer of any size with an optional sign
    size_t i = (str[0] == '-' || str[0] == '+') ? 1 : 0;
    if (i == len) {
        return -1;
    }
    bool nonzero = false;
    for (; i < len; ++i) {
        if (str[i] < '0' || str[i] > '9') {
            return -1;
        }
        if (str[i] != '0') {
            nonzero = true;
        }
    }
    rv = nonzero;
    return 0;
}

bool QoreStringNode::getAsBoolImpl() const {
    return QoreAsciiCompatStringHelper::withText(*this, [] (const char* p, size_t len) -> bool {
        return qore_string_get_as_bool(p, len);
    });
}

// get the value of the type in a string context, empty string for complex types (default implementation)
QoreString* QoreStringNode::getStringRepresentation(bool& del) const {
    del = false;
    return const_cast<QoreStringNode*>(this);
}

QoreStringNode* QoreStringNode::convertEncoding(const QoreEncoding* nccs, ExceptionSink* xsink) const {
    printd(5, "QoreStringNode::convertEncoding() from '%s' to '%s'\n", getEncoding()->getCode(), nccs->getCode());

    // text in a generic Unicode encoding that starts with a byte order mark is converted to its own encoding too
    // (qore#8709)
    if (!priv->needsEncodingConversion(nccs)) {
        ref();
        return const_cast<QoreStringNode*>(this);
    }
    if (!priv->len) {
        return new QoreStringNode(nccs);
    }

    QoreStringNode* targ = new QoreStringNode(nccs);

    if (qore_string_private::convert_encoding_intern(priv->effective_buf(), priv->len, priv->encoding, *targ, nccs, xsink)) {
        targ->deref();
        return 0;
    }
    // tag generic UTF-16/UTF-32 BOM look-alikes with explicit BE (only a generic target can have one)
    if (nccs != QCS_UTF8 && targ->size() && qore_encoding_private::get(*nccs)->isGenericUnicode()) {
        qore_string_private::get(*targ)->encoding = qore_encoding_private::get(*nccs)->getPartEncoding(
            nccs, nullptr, 0, targ->c_str(), targ->size(), false);
    }
    return targ;
}

// DLLLOCAL constructor
QoreStringNode::QoreStringNode(const char* str, const QoreEncoding* from, const QoreEncoding* to,
        ExceptionSink* xsink) : SimpleValueQoreNode(NT_STRING), QoreString(to) {
    qore_string_private::get(*this)->owning_node = this;
    if (!qore_string_private::convert_encoding_intern(str, ::strlen(str), from, *this, to, xsink)
            && to != QCS_UTF8 && priv->len && qore_encoding_private::get(*to)->isGenericUnicode()) {
        priv->encoding = qore_encoding_private::get(*to)->getPartEncoding(
            to, nullptr, 0, c_str(), priv->len, false);
    }
}

// static function
QoreStringNode* QoreStringNode::createAndConvertEncoding(const char* str, const QoreEncoding* from,
        const QoreEncoding* to, ExceptionSink* xsink) {
    QoreStringNodeHolder rv(new QoreStringNode(str, from, to, xsink));
    return *xsink ? nullptr : rv.release();
}

int qore_string_private::replaceWithUtf8(QoreStringNode*& src, ExceptionSink* xsink) {
    assert(src);
    QoreStringNode* utf8 = src->convertEncoding(QCS_UTF8, xsink);
    if (!utf8) {
        return -1;
    }
    src->deref();
    src = utf8;
    return 0;
}

// static function
QoreStringNode* QoreStringNode::makeView(QoreStringNode* parent, size_t byte_offset, size_t byte_len) {
    assert(parent);
    qore_string_private* pp = qore_string_private::get(parent);
    assert(byte_offset <= pp->len);
    assert(byte_offset + byte_len <= pp->len);
    // a view always reaches the end of its parent, whose terminator it shares: a part in the middle would need a
    // terminator of its own, made by a copy on its first read, which a read of a string shared between threads cannot
    // make safely (issue #6239); such a part is copied here, as almost every use of it would copy it anyway
    if (byte_offset + byte_len != pp->len) {
        // an exact allocation, as materialize() makes, and the part of the string's known ASCII prefix that the
        // copy holds (see qore_string_private::asciiPrefixStorage())
        size_t prefix = pp->getAsciiPrefix();
        prefix = prefix > byte_offset ? std::min(prefix - byte_offset, byte_len) : 0;
        qore_string_private* cp = new qore_string_private;
        cp->encoding = pp->getSliceEncoding(byte_offset, byte_len);
        cp->adoptCopy(pp->effective_buf() + byte_offset, byte_len, prefix);
        return new QoreStringNode(cp);
    }

    // Collapse view-of-view: never chain. If parent is itself a view, hop once.
    QoreStringNode* actual_parent = parent;
    size_t actual_offset = byte_offset;
    if (pp->view_parent) {
        actual_parent = pp->view_parent;
        actual_offset += pp->view_offset;
    }

    // Build the view in a fresh qore_string_private with no owned buffer, then
    // adopt it into a QoreStringNode via the adopt ctor. The default QoreString
    // ctor does not allocate a buffer, so there is nothing to free.
    qore_string_private* vp = new qore_string_private;
    vp->len = byte_len;
    vp->encoding = pp->getSliceEncoding(byte_offset, byte_len);
    vp->view_parent = actual_parent;
    vp->view_offset = actual_offset;
    // the view starts with the part of the known ASCII prefix of its parent that it contains (see
    // qore_string_private::asciiPrefixStorage()); the parent does not change while the view exists
    size_t parent_prefix = qore_string_private::get(actual_parent)->getAsciiPrefix();
    vp->allocated = parent_prefix > actual_offset ? std::min(parent_prefix - actual_offset, byte_len) : 0;

    actual_parent->ref();
    return new QoreStringNode(vp);
}

AbstractQoreNode* QoreStringNode::realCopy() const {
    return copy();
}

QoreStringNode* QoreStringNode::copy() const {
    return new QoreStringNode(*this);
}

// Below this slice size, substr() copies the bytes outright instead of
// returning a zero-copy view.  Rationale: at the measured crossover (see
// bench/cases/bench_view_clear.qr) the malloc + memcpy that the view would
// avoid is dominated by Qore VM dispatch (~1.8 µs), so the view delivers
// no observable speedup below ~4 KB.  Above ~16 KB the saved memcpy
// scales linearly and the view reaches double-digit speedups.  Forcing a
// view for sub-threshold slices has two real downsides: (1) every view
// pins its parent for the lifetime of the view, so a small substring
// stashed in a long-lived hash key or cache record can keep a multi-MB
// parent alive invisibly; (2) any later mutation on the view triggers
// materialize() which copies the bytes anyway — net loss vs. copying up
// front.  4096 was chosen for measurable break-even and one-page alignment.
constexpr size_t QORE_VIEW_SUBSTR_THRESHOLD = 4096;

// returns the substring of a string in a stateful encoding, taken from its text in UTF-8
static QoreStringNode* stateful_substr(const QoreStringNode& str, qore_offset_t offset, const qore_offset_t* length,
        ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> utf8(str.convertEncoding(QCS_UTF8, xsink));
    if (!utf8) {
        return nullptr;
    }
    SimpleRefHolder<QoreStringNode> part(length ? utf8->substr(offset, *length, xsink) : utf8->substr(offset, xsink));
    if (!part) {
        return nullptr;
    }
    return part->convertEncoding(str.getEncoding(), xsink);
}

QoreStringNode* QoreStringNode::substr(qore_offset_t offset, ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        return stateful_substr(*this, offset, nullptr, xsink);
    }
    size_t byte_offset, byte_len;
    if (priv->compute_substr_range(offset, byte_offset, byte_len, xsink)) {
        return nullptr;
    }
    if (byte_len < QORE_VIEW_SUBSTR_THRESHOLD) {
        QoreStringNode* ns = new QoreStringNode(priv->getSliceEncoding(byte_offset, byte_len));
        ns->concat(priv->effective_buf() + byte_offset, byte_len);
        return ns;
    }
    return makeView(const_cast<QoreStringNode*>(this), byte_offset, byte_len);
}

QoreStringNode* QoreStringNode::substr(qore_offset_t offset, qore_offset_t length, ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        return stateful_substr(*this, offset, &length, xsink);
    }
    size_t byte_offset, byte_len;
    if (priv->compute_substr_range(offset, length, byte_offset, byte_len, xsink)) {
        return nullptr;
    }
    // (makeView() copies a part that does not reach the end of the string, issue #6239)
    if (byte_len < QORE_VIEW_SUBSTR_THRESHOLD) {
        QoreStringNode* ns = new QoreStringNode(priv->getSliceEncoding(byte_offset, byte_len));
        ns->concat(priv->effective_buf() + byte_offset, byte_len);
        return ns;
    }
    return makeView(const_cast<QoreStringNode*>(this), byte_offset, byte_len);
}

QoreStringNode* QoreStringNode::reverse() const {
    QoreStringNode* str = new QoreStringNode(priv->encoding);
    // the reversed text starts with the last character of the text (qore#8762)
    str->priv->encoding = priv->concat_reverse_part(*str->priv);
    return str;
}

QoreStringNode* QoreStringNode::regexSubst(QoreString& match, QoreString& subst, int opts,
        ExceptionSink* xsink) const {
    QoreRegexSubst regex;
    priv->setRegexOpts(regex, opts);
    if (regex.parseRT(&match, xsink)) {
        assert(*xsink);
        return nullptr;
    }
    return *xsink ? nullptr : regex.exec(this, &subst, xsink);
}

QoreStringNode* QoreStringNode::parseBase64ToString(const QoreEncoding* qe, ExceptionSink* xsink) const {
    SimpleRefHolder<BinaryNode> b(qore_parse_base64(priv->effective_buf(), priv->len, xsink));
    return binary_to_string<QoreStringNode>(b.release(), qe);
}

QoreStringNode* QoreStringNode::parseBase64ToString(ExceptionSink* xsink) const {
    return parseBase64ToString(QCS_DEFAULT, xsink);
}

QoreStringNode* QoreStringNode::parseBase64UrlToString(const QoreEncoding* qe, ExceptionSink* xsink) const {
    SimpleRefHolder<BinaryNode> b(qore_parse_base64_url(priv->effective_buf(), priv->len, xsink));
    return binary_to_string<QoreStringNode>(b.release(), qe);
}

QoreStringNode* QoreStringNode::parseBase64UrlToString(ExceptionSink* xsink) const {
    return parseBase64UrlToString(QCS_DEFAULT, xsink);
}

void QoreStringNode::getStringRepresentation(QoreString &str) const {
    qore_string_private::get(str)->concat(this);
}

// if del is true, then the returned DateTime * should be deleted, if false, then it should not
DateTime *QoreStringNode::getDateTimeRepresentation(bool& del) const {
    del = true;
    QoreAsciiCompatStringHelper str(*this);
    return new DateTime(str.c_str());
}

// assign date representation to a DateTime * (no action for complex types = default implementation)
void QoreStringNode::getDateTimeRepresentation(DateTime& dt) const {
    QoreAsciiCompatStringHelper str(*this);
    dt.setDate(str.c_str());
}

bool QoreStringNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    assert(xsink);
    if (get_node_type(v) == NT_STRING) {
        // note: safe; v is a node pointer, not a value: an inline short string has no node
        return equalSoft(*reinterpret_cast<const QoreStringNode*>(v), xsink);
    }
    QoreStringValueHelper str(v, getEncoding(), xsink);
    if (*xsink) {
        return false;
    }
    return equal(*str);
}

bool QoreStringNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    // note that "hard" equality checks now do encoding conversions if necessary
    if (get_node_type(v) == NT_STRING) {
        // note: safe; v is a node pointer, not a value: an inline short string has no node
        return equalSoft(*reinterpret_cast<const QoreStringNode*>(v), xsink);
    }
    return false;
}

QoreStringNode* QoreStringNode::stringRefSelf() const {
    ref();
    return const_cast<QoreStringNode*>(this);
}

const char* QoreStringNode::getTypeName() const {
    return getStaticTypeName();
}

int QoreStringNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    parse_context.typeInfo = stringTypeInfo;
    return 0;
}

QoreStringNode* QoreStringNode::extract(qore_offset_t offset, ExceptionSink* xsink) {
    QoreStringNode* str = new QoreStringNode(priv->encoding);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, 0, true, nullptr, str, xsink);
        return str;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset = priv->check_offset(offset);
        if (n_offset != priv->len)
            priv->splice_simple(n_offset, priv->len - n_offset, str);
    } else {
        priv->splice_complex(offset, xsink, str);
    }
    return str;
}

QoreStringNode* QoreStringNode::extract(qore_offset_t offset, qore_offset_t num, ExceptionSink* xsink) {
    QoreStringNode* str = new QoreStringNode(priv->encoding);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, nullptr, str, xsink);
        return str;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset, n_num;
        priv->check_offset(offset, num, n_offset, n_num);
        if (n_offset != priv->len && n_num)
            priv->splice_simple(n_offset, n_num, str);
    } else {
        priv->splice_complex(offset, num, xsink, str);
    }
    return str;
}

QoreStringNode* QoreStringNode::extract(qore_offset_t offset, qore_offset_t num, QoreValue strn,
        ExceptionSink* xsink) {
    QoreStringNodeValueHelper tmp(strn, priv->getEffectiveEncoding(), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (!tmp->strlen())
        return extract(offset, num, xsink);

    QoreStringNode* rv = new QoreStringNode(priv->encoding);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, *tmp, rv, xsink);
        return rv;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset, n_num;
        priv->check_offset(offset, num, n_offset, n_num);
        if (n_offset == priv->len) {
            if (!tmp->strlen())
                return rv;
            n_num = 0;
        }
        priv->splice_simple(n_offset, n_num, tmp->c_str(), tmp->strlen(), rv);
    } else {
        priv->splice_complex(offset, num, *tmp, xsink, rv);
    }
    return rv;
}

QoreNodeAsStringHelper::QoreNodeAsStringHelper(const AbstractQoreNode* n, int format_offset, ExceptionSink* xsink) {
    if (n) {
        str = n->getAsString(del, format_offset, xsink);
    } else {
        str = format_offset == FMT_YAML_SHORT ? &YamlNullString : &NothingTypeString;
        del = false;
    }
}

QoreNodeAsStringHelper::QoreNodeAsStringHelper(const QoreValue n, int format_offset, ExceptionSink* xsink) {
    str = n.getAsString(del, format_offset, xsink);
}

QoreNodeAsStringHelper::~QoreNodeAsStringHelper() {
    if (del) {
        delete str;
    }
}

QoreString* QoreNodeAsStringHelper::giveString() {
    if (!str) {
        return nullptr;
    }
    if (!del) {
        return str->copy();
    }

    QoreString* rv = str;
    del = false;
    str = nullptr;
    return rv;
}

const QoreString* QoreNodeAsStringHelper::operator->() {
    return str;
}

const QoreString* QoreNodeAsStringHelper::operator*() {
    return str;
}


static inline void q_numeric_string_release(QoreString* str) {
    delete str;
}

static inline void q_numeric_string_release(QoreStringNode* str) {
    str->deref();
}

//! gives the ASCII string of a number or boolean the target encoding of a value-to-string conversion
/** The digits, sign, decimal point and exponent of such a string are ASCII, which an ASCII-compatible encoding spells
    with the same bytes; any other target is converted.  The maker builds it in the default encoding, which is not the
    target when the caller asks for another one (for example a UTF-8 separator of join() while the default encoding is
    ISO-8859-1, as for the UTF-8 string literals of a source, #6816)
    @return 0 for OK, -1 if the conversion raised an exception
*/
template <typename S>
static int q_numeric_string_encoding(S*& str, const QoreEncoding* enc, ExceptionSink* xsink) {
    if (!enc || str->getEncoding() == enc) {
        return 0;
    }
    if (enc->isAsciiCompat() && str->getEncoding()->isAsciiCompat()) {
        str->setEncoding(enc);
        return 0;
    }
    if (!xsink) {
        return 0;
    }
    S* t = str->convertEncoding(enc, xsink);
    if (!t) {
        q_numeric_string_release(str);
        str = nullptr;
        return -1;
    }
    q_numeric_string_release(str);
    str = t;
    return 0;
}

void QoreStringValueHelper::setup(ExceptionSink* xsink, const QoreValue n, const QoreEncoding* enc) {
    str = nullptr;
    del = false;
    if (n.isEnum()) {
        setup(xsink, n.getEnumMember()->getValue(), enc);
        return;
    }
    qore_type_t t = n.getType();
    if (t == NT_BOOLEAN || t == NT_INT) {
        str = new QoreStringMaker(QLLD, n.getAsBigInt());
        del = true;
        if (q_numeric_string_encoding(str, enc, xsink)) {
            del = false;
        }
    } else if (t == NT_CHAR) {
        str = new QoreString("", enc ? enc : QCS_UTF8);
        int err = xsink ? str->concatUnicode(n.getChar(), xsink) : str->concatUnicode(n.getChar());
        if (err) {
            delete str;
            str = nullptr;
        } else {
            del = true;
        }
    } else if (t == NT_FLOAT) {
        str = new QoreString(n.getAsFloat());
        del = true;
        if (q_numeric_string_encoding(str, enc, xsink)) {
            del = false;
        }
    } else if (n.isShortString()) {
        char buf[7];
        n.getShortString(buf);
        str = new QoreString(buf, n.shortStringLen(), QCS_UTF8);
        del = true;
        if (xsink && enc && enc != QCS_UTF8) {
            QoreString* t = str->convertEncoding(enc, xsink);
            if (!t) {
                return;
            }
            delete str;
            str = t;
        }
    } else if (n.hasNode()) {
        const AbstractQoreNode* node = n.getInternalNode();
        //optimization to remove the need for a virtual function call in the most common case
        if (node->getType() == NT_STRING) {
            del = false;
            str = const_cast<QoreStringNode*>(n.get<const QoreStringNode>());
        } else {
            // a number that is too large for the sandbox memory limit raises an exception here; the string is then the
            // number in scientific notation
            if (xsink && t == NT_NUMBER) {
                qore_number_private::get(*n.get<const QoreNumberNode>())->checkStringSize(10, xsink);
            }
            str = n.get<const AbstractQoreNode>()->getStringRepresentation(del);
        }
        if (xsink && enc && qore_string_private::get(*str)->needsEncodingConversion(enc)) {
            QoreString* t = str->convertEncoding(enc, xsink);
            if (!t)
                return;
            if (del)
                delete str;
            str = t;
            del = true;
        }
    } else if (t == NT_NOTHING || t == NT_NULL) {
        str = NullString;
        del = false;
    } else {
        assert(false);
    }
}

QoreStringValueHelper::QoreStringValueHelper(const QoreValue n) {
    setup(nullptr, n);
}

QoreStringValueHelper::QoreStringValueHelper(const QoreValue n, const QoreEncoding* enc, ExceptionSink* xsink) {
    setup(xsink, n, enc);
}

QoreStringValueHelper::~QoreStringValueHelper() {
    if (del) {
        delete str;
    }
}

const QoreString* QoreStringValueHelper::operator->() {
    return str;
}

const QoreString* QoreStringValueHelper::operator*() {
    return str;
}

QoreStringValueHelper::operator bool() const {
    return str;
}

QoreString* QoreStringValueHelper::giveString() {
    if (!str) {
        return nullptr;
    }
    if (!del) {
        return str->copy();
    }

    QoreString* rv = str;
    del = false;
    str = nullptr;
    return rv;
}

char* QoreStringValueHelper::giveBuffer() {
    if (!str) {
        return nullptr;
    }
    if (!del) {
        return strdup(str->c_str());
    }
    char* rv = str->giveBuffer();
    delete str;
    del = false;
    str = nullptr;
    return rv;
}

bool QoreStringValueHelper::is_temp() const {
    return del;
}

void QoreStringNodeValueHelper::setup(ExceptionSink* xsink, const QoreValue n, const QoreEncoding* enc) {
    str = nullptr;
    del = false;
    if (n.isEnum()) {
        setup(xsink, n.getEnumBaseValue(), enc);
        return;
    }
    qore_type_t t = n.getType();
    if (t == NT_BOOLEAN || t == NT_INT) {
        str = new QoreStringNodeMaker(QLLD, n.getAsBigInt());
        del = true;
        if (q_numeric_string_encoding(str, enc, xsink)) {
            del = false;
        }
    } else if (t == NT_CHAR) {
        str = QoreValue::makeCharString(n.getChar(), enc ? enc : QCS_UTF8, xsink);
        del = true;
    } else if (t == NT_FLOAT) {
        str = q_float_to_string_node(n.getAsFloat());
        del = true;
        if (q_numeric_string_encoding(str, enc, xsink)) {
            del = false;
        }
    } else if (n.isShortString()) {
        char buf[7];
        n.getShortString(buf);
        str = new QoreStringNode(buf, n.shortStringLen(), QCS_UTF8);
        del = true;
        if (xsink && enc && enc != QCS_UTF8) {
            QoreStringNode* t = str->convertEncoding(enc, xsink);
            if (!t) {
                return;
            }
            str->deref();
            str = t;
        }
    } else if (n.hasNode()) {
        const AbstractQoreNode* node = n.getInternalNode();
        //optimization to remove the need for a virtual function call in the most common case
        if (node->getType() == NT_STRING) {
            del = false;
            str = const_cast<QoreStringNode*>(n.get<const QoreStringNode>());
        } else {
            // see QoreStringValueHelper::setup()
            if (xsink && t == NT_NUMBER) {
                qore_number_private::get(*n.get<const QoreNumberNode>())->checkStringSize(10, xsink);
            }
            del = true;
            str = new QoreStringNode;
            n.get<const AbstractQoreNode>()->getStringRepresentation(*str);
        }
        if (xsink && enc && qore_string_private::get(*str)->needsEncodingConversion(enc)) {
            QoreStringNode* t = str->convertEncoding(enc, xsink);
            if (!t)
                return;
            if (del)
                str->deref();
            str = t;
            del = true;
        }
    } else if (t == NT_NOTHING || t == NT_NULL) {
        str = NullString;
        del = false;
    } else {
        assert(false);
    }
}

QoreStringNodeValueHelper::QoreStringNodeValueHelper(const QoreValue n) {
    setup(nullptr, n);
}

QoreStringNodeValueHelper::QoreStringNodeValueHelper(const QoreValue n, const QoreEncoding* enc, ExceptionSink* xsink) {
    setup(xsink, n, enc);
}

QoreStringNodeValueHelper::~QoreStringNodeValueHelper() {
    if (del && str) {
        str->deref();
    }
}

const QoreStringNode* QoreStringNodeValueHelper::operator->() {
    return str;
}

const QoreStringNode* QoreStringNodeValueHelper::operator*() {
    return str;
}

QoreStringNodeValueHelper::operator bool() const {
    return str;
}

//! returns true if the referenced being managed is temporary
bool QoreStringNodeValueHelper::is_temp() const {
    return del;
}

QoreStringNode* QoreStringNodeValueHelper::getReferencedValue() {
    if (del) {
        del = false;
    } else if (str) {
        str->ref();
    }
    return str;
}
