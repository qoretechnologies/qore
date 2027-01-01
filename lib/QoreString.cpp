/*
    QoreString.cpp

    QoreString Class Definition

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
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreUtf8.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/IconvHelper.h"
#include "qore/intern/Utf8OffsetDecoder.h"
#include "qore/intern/StringReaderHelper.h"
#include "qore/intern/QoreRegexSubst.h"

#include <cctype>

// Debug-only check asserted before any in-place mutation on a QoreString.
// The Qore CoW convention requires callers to clone a QoreStringNode (via
// is_unique() + ->copy()) before mutating when its refcount is > 1.  If a
// QoreStringNodeView is outstanding on the same parent, mutating the parent
// without cloning corrupts the view's reads because views read the parent's
// *current* buffer.  Catch violators at the mutation site in debug builds;
// release builds compile this away to nothing.  We use the `owning_node`
// back-pointer populated by QoreStringNode ctors rather than dynamic_cast
// because QoreString is not polymorphic.
#ifndef NDEBUG
#  define QORE_ASSERT_MUTABLE(self) do { \
        const qore_string_private* _p = qore_string_private::get( \
            const_cast<QoreString*>(static_cast<const QoreString*>(self))); \
        if (_p->owning_node) { \
            assert(_p->owning_node->is_unique() && \
                "mutating a shared QoreStringNode: caller must check is_unique() " \
                "and clone via ->copy() before mutating (ref>1 strings must CoW)"); \
        } \
    } while (0)
#else
#  define QORE_ASSERT_MUTABLE(self) ((void)0)
#endif
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <iconv.h>
#include <map>
#include <memory>
#include <new>

//! returns a copy of a source string that is the target of an operation or part of its text, or nullptr if it cannot
//! be made (out of line: the slow path of the operations that take a source string)
static QORE_INTERN_NOINLINE QoreString* qore_own_source_copy(const QoreString* str);
#include <set>
#include <string>

// to be used for trim
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<intvec_t> default_whitespace_storage(intvec_t{
    ' ', '\t', '\n', '\r', '\v',
});
static intvec_t& default_whitespace = default_whitespace_storage.value;

struct code_table {
    char symbol;
    const char* code;
    unsigned len;
};

// complete set of characters to percent-encode (RFC 3986 http://tools.ietf.org/html/rfc3986)
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<int_set_t> url_reserved_storage;
static int_set_t& url_reserved = url_reserved_storage.value;

// maps from entity strings to unicode code points
typedef std::map<std::string, uint32_t> emap_t;
// entity map from strings to unicode code points
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<emap_t> emap_storage;
static emap_t& emap = emap_storage.value;

// maps from unicode code points to known entity references
typedef std::map<uint32_t, std::string> smap_t;
// entity map from unicode code points to strings
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<smap_t> smap_storage;
static smap_t& smap = smap_storage.value;

struct unicode_entity {
    // unicode code point for symbol
    uint32_t symbol;
    // entity string
    std::string entity;
};

// contains the 252 character entities in HTML + &apos; for XML
static const struct unicode_entity xhtml_entity_list[] = {
    {34, "quot"},         // HTML 2.0: double quotation mark
    {38, "amp"},          // HTML 2.0: ampersand
    {39, "apos"},         // XHTML 1.0: apostrophe
    {60, "lt"},           // HTML 2.0: less-than sign
    {62, "gt"},           // HTML 2.0: greater-than sign
    {160, "nbsp"},        // HTML 3.2: no-break space (non-breaking space)[d]
    {161, "iexcl"},       // HTML 3.2: inverted exclamation mark
    {162, "cent"},        // HTML 3.2: cent sign
    {163, "pound"},       // HTML 3.2: pound sign
    {164, "curren"},      // HTML 3.2: currency sign
    {165, "yen"},         // HTML 3.2: yen sign (yuan sign)
    {166, "brvbar"},      // HTML 3.2: broken bar (broken vertical bar)
    {167, "sect"},        // HTML 3.2: section sign
    {168, "uml"},         // HTML 3.2: diaeresis (spacing diaeresis); see Germanic umlaut
    {169, "copy"},        // HTML 3.2: copyright symbol
    {170, "ordf"},        // HTML 3.2: feminine ordinal indicator
    {171, "laquo"},       // HTML 3.2: left-pointing double angle quotation mark (left pointing guillemet)
    {172, "not"},         // HTML 3.2: not sign
    {173, "shy"},         // HTML 3.2: soft hyphen (discretionary hyphen)
    {174, "reg"},         // HTML 3.2: registered sign (registered trademark symbol)
    {175, "macr"},        // HTML 3.2: macron (spacing macron, overline, APL overbar)
    {176, "deg"},         // HTML 3.2: degree symbol
    {177, "plusmn"},      // HTML 3.2: plus-minus sign (plus-or-minus sign)
    {178, "sup2"},        // HTML 3.2: superscript two (superscript digit two, squared)
    {179, "sup3"},        // HTML 3.2: superscript three (superscript digit three, cubed)
    {180, "acute"},       // HTML 3.2: acute accent (spacing acute)
    {181, "micro"},       // HTML 3.2: micro sign
    {182, "para"},        // HTML 3.2: pilcrow sign (paragraph sign)
    {183, "middot"},      // HTML 3.2: middle dot (Georgian comma, Greek middle dot)
    {184, "cedil"},       // HTML 3.2: cedilla (spacing cedilla)
    {185, "sup1"},        // HTML 3.2: superscript one (superscript digit one)
    {186, "ordm"},        // HTML 3.2: masculine ordinal indicator
    {187, "raquo"},       // HTML 3.2: right-pointing double angle quotation mark (right pointing guillemet)
    {188, "frac14"},      // HTML 3.2: vulgar fraction one quarter (fraction one quarter)
    {189, "frac12"},      // HTML 3.2: vulgar fraction one half (fraction one half)
    {190, "frac34"},      // HTML 3.2: vulgar fraction three quarters (fraction three quarters)
    {191, "iquest"},      // HTML 3.2: inverted question mark (turned question mark)
    {192, "Agrave"},      // HTML 2.0: Latin capital letter A with grave accent (Latin capital letter A grave)
    {193, "Aacute"},      // HTML 2.0: Latin capital letter A with acute accent
    {194, "Acirc"},       // HTML 2.0: Latin capital letter A with circumflex
    {195, "Atilde"},      // HTML 2.0: Latin capital letter A with tilde
    {196, "Auml"},        // HTML 2.0: Latin capital letter A with diaeresis
    {197, "Aring"},       // HTML 2.0: Latin capital letter A with ring above (Latin capital letter A ring)
    {198, "AElig"},       // HTML 2.0: Latin capital letter AE (Latin capital ligature AE)
    {199, "Ccedil"},      // HTML 2.0: Latin capital letter C with cedilla
    {200, "Egrave"},      // HTML 2.0: Latin capital letter E with grave accent
    {201, "Eacute"},      // HTML 2.0: Latin capital letter E with acute accent
    {202, "Ecirc"},       // HTML 2.0: Latin capital letter E with circumflex
    {203, "Euml"},        // HTML 2.0: Latin capital letter E with diaeresis
    {204, "Igrave"},      // HTML 2.0: Latin capital letter I with grave accent
    {205, "Iacute"},      // HTML 2.0: Latin capital letter I with acute accent
    {206, "Icirc"},       // HTML 2.0: Latin capital letter I with circumflex
    {207, "Iuml"},        // HTML 2.0: Latin capital letter I with diaeresis
    {208, "ETH"},         // HTML 2.0: Latin capital letter Eth
    {209, "Ntilde"},      // HTML 2.0: Latin capital letter N with tilde
    {210, "Ograve"},      // HTML 2.0: Latin capital letter O with grave accent
    {211, "Oacute"},      // HTML 2.0: Latin capital letter O with acute accent
    {212, "Ocirc"},       // HTML 2.0: Latin capital letter O with circumflex
    {213, "Otilde"},      // HTML 2.0: Latin capital letter O with tilde
    {214, "Ouml"},        // HTML 2.0: Latin capital letter O with diaeresis
    {215, "times"},       // HTML 3.2: multiplication sign
    {216, "Oslash"},      // HTML 2.0: Latin capital letter O with stroke (Latin capital letter O slash)
    {217, "Ugrave"},      // HTML 2.0: Latin capital letter U with grave accent
    {218, "Uacute"},      // HTML 2.0: Latin capital letter U with acute accent
    {219, "Ucirc"},       // HTML 2.0: Latin capital letter U with circumflex
    {220, "Uuml"},        // HTML 2.0: Latin capital letter U with diaeresis
    {221, "Yacute"},      // HTML 2.0: Latin capital letter Y with acute accent
    {222, "THORN"},       // HTML 2.0: Latin capital letter THORN
    {223, "szlig"},       // HTML 2.0: Latin small letter sharp s (ess-zed); see German Eszett
    {224, "agrave"},      // HTML 2.0: Latin small letter a with grave accent
    {225, "aacute"},      // HTML 2.0: Latin small letter a with acute accent
    {226, "acirc"},       // HTML 2.0: Latin small letter a with circumflex
    {227, "atilde"},      // HTML 2.0: Latin small letter a with tilde
    {228, "auml"},        // HTML 2.0: Latin small letter a with diaeresis
    {229, "aring"},       // HTML 2.0: Latin small letter a with ring above
    {230, "aelig"},       // HTML 2.0: Latin small letter ae (Latin small ligature ae)
    {231, "ccedil"},      // HTML 2.0: Latin small letter c with cedilla
    {232, "egrave"},      // HTML 2.0: Latin small letter e with grave accent
    {233, "eacute"},      // HTML 2.0: Latin small letter e with acute accent
    {234, "ecirc"},       // HTML 2.0: Latin small letter e with circumflex
    {235, "euml"},        // HTML 2.0: Latin small letter e with diaeresis
    {236, "igrave"},      // HTML 2.0: Latin small letter i with grave accent
    {237, "iacute"},      // HTML 2.0: Latin small letter i with acute accent
    {238, "icirc"},       // HTML 2.0: Latin small letter i with circumflex
    {239, "iuml"},        // HTML 2.0: Latin small letter i with diaeresis
    {240, "eth"},         // HTML 2.0: Latin small letter eth
    {241, "ntilde"},      // HTML 2.0: Latin small letter n with tilde
    {242, "ograve"},      // HTML 2.0: Latin small letter o with grave accent
    {243, "oacute"},      // HTML 2.0: Latin small letter o with acute accent
    {244, "ocirc"},       // HTML 2.0: Latin small letter o with circumflex
    {245, "otilde"},      // HTML 2.0: Latin small letter o with tilde
    {246, "ouml"},        // HTML 2.0: Latin small letter o with diaeresis
    {247, "divide"},      // HTML 3.2: division sign (obelus)
    {248, "oslash"},      // HTML 2.0: Latin small letter o with stroke (Latin small letter o slash)
    {249, "ugrave"},      // HTML 2.0: Latin small letter u with grave accent
    {250, "uacute"},      // HTML 2.0: Latin small letter u with acute accent
    {251, "ucirc"},       // HTML 2.0: Latin small letter u with circumflex
    {252, "uuml"},        // HTML 2.0: Latin small letter u with diaeresis
    {253, "yacute"},      // HTML 2.0: Latin small letter y with acute accent
    {254, "thorn"},       // HTML 2.0: Latin small letter thorn
    {255, "yuml"},        // HTML 2.0: Latin small letter y with diaeresis
    {338, "OElig"},       // HTML 4.0: Latin capital ligature oe[e]
    {339, "oelig"},       // HTML 4.0: Latin small ligature oe[e]
    {352, "Scaron"},      // HTML 4.0: Latin capital letter s with caron
    {353, "scaron"},      // HTML 4.0: Latin small letter s with caron
    {376, "Yuml"},        // HTML 4.0: Latin capital letter y with diaeresis
    {402, "fnof"},        // HTML 4.0: Latin small letter f with hook (function, florin)
    {710, "circ"},        // HTML 4.0: modifier letter circumflex accent
    {732, "tilde"},       // HTML 4.0: small tilde
    {913, "Alpha"},       // HTML 4.0: Greek capital letter Alpha
    {914, "Beta"},        // HTML 4.0: Greek capital letter Beta
    {915, "Gamma"},       // HTML 4.0: Greek capital letter Gamma
    {916, "Delta"},       // HTML 4.0: Greek capital letter Delta
    {917, "Epsilon"},     // HTML 4.0: Greek capital letter Epsilon
    {918, "Zeta"},        // HTML 4.0: Greek capital letter Zeta
    {919, "Eta"},         // HTML 4.0: Greek capital letter Eta
    {920, "Theta"},       // HTML 4.0: Greek capital letter Theta
    {921, "Iota"},        // HTML 4.0: Greek capital letter Iota
    {922, "Kappa"},       // HTML 4.0: Greek capital letter Kappa
    {923, "Lambda"},      // HTML 4.0: Greek capital letter Lambda
    {924, "Mu"},          // HTML 4.0: Greek capital letter Mu
    {925, "Nu"},          // HTML 4.0: Greek capital letter Nu
    {926, "Xi"},          // HTML 4.0: Greek capital letter Xi
    {927, "Omicron"},     // HTML 4.0: Greek capital letter Omicron
    {928, "Pi"},          // HTML 4.0: Greek capital letter Pi
    {929, "Rho"},         // HTML 4.0: Greek capital letter Rho
    {931, "Sigma"},       // HTML 4.0: Greek capital letter Sigma
    {932, "Tau"},         // HTML 4.0: Greek capital letter Tau
    {933, "Upsilon"},     // HTML 4.0: Greek capital letter Upsilon
    {934, "Phi"},         // HTML 4.0: Greek capital letter Phi
    {935, "Chi"},         // HTML 4.0: Greek capital letter Chi
    {936, "Psi"},         // HTML 4.0: Greek capital letter Psi
    {937, "Omega"},       // HTML 4.0: Greek capital letter Omega
    {945, "alpha"},       // HTML 4.0: Greek small letter alpha
    {946, "beta"},        // HTML 4.0: Greek small letter beta
    {947, "gamma"},       // HTML 4.0: Greek small letter gamma
    {948, "delta"},       // HTML 4.0: Greek small letter delta
    {949, "epsilon"},     // HTML 4.0: Greek small letter epsilon
    {950, "zeta"},        // HTML 4.0: Greek small letter zeta
    {951, "eta"},         // HTML 4.0: Greek small letter eta
    {952, "theta"},       // HTML 4.0: Greek small letter theta
    {953, "iota"},        // HTML 4.0: Greek small letter iota
    {954, "kappa"},       // HTML 4.0: Greek small letter kappa
    {955, "lambda"},      // HTML 4.0: Greek small letter lambda
    {956, "mu"},          // HTML 4.0: Greek small letter mu
    {957, "nu"},          // HTML 4.0: Greek small letter nu
    {958, "xi"},          // HTML 4.0: Greek small letter xi
    {959, "omicron"},     // HTML 4.0: Greek small letter omicron
    {960, "pi"},          // HTML 4.0: Greek small letter pi
    {961, "rho"},         // HTML 4.0: Greek small letter rho
    {962, "sigmaf"},      // HTML 4.0: Greek small letter final sigma
    {963, "sigma"},       // HTML 4.0: Greek small letter sigma
    {964, "tau"},         // HTML 4.0: Greek small letter tau
    {965, "upsilon"},     // HTML 4.0: Greek small letter upsilon
    {966, "phi"},         // HTML 4.0: Greek small letter phi
    {967, "chi"},         // HTML 4.0: Greek small letter chi
    {968, "psi"},         // HTML 4.0: Greek small letter psi
    {969, "omega"},       // HTML 4.0: Greek small letter omega
    {977, "thetasym"},    // HTML 4.0: Greek theta symbol
    {978, "upsih"},       // HTML 4.0: Greek Upsilon with hook symbol
    {982, "piv"},         // HTML 4.0: Greek pi symbol
    {8194, "ensp"},       // HTML 4.0: en space[d]
    {8195, "emsp"},       // HTML 4.0: em space[d]
    {8201, "thinsp"},     // HTML 4.0: thin space[d]
    {8204, "zwnj"},       // HTML 4.0: zero-width non-joiner
    {8205, "zwj"},        // HTML 4.0: zero-width joiner
    {8206, "lrm"},        // HTML 4.0: left-to-right mark
    {8207, "rlm"},        // HTML 4.0: right-to-left mark
    {8211, "ndash"},      // HTML 4.0: en dash
    {8212, "mdash"},      // HTML 4.0: em dash
    {8216, "lsquo"},      // HTML 4.0: left single quotation mark
    {8217, "rsquo"},      // HTML 4.0: right single quotation mark
    {8218, "sbquo"},      // HTML 4.0: single low-9 quotation mark
    {8220, "ldquo"},      // HTML 4.0: left double quotation mark
    {8221, "rdquo"},      // HTML 4.0: right double quotation mark
    {8222, "bdquo"},      // HTML 4.0: double low-9 quotation mark
    {8224, "dagger"},     // HTML 4.0: dagger, obelisk
    {8225, "Dagger"},     // HTML 4.0: double dagger, double obelisk
    {8226, "bull"},       // HTML 4.0: bullet (black small circle)[f]
    {8230, "hellip"},     // HTML 4.0: horizontal ellipsis (three dot leader)
    {8240, "permil"},     // HTML 4.0: per mille sign
    {8242, "prime"},      // HTML 4.0: prime (minutes, feet)
    {8243, "Prime"},      // HTML 4.0: double prime (seconds, inches)
    {8249, "lsaquo"},     // HTML 4.0: single left-pointing angle quotation mark[g]
    {8250, "rsaquo"},     // HTML 4.0: single right-pointing angle quotation mark[g]
    {8254, "oline"},      // HTML 4.0: overline (spacing overscore)
    {8260, "frasl"},      // HTML 4.0: fraction slash (solidus)
    {8364, "euro"},       // HTML 4.0: euro sign
    {8465, "image"},      // HTML 4.0: black-letter capital I (imaginary part)
    {8472, "weierp"},     // HTML 4.0: script capital P (power set, Weierstrass p)
    {8476, "real"},       // HTML 4.0: black-letter capital R (real part symbol)
    {8482, "trade"},      // HTML 4.0: trademark symbol
    {8501, "alefsym"},    // HTML 4.0: alef symbol (first transfinite cardinal)[h]
    {8592, "larr"},       // HTML 4.0: leftwards arrow
    {8593, "uarr"},       // HTML 4.0: upwards arrow
    {8594, "rarr"},       // HTML 4.0: rightwards arrow
    {8595, "darr"},       // HTML 4.0: downwards arrow
    {8596, "harr"},       // HTML 4.0: left right arrow
    {8629, "crarr"},      // HTML 4.0: downwards arrow with corner leftwards (carriage return)
    {8656, "lArr"},       // HTML 4.0: leftwards double arrow[i]
    {8657, "uArr"},       // HTML 4.0: upwards double arrow
    {8658, "rArr"},       // HTML 4.0: rightwards double arrow[j]
    {8659, "dArr"},       // HTML 4.0: downwards double arrow
    {8660, "hArr"},       // HTML 4.0: left right double arrow
    {8704, "forall"},     // HTML 4.0: for all
    {8706, "part"},       // HTML 4.0: partial differential
    {8707, "exist"},      // HTML 4.0: there exists
    {8709, "empty"},      // HTML 4.0: empty set (null set); see also U+8960, ⌀
    {8711, "nabla"},      // HTML 4.0: del or nabla (vector differential operator)
    {8712, "isin"},       // HTML 4.0: element of
    {8713, "notin"},      // HTML 4.0: not an element of
    {8715, "ni"},         // HTML 4.0: contains as member
    {8719, "prod"},       // HTML 4.0: n-ary product (product sign)[k]
    {8721, "sum"},        // HTML 4.0: n-ary summation[l]
    {8722, "minus"},      // HTML 4.0: minus sign
    {8727, "lowast"},     // HTML 4.0: asterisk operator
    {8730, "radic"},      // HTML 4.0: square root (radical sign)
    {8733, "prop"},       // HTML 4.0: proportional to
    {8734, "infin"},      // HTML 4.0: infinity
    {8736, "ang"},        // HTML 4.0: angle
    {8743, "and"},        // HTML 4.0: logical and (wedge)
    {8744, "or"},         // HTML 4.0: logical or (vee)
    {8745, "cap"},        // HTML 4.0: intersection (cap)
    {8746, "cup"},        // HTML 4.0: union (cup)
    {8747, "int"},        // HTML 4.0: integral
    {8756, "there4"},     // HTML 4.0: therefore sign
    {8764, "sim"},        // HTML 4.0: tilde operator (varies with, similar to)[m]
    {8773, "cong"},       // HTML 4.0: congruent to
    {8776, "asymp"},      // HTML 4.0: almost equal to (asymptotic to)
    {8800, "ne"},         // HTML 4.0: not equal to
    {8801, "equiv"},      // HTML 4.0: identical to; sometimes used for 'equivalent to'
    {8804, "le"},         // HTML 4.0: less-than or equal to
    {8805, "ge"},         // HTML 4.0: greater-than or equal to
    {8834, "sub"},        // HTML 4.0: subset of
    {8835, "sup"},        // HTML 4.0: superset of[n]
    {8836, "nsub"},       // HTML 4.0: not a subset of
    {8838, "sube"},       // HTML 4.0: subset of or equal to
    {8839, "supe"},       // HTML 4.0: superset of or equal to
    {8853, "oplus"},      // HTML 4.0: circled plus (direct sum)
    {8855, "otimes"},     // HTML 4.0: circled times (vector product)
    {8869, "perp"},       // HTML 4.0: up tack (orthogonal to, perpendicular)[o]
    {8901, "sdot"},       // HTML 4.0: dot operator[p]
    {8968, "lceil"},      // HTML 4.0: left ceiling (APL upstile)
    {8969, "rceil"},      // HTML 4.0: right ceiling
    {8970, "lfloor"},     // HTML 4.0: left floor (APL downstile)
    {8971, "rfloor"},     // HTML 4.0: right floor
    {9001, "lang"},       // HTML 4.0: left-pointing angle bracket (bra)[q]
    {9002, "rang"},       // HTML 4.0: right-pointing angle bracket (ket)[r]
    {9674, "loz"},        // HTML 4.0: lozenge
    {9824, "spades"},     // HTML 4.0: black spade suit[f]
    {9827, "clubs"},      // HTML 4.0: black club suit (shamrock)[f]
    {9829, "hearts"},     // HTML 4.0: black heart suit (valentine)[f]
    {9830, "diams"},      // HTML 4.0: black diamond suit[f]
};

#define HTML_ASCII(c) (c==34||c==38||c==60||c==62)
#define XML_ASCII(c) (HTML_ASCII(c)||c==39)

#define NUM_ENTITIES (sizeof(xhtml_entity_list) / sizeof (struct unicode_entity))

static const struct code_table html_codes[] = {
    { '&', "&amp;", 5 },
    { '<', "&lt;", 4 },
    { '>', "&gt;", 4 },
    { '"', "&quot;", 6 },
};

#define NUM_HTML_CODES (sizeof(html_codes) / sizeof (struct code_table))

// for binary searches of non-spacing unicode characters
typedef std::map<int, int> intmap_t;

// non-spacing ranges - {end, start} so std::map::lower_bound() can be used
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<intmap_t> non_spacing_map_storage(intmap_t{
    {0x0036f, 0x00300}, {0x00486, 0x00483}, {0x00489, 0x00488}, {0x005bd, 0x00591},
    {0x005bf, 0x005bf}, {0x005c2, 0x005c1}, {0x005c5, 0x005c4}, {0x005c7, 0x005c7},
    {0x00603, 0x00600}, {0x00615, 0x00610}, {0x0065e, 0x0064b}, {0x00670, 0x00670},
    {0x006e4, 0x006d6}, {0x006e8, 0x006e7}, {0x006ed, 0x006ea}, {0x0070f, 0x0070f},
    {0x00711, 0x00711}, {0x0074a, 0x00730}, {0x007b0, 0x007a6}, {0x007f3, 0x007eb},
    {0x00902, 0x00901}, {0x0093c, 0x0093c}, {0x00948, 0x00941}, {0x0094d, 0x0094d},
    {0x00954, 0x00951}, {0x00963, 0x00962}, {0x00981, 0x00981}, {0x009bc, 0x009bc},
    {0x009c4, 0x009c1}, {0x009cd, 0x009cd}, {0x009e3, 0x009e2}, {0x00a02, 0x00a01},
    {0x00a3c, 0x00a3c}, {0x00a42, 0x00a41}, {0x00a48, 0x00a47}, {0x00a4d, 0x00a4b},
    {0x00a71, 0x00a70}, {0x00a82, 0x00a81}, {0x00abc, 0x00abc}, {0x00ac5, 0x00ac1},
    {0x00ac8, 0x00ac7}, {0x00acd, 0x00acd}, {0x00ae3, 0x00ae2}, {0x00b01, 0x00b01},
    {0x00b3c, 0x00b3c}, {0x00b3f, 0x00b3f}, {0x00b43, 0x00b41}, {0x00b4d, 0x00b4d},
    {0x00b56, 0x00b56}, {0x00b82, 0x00b82}, {0x00bc0, 0x00bc0}, {0x00bcd, 0x00bcd},
    {0x00c40, 0x00c3e}, {0x00c48, 0x00c46}, {0x00c4d, 0x00c4a}, {0x00c56, 0x00c55},
    {0x00cbc, 0x00cbc}, {0x00cbf, 0x00cbf}, {0x00cc6, 0x00cc6}, {0x00ccd, 0x00ccc},
    {0x00ce3, 0x00ce2}, {0x00d43, 0x00d41}, {0x00d4d, 0x00d4d}, {0x00dca, 0x00dca},
    {0x00dd4, 0x00dd2}, {0x00dd6, 0x00dd6}, {0x00e31, 0x00e31}, {0x00e3a, 0x00e34},
    {0x00e4e, 0x00e47}, {0x00eb1, 0x00eb1}, {0x00eb9, 0x00eb4}, {0x00ebc, 0x00ebb},
    {0x00ecd, 0x00ec8}, {0x00f19, 0x00f18}, {0x00f35, 0x00f35}, {0x00f37, 0x00f37},
    {0x00f39, 0x00f39}, {0x00f7e, 0x00f71}, {0x00f84, 0x00f80}, {0x00f87, 0x00f86},
    {0x00f97, 0x00f90}, {0x00fbc, 0x00f99}, {0x00fc6, 0x00fc6}, {0x01030, 0x0102d},
    {0x01032, 0x01032}, {0x01037, 0x01036}, {0x01039, 0x01039}, {0x01059, 0x01058},
    {0x011ff, 0x01160}, {0x0135f, 0x0135f}, {0x01714, 0x01712}, {0x01734, 0x01732},
    {0x01753, 0x01752}, {0x01773, 0x01772}, {0x017b5, 0x017b4}, {0x017bd, 0x017b7},
    {0x017c6, 0x017c6}, {0x017d3, 0x017c9}, {0x017dd, 0x017dd}, {0x0180d, 0x0180b},
    {0x018a9, 0x018a9}, {0x01922, 0x01920}, {0x01928, 0x01927}, {0x01932, 0x01932},
    {0x0193b, 0x01939}, {0x01a18, 0x01a17}, {0x01b03, 0x01b00}, {0x01b34, 0x01b34},
    {0x01b3a, 0x01b36}, {0x01b3c, 0x01b3c}, {0x01b42, 0x01b42}, {0x01b73, 0x01b6b},
    {0x01dca, 0x01dc0}, {0x01dff, 0x01dfe}, {0x0200f, 0x0200b}, {0x0202e, 0x0202a},
    {0x02063, 0x02060}, {0x0206f, 0x0206a}, {0x020ef, 0x020d0}, {0x0302f, 0x0302a},
    {0x0309a, 0x03099}, {0x0a806, 0x0a806}, {0x0a80b, 0x0a80b}, {0x0a826, 0x0a825},
    {0x0fb1e, 0x0fb1e}, {0x0fe0f, 0x0fe00}, {0x0fe23, 0x0fe20}, {0x0feff, 0x0feff},
    {0x0fffb, 0x0fff9}, {0x10a03, 0x10a01}, {0x10a06, 0x10a05}, {0x10a0f, 0x10a0c},
    {0x10a3a, 0x10a38}, {0x10a3f, 0x10a3f}, {0x1d169, 0x1d167}, {0x1d182, 0x1d173},
    {0x1d18b, 0x1d185}, {0x1d1ad, 0x1d1aa}, {0x1d244, 0x1d242}, {0xe0001, 0xe0001},
    {0xe007f, 0xe0020}, {0xe01ef, 0xe0100},
});
static intmap_t& non_spacing_map = non_spacing_map_storage.value;

void qore_string_init() {
    static int url_reserved_list[] = {
        '!', '*', '\'', '(',
        ')', ';', ':', '@',
        '&', '=', '+', '$',
        ',', '/', '?', '#',
        '[', ']', '%', '\'',
        '<', '>', '\\', '^',
        '`', '{', '}', '|',
        '~', ' '
    };
#define URLIST_SIZE (sizeof(url_reserved_list) / sizeof(int))

    for (unsigned i = 0; i < URLIST_SIZE; ++i)
        url_reserved.insert(url_reserved_list[i]);

    for (unsigned i = 0; i < NUM_ENTITIES; ++i) {
        assert(emap.find(xhtml_entity_list[i].entity) == emap.end());
        emap[xhtml_entity_list[i].entity] = xhtml_entity_list[i].symbol;
        assert(smap.find(xhtml_entity_list[i].symbol) == smap.end());
        smap[xhtml_entity_list[i].symbol] = xhtml_entity_list[i].entity;
    }
}

static unsigned get_unicode_from_utf8(const char* buf, unsigned bl) {
    if (bl == 1)
        return buf[0];

    if (bl == 2)
        return ((buf[0] & 0x1f) << 6)
            | (buf[1] & 0x3f);

    if (bl == 3)
        return ((buf[0] & 0x0f) << 12)
            | ((buf[1] & 0x3f) << 6)
            | (buf[2] & 0x3f);

    return (((unsigned)(buf[0] & 0x07)) << 18)
        | (((unsigned)(buf[1] & 0x3f)) << 12)
        | ((((unsigned)buf[2] & 0x3f)) << 6)
        | (((unsigned)buf[3] & 0x3f));
}

// based on: https://www.cl.cam.ac.uk/~mgk25/ucs/wcwidth.c by Markus Kuhn -- 2007-05-26 (Unicode 5.0)
size_t qore_get_unicode_character_width(int ucs) {
    // see if character is a non-spacing character or control character
    if (!ucs || (ucs < 32 || (ucs >= 0x7f && ucs < 0xa0))) {
        return 0;
    }

    intmap_t::const_iterator i = non_spacing_map.lower_bound(ucs);
    if (i != non_spacing_map.end()
        && (i->first == ucs || i->second <= ucs)) {
        return 0;
    }

    return 1 +
        (ucs >= 0x1100 &&
            (ucs <= 0x115f ||                    /* Hangul Jamo init. consonants */
                ucs == 0x2329 || ucs == 0x232a ||
                (ucs >= 0x2e80 && ucs <= 0xa4cf && ucs != 0x303f)
                ||                  /* CJK ... Yi */
                (ucs >= 0xac00 && ucs <= 0xd7a3) || /* Hangul Syllables */
                (ucs >= 0xf900 && ucs <= 0xfaff) || /* CJK Compatibility Ideographs */
                (ucs >= 0xfe10 && ucs <= 0xfe19) || /* Vertical forms */
                (ucs >= 0xfe30 && ucs <= 0xfe6f) || /* CJK Compatibility Forms */
                (ucs >= 0xff00 && ucs <= 0xff60) || /* Fullwidth Forms */
                (ucs >= 0xffe0 && ucs <= 0xffe6) ||
                (ucs >= 0x20000 && ucs <= 0x2fffd) ||
                (ucs >= 0x30000 && ucs <= 0x3fffd)));
}

static void base64_concat(qore_string_private& str, unsigned char c, size_t& linelen, size_t maxlinelen,
        bool url_encode = false) {
    c = table64[c];
    if (url_encode) {
        if (c == '+') {
            str.concat('-');
        } else if (c == '/') {
            str.concat('_');
        } else {
            str.concat(c);
        }
        // ignore maxlinelen when url_encode == true
        return;
    }
    str.concat(c);
    ++linelen;
    if (maxlinelen > 0 && linelen == maxlinelen) {
        str.concat("\r\n");
        linelen = 0;
    }
}

void qore_string_private::concatBase64(const char* bbuf, size_t size, size_t maxlinelen, bool url_encode) {
    //printd(0, "bbuf=%p, size=" QSD "\n", bbuf, size);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*this, bbuf, size);
    bbuf = src.get();
    if (!src.ok()) {
        return;
    }
    if (!size) {
        return;
    }

    size_t linelen = 0;

    unsigned char* p = (unsigned char*)bbuf;
    unsigned char* endbuf = p + size;
    while (p < endbuf) {
        // get 6 bits of data
        unsigned char c = p[0] >> 2;

        // byte 1: concat 1st 6-bit value
        base64_concat(*this, c, linelen, maxlinelen, url_encode);

        // byte 1: use remaining 2 bits in low order position
        c = (p[0] & 3) << 4;

        // check end
        if ((endbuf - p) == 1) {
            base64_concat(*this, c, linelen, maxlinelen, url_encode);
            if (!url_encode) {
                concat("==");
            }
            break;
        }

        // byte 2: get 4 bits to make next 6-bit unit
        c |= p[1] >> 4;

        // concat 2nd 6-bit value
        base64_concat(*this, c, linelen, maxlinelen, url_encode);

        // byte 2: get 4 low bits
        c = (p[1] & 15) << 2;

        if ((endbuf - p) == 2) {
            base64_concat(*this, c, linelen, maxlinelen, url_encode);
            if (!url_encode) {
                concat('=');
            }
            break;
        }

        // byte 3: get high 2 bits to make next 6-bit unit
        c |= p[2] >> 6;

        // concat 3rd 6-bit value
        base64_concat(*this, c, linelen, maxlinelen, url_encode);

        // byte 3: concat final 6 bits
        base64_concat(*this, p[2] & 63, linelen, maxlinelen, url_encode);
        p += 3;
    }
}

void qore_string_private::concatUTF8FromUnicode(unsigned code) {
    if (code > 0xffff) { // 4-byte code
        concat(0xf0 | ((code & (0x7 << 18)) >> 18));
        concat(0x80 | ((code & (0x3f << 12)) >> 12));
        concat(0x80 | ((code & (0x3f << 6)) >> 6));
        concat(0x80 | (code & 0x3f));
    } else if (code > 0x7ff) { // 3-byte code
        concat(0xe0 | ((code & (0xf << 12)) >> 12));
        concat(0x80 | ((code & (0x3f << 6)) >> 6));
        concat(0x80 | (code & 0x3f));
    } else if (code > 0x7f) { // 2-byte code
        concat(0xc0 | ((code & (0x1f << 6)) >> 6));
        concat(0x80 | (code & 0x3f));
    } else
        concat((char)code);
}

void QoreAsciiCompatStringHelper::setupSlow(const qore_string_private& str) {
    tmp.reset(new QoreString(QCS_UTF8));
    decodeToUtf8(str.encoding, str.effective_buf(), str.len, *tmp);
    buf = tmp->c_str();
    len = tmp->size();
    enc = QCS_UTF8;
}

// skips a byte order mark at the start of text in a generic Unicode encoding (the built-in "UTF-16", and one created
// on the fly, ex: "UTF-32") and sets the encoding to the one of the byte order found (ex: "UTF-32LE"); text without
// one is big-endian
static void q_skip_generic_bom(const char*& p, size_t& size, const QoreEncoding*& enc) {
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    if (ep->iconv_source_code.empty()) {
        return;
    }
    size_t bom_len;
    const QoreEncoding* bom_enc = ep->getBomEncoding(enc, p, size, bom_len);
    if (bom_enc) {
        p += bom_len;
        size -= bom_len;
        enc = bom_enc;
    }
}

// decodes text with iconv; for an encoding with no character decoding functions (ex: EBCDIC), or one whose text can
// start with a byte order mark in either byte order (ex: "UTF-32"), which iconv resolves
static void decode_to_utf8_iconv(const QoreEncoding* enc, const char* p, size_t size, QoreString& out) {
    q_skip_generic_bom(p, size, enc);
    qore_string_private* op = qore_string_private::get(out);
    IconvHelper c(QCS_UTF8, enc, nullptr);
    if (!c.isValid()) {
        op->concatUTF8FromUnicode(0xfffd);
        return;
    }
    char buf[1024];
    char* ib = const_cast<char*>(p);
    size_t il = size;
    // after the input is converted, iconv is called once more to complete the output of a stateful encoding
    bool flushing = false;
    while (true) {
        char* ob = buf;
        size_t ol = sizeof(buf);
        size_t rc = flushing ? c.iconv(nullptr, nullptr, &ob, &ol) : c.iconv(&ib, &il, &ob, &ol);
        int err = errno;
        out.concat(buf, ob - buf);
        if (rc == static_cast<size_t>(-1)) {
            if (err == E2BIG) {
                continue;
            }
            // an invalid or incomplete character, where parsing stops
            op->concatUTF8FromUnicode(0xfffd);
            return;
        }
        if (flushing) {
            return;
        }
        assert(!il);
        flushing = true;
    }
}

void QoreAsciiCompatStringHelper::decodeToUtf8(const QoreEncoding* enc, const char* p, size_t size,
        QoreString& out) {
    assert(enc);
    assert(!enc->isAsciiCompat());
    assert(out.getEncoding() == QCS_UTF8);
    {
        // the built-in generic "UTF-16" encoding is decoded with its character functions, as the explicit UTF-16
        // encodings are (qore#6604), in the byte order of a byte order mark at the start of the text
        const qore_encoding_private* ep = qore_encoding_private::get(*enc);
        if (!ep->get_unicode || (!ep->iconv_target_code.empty() && enc != QCS_UTF16)) {
            decode_to_utf8_iconv(enc, p, size, out);
            return;
        }
    }
    // a byte order mark gives the byte order of a string in the generic "UTF-16" encoding (big-endian by default)
    q_skip_generic_bom(p, size, enc);
    const char* end = p + size;
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    qore_string_private* op = qore_string_private::get(out);
    // most characters in a string to be parsed are ASCII and need one byte each
    op->check_char(op->len + static_cast<size_t>(end - p) / ep->getMinCharWidth() + 1);
    while (p < end) {
        size_t left = static_cast<size_t>(end - p);
        qore_offset_t clen = enc->getCharLen(p, left);
        if (clen < 0) {
            // an incomplete character at the end of the string
            op->concatUTF8FromUnicode(0xfffd);
            break;
        }
        if (!clen) {
            // an invalid character (ex: an unpaired surrogate in UTF-16) is replaced, and the text after it is
            // decoded: only its first code unit is skipped, since the next one may be a valid character (qore#6604)
            op->concatUTF8FromUnicode(0xfffd);
            size_t unit = ep->getMinCharWidth();
            p += unit < left ? unit : left;
            continue;
        }
        unsigned code = ep->getUnicode(p);
        // the character functions accept no surrogate code point as a character
        assert(code < 0xd800 || code > 0xdfff);
        op->concatUTF8FromUnicode(code);
        p += clen;
    }
}

// the target must be ASCII-compatible; QoreString::concatDecodeUrl() and QoreString::concatDecodeUriRequest()
// decode to a target in another encoding through UTF-8
int qore_string_private::concatDecodeUriIntern(ExceptionSink* xsink, const qore_string_private& str,
        bool detect_query) {
    if (!getEncoding()->isAsciiCompat()) {
        xsink->raiseException("UNSUPPORTED-ENCODING", "cannot decode a URI to non-ASCII-compatible encoding \"%s\"",
            getEncoding()->getCode());
        return -1;
    }

    // the fragment starts at the first "#" in the path or in the query, and goes to the end
    int state = QUS_PATH;
    // the decoded text is appended from here; it is checked when the decoding is complete
    size_t start = len;

    // the whole string is decoded, including any part after a NUL character
    const char* url = str.effective_buf();
    const char* end = url + str.len;
    while (url < end) {
        int x1 = getHex(url);
        if (x1 >= 0) {
            // see if a multi-byte char is starting
            if ((x1 & 0xc0) == 0xc0) {
                int x2 = getHex(url);
                if (x2 == -1) {
                    xsink->raiseException("URL-ENCODING-ERROR", "percent encoding indicated a multi-byte UTF-8 "
                        "character but only one byte was provided");
                    return -1;
                }
                // check for a 3-byte sequence
                if (x1 & 0x20) {
                    int x3 = getHex(url);
                    if (x3 == -1) {
                        xsink->raiseException("URL-ENCODING-ERROR", "percent encoding indicated a %s-byte UTF-8 "
                            "character but only two bytes were provided", (x1 & 0x10) ? "four" : "three");
                        return -1;
                    }

                    // check for a 4-byte sequence
                    if (x1 & 0x10) {
                        int x4 = getHex(url);
                        if (x4 == -1) {
                            xsink->raiseException("URL-ENCODING-ERROR", "percent encoding indicated a four-byte "
                                "UTF-8 character but only three bytes were provided");
                            return -1;
                        }
                        if (!(x2 & 0x80 && x3 & 0x80 && x4 & 0x80)) {
                            xsink->raiseException("URL-ENCODING-ERROR", "percent encoding gave an invalid four-byte "
                                "UTF-8 character");
                            return -1;
                        }

                        // if utf8 then concat directly
                        if (encoding == QCS_UTF8) {
                            concat((char)x1);
                            concat((char)x2);
                            concat((char)x3);
                            concat((char)x4);
                        } else {
                            unsigned cp = (((unsigned)(x1 & 0x07)) << 18)
                                | (((unsigned)(x2 & 0x3f)) << 12)
                                | ((((unsigned)x3 & 0x3f)) << 6)
                                | (((unsigned)x4 & 0x3f));
                            if (concatUnicode(cp, xsink))
                                return -1;
                        }
                        continue;
                    }
                    // 3-byte sequence
                    if (!(x2 & 0x80 && x3 & 0x80)) {
                        xsink->raiseException("URL-ENCODING-ERROR", "percent encoding gave an invalid three-byte "
                            "UTF-8 character");
                        return -1;
                    }

                    // if utf8 then concat directly
                    if (encoding == QCS_UTF8) {
                        concat((char)x1);
                        concat((char)x2);
                        concat((char)x3);
                    } else {
                        unsigned cp = (((unsigned)(x1 & 0x0f)) << 12)
                            | (((unsigned)(x2 & 0x3f)) << 6)
                            | (((unsigned)x3 & 0x3f));

                        if (concatUnicode(cp, xsink))
                            return -1;
                    }
                    continue;
                }
                // 2-byte sequence
                if (!(x2 & 0x80)) {
                    xsink->raiseException("URL-ENCODING-ERROR", "percent encoding gave an invalid two-byte UTF-8 "
                        "character");
                    return -1;
                }

                // if utf8 then concat directly
                if (encoding == QCS_UTF8) {
                    concat((char)x1);
                    concat((char)x2);
                } else {
                    unsigned cp = (((unsigned)(x1 & 0x1f)) << 6)
                        | ((unsigned)(x2 & 0x3f));
                    if (concatUnicode(cp, xsink))
                        return -1;
                }
                continue;
            }
            // single byte
            concat(x1);
            continue;
        }

        if (detect_query && state != QUS_FRAGMENT) {
            if (*url == '#') {
                state = QUS_FRAGMENT;
            } else if (state == QUS_PATH) {
                if (*url == '?') {
                    state = QUS_QUERY;
                }
            } else if (*url == '+') {
                ++url;
                concat(' ');
                continue;
            }
        }

        concat(*(url++));
    }

    // percent encoding can give byte sequences that are not valid in the target encoding (ex: "%FF", "%C0%AF", a
    // lone continuation byte or a surrogate in UTF-8), and the source can have raw bytes that are not; such a result
    // is not text and is refused, so that what is decoded from outside the program is valid text (qore#6554)
    if (len > start) {
        size_t bad = 0;
        bool valid;
        if (encoding == QCS_UTF8) {
            bool incomplete = false;
            bad = IconvHelper::validUtf8Prefix(effective_buf() + start, len - start, incomplete);
            valid = (bad == len - start);
        } else {
            QoreString decoded(effective_buf() + start, len - start, encoding);
            valid = qore_string_encoding_valid(decoded);
        }
        if (!valid) {
            // the target is left as it was
            terminate(start);
            if (encoding == QCS_UTF8) {
                xsink->raiseException("URL-ENCODING-ERROR", "decoding gave a string that is not valid UTF-8: invalid "
                    "byte sequence at byte offset %zu of the decoded string", bad);
            } else {
                xsink->raiseException("URL-ENCODING-ERROR", "decoding gave a string that is not valid in encoding "
                    "\"%s\"", encoding->getCode());
            }
            return -1;
        }
    }
    return 0;
}

// the target must be ASCII-compatible; QoreString::concatEncodeUriRequest() encodes to a target in another
// encoding through UTF-8
int qore_string_private::concatEncodeUriRequest(ExceptionSink* xsink, const qore_string_private& str) {
    assert(str.len);

    if (!getEncoding()->isAsciiCompat()) {
        xsink->raiseException("UNSUPPORTED-ENCODING", "cannot encode a URI to non-ASCII-compatible encoding \"%s\"",
            getEncoding()->getCode());
        return -1;
    }

    int state = QUS_PATH;

    // the whole string is encoded, including any part after a NUL character
    const unsigned char* p = (const unsigned char*)str.effective_buf();
    const unsigned char* end = p + str.len;
    while (p < end) {
        if ((*p) == '%') {
            concat("%25");
        } else if (*p == '"') {
            concat("%22");
        } else if (*p > 127) {
            // a negative length means an incomplete character at the end of the string
            qore_offset_t len = q_UTF8_get_char_len((const char*)p, end - p);
            if (len <= 0) {
                xsink->raiseException("INVALID-ENCODING", "invalid UTF-8 encoding found in string");
                return -1;
            }
            // add UTF-8 percent-encoded characters
            for (qore_offset_t i = 0; i < len; ++i) {
                sprintf("%%%X", (unsigned)p[i]);
            }
            p += len;
            continue;
        } else if (state == QUS_PATH) {
            if ((*p) == '?') {
                state = QUS_QUERY;
                concat(*p);
            } else if ((*p) == '#') {
                state = QUS_FRAGMENT;
                concat(*p);
            } else if ((*p) == ' ')
                concat("%20");
            else
                concat(*p);
        } else if (state == QUS_QUERY) {
            if ((*p) == '#') {
                state = QUS_FRAGMENT;
                concat(*p);
            } else if ((*p) == ' ')
                concat('+');
            else if ((*p) == '+')
                concat("%2b");
            else
                concat(*p);
        } else {
            assert(state == QUS_FRAGMENT);
            if ((*p) == ' ')
                concat("%20");
            else
                concat(*p);
        }

        ++p;
    }

    return 0;
}

// The first non-ASCII byte in [prefix, end), or end if all bytes are ASCII, including embedded nulls.
static inline size_t qore_ascii_prefix_end(const char* b, size_t prefix, size_t end) {
    constexpr size_t ascii_high_bit_mask = (~static_cast<size_t>(0) / 0xff) * 0x80;
    size_t i = prefix;
    while (end - i >= sizeof(size_t)) {
        size_t word;
        memcpy(&word, b + i, sizeof(word));
        if (word & ascii_high_bit_mask) {
            break;
        }
        i += sizeof(size_t);
    }
    while (i < end && static_cast<unsigned char>(b[i]) < 0x80) {
        ++i;
    }
    return i;
}

// static function
bool qore_string_private::conversion_needs_roundtrip_check(const QoreEncoding* from, const QoreEncoding* to,
        const char* src, size_t src_len) {
    if (from == to) {
        return false;
    }
    // every character has a representation in Unicode, so these conversions cannot lose data
    if (qore_encoding_private::get(*to)->unicode_complete) {
        return false;
    }
    // an all-ASCII source moving between ASCII-compatible encodings cannot lose data either;
    // this keeps the common case free of a second conversion
    if (from->isAsciiCompat() && to->isAsciiCompat()) {
        return qore_ascii_prefix_end(src, 0, src_len) != src_len;
    }
    return true;
}

// static function
size_t qore_string_private::find_unconvertible_char(const char* src, size_t len, const QoreEncoding* from,
        const QoreEncoding* to, size_t fallback) {
    Utf8OffsetDecoder decoder(from, nullptr);
    if (!decoder.isValid()) {
        return fallback;
    }
    std::string utf8;
    // the byte position in utf8 and the byte offset in the source of each character
    std::vector<std::pair<size_t, int64>> chars;
    int rc = decoder.decode(src, len, utf8, [&chars] (size_t pos, int64 offset) {
        chars.emplace_back(pos, offset);
    });
    if (to != QCS_UTF8) {
        // every ASCII character has its own byte in an ASCII-compatible encoding
        bool ascii_compat = to->isAsciiCompat();
        for (size_t i = 0, e = chars.size(); i < e; ++i) {
            size_t start = chars[i].first;
            size_t end = i + 1 < e ? chars[i + 1].first : utf8.size();
            if (ascii_compat && end - start == 1 && !(static_cast<unsigned char>(utf8[start]) & 0x80)) {
                continue;
            }
            QoreString check(to);
            if (convert_encoding_intern(utf8.data() + start, end - start, QCS_UTF8, check, to, nullptr, true,
                    false)) {
                return static_cast<size_t>(chars[i].second);
            }
        }
    }
    if (rc == -1) {
        return static_cast<size_t>(decoder.errorOffset());
    }
    if (decoder.hasPending()) {
        return static_cast<size_t>(decoder.pendingOffset());
    }
    return fallback;
}

// static function
int qore_string_private::convert_stateful_intern(const char* src, size_t src_len, const QoreEncoding* from,
        QoreString& targ, const QoreEncoding* nccs, ExceptionSink* xsink, bool verify, bool locate,
        size_t* err_offset) {
    Utf8OffsetDecoder decoder(from, xsink);
    if (!decoder.isValid()) {
        return -1;
    }
    std::string utf8;
    // the byte position in utf8 and the byte offset in the source of each character
    std::vector<std::pair<size_t, int64>> chars;
    int rc = decoder.decode(src, src_len, utf8, [&chars] (size_t pos, int64 offset) {
        chars.emplace_back(pos, offset);
    }, xsink);
    if (rc == -2) {
        // the exception has been raised
        return -1;
    }
    if (rc == -1 || decoder.hasPending()) {
        size_t offset = static_cast<size_t>(rc == -1 ? decoder.errorOffset() : decoder.pendingOffset());
        if (err_offset) {
            *err_offset = offset;
        }
        IconvHelper::reportIllegalSequence(offset, from, nccs, xsink);
        return -1;
    }
    if (nccs == QCS_UTF8) {
        targ.allocate(utf8.size() + 1);
        memcpy(targ.priv->ownedBuffer(), utf8.data(), utf8.size());
        targ.priv->len = utf8.size();
        targ.priv->ownedBuffer()[utf8.size()] = '\0';
        return 0;
    }
    size_t utf8_offset = 0;
    if (convert_encoding_intern(utf8.data(), utf8.size(), QCS_UTF8, targ, nccs, nullptr, verify, locate,
            &utf8_offset)) {
        // the offset of the character in the source: the last character that starts at or before the UTF-8 offset
        int64 offset = 0;
        for (const auto& c : chars) {
            if (c.first > utf8_offset) {
                break;
            }
            offset = c.second;
        }
        if (err_offset) {
            *err_offset = static_cast<size_t>(offset);
        }
        IconvHelper::reportIllegalSequence(offset, from, nccs, xsink);
        return -1;
    }
    return 0;
}

int qore_string_private::convert_encoding_intern(const char* src, size_t src_len, const QoreEncoding* from,
        QoreString& targ, const QoreEncoding* nccs, ExceptionSink* xsink, bool verify, bool locate,
        size_t* err_offset) {
    assert(targ.priv->getEncoding() == nccs);
    assert(targ.empty());

    // A decoder can establish the identity of ASCII bytes even when iconv has no encoder (GBK on musl).
    // Test the bytes first so an ordinary non-ASCII conversion does not probe either encoding.
    if (from->isAsciiCompat() && nccs->isAsciiCompat() && qore_ascii_prefix_end(src, 0, src_len) == src_len
            && qore_encoding_private::get(*from)->isAsciiIdentical()
            && qore_encoding_private::get(*nccs)->isAsciiIdentical()) {
        targ.concat(src, src_len);
        return 0;
    }

    // text in a generic Unicode encoding (ex: "UTF-16", "UTF-32") can start with a byte order mark in either byte
    // order, which gives its byte order and is not converted; iconv converts the text with the explicit name of the
    // byte order (see IconvHelper::getIconvCode())
    size_t bom_len = src_len;
    q_skip_generic_bom(src, src_len, from);
    // the offsets of the errors are those in the text given, with its byte order mark
    bom_len -= src_len;

    // where the platform's iconv decodes stateful text cut off in a character as other characters instead of failing,
    // the text is decoded one byte at a time
    if (qore_encoding_private::isStateful(from) && !IconvHelper::reportsTruncatedStatefulInput()) {
        return convert_stateful_intern(src, src_len, from, targ, nccs, xsink, verify, locate, err_offset);
    }

    IconvHelper c(nccs, from, xsink);
    if (xsink && *xsink)
        return -1;
    // Also check if iconv handle is valid when xsink is null
    if (!c.isValid())
        return -1;

    // Grow geometrically so retries take linear time in the size of the output.  Restart each attempt with a
    // reset descriptor: older Apple iconv implementations consume input without accounting for all the output
    // written on E2BIG (for example with ISO-2022-JP), so resuming can silently drop characters.  A complete
    // attempt also preserves iconv's count of non-reversible conversions, which is not returned on E2BIG.
    size_t al = src_len + STR_CLASS_BLOCK;
    targ.allocate(al + 1);
    while (true) {
        char* ib = const_cast<char*>(src);
        size_t ilen = src_len;
        char* ob = targ.priv->ownedBuffer();
        size_t olen = al;
        size_t rc = c.iconv(&ib, &ilen, &ob, &olen, xsink);
        if (rc == static_cast<size_t>(-1)) {
            switch (errno) {
                case ECANCELED:
                    // the exception has been raised
                    targ.clear();
                    return -1;
                case EINVAL:
                case EILSEQ:
                    if (err_offset) {
                        *err_offset = (ib - src) + bom_len;
                    }
                    c.reportIllegalSequence((ib - src) + bom_len, xsink);
                    targ.clear();
                    return -1;
                case E2BIG:
                    if (c.iconv(nullptr, nullptr, nullptr, nullptr) == static_cast<size_t>(-1)) {
                        c.reportUnknownError(xsink);
                        targ.clear();
                        return -1;
                    }
                    al *= 2;
                    targ.allocate(al + 1);
                    break;
                default: {
                    c.reportUnknownError(xsink);
                    targ.clear();
                    return -1;
                }
            }
        } else if (rc > 0) {
            // issue #2500 non-reversible encoding executed (i.e. source char does not exist in target encoding); the
            // count gives no position, so the first character that cannot be converted is found
            size_t offset = (locate ? find_unconvertible_char(src, src_len, from, nccs, ib - src) : ib - src) + bom_len;
            if (err_offset) {
                *err_offset = offset;
            }
            c.reportIllegalSequence(offset, xsink);
            targ.clear();
            return -1;
        } else {
            // write the bytes that return a stateful encoding (ex: UTF-7, ISO-2022-JP) to its initial state; without
            // them, the last characters of the output cannot be decoded
            if (c.iconv(nullptr, nullptr, &ob, &olen) == static_cast<size_t>(-1)) {
                if (errno != E2BIG) {
                    c.reportUnknownError(xsink);
                    targ.clear();
                    return -1;
                }
                // retry the conversion with a larger buffer
                if (c.iconv(nullptr, nullptr, nullptr, nullptr) == static_cast<size_t>(-1)) {
                    c.reportUnknownError(xsink);
                    targ.clear();
                    return -1;
                }
                al *= 2;
                targ.allocate(al + 1);
                continue;
            }
            // terminate string
            targ.priv->ownedBuffer()[al - olen] = '\0';
            targ.priv->len = al - olen;
            break;
        }
    }

    // Apple's system libiconv transliterates a character the target encoding cannot represent
    // and still returns 0, so on that platform neither the EILSEQ branch nor the issue #2500
    // "rc > 0" branch above ever fires and the approximation would be returned as if it were
    // the real conversion.  Establish representability the same way concat_case_mapped() does:
    // convert the result back and require it to reproduce the source exactly.  Platforms whose
    // iconv reports the loss keep the original path and never pay for a second conversion.
    if (verify && !IconvHelper::reportsNonReversibleConversions()
            && conversion_needs_roundtrip_check(from, nccs, src, src_len)) {
        QoreString check(from);
        if (convert_encoding_intern(targ.priv->ownedBuffer(), targ.priv->len, nccs, check, from, nullptr, false)
                || check.priv->len != src_len
                || memcmp(check.priv->ownedBuffer(), src, src_len)) {
            // report the first character that did not survive the round trip
            size_t offset = 0;
            while (offset < src_len && offset < check.priv->len
                    && check.priv->ownedBuffer()[offset] == src[offset]) {
                ++offset;
            }
            if (locate) {
                offset = find_unconvertible_char(src, src_len, from, nccs, offset);
            }
            offset += bom_len;
            if (err_offset) {
                *err_offset = offset;
            }
            c.reportIllegalSequence(offset, xsink);
            targ.clear();
            return -1;
        }
    }

    // note: no byte order mark is written to a generic Unicode encoding (ex: "UTF-16", "UTF-32"): IconvHelper
    // requests its explicit big-endian name (ex: "UTF-16BE"), so iconv never writes a byte order mark or
    // native-endian code units
    return 0;
}

unsigned int qore_string_private::getUnicodePointFromBytePos(size_t offset, unsigned& clen, ExceptionSink* xsink) const {
    if (isStateful()) {
        // the bytes at an offset are a character only in the shift state at that offset; every function that walks
        // the characters of a string walks the text of a string in a stateful encoding in UTF-8
        raiseStatefulByteOffsetError(xsink);
        // guarantees the progress of a loop over the characters
        clen = offset < len ? static_cast<unsigned>(len - offset) : 1;
        return static_cast<unsigned int>(-1);
    }
    // gets the unicode code point (source may be a view); at or after the end of the string, there is no character:
    // QoreEncoding::getUnicode() returns 0 with a length of 0 there and reads no byte, so the loops over the
    // characters of a string pay no check of their own
    const char* b = effective_buf();
    return getEffectiveEncoding()->getUnicode(b + offset, b + len, clen, xsink);
}

int qore_string_private::concatEncode(ExceptionSink* xsink, const QoreString& str, unsigned code) {
    //printd(5, "qore_string_private::concatEncode() '%s' code: 0x%x\n", str.c_str(), code);

    // if it's not a null string
    if (!str.priv->len)
        return 0;

    // if no encoding should be done, then just concat normally
    if (!code) {
        concat(&str, xsink);
        return *xsink ? -1 : 0;
    }

    if (!getEncoding()->isAsciiCompat()) {
        // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
        // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
        // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
        QoreString utf8(QCS_UTF8);
        if (utf8.priv->concatEncode(xsink, str, code)) {
            return -1;
        }
        concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }

    qore_string_private* p = 0;
    TempEncodingHelper cstr;

    // convert getEncoding() if we are not going to encode all non-ascii characters anyway
    if (!(code & CE_NONASCII)) {
        if (!cstr.set(&str, getEncoding(), xsink))
            return -1;
        p = cstr->priv;
    } else {
        if (!str.priv->getEncoding()->isAsciiCompat()) {
            // the characters of text in an encoding that is not ASCII-compatible are read from its text in UTF-8
            if (!cstr.set(&str, QCS_UTF8, xsink)) {
                return -1;
            }
            p = cstr->priv;
        } else {
            p = str.priv;
        }
    }

    //printd(5, "qore_string_private::concatEncode() p: %p '%s' len: %d\n", p, p->effective_buf(), p->len);

    allocate(len + p->len + p->len / 10 + 10); // avoid reallocations inside the loop, value guesstimated
    const char* p_buf = p->effective_buf();
    for (size_t i = 0; i < p->len; ++i) {
        // see if we are dealing with a non-ascii character (source may be a view)
        const unsigned char c = p_buf[i];
        if ((c & 0x80)) {
            unsigned len = 0;
            unsigned cp = p->getUnicodePointFromBytePos(i, len, xsink);
            if (*xsink)
                return -1;
            if ((code & CE_HTML)) {
                assert(len);
                assert(cp);
                // see if it's an known special character
                smap_t::iterator si = smap.find(cp);
                //printd(5, "qore_string_private::concatEncode() i: %u c: %u cp: %u len: %u found: %s (%s)\n", i, c,
                //    cp, len, si != smap.end() ? "true" : "false", getEncoding()->getCode());
                if (si != smap.end()) {
                    sprintf("&%s;", si->second.c_str());
                    i += len - 1;
                    continue;
                }
            }

            if (code & CE_NONASCII) {
                // otherwise just output the character entity
                sprintf("&#%u;", cp);
                i += len - 1;
                continue;
            }

            // the character is not encoded: all of its bytes are output, as the bytes after the first one of a
            // multi-byte character are not characters themselves (ex: in EUC-JP, GB18030, or Big5)
            assert(len);
            for (unsigned j = 0; j < len; ++j) {
                concat(p_buf[i + j]);
            }
            i += len - 1;
            continue;
        } else if (((code & CE_HTML) && HTML_ASCII(c))
                || ((code & CE_XML) && XML_ASCII(c))) {
            smap_t::iterator it = smap.find(c);
            assert(it != smap.end());
            concat('&');
            concat(it->second.c_str());
            concat(';');
            continue;
        }

        concat(p_buf[i]);
    }
    return 0;
}

int qore_string_private::concatDecode(ExceptionSink* xsink, const QoreString& str, unsigned code) {
   // if it's not a null string
   if (!str.priv->len)
      return 0;

   // if no decoding should be done, then just concat normally
   if (!code) {
      concat(&str, xsink);
      return *xsink ? -1 : 0;
   }

   const QoreEncoding* enc = getEncoding();
   if (!enc->isAsciiCompat()) {
       // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
       // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
       // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
       QoreString utf8(QCS_UTF8);
       if (utf8.priv->concatDecode(xsink, str, code)) {
           return -1;
       }
       concat(&utf8, xsink);
       return *xsink ? -1 : 0;
   }

   TempEncodingHelper cstr(str, enc, xsink);
   if (!cstr)
      return -1;

   qore_string_private* p = cstr->priv;
   //printd(5, "qore_string_private::concatDecode() p: %p '%s' len: %d\n", p, p->effective_buf(), p->len);

   // decode all entity references
   bool dall = (code & CD_XHTML) == CD_XHTML;

   // try to avoid reallocations inside the loop
   allocate(len + p->len + 1);
   const char* p_buf = p->effective_buf();
   for (size_t i = 0; i < p->len; ++i) {
      // see if we are dealing with a non-ascii character (source may be a view)
      const char* s = p_buf + i;
      if (*s != '&') {
         concat(*s);
         continue;
      }
      // concatenate translated character
      // check for unicode character references
      if ((*(s + 1) == '#')) {
         if (code & CD_NUM_REF) {
            s += 2;
            // find end of character sequence
            const char* e = strchr(s, ';');
            // if not found or the number is too big, then don't try to decode it
            if (e && (e - s) < 8) {
               unsigned code;
               if (*s == 'x')
                  code = strtoul(s + 1, 0, 16);
               else
                  code = strtoul(s, 0, 10);

               if (!concatUnicode(code)) {
                  i = e - p_buf;
                  continue;
               }
               // error occurred, so back out
               s -= 2;
            }
         }
      } else if (isascii(*(s + 1)) && (code & CD_XHTML)) {
         s += 1;
         // find end of character sequence
         const char* e = strchr(s, ';');
         // if not found or the number is too big, then don't try to decode it
         if (e && (e - s) < 16) {
            // find unicode code point
            std::string entity(s, e - s);
            //printd(0, "entity: %s\n", entity.c_str());
            emap_t::iterator it = emap.find(entity);
            if (it != emap.end()) {
               bool ok = dall;
               // if XML only
               if (!ok && !(code & CD_HTML))
                  ok = it->second < 0x80;
               // if HTML only
               else if (!ok && !(code & CD_XML))
                  ok = it->second != 0x27;
               else
                  ok = true;
               if (ok && !concatUnicode(it->second)) {
                  i = e - p_buf;
                  continue;
               }
            }
         }
         // not found or error occurred concatenating char, so back out
         s -= 1;
      }

      // concatentate ASCII characters directly
      if ((unsigned char)(*s) < 0x80) {
         concat(*s);
         continue;
      }
      // concatenate character as a single unit
      size_t cl = enc->getByteLen(s, p_buf + p->len, 1, xsink);
      if (*xsink)
         return -1;
      concat_intern(s, cl);
      i += cl - 1;
   }

   return 0;
}

int qore_string_private::raiseGrowFailure(ExceptionSink* xsink) {
    if (!xsink) {
        qore_throw_bad_alloc();
    }
    qore_raise_allocation_failure(xsink, "the growth of a string");
    return -1;
}

void qore_string_private::resolveGenericAfterMutationSlow(const QoreEncoding* eff_enc, bool keep_leading_bom) {
    const QoreEncoding* enc = getEncoding();
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    if (!ep->isGenericUnicode()) {
        return;
    }
    if (eff_enc == ep->swapped_enc) {
        if (!keep_leading_bom || !ep->hasSwappedBom(effective_buf(), len)) {
            encoding = eff_enc;
        }
        return;
    }
    if (!keep_leading_bom && ep->startsWithBom(effective_buf(), len)) {
        encoding = ep->getFragmentEncoding(enc);
    }
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_string_private::concatGeneric(const QoreString* str,
        ExceptionSink* xsink) {
    // if it's not a null string
    if (!str) {
        return 0;
    }

    qore_encoding_private::GenericBomResolution bom;
    if (!qore_encoding_private::resolveGenericBom(getEncoding(), effective_buf(), len, bom, xsink != nullptr, xsink)) {
        return -1;
    }
    if (!str->priv->len) {
        return 0;
    }
    const bool keep_leading_bom = bom.bom_len > 0;

    TempEncodingHelper cstr(str, bom.eff_enc, xsink);
    if (*xsink) {
        return -1;
    }

    // if priv->buffer needs to be resized
    check_char(cstr->priv->len + len + STR_CLASS_EXTRA);
    // concatenate new string (source may be a view)
    memcpy(ownedBuffer() + len, cstr->priv->effective_buf(), cstr->priv->len);
    len += cstr->priv->len;
    ownedBuffer()[len] = '\0';
    resolveGenericAfterMutation(bom.eff_enc, keep_leading_bom);
    return 0;
}

int qore_string_private::concat(const QoreString* str, ExceptionSink* xsink) {
    //printd(5, "concat() buf='%s' str='%s'\n", ownedBuffer(), str->priv->effective_buf());
    const QoreEncoding* enc = getEncoding();
    // only a generic Unicode string (UTF-16, UTF-32) can start with a byte order mark that gives its byte order
    if (enc != QCS_UTF8 && qore_encoding_private::get(*enc)->isGenericUnicode()) [[unlikely]] {
        return concatGeneric(str, xsink);
    }
    // if it's not a null string
    if (!str || !str->priv->len) {
        return 0;
    }

    TempEncodingHelper cstr(str, enc, xsink);
    if (*xsink) {
        return -1;
    }

    // if priv->buffer needs to be resized
    check_char(cstr->priv->len + len + STR_CLASS_EXTRA);
    // concatenate new string (source may be a view)
    memcpy(ownedBuffer() + len, cstr->priv->effective_buf(), cstr->priv->len);
    len += cstr->priv->len;
    ownedBuffer()[len] = '\0';
    return 0;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_string_private::concatRaisingGeneric(const QoreString* str,
        ExceptionSink* xsink) try {
    // if it's not a null string
    if (!str) {
        return 0;
    }

    qore_encoding_private::GenericBomResolution bom;
    if (!qore_encoding_private::resolveGenericBom(getEncoding(), effective_buf(), len, bom, xsink != nullptr, xsink)) {
        return -1;
    }
    if (!str->priv->len) {
        return 0;
    }
    const bool keep_leading_bom = bom.bom_len > 0;

    TempEncodingHelper cstr(str, bom.eff_enc, xsink);
    if (*xsink) {
        return -1;
    }

    // memory that cannot be allocated raises an exception and leaves the string unchanged (qore#7466)
    if (check_char(cstr->priv->len + len + STR_CLASS_EXTRA, xsink)) {
        return -1;
    }
    // concatenate new string (source may be a view)
    memcpy(ownedBuffer() + len, cstr->priv->effective_buf(), cstr->priv->len);
    len += cstr->priv->len;
    ownedBuffer()[len] = '\0';
    resolveGenericAfterMutation(bom.eff_enc, keep_leading_bom);
    return 0;
} catch (const std::bad_alloc&) {
    qore_raise_allocation_failure(xsink, "the conversion of a string");
    return -1;
}

QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_string_private::concatRaisingConverted(const QoreString* str,
        const QoreEncoding* enc, ExceptionSink* xsink) try {
    TempEncodingHelper cstr(str, enc, xsink);
    if (*xsink) {
        return -1;
    }
    return concatRaising(*cstr, xsink);
} catch (const std::bad_alloc&) {
    qore_raise_allocation_failure(xsink, "the conversion of a string");
    return -1;
}

int qore_string_private::concatRaising(const QoreString* str, ExceptionSink* xsink) {
    const QoreEncoding* enc = getEncoding();
    // only a generic Unicode string (UTF-16, UTF-32) can start with a byte order mark that gives its byte order
    if (enc != QCS_UTF8 && qore_encoding_private::get(*enc)->isGenericUnicode()) [[unlikely]] {
        return concatRaisingGeneric(str, xsink);
    }
    // if it's not a null string
    if (!str || !str->priv->len) {
        return 0;
    }

    if (str->getEncoding() != enc) {
        return concatRaisingConverted(str, enc, xsink);
    }

    // memory that cannot be allocated raises an exception and leaves the string unchanged (qore#7466)
    if (check_char(str->priv->len + len + STR_CLASS_EXTRA, xsink)) {
        return -1;
    }
    // concatenate new string (source may be a view)
    memcpy(ownedBuffer() + len, str->priv->effective_buf(), str->priv->len);
    len += str->priv->len;
    ownedBuffer()[len] = '\0';
    return 0;
}

int qore_string_private::concatUnicode(unsigned code) {
    if (getEncoding() == QCS_UTF8) {
        concatUTF8FromUnicode(code);
        return 0;
    }
    QoreString tmp(QCS_UTF8);
    tmp.priv->concatUTF8FromUnicode(code);

    ExceptionSink xsink;

    const QoreEncoding* eff_enc = getEffectiveEncoding();
    // only a character appended to an empty string starts it
    const bool was_empty = !len;
    TempString ns(tmp.convertEncoding(eff_enc, &xsink));
    if (xsink) {
        // ignore exceptions
        xsink.clear();
        return -1;
    }

    // note: "*ns" and not "ns"; TempString has an implicit operator bool(), so passing the holder
    // itself here selects concat(char) and appends a 0x01 byte instead of the character
    if (ns->size()) {
        concat_intern(ns->c_str(), ns->size());
        // a U+FEFF or U+FFFE that starts a generic Unicode string is a character, not a byte order mark (qore#8722)
        if (was_empty) {
            resolveGenericAfterMutation(eff_enc);
        }
    }
    return 0;
}

int qore_string_private::statefulTrim(ExceptionSink* xsink, const intvec_t& cvec, bool leading) {
    assert(isStateful());
    QoreString utf8(QCS_UTF8);
    if (statefulToUtf8(utf8, xsink)) {
        return -1;
    }
    if (leading ? utf8.priv->trimLeading(xsink, cvec) : utf8.priv->trimTrailing(xsink, cvec)) {
        return -1;
    }
    QoreString result(getEncoding());
    if (statefulFromUtf8(utf8, result, xsink)) {
        return -1;
    }
    swapText(*result.priv);
    return 0;
}

int qore_string_private::trimLeading(ExceptionSink* xsink, const intvec_t& cvec) {
    if (!len) {
        return 0;
    }
    if (isStateful()) {
        return statefulTrim(xsink, cvec, true);
    }
    if (view_parent) {
        materialize();
    }
    const QoreEncoding* eff_enc = getEffectiveEncoding();
    size_t i = 0;

    // trim default whitespace
    while (i < len) {
        // get unicode code point of first character in string
        unsigned clen;
        int c = getUnicodePointFromBytePos(i, clen, xsink);
        if (*xsink)
            return -1;
        // see if the character is in the character vector
        if (c && !inVector(c, cvec))
            break;
        i += clen;
    }

    const bool keep_bom = (i == 0) && startsWithGenericBom();
    memmove(ownedBuffer(), ownedBuffer() + i, len + 1 - i);
    len -= i;
    resetOwnedAsciiPrefix();
    resolveGenericAfterMutation(eff_enc, keep_bom);
    return 0;
}

int qore_string_private::trimLeading(ExceptionSink* xsink, const qore_string_private* chars) {
    if (!len)
        return 0;

    if (!chars)
        return trimLeading(xsink, default_whitespace);

    // get a list of unicode points for the characters in chars
    intvec_t cvec;
    if (chars->getUnicodeCharArray(cvec, xsink))
        return -1;

    return trimLeading(xsink, cvec);
}

int qore_string_private::trimTrailing(ExceptionSink* xsink, const intvec_t& cvec) {
    if (!len) {
        return 0;
    }
    if (isStateful()) {
        return statefulTrim(xsink, cvec, false);
    }

    // Build an O(1) bitmask for ASCII code points (0..127); bit 0 is always set because embedded NUL
    // characters (c == 0) are always trimmed by `c && !inVector(c, cvec)`.
    uint64_t ascii_lo = 1;
    uint64_t ascii_hi = 0;
    bool ascii_only_cvec = true;
    for (int ch : cvec) {
        if (ch >= 0 && ch < 64) {
            ascii_lo |= (uint64_t{1} << ch);
        } else if (ch >= 64 && ch < 128) {
            ascii_hi |= (uint64_t{1} << (ch - 64));
        } else {
            ascii_only_cvec = false;
        }
    }
    auto is_trimmed_ascii = [ascii_lo, ascii_hi](unsigned char uc) -> bool {
        assert(uc < 128);
        return uc < 64 ? ((ascii_lo >> uc) & 1u) != 0 : ((ascii_hi >> (uc - 64)) & 1u) != 0;
    };

    const char* b = effective_buf();
    const QoreEncoding* eff_enc = getEffectiveEncoding();
    size_t new_len = len;

    if (getEncoding() == QCS_UTF8) {
        size_t prefix = getAsciiPrefix(b, len);
        if (prefix == len) {
            // Pure-ASCII UTF-8: already validated; walk backwards O(trailing_run).
            while (new_len > 0 && is_trimmed_ascii(static_cast<unsigned char>(b[new_len - 1]))) {
                --new_len;
            }
        } else {
            // Multi-byte UTF-8: walk backwards to find the start of the trailing run (validating each
            // trimmed UTF-8 character), then validate [prefix, new_len) once using SWAR q_utf8_count_chars().
            while (new_len > 0) {
                unsigned char last = static_cast<unsigned char>(b[new_len - 1]);
                if (last < 0x80) {
                    if (!is_trimmed_ascii(last)) {
                        break;
                    }
                    --new_len;
                } else if (ascii_only_cvec) {
                    // Non-ASCII byte cannot match any ASCII-only trim character; remaining bytes will be
                    // validated by the single prefix pass below.
                    break;
                } else {
                    size_t start = new_len - 1;
                    while (start > 0 && (static_cast<unsigned char>(b[start]) & 0xc0) == 0x80
                            && new_len - start < 4) {
                        --start;
                    }
                    long bl = q_utf8_char_len(b + start, new_len - start);
                    if (bl <= 0 || static_cast<size_t>(bl) != new_len - start) {
                        raiseInvalidEncoding(xsink);
                        return -1;
                    }
                    int c = static_cast<int>(q_utf8_decode_valid(b + start, static_cast<size_t>(bl)));
                    if (!inVector(c, cvec)) {
                        break;
                    }
                    new_len = start;
                }
            }
            // Validate the unwalked non-ASCII span [prefix, new_len) in a single pass before any mutation.
            QORE_DBG_STRING_SCAN(len - (new_len < prefix ? new_len : prefix));
            if (new_len > prefix) {
                if (q_utf8_count_chars(b + prefix, b + new_len) == Q_UTF8_INVALID_COUNT) {
                    raiseInvalidEncoding(xsink);
                    return -1;
                }
            }
        }
    } else if (!eff_enc->isMultiByte()) {
        // Single-byte encoding: preserve strlen() character count semantics (stopping before embedded NUL)
        // while staying bounded to [b, b + len), and walk backwards O(trailing_run).
        const void* nul = memchr(b, '\0', len);
        size_t start_pos = nul ? static_cast<size_t>(static_cast<const char*>(nul) - b) : len;
        size_t pos = start_pos;
        while (pos > 0) {
            size_t char_start = pos - 1;
            unsigned char uc = static_cast<unsigned char>(b[char_start]);
            if (eff_enc->isAsciiCompat() && uc < 0x80) {
                if (!is_trimmed_ascii(uc)) {
                    break;
                }
            } else {
                unsigned clen;
                int c = eff_enc->getUnicode(b + char_start, b + len, clen, xsink);
                if (*xsink) {
                    return -1;
                }
                if (c && !inVector(c, cvec)) {
                    break;
                }
            }
            pos = char_start;
        }
        if (pos < start_pos) {
            new_len = pos;
        }
    } else if (eff_enc->getMinCharWidth() == static_cast<size_t>(eff_enc->getMaxCharWidth())) {
        // Fixed-width multi-byte encoding (e.g., UTF-32/BE/LE, UCS-2/4): validate whole string once,
        // then walk backwards by fixed character width.
        getLengthFrom(b, 0, xsink);
        if (*xsink) {
            return -1;
        }
        size_t width = eff_enc->getMinCharWidth();
        assert(width > 0 && (len % width) == 0);
        while (new_len > 0) {
            size_t char_start = new_len - width;
            unsigned clen;
            int c = eff_enc->getUnicode(b + char_start, b + len, clen, xsink);
            if (*xsink) {
                return -1;
            }
            if (c && !inVector(c, cvec)) {
                break;
            }
            new_len = char_start;
        }
    } else if (eff_enc == QCS_UTF16BE || eff_enc == QCS_UTF16LE) {
        // UTF-16 (BE/LE, including generic UTF-16 resolved via getEffectiveEncoding()): single zero-allocation
        // forward pass using built-in inline decoding (no iconv, unicode-complete).
        const char* p = b;
        const char* end = b + len;
        size_t trim_pos = 0;
        while (p < end) {
            unsigned clen;
            int c = eff_enc->getUnicode(p, end, clen, xsink);
            if (*xsink) {
                return -1;
            }
            assert(clen > 0);
            p += clen;
            if (c && !inVector(c, cvec)) {
                trim_pos = static_cast<size_t>(p - b);
            }
        }
        new_len = trim_pos;
    } else {
        // Variable-width iconv-decoded multi-byte encoding (e.g., Shift-JIS, GBK, Big5, EUC-JP, GB18030,
        // ISO-6937): one forward boundary pass (no iconv on prefix), then walk backwards decoding only
        // the trailing run + stopping character via getUnicode() to preserve exact unmapped-byte semantics.
        std::vector<size_t> char_starts;
        const char* p = b;
        const char* end = b + len;
        while (p < end) {
            char_starts.push_back(static_cast<size_t>(p - b));
            size_t clen = eff_enc->getByteLen(p, end, 1, xsink);
            if (*xsink) {
                return -1;
            }
            assert(clen > 0);
            p += clen;
        }
        for (size_t idx = char_starts.size(); idx > 0; --idx) {
            size_t char_start = char_starts[idx - 1];
            unsigned clen;
            int c = eff_enc->getUnicode(b + char_start, end, clen, xsink);
            if (*xsink) {
                return -1;
            }
            if (c && !inVector(c, cvec)) {
                break;
            }
            new_len = char_start;
        }
    }

    // Truncate once only if trailing characters were removed.
    if (new_len < len) {
        if (view_parent) {
            materialize();
        }
        // The bytes before the new end do not change, so the ASCII prefix is only lowered.
        len = new_len;
        ownedBuffer()[new_len] = '\0';
        lowerOwnedAsciiPrefix(new_len);
    }

    return 0;
}

int qore_string_private::trimTrailing(ExceptionSink* xsink, const qore_string_private* chars) {
    if (!len)
        return 0;

    if (!chars)
        return trimTrailing(xsink, default_whitespace);

    // get a list of unicode points for the characters in chars
    intvec_t cvec;
    if (chars->getUnicodeCharArray(cvec, xsink))
        return -1;

    return trimTrailing(xsink, cvec);
}

void qore_string_private::terminate(size_t size) {
    mutableBuffer();
    if (size > len)
        check_char(size);
    len = size;
    ownedBuffer()[size] = '\0';
    // callers can write the bytes through the buffer pointer before they set the length (ex: reserve(),
    // getBuffer() and terminate()), so no byte is known to be ASCII
    resetOwnedAsciiPrefix();
}

int qore_string_private::substr_simple(QoreString* ns, qore_offset_t offset, qore_offset_t length) const {
    const char* data = effective_buf();
    printd(5, "qore_string_private::substr_simple(offset=" QLLD ", length=" QLLD ") string=\"%s\" (this=%p len="
        QLLD ")\n", (int64)offset, (int64)length, data, this, (int64)len);

    size_t n_offset;
    if (offset < 0)
        n_offset = len + offset;
    else
        n_offset = offset;
    if (n_offset >= len)  // if offset outside of string, return nothing
        return -1;

    size_t n_length;
    if (length < 0) {
        length = len - n_offset + length;
        if (length < 0)
            n_length = 0;
        else
            n_length = length;
    } else if ((size_t)length > (len - n_offset))
        n_length = len - n_offset;
    else
        n_length = length;

    ns->concat(data + n_offset, n_length);
    return 0;
}

int qore_string_private::substr_simple(QoreString* ns, qore_offset_t offset) const {
    const char* data = effective_buf();
    printd(5, "qore_string_private::substr_simple(offset=" QLLD ") string=\"%s\" (this=%p len=" QLLD ")\n",
            (int64)offset, data, this, (int64)len);

    size_t n_offset;
    if (offset < 0)
        n_offset = len + offset;
    else
        n_offset = offset;
    if (n_offset >= len)  // if offset outside of string, return nothing
        return -1;

    // add length to ensure that the entire string is copied even if it has embedded nulls
    ns->concat(data + n_offset, len - n_offset);
    return 0;
}

int qore_string_private::resolveUtf8SubstrRange(const char* b, qore_offset_t offset, qore_offset_t length,
        size_t& byte_offset, size_t& byte_len, ExceptionSink* xsink) const {
    assert(getEncoding() == QCS_UTF8);
    if (getAsciiPrefix(b, 0) == len) {
        if (offset < 0) {
            offset = static_cast<qore_offset_t>(len) + offset;
            if (offset < 0 || static_cast<size_t>(offset) >= len) {
                return -1;
            }
        } else if (static_cast<size_t>(offset) >= len) {
            return -1;
        }
        size_t start = static_cast<size_t>(offset);
        size_t end_bytes;
        if (length < 0) {
            qore_offset_t l2 = static_cast<qore_offset_t>(len) - static_cast<qore_offset_t>(start) + length;
            end_bytes = l2 < 0 ? 0 : static_cast<size_t>(l2);
        } else if (static_cast<size_t>(length) > (len - start)) {
            end_bytes = len - start;
        } else {
            end_bytes = static_cast<size_t>(length);
        }
        byte_offset = start;
        byte_len = end_bytes;
        return 0;
    }

    size_t start;
    size_t suffix_chars = 0;
    bool have_suffix_chars = false;
    if (offset < 0) {
        size_t back = negOffsetMagnitude(offset);
        bool invalid = false;
        start = getUtf8ByteOffsetFromEnd(b, len, 0, back, suffix_chars, invalid);
        if (invalid) {
            if (xsink) {
                raiseInvalidEncoding(xsink);
            }
            return -1;
        }
        if (suffix_chars < back || start >= len) {
            return -1;
        }
        if (validateUtf8Range(b, 0, start, xsink)) {
            return -1;
        }
        have_suffix_chars = true;
    } else {
        start = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (xsink && *xsink) {
            return -1;
        }
        if (start >= len) {
            return -1;
        }
    }

    size_t end_bytes;
    if (length < 0) {
        size_t back_len = negOffsetMagnitude(length);
        if (have_suffix_chars && back_len >= suffix_chars) {
            end_bytes = 0;
        } else {
            size_t walked = 0;
            bool invalid = false;
            size_t end_pos = getUtf8ByteOffsetFromEnd(b, len, start, back_len, walked, invalid);
            if (invalid) {
                if (xsink) {
                    raiseInvalidEncoding(xsink);
                }
                return -1;
            }
            if (walked < back_len || end_pos <= start) {
                end_bytes = 0;
            } else {
                // When have_suffix_chars is true, [start, len) was already validated during the offset backward scan
                if (!have_suffix_chars && validateUtf8Range(b, start, end_pos, xsink)) {
                    return -1;
                }
                end_bytes = end_pos - start;
            }
        }
    } else if (have_suffix_chars && static_cast<size_t>(length) >= suffix_chars) {
        end_bytes = len - start;
    } else {
        end_bytes = length ? getByteLenFrom(b, start, static_cast<size_t>(length), xsink) : 0;
        if (xsink && *xsink) {
            return -1;
        }
    }

    byte_offset = start;
    byte_len = end_bytes;
    return 0;
}

int qore_string_private::substr_complex(QoreString* ns, qore_offset_t offset, qore_offset_t length,
        ExceptionSink* xsink) const {
    const char* data = effective_buf();
    assert(xsink);
    QORE_TRACE("qore_string_private::substr_complex(offset, length)");
    printd(5, "qore_string_private::substr_complex(offset=" QLLD ", length=" QLLD ") string=\"%s\" (this=%p len="
        QLLD ")\n", (int64)offset, (int64)length, data, this, (int64)len);

    if (getEncoding() == QCS_UTF8 && (offset < 0 || length < 0)) {
        size_t start, end;
        if (resolveUtf8SubstrRange(data, offset, length, start, end, xsink)) {
            return -1;
        }
        ns->priv->encoding = getSliceEncoding(start, end);
        ns->concat(data + start, end);
        return 0;
    }

    if (offset < 0) {
        int clength = getLengthFrom(data, 0, xsink);
        if (*xsink)
            return -1;

        offset = clength + offset;

        if ((offset < 0) || (offset >= clength))  // if offset outside of string, return nothing
            return -1;
    }

    size_t start = getByteLenFrom(data, 0, offset, xsink);
    if (*xsink)
        return -1;

    if (start == len)
        return -1;

    if (length < 0) {
        length = getLengthFrom(data, start, xsink) + length;
        if (*xsink)
            return -1;

        if (length < 0)
            length = 0;
    }
    size_t end = getByteLenFrom(data, start, length, xsink);
    if (*xsink)
        return -1;

    ns->priv->encoding = getSliceEncoding(start, end);
    ns->concat(data + start, end);
    return 0;
}

int qore_string_private::substr_complex(QoreString* ns, qore_offset_t offset, ExceptionSink* xsink) const {
    const char* data = effective_buf();
    assert(xsink);
    //printd(5, "qore_string_private::substr_complex(offset=" QSD ") string=\"%s\" (this=%p len=" QSD ")\n", offset, data, this, len);
    size_t start;
    if (offset < 0) {
        if (getEncoding() == QCS_UTF8) {
            if (getAsciiPrefix(data, 0) == len) {
                qore_offset_t resolved = static_cast<qore_offset_t>(len) + offset;
                if (resolved < 0 || static_cast<size_t>(resolved) >= len) {
                    return -1;
                }
                start = static_cast<size_t>(resolved);
            } else {
                size_t back = negOffsetMagnitude(offset);
                size_t walked = 0;
                bool invalid = false;
                bool span_validated;
                start = getUtf8ByteOffsetFromEnd(data, len, 0, back, walked, invalid, &span_validated);
                if (invalid) {
                    raiseInvalidEncoding(xsink);
                    return -1;
                }
                if (walked < back || start >= len) {
                    return -1;
                }
                if (!span_validated && validateUtf8Range(data, 0, start, xsink)) {
                    return -1;
                }
            }
            ns->priv->encoding = getSliceEncoding(start, len - start);
            ns->concat(data + start, len - start);
            return 0;
        }
        size_t clength = getLengthFrom(data, 0, xsink);
        if (*xsink)
            return -1;

        offset = clength + offset;

        if ((offset < 0) || ((size_t)offset >= clength)) {  // if offset outside of string, return nothing
            //printd(5, "this=%p, len=" QSD ", offset=" QSD ", clength=" QSD ", data=%s\n", this, len, offset, clength, data);
            return -1;
        }
    }

    start = getByteLenFrom(data, 0, offset, xsink);
    if (*xsink)
        return -1;

    //printd(5, "offset=" QSD ", start=" QSD "\n", offset, start);
    if (start == len) {
        //printd(5, "this=%p, len=" QSD ", offset=" QSD ", data=%p, start=" QSD ", %s\n", this, len, offset, data, start, data);
        return -1;
    }

    // calculate byte offset
    ns->priv->encoding = getSliceEncoding(start, len - start);
    ns->concat(data + start, len - start);
    return 0;
}

void qore_string_private::splice_simple(size_t offset, size_t num, QoreString* extract) {
    mutableBuffer();
    // the callers give an offset within the string; see QoreString::replace()
    assert(offset <= len);
    // the bytes before the offset do not change
    lowerOwnedAsciiPrefix(offset);
    //printd(5, "splice_intern(offset=" QSD ", num=" QSD ", len=" QSD ")\n", offset, num, len);
    size_t end;
    if (num > (len - offset)) {
        end = len;
        num = len - offset;
    } else {
        end = offset + num;
    }

    // add to extract string if any
    if (extract && num) {
        extract->concat(ownedBuffer() + offset, num);
    }

    // move down entries if necessary
    if (end != len) {
        memmove(ownedBuffer() + offset, ownedBuffer() + end, sizeof(char) * (len - end));
    }

    // calculate new length
    len -= num;
    // set last entry to NULL
    ownedBuffer()[len] = '\0';
}

void qore_string_private::splice_simple(size_t offset, size_t num, const char* str, size_t str_len,
        QoreString* extract) {
    // a source that is part of the target's text (including a view) is located again after the buffer changes
    qore_offset_t own = str_len ? ownDataOffset(str) : -1;
    mutableBuffer();
    // the callers give an offset within the string; see QoreString::replace()
    assert(offset <= len);
    // the bytes before the offset do not change
    lowerOwnedAsciiPrefix(offset);
    //printd(5, "splice_intern(offset=" QSD ", num=" QSD ", len=" QSD ")\n", offset, num, len);

    size_t end;
    if (num > (len - offset)) {
        end = len;
        num = len - offset;
    } else {
        end = offset + num;
    }

    // a source that is part of the string is moved by the changes below: it is copied first, before anything is
    // changed
    std::unique_ptr<char, QoreFreeDeleter> own_copy;
    if (own >= 0) {
        str = ownedBuffer() + own;
        own_copy.reset(static_cast<char*>(malloc(str_len)));
        if (!own_copy) {
            return;
        }
        memcpy(own_copy.get(), str, str_len);
        str = own_copy.get();
    }

    // add to extract string if any
    if (extract && num) {
        extract->concat(ownedBuffer() + offset, num);
    }

    // get number of entries to insert
    if (str_len > num) { // make bigger
        size_t ol = len;
        check_char(len + str_len - num);
        // move trailing entries forward if necessary
        if (end != ol) {
            assert(ol == len);
            memmove(ownedBuffer() + offset + str_len, ownedBuffer() + offset + num, ol - end);
        }
    } else if (num > str_len) { // make list smaller
        // move the trailing entries down: only the len - end bytes after the removed range exist
        if (end != len) {
            memmove(ownedBuffer() + offset + str_len, ownedBuffer() + end, sizeof(char) * (len - end));
        }
    }

    if (str_len) {
        memcpy(ownedBuffer() + offset, str, str_len);
    }

    // calculate new length
    len = len - num + str_len;
    // set last entry to NULL
    ownedBuffer()[len] = '\0';
}

int qore_string_private::statefulToUtf8(QoreString& utf8, ExceptionSink* xsink) const {
    assert(isStateful());
    assert(utf8.getEncoding() == QCS_UTF8);
    if (!len) {
        return 0;
    }
    return convert_encoding_intern(effective_buf(), len, getEncoding(), utf8, QCS_UTF8, xsink);
}

int qore_string_private::statefulFromUtf8(const QoreString& utf8, QoreString& targ, ExceptionSink* xsink) const {
    assert(isStateful());
    assert(utf8.getEncoding() == QCS_UTF8);
    assert(targ.getEncoding() == getEncoding());
    if (!utf8.priv->len) {
        return 0;
    }
    return convert_encoding_intern(utf8.priv->effective_buf(), utf8.priv->len, QCS_UTF8, targ, getEncoding(), xsink);
}

int qore_string_private::statefulSplice(qore_offset_t offset, qore_offset_t num, bool to_end, const QoreString* repl,
        QoreString* extract, ExceptionSink* xsink) {
    assert(xsink);
    QoreString utf8(QCS_UTF8);
    if (statefulToUtf8(utf8, xsink)) {
        return -1;
    }
    QoreString utf8_extract(QCS_UTF8);
    QoreString* ext = extract ? &utf8_extract : nullptr;
    if (to_end) {
        if (utf8.priv->len) {
            utf8.priv->splice_complex(offset, xsink, ext);
        }
    } else if (repl) {
        TempEncodingHelper utf8_repl(repl, QCS_UTF8, xsink);
        if (!utf8_repl) {
            return -1;
        }
        utf8.priv->splice_complex(offset, num, *utf8_repl, xsink, ext);
    } else if (utf8.priv->len) {
        utf8.priv->splice_complex(offset, num, xsink, ext);
    }
    if (*xsink) {
        return -1;
    }

    // the text is converted back before the string is changed, so that it is not changed if an exception is raised
    QoreString result(getEncoding());
    if (statefulFromUtf8(utf8, result, xsink)) {
        return -1;
    }
    if (extract && statefulFromUtf8(utf8_extract, *extract, xsink)) {
        return -1;
    }
    swapText(*result.priv);
    return 0;
}

int qore_string_private::concatStateful(const qore_string_private& str, qore_offset_t pos, const qore_offset_t* plen,
        ExceptionSink* xsink) {
    assert(xsink);
    assert(str.getEncoding() == getEncoding());
    assert(isStateful());
    QoreString utf8(QCS_UTF8);
    if (str.statefulToUtf8(utf8, xsink)) {
        return -1;
    }
    QoreString part(QCS_UTF8);
    if (plen) {
        if (part.priv->concat(*utf8.priv, pos, *plen, xsink)) {
            return -1;
        }
    } else if (part.priv->concat(*utf8.priv, pos, xsink)) {
        return -1;
    }
    // the characters are converted on their own, so that they end in the initial shift state
    QoreString tmp(getEncoding());
    if (statefulFromUtf8(part, tmp, xsink)) {
        return -1;
    }
    concat(tmp.priv);
    return 0;
}

bool qore_string_private::containsText(const QoreString& needle, ExceptionSink* xsink) const {
    assert(needle.getEncoding() == getEncoding() || needle.getEncoding() == getEffectiveEncoding());
    if (isStateful()) {
        ExceptionSink local_xsink;
        ExceptionSink* xs = xsink ? xsink : &local_xsink;
        qore_offset_t i = index(needle, 0, xs);
        local_xsink.clear();
        return i >= 0;
    }
    return bindex(needle, 0) >= 0;
}

void qore_string_private::raiseStatefulByteOffsetError(ExceptionSink* xsink) const {
    assert(isStateful());
    if (xsink) {
        xsink->raiseException("UNSUPPORTED-ENCODING", "cannot get the byte position of a character in a string in "
            "the stateful encoding \"%s\", where a character has no byte sequence of its own; convert the string "
            "to UTF-8 to work with the byte positions of its characters", getEncoding()->getCode());
    }
}

void qore_string_private::splice_complex(qore_offset_t offset, ExceptionSink* xsink, QoreString* extract) {
    mutableBuffer();
    assert(xsink);
    char* b = ownedBuffer();
    const bool is_utf8 = (getEncoding() == QCS_UTF8);
    size_t n_offset;
    if (is_utf8 && getAsciiPrefix(b, 0) == len) {
        if (offset < 0) {
            offset = static_cast<qore_offset_t>(len) + offset;
            if (offset < 0) {
                offset = 0;
            }
        } else if (static_cast<size_t>(offset) >= len) {
            return;
        }
        n_offset = static_cast<size_t>(offset);
    } else if (offset >= 0) {
        // single prefix walk: walk [0, n_offset) then validate remaining tail [n_offset, len) once (qore#8830)
        n_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
        if (n_offset >= len) {
            return;
        }
        if (validateTail(b, n_offset, xsink)) {
            return;
        }
    } else if (is_utf8) {
        // backward UTF-8 scan from end + single prefix validation [0, n_offset) before mutation (qore#8918)
        size_t back = negOffsetMagnitude(offset);
        size_t walked = 0;
        bool invalid = false;
        n_offset = getUtf8ByteOffsetFromEnd(b, len, 0, back, walked, invalid);
        if (invalid) {
            raiseInvalidEncoding(xsink);
            return;
        }
        if (validateUtf8Range(b, 0, n_offset, xsink)) {
            return;
        }
    } else {
        size_t clen = getLengthFrom(b, 0, xsink);
        if (*xsink) {
            return;
        }
        offset = static_cast<qore_offset_t>(clen) + offset;
        if (offset < 0) {
            offset = 0;
        }
        n_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
    }

    const QoreEncoding* eff_enc = getEffectiveEncoding();
    // add to extract string if any
    if (extract && n_offset < len) {
        extract->priv->encoding = getSliceEncoding(n_offset, len - n_offset);
        extract->concat(ownedBuffer() + n_offset, len - n_offset);
    }

    // truncate string at offset
    const bool keep_bom = n_offset > 0 && startsWithGenericBom();
    len = n_offset;
    ownedBuffer()[len] = '\0';
    lowerOwnedAsciiPrefix(n_offset);
    resolveGenericAfterMutation(eff_enc, keep_bom);
}

void qore_string_private::splice_complex(qore_offset_t offset, qore_offset_t num, ExceptionSink* xsink,
        QoreString* extract) {
    mutableBuffer();
    assert(xsink);
    char* b = ownedBuffer();
    const bool is_utf8 = (getEncoding() == QCS_UTF8);
    size_t byte_offset;
    size_t byte_num;
    if (is_utf8 && getAsciiPrefix(b, 0) == len) {
        if (offset < 0) {
            offset = static_cast<qore_offset_t>(len) + offset;
            if (offset < 0) {
                offset = 0;
            }
        } else if (static_cast<size_t>(offset) >= len) {
            return;
        }
        if (num < 0) {
            num = static_cast<qore_offset_t>(len) + num - offset;
            if (num < 0) {
                num = 0;
            }
        }
        byte_offset = static_cast<size_t>(offset);
        byte_num = static_cast<size_t>(num) > (len - byte_offset) ? (len - byte_offset) : static_cast<size_t>(num);
    } else if (offset >= 0 && num >= 0) {
        // single forward walk [0, byte_offset), [byte_offset, byte_end), then validate tail [byte_end, len) (qore#8830)
        byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
        if (byte_offset >= len) {
            return;
        }
        byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
        if (*xsink) {
            return;
        }
        if (validateTail(b, byte_offset + byte_num, xsink)) {
            return;
        }
    } else if (is_utf8) {
        // backward UTF-8 scan for negative offset/num + single validation before mutation (qore#8918)
        if (offset < 0) {
            size_t back = negOffsetMagnitude(offset);
            size_t suffix_chars = 0;
            bool invalid = false;
            byte_offset = getUtf8ByteOffsetFromEnd(b, len, 0, back, suffix_chars, invalid);
            if (invalid) {
                raiseInvalidEncoding(xsink);
                return;
            }
            if (validateUtf8Range(b, 0, byte_offset, xsink)) {
                return;
            }
            if (num < 0) {
                size_t back_num = negOffsetMagnitude(num);
                if (back_num >= suffix_chars) {
                    byte_num = 0;
                } else {
                    size_t walked = 0;
                    size_t byte_end = getUtf8ByteOffsetFromEnd(b, len, byte_offset, back_num, walked, invalid);
                    if (invalid) {
                        raiseInvalidEncoding(xsink);
                        return;
                    }
                    byte_num = (walked < back_num || byte_end <= byte_offset) ? 0 : (byte_end - byte_offset);
                }
            } else if (static_cast<size_t>(num) >= suffix_chars) {
                byte_num = len - byte_offset;
            } else {
                byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
                if (*xsink) {
                    return;
                }
            }
        } else {
            // offset >= 0 && num < 0
            byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
            if (*xsink) {
                return;
            }
            if (byte_offset >= len) {
                return;
            }
            size_t back_num = negOffsetMagnitude(num);
            size_t walked = 0;
            bool invalid = false;
            size_t byte_end = getUtf8ByteOffsetFromEnd(b, len, byte_offset, back_num, walked, invalid);
            if (invalid) {
                raiseInvalidEncoding(xsink);
                return;
            }
            if (walked < back_num || byte_end <= byte_offset) {
                byte_num = 0;
            } else {
                if (validateUtf8Range(b, byte_offset, byte_end, xsink)) {
                    return;
                }
                byte_num = byte_end - byte_offset;
            }
        }
    } else {
        size_t clen = getLengthFrom(b, 0, xsink);
        if (*xsink) {
            return;
        }
        if (offset < 0) {
            offset = static_cast<qore_offset_t>(clen) + offset;
            if (offset < 0) {
                offset = 0;
            }
        } else if (static_cast<size_t>(offset) >= clen) {
            return;
        }
        if (num < 0) {
            num = static_cast<qore_offset_t>(clen) + num - offset;
            if (num < 0) {
                num = 0;
            }
        }
        if (static_cast<size_t>(num) > (clen - static_cast<size_t>(offset))) {
            num = static_cast<qore_offset_t>(clen - static_cast<size_t>(offset));
        }
        byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
        byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
        if (*xsink) {
            return;
        }
    }

    size_t byte_end = byte_offset + byte_num;

    // the bytes before the offset do not change
    lowerOwnedAsciiPrefix(byte_offset);

    const QoreEncoding* eff_enc = getEffectiveEncoding();
    // add to extract string if any
    if (extract && byte_num) {
        extract->priv->encoding = getSliceEncoding(byte_offset, byte_num);
        extract->concat(ownedBuffer() + byte_offset, byte_num);
    }

    const bool keep_bom = (byte_offset > 0 || byte_num == 0) && startsWithGenericBom();
    // move down entries if necessary
    if (byte_end != len) {
        memmove(ownedBuffer() + byte_offset, ownedBuffer() + byte_end, sizeof(char) * (len - byte_end));
    }

    // calculate new length
    len -= byte_num;

    // set last entry to NULL
    ownedBuffer()[len] = '\0';
    resolveGenericAfterMutation(eff_enc, keep_bom);
}

void qore_string_private::splice_complex(qore_offset_t offset, qore_offset_t num, const QoreString* str,
        ExceptionSink* xsink, QoreString* extract) {
    mutableBuffer();
    assert(xsink);

    // a source that is part of the string is moved by the changes below: it is copied first, before anything is
    // changed
    const char* src = str->priv->effective_buf();
    size_t src_len = str->priv->len;
    std::unique_ptr<char, QoreFreeDeleter> own_copy;
    if (src_len && ownDataOffset(src) >= 0) {
        own_copy.reset(static_cast<char*>(malloc(src_len)));
        if (!own_copy) {
            return;
        }
        memcpy(own_copy.get(), src, src_len);
        src = own_copy.get();
    }

    char* b = ownedBuffer();
    const bool is_utf8 = (getEncoding() == QCS_UTF8);
    size_t byte_offset;
    size_t byte_num;
    if (is_utf8 && getAsciiPrefix(b, 0) == len) {
        if (offset >= static_cast<qore_offset_t>(len)) {
            offset = static_cast<qore_offset_t>(len);
        } else if (offset < 0) {
            offset = static_cast<qore_offset_t>(len) + offset;
            if (offset < 0) {
                offset = 0;
            }
        }
        if (num < 0) {
            num = static_cast<qore_offset_t>(len) + num - offset;
            if (num < 0) {
                num = 0;
            }
        }
        byte_offset = static_cast<size_t>(offset);
        byte_num = static_cast<size_t>(num) > (len - byte_offset) ? (len - byte_offset) : static_cast<size_t>(num);
    } else if (offset >= 0 && num >= 0) {
        // single forward walk [0, byte_offset), [byte_offset, byte_end), then validate tail [byte_end, len) (qore#8830)
        byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
        if (byte_offset >= len) {
            byte_offset = len;
            byte_num = 0;
        } else {
            byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
            if (*xsink) {
                return;
            }
            if (validateTail(b, byte_offset + byte_num, xsink)) {
                return;
            }
        }
    } else if (is_utf8) {
        // backward UTF-8 scan for negative offset/num + single validation before mutation (qore#8918)
        if (offset < 0) {
            size_t back = negOffsetMagnitude(offset);
            size_t suffix_chars = 0;
            bool invalid = false;
            byte_offset = getUtf8ByteOffsetFromEnd(b, len, 0, back, suffix_chars, invalid);
            if (invalid) {
                raiseInvalidEncoding(xsink);
                return;
            }
            if (validateUtf8Range(b, 0, byte_offset, xsink)) {
                return;
            }
            if (num < 0) {
                size_t back_num = negOffsetMagnitude(num);
                if (back_num >= suffix_chars) {
                    byte_num = 0;
                } else {
                    size_t walked = 0;
                    size_t byte_end = getUtf8ByteOffsetFromEnd(b, len, byte_offset, back_num, walked, invalid);
                    if (invalid) {
                        raiseInvalidEncoding(xsink);
                        return;
                    }
                    byte_num = (walked < back_num || byte_end <= byte_offset) ? 0 : (byte_end - byte_offset);
                }
            } else if (static_cast<size_t>(num) >= suffix_chars) {
                byte_num = len - byte_offset;
            } else {
                byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
                if (*xsink) {
                    return;
                }
            }
        } else {
            // offset >= 0 && num < 0
            byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
            if (*xsink) {
                return;
            }
            if (byte_offset >= len) {
                byte_offset = len;
                byte_num = 0;
            } else {
                size_t back_num = negOffsetMagnitude(num);
                size_t walked = 0;
                bool invalid = false;
                size_t byte_end = getUtf8ByteOffsetFromEnd(b, len, byte_offset, back_num, walked, invalid);
                if (invalid) {
                    raiseInvalidEncoding(xsink);
                    return;
                }
                if (walked < back_num || byte_end <= byte_offset) {
                    byte_num = 0;
                } else {
                    if (validateUtf8Range(b, byte_offset, byte_end, xsink)) {
                        return;
                    }
                    byte_num = byte_end - byte_offset;
                }
            }
        }
    } else {
        size_t clen = getLengthFrom(b, 0, xsink);
        if (*xsink) {
            return;
        }
        if (offset >= static_cast<qore_offset_t>(clen)) {
            offset = static_cast<qore_offset_t>(clen);
        } else if (offset < 0) {
            offset = static_cast<qore_offset_t>(clen) + offset;
            if (offset < 0) {
                offset = 0;
            }
        }
        if (num < 0) {
            num = static_cast<qore_offset_t>(clen) + num - offset;
            if (num < 0) {
                num = 0;
            }
        }
        if (static_cast<size_t>(num) > (clen - static_cast<size_t>(offset))) {
            num = static_cast<qore_offset_t>(clen - static_cast<size_t>(offset));
        }
        byte_offset = offset ? getByteLenFrom(b, 0, static_cast<size_t>(offset), xsink) : 0;
        if (*xsink) {
            return;
        }
        byte_num = num ? getByteLenFrom(b, byte_offset, static_cast<size_t>(num), xsink) : 0;
        if (*xsink) {
            return;
        }
    }

    size_t byte_end = byte_offset + byte_num;

    // the bytes before the offset do not change
    lowerOwnedAsciiPrefix(byte_offset);

    const QoreEncoding* eff_enc = getEffectiveEncoding();
    // add to extract string if any
    if (extract && byte_num) {
        extract->priv->encoding = getSliceEncoding(byte_offset, byte_num);
        extract->concat(ownedBuffer() + byte_offset, byte_num);
    }

    const bool keep_bom = (byte_offset > 0 || (byte_num == 0 && src_len == 0)) && startsWithGenericBom();
    // get number of entries to insert
    if (src_len > byte_num) { // make bigger
        size_t ol = len;
        check_char(len - byte_num + src_len);
        if (byte_end != ol)
            memmove(ownedBuffer() + (byte_end - byte_num + src_len), ownedBuffer() + byte_end, ol - byte_end);
    } else if (byte_num > src_len) { // make string smaller
        // move the trailing bytes down: only the len - byte_end bytes after the removed range exist
        if (byte_end != len) {
            memmove(ownedBuffer() + byte_offset + src_len, ownedBuffer() + byte_end, sizeof(char) * (len - byte_end));
        }
    }

    if (src_len) {
        memmove(ownedBuffer() + byte_offset, src, src_len);
    }

    // calculate new length
    len = len - byte_num + src_len;

    // set last entry to NULL
    ownedBuffer()[len] = '\0';
    resolveGenericAfterMutation(eff_enc, keep_bom);
}

void qore_string_private::setRegexBaseOpts(QoreRegexBase& re, int opts) {
    if (opts & QS_RE_CASELESS) {
        re.setCaseInsensitive();
    }
    if (opts & QS_RE_DOTALL) {
        re.setDotAll();
    }
    if (opts & QS_RE_EXTENDED) {
        re.setExtended();
    }
    if (opts & QS_RE_MULTILINE) {
        re.setMultiline();
    }
}

void qore_string_private::setRegexOpts(QoreRegexSubst& re, int opts) {
    if (opts & QS_RE_GLOBAL) {
        re.setGlobal();
    }
    setRegexBaseOpts(re, opts);
}

QoreStringMaker::QoreStringMaker(const char* fmt, ...) {
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = vsprintf(fmt, args);
        va_end(args);
        if (!rc)
            break;
    }
}

QoreStringMaker::QoreStringMaker(const QoreEncoding* enc, const char* fmt, ...) : QoreString(enc) {
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = vsprintf(fmt, args);
        va_end(args);
        if (!rc)
            break;
    }
}

//! allocates the buffer of a string that is being constructed
/** Memory that cannot be allocated deletes the string's data and fails with std::bad_alloc, which the constructor
    passes on (qore#7466)
*/
static char* qore_string_ctor_alloc(qore_string_private*& priv, size_t size) {
    try {
        return static_cast<char*>(qore_malloc_or_throw(size));
    } catch (...) {
        delete priv;
        priv = nullptr;
        throw;
    }
}

//! runs the part of a string's constructor that follows the allocation of its data
/** A constructor that fails does not run the destructor, so memory that cannot be allocated while the text is set
    (std::bad_alloc) deletes the string's data, with its buffer, before the constructor passes the failure on
    (qore#8452)
*/
template <typename F>
static void qore_string_ctor_init(qore_string_private*& priv, F&& init) {
    try {
        init();
    } catch (...) {
        delete priv;
        priv = nullptr;
        throw;
    }
}

QoreString::QoreString() : priv(new qore_string_private) {
    priv->len = 0;
    priv->allocated = STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, priv->allocated * sizeof(char));
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = '\0';
    priv->encoding = QCS_DEFAULT;
}

// FIXME: this is not very efficient with the array offsets...
QoreString::QoreString(const char* str) : priv(new qore_string_private) {
    priv->len = 0;
    priv->allocated = STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, priv->allocated * sizeof(char));
    priv->sb.sync(priv->allocated);
    qore_string_ctor_init(priv, [this, str]() {
        if (str) {
            while (str[priv->len]) {
                priv->check_char(priv->len);
                priv->ownedBuffer()[priv->len] = str[priv->len];
                priv->len++;
            }
            priv->check_char(priv->len);
            priv->ownedBuffer()[priv->len] = '\0';
        } else {
            priv->ownedBuffer()[0] = '\0';
        }
    });
    priv->encoding = QCS_DEFAULT;
}

// FIXME: this is not very efficient with the array offsets...
QoreString::QoreString(const char* str, const QoreEncoding* new_qore_encoding) : priv(new qore_string_private) {
    priv->len = 0;
    priv->allocated = STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, priv->allocated * sizeof(char));
    priv->sb.sync(priv->allocated);
    qore_string_ctor_init(priv, [this, str]() {
        if (str) {
            while (str[priv->len]) {
                priv->check_char(priv->len);
                priv->ownedBuffer()[priv->len] = str[priv->len];
                priv->len++;
            }
            priv->check_char(priv->len);
            priv->ownedBuffer()[priv->len] = '\0';
        } else {
            priv->ownedBuffer()[0] = '\0';
        }
    });
    priv->encoding = new_qore_encoding;
}

QoreString::QoreString(const std::string& str, const QoreEncoding* new_encoding) : priv(new qore_string_private) {
    priv->allocated = str.size() + 1 + STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, priv->allocated * sizeof(char));
    priv->sb.sync(priv->allocated);
    memcpy(priv->ownedBuffer(), str.c_str(), str.size() + 1);
    priv->len = str.size();
    priv->encoding = new_encoding;
}

QoreString::QoreString(const QoreEncoding* new_qore_encoding) : priv(new qore_string_private) {
    priv->len = 0;
    priv->allocated = STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, priv->allocated * sizeof(char));
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = '\0';
    priv->encoding = new_qore_encoding;
}

QoreString::QoreString(const char* str, size_t size, const QoreEncoding* new_qore_encoding) : priv(new qore_string_private) {
    priv->len = size;
    priv->allocated = size + STR_CLASS_EXTRA;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    if (size) {
        memcpy(priv->ownedBuffer(), str, size);
    }
    priv->ownedBuffer()[size] = '\0';
    priv->encoding = new_qore_encoding;
}

QoreString::QoreString(const QoreString* str) : priv(new qore_string_private(*(str->priv))) {
}

QoreString::QoreString(const QoreString& str) : priv(new qore_string_private(*(str.priv))) {
}

QoreString::QoreString(const QoreString* str, size_t size) : priv(new qore_string_private) {
    if (size >= str->priv->len)
        size = str->priv->len;
    priv->len = size;
    priv->allocated = size + STR_CLASS_EXTRA;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    if (size)
        memcpy(priv->ownedBuffer(), str->priv->effective_buf(), size);
    priv->ownedBuffer()[size] = '\0';
    priv->encoding = str->priv->encoding;
}

QoreString::QoreString(char c) : priv(new qore_string_private) {
    priv->len = 1;
    priv->allocated = STR_CLASS_BLOCK;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = c;
    priv->ownedBuffer()[1] = '\0';
    priv->encoding = QCS_DEFAULT;
}

QoreString::QoreString(int64 i) : priv(new qore_string_private) {
    priv->allocated = MAX_BIGINT_STRING_LEN + 1;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    priv->len = ::snprintf(priv->ownedBuffer(), MAX_BIGINT_STRING_LEN, QLLD, i);
    // terminate string just in case
    priv->ownedBuffer()[MAX_BIGINT_STRING_LEN] = '\0';
    priv->encoding = QCS_DEFAULT;
}

QoreString::QoreString(bool b) : priv(new qore_string_private) {
    priv->allocated = 2;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = b ? '1' : '0';
    priv->ownedBuffer()[1] = 0;
    priv->len = 1;
    priv->encoding = QCS_DEFAULT;
}

QoreString::QoreString(double f) : priv(new qore_string_private) {
    priv->allocated = MAX_FLOAT_STRING_LEN + 1;
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    if (std::isnan(f)) [[unlikely]] {
        // the C library of macOS writes a negative NaN without its sign; glibc writes it (see q_concat_float())
        priv->len = ::snprintf(priv->ownedBuffer(), MAX_FLOAT_STRING_LEN, "%s", std::signbit(f) ? "-nan" : "nan");
    } else {
        // as "%.9g" in the C locale: the decimal point does not depend on the locale (issue 1556, qore#8421)
        std::to_chars_result rv = std::to_chars(priv->ownedBuffer(), priv->ownedBuffer() + MAX_FLOAT_STRING_LEN, f,
            std::chars_format::general, 9);
        assert(rv.ec == std::errc());
        *rv.ptr = '\0';
        priv->len = rv.ptr - priv->ownedBuffer();
    }
    priv->encoding = QCS_DEFAULT;
    // concatenates ".0" to a value without a decimal point or an exponent
    qore_string_ctor_init(priv, [this]() {
        q_fix_decimal(this, 0);
    });
}

QoreString::QoreString(const DateTime *d) : QoreString() {
    concat(d);
}

QoreString::QoreString(const BinaryNode *b) : priv(new qore_string_private) {
    priv->allocated = b->size() + (b->size() * 4) / 10 + 10; // estimate for base64 encoding
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = '\0';
    priv->len = 0;
    priv->encoding = QCS_DEFAULT;
    qore_string_ctor_init(priv, [this, b]() {
        concatBase64(b, -1);
    });
}

QoreString::QoreString(const BinaryNode *b, size_t maxlinelen) : priv(new qore_string_private) {
    priv->allocated = b->size() + (b->size() * 4) / 10 + 10; // estimate for base64 encoding
    priv->ownedBuffer() = qore_string_ctor_alloc(priv, sizeof(char) * priv->allocated);
    priv->sb.sync(priv->allocated);
    priv->ownedBuffer()[0] = '\0';
    priv->len = 0;
    priv->encoding = QCS_DEFAULT;
    qore_string_ctor_init(priv, [this, b, maxlinelen]() {
        concatBase64(b, maxlinelen);
    });
}

QoreString::QoreString(char* nbuf, size_t nlen, size_t nallocated, const QoreEncoding* enc) : priv(new qore_string_private) {
    assert(nallocated >= nlen);
    priv->ownedBuffer() = nbuf;
    priv->len = nlen;
    priv->allocated = nallocated;
    priv->sb.sync(priv->allocated);
    if (nallocated == nlen) {
        // the string owns the buffer, which it frees if the buffer cannot be grown for the terminator
        qore_string_ctor_init(priv, [this, nlen]() {
            priv->check_char(nlen);
            priv->ownedBuffer()[nlen] = '\0';
        });
    }
    priv->encoding = enc;
}

// FIXME: remove this function
// private constructor
QoreString::~QoreString() {
    delete priv;
}

QoreListNode* QoreString::split(const char* sep, bool with_separator) {
    return split_intern(sep, ::strlen(sep), priv->effective_buf(), priv->len, priv->encoding, with_separator);
}

QoreListNode* QoreString::split(ExceptionSink* xsink, const char* sep, const char* quote,
        bool trim_unquoted) {
    return split_with_quote(xsink, sep, ::strlen(sep), this, quote, ::strlen(quote), trim_unquoted);
}

// NULL values sorted at end
namespace {
//! the text of two strings in UTF-8, for comparing strings of which at least one is in a stateful encoding
/** The same text can have more than one byte sequence in a stateful encoding (ex: ISO-2022-JP text concatenated from
    two strings shifts to JIS X 0208 twice, where converted text shifts once), and the bytes of a stateful encoding
    are not in the order of the characters, so such strings are compared with their text in UTF-8
*/
class StatefulCompareHelper {
public:
    //! converts both strings to UTF-8; if \a xsink is nullptr, an invalid text leaves the helper invalid
    StatefulCompareHelper(const QoreString& a, const QoreString& b, ExceptionSink* xsink) {
        ExceptionSink local_xsink;
        ExceptionSink* xs = xsink ? xsink : &local_xsink;
        if (!ua.set(&a, QCS_UTF8, xs) || !ub.set(&b, QCS_UTF8, xs)) {
            local_xsink.clear();
            ok = false;
            return;
        }
        a_utf8 = *ua;
        b_utf8 = *ub;
    }

    //! returns true if both strings were converted
    explicit operator bool() const {
        return ok;
    }

    //! compares the text: < 0, 0, or > 0 as the text of the first string is before, the same as, or after the second
    /** UTF-8 text in byte order is in the order of its code points
    */
    int compare() const {
        size_t al = a_utf8->size();
        size_t bl = b_utf8->size();
        int rc = memcmp(a_utf8->c_str(), b_utf8->c_str(), QORE_MIN(al, bl));
        if (rc) {
            return rc < 0 ? -1 : 1;
        }
        return al < bl ? -1 : (al > bl ? 1 : 0);
    }

    //! returns true if the text of the first string starts with the text of the second
    bool startsWith() const {
        return a_utf8->size() >= b_utf8->size() && !memcmp(a_utf8->c_str(), b_utf8->c_str(), b_utf8->size());
    }

    //! returns true if the text of the first string ends with the text of the second
    bool endsWith() const {
        return a_utf8->size() >= b_utf8->size() && !memcmp(a_utf8->c_str() + a_utf8->size() - b_utf8->size(), b_utf8->c_str(), b_utf8->size());
    }

private:
    TempEncodingHelper ua;
    TempEncodingHelper ub;
    //! the text of the strings in UTF-8, if converted
    const QoreString* a_utf8 = nullptr;
    const QoreString* b_utf8 = nullptr;
    bool ok = true;
};
}

int QoreString::compare(const QoreString* str) const {
    // empty strings are always equal even if the character encoding is different; an empty string is less than any
    // other string (qore#6090)
    if (!priv->len) {
        return str->priv->len ? -1 : 0;
    }

    if (str->priv->getEncoding() != priv->getEncoding())
        return 1;

    if (priv->isStateful() || priv->startsWithGenericBom() || str->priv->startsWithGenericBom()) {
        StatefulCompareHelper ch(*this, *str, nullptr);
        if (ch) {
            return ch.compare();
        }
        // text that is not valid in its encoding is compared byte by byte, as this function cannot raise an exception
    }

    int rc = memcmp(priv->effective_buf(), str->priv->effective_buf(), QORE_MIN(priv->len, str->size()));
    if (rc == 0) {
        if (priv->len < str->size()) {
            return -1;
        }
        if (priv->len > str->size()) {
            return 1;
        }
        return 0;
    }
    return (rc < 0) ? -1 : 1;
}

int QoreString::compare(const char* str) const {
    // an empty string is equal to an empty or null string and less than any other string (qore#6090)
    if (!priv->len) {
        return str && *str ? -1 : 0;
    }
    if (!str) {
        return 1;
    }

    return strcmp(priv->effective_buf(), str);
}

bool QoreString::equal(const QoreString& str) const {
    if (priv->len != str.priv->len)
        return false;

    // empty strings are always equal even if the character encoding is different
    if (!priv->len)
        return true;

    if (priv->getEncoding() != str.priv->getEncoding())
        return false;

    return !memcmp(priv->effective_buf(), str.priv->effective_buf(), priv->len);
}

bool QoreString::equalPartial(const QoreString& str) const {
    // empty strings are always equal even if the character encoding is different
    if (!priv->len) {
        if (!str.priv->len)
            return true;
        return false;
    }
    if (!str.priv->len)
        return false;

    if (priv->getEncoding() != str.priv->getEncoding())
        return false;

    if (priv->len < str.priv->len)
        return false;

    return !memcmp(priv->effective_buf(), str.priv->effective_buf(), str.priv->len);
}

bool QoreString::equal(const char* str) const {
    // empty strings are always equal even if the character encoding is different
    if (!str || !str[0]) {
        if (!priv->len)
            return true;
        return false;
    }
    if (!priv->len)
        return false;

    return !strcmp(priv->effective_buf(), str);
}

bool QoreString::equalPartial(const char* str) const {
    // empty strings are always equal even if the character encoding is different
    if (!str || !str[0]) {
        if (!priv->len)
            return true;
        return false;
    }
    if (!priv->len)
        return false;

    return !strncmp(priv->effective_buf(), str, ::strlen(str));
}

bool QoreString::equalSoft(const QoreString& str, ExceptionSink* xsink) const {
    // empty strings are always equal even if the character encoding is different
    if (!priv->len) {
        if (!str.priv->len)
            return true;
        return false;
    }
    if (!str.priv->len)
        return false;

    if (priv->isStateful() || str.priv->isStateful()
            || priv->startsWithGenericBom() || str.priv->startsWithGenericBom()) {
        StatefulCompareHelper ch(*this, str, xsink);
        return ch && !ch.compare();
    }

    // if the encodings are equal or equivalent and the lenghts are different then the strings are not equal
    if ((priv->getEncoding() == str.priv->getEncoding() || (!priv->getEncoding()->isMultiByte() && !str.priv->getEncoding()->isMultiByte())) && priv->len != str.priv->len)
        return false;

    // optionally convert both strings to the same encoding
    const QoreEncoding* enc = priv->getEncoding();
    if (enc == QCS_USASCII)
        enc = str.priv->getEncoding();
    TempEncodingHelper a(this, enc, xsink);
    if (xsink && *xsink)
        return false;
    TempEncodingHelper b(str, enc, xsink);
    if (xsink && *xsink)
        return false;

    if (a->size() != b->size())
        return false;

    return !memcmp(a->c_str(), b->c_str(), a->size());
}

bool QoreString::equalPartialSoft(const QoreString& str, ExceptionSink* xsink) const {
    // empty strings are always equal even if the character encoding is different
    if (!priv->len) {
        if (!str.priv->len)
            return true;
        return false;
    }
    if (!str.priv->len)
        return false;

    if (priv->isStateful() || str.priv->isStateful()
            || priv->startsWithGenericBom() || str.priv->startsWithGenericBom()) {
        StatefulCompareHelper ch(*this, str, xsink);
        return ch && ch.startsWith();
    }

    // if the encodings are equal or equivalent and the lengths are different then the strings are not equal
    if ((priv->getEncoding() == str.priv->getEncoding() || (!priv->getEncoding()->isMultiByte()
        && !str.priv->getEncoding()->isMultiByte())) && priv->len < str.priv->len)
        return false;

    // optionally convert both strings to the same encoding
    const QoreEncoding* enc = priv->getEncoding();
    if (enc == QCS_USASCII)
        enc = str.priv->getEncoding();
    TempEncodingHelper a(this, enc, xsink);
    if (xsink && *xsink)
        return false;
    TempEncodingHelper b(str, enc, xsink);
    if (xsink && *xsink)
        return false;

    if (a->size() < b->size())
        return false;

    return !memcmp(a->c_str(), b->c_str(), b->size());
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
bool QoreString::equalPartialPath(const QoreString& str, ExceptionSink* xsink) const {
    // empty strings are always equal even if the character encoding is different
    if (!priv->len) {
        if (!str.priv->len)
            return true;
        return false;
    }
    if (!str.priv->len)
        return false;

    // if the encodings are equal or equivalent and the lenghts are different then the strings are not equal
    if ((priv->getEncoding() == str.priv->getEncoding() || (!priv->getEncoding()->isMultiByte() && !str.priv->getEncoding()->isMultiByte())) && priv->len < str.priv->len)
        return false;

    // optionally convert both strings to the same encoding
    const QoreEncoding* enc = priv->getEncoding();
    if (enc == QCS_USASCII || !enc->isAsciiCompat())
        enc = str.priv->getEncoding();

    if (!enc->isAsciiCompat()) {
        if (xsink) {
            xsink->raiseException("UNSUPPORTED-ENCODING", "cannot perform path matching on non-ASCII-compatible " \
                "encoding \"%s\"", enc->getCode());
        }
        return false;
    }

    TempEncodingHelper a(this, enc, xsink);
    if ((xsink && *xsink) || !a)
        return false;
    TempEncodingHelper b(str, enc, xsink);
    if ((xsink && *xsink) || !b)
        return false;

    if (a->size() < b->size())
        return false;

    int rc = !memcmp(a->c_str(), b->c_str(), b->size());
    if (!rc)
        return false;

    if (a->priv->len == b->priv->len)
        return true;

    // NOTE: does not work with UTF-16 or other non-ASCII-compatible multi-byte encodings
    const char* ab = a->priv->effective_buf();
    if (ab[b->priv->len] == '/' || ab[b->priv->len] == '?')
        return true;
    return false;
}

void QoreString::terminate(size_t size) {
    QORE_ASSERT_MUTABLE(this);
    priv->terminate(size);
}

void QoreString::reserve(size_t size) {
    QORE_ASSERT_MUTABLE(this);
    // leave room for the terminator char '\0'
    ++size;
    if (size > priv->len)
        priv->check_char(size);
}

void QoreString::take(char* str) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    if (priv->ownedBuffer())
        free(priv->ownedBuffer());
    priv->ownedBuffer() = str;
    if (str) {
        priv->len = ::strlen(str);
        priv->allocated = priv->len + 1;
    } else {
        priv->allocated = 0;
        priv->len = 0;
    }
    priv->resetOwnedAsciiPrefix();
    priv->sb.sync(priv->allocated);
}

void QoreString::take(char* str, const QoreEncoding* new_qore_encoding) {
    QORE_ASSERT_MUTABLE(this);
    take(str);
    priv->encoding = new_qore_encoding;
}

void QoreString::take(char* str, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    if (priv->ownedBuffer())
        free(priv->ownedBuffer());
    priv->ownedBuffer() = str;
    priv->len = size;
    priv->allocated = size + 1;
    priv->resetOwnedAsciiPrefix();
    priv->sb.sync(priv->allocated);
}

void QoreString::take(char* str, size_t size, const QoreEncoding* enc) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    if (priv->ownedBuffer())
        free(priv->ownedBuffer());
    priv->ownedBuffer() = str;
    priv->len = size;
    priv->allocated = size + 1;
    priv->resetOwnedAsciiPrefix();
    priv->sb.sync(priv->allocated);

    priv->encoding = enc;
}

void QoreString::takeAndTerminate(char* str, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    if (priv->ownedBuffer())
        free(priv->ownedBuffer());
    priv->ownedBuffer() = str;
    priv->len = size;
    priv->allocated = size + 1;
    priv->resetOwnedAsciiPrefix();
    priv->sb.sync(priv->allocated);
    priv->check_char(size);
    priv->ownedBuffer()[size] = '\0';
}

void QoreString::takeAndTerminate(char* str, size_t size, const QoreEncoding* enc) {
    QORE_ASSERT_MUTABLE(this);
    takeAndTerminate(str, size);
    priv->encoding = enc;
}

// NOTE: could be dangerous if we refer to the priv->buffer after this
// call and it's NULL (the only way the priv->buffer can become NULL)
char* QoreString::giveBuffer() {
    QORE_ASSERT_MUTABLE(this);
    // If this string is a view, materialise first so the caller gets an
    // owned buffer they can free(); otherwise handing them a null pointer
    // (the view's buf) would silently leak the view's parent ref.
    if (priv->view_parent) {
        priv->materialize();
    }
    char* rv = priv->ownedBuffer();
    // the buffer leaves the string, and with it its sandbox charge
    priv->sb.release();
    priv->ownedBuffer() = 0;
    priv->len = 0;
    priv->allocated = 0;
    priv->resetOwnedAsciiPrefix();
    // reset character set, just in case the string will be reused
    // (normally not after this call)
    priv->encoding = QCS_DEFAULT;
    return rv;
}

void QoreString::clear() {
    QORE_ASSERT_MUTABLE(this);
    priv->clear();
}

void QoreString::reset() {
    QORE_ASSERT_MUTABLE(this);
    char* b = giveBuffer();
    if (b)
        free(b);
    priv->check_char(0);
    priv->ownedBuffer()[0] = '\0';
}

void QoreString::set(const char* str, const QoreEncoding* new_qore_encoding) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text is replaced
    QoreStringOwnSource src(*priv, str);
    str = src.get();
    if (!src.ok()) {
        return;
    }
    if (priv->view_parent) {
        priv->abandon_view();
    }
    priv->len = 0;
    priv->resetOwnedAsciiPrefix();
    priv->encoding = new_qore_encoding;
    if (!str) {
        if (priv->ownedBuffer())
            priv->ownedBuffer()[0] = '\0';
    } else
        concat(str);
}

void QoreString::set(const char* str, size_t len) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text is replaced
    QoreStringOwnSource src(*priv, str, len);
    str = src.get();
    if (!src.ok()) {
        return;
    }
    if (priv->view_parent) {
        priv->abandon_view();
    }
    priv->len = 0;
    priv->resetOwnedAsciiPrefix();
    if (!str) {
        if (priv->ownedBuffer()) {
            priv->ownedBuffer()[0] = '\0';
        }
    } else {
        concat(str, len);
    }
}

void QoreString::set(const QoreString* str) {
    QORE_ASSERT_MUTABLE(this);
    // the string itself is unchanged
    if (str == this) {
        return;
    }
    // a source that is part of the string's text (such as a view of it) is copied first, as the text is replaced
    size_t slen = str->priv->len;
    const QoreEncoding* senc = str->priv->getEncoding();
    QoreStringOwnSource src(*priv, slen ? str->priv->effective_buf() : nullptr, slen);
    if (!src.ok()) {
        return;
    }
    if (priv->view_parent) {
        priv->abandon_view();
    }
    priv->len = slen;
    priv->resetOwnedAsciiPrefix();
    priv->encoding = senc;
    allocate(slen + 1);
    // copy string and trailing null (source may be a view)
    if (slen) {
        memcpy(priv->ownedBuffer(), src.get(), slen);
    }
    priv->ownedBuffer()[slen] = '\0';
}

void QoreString::set(const QoreString& str) {
    QORE_ASSERT_MUTABLE(this);
    set(&str);
}

void QoreString::set(const std::string& str, const QoreEncoding* ne) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    priv->len = str.size();
    priv->resetOwnedAsciiPrefix();
    priv->encoding = ne;
    allocate(priv->len + 1);
    // copy string and trailing null
    memcpy(priv->ownedBuffer(), str.c_str(), priv->len + 1);
}

void QoreString::set(char* nbuf, size_t nlen, size_t nallocated, const QoreEncoding* enc) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->view_parent) {
        priv->abandon_view();
    }
    if (priv->ownedBuffer())
        free(priv->ownedBuffer());

    assert(nallocated >= nlen);
    priv->ownedBuffer() = nbuf;
    priv->len = nlen;
    priv->allocated = nallocated;
    priv->resetOwnedAsciiPrefix();
    priv->sb.sync(priv->allocated);
    if (nallocated == nlen) {
        priv->check_char(nlen);
        priv->ownedBuffer()[nlen] = '\0';
    }
    priv->encoding = enc;
}

void QoreString::setEncoding(const QoreEncoding* new_encoding) {
    QORE_ASSERT_MUTABLE(this);
    priv->encoding = new_encoding;
}

void QoreString::replaceAll(const char* old_str, const char* new_str) {
    QORE_ASSERT_MUTABLE(this);
    assert(old_str);
    assert(new_str);
    // sources that are part of the string's text are copied first, as the text changes
    QoreStringOwnSource old_src(*priv, old_str);
    QoreStringOwnSource new_src(*priv, new_str);
    old_str = old_src.get();
    if (!old_src.ok()) {
        return;
    }
    new_str = new_src.get();
    if (!new_src.ok()) {
        return;
    }

    int old_len = ::strlen(old_str);
    // an empty string is found at every position; there is nothing to replace
    if (!old_len) {
        return;
    }
    qore_offset_t i = bindex(old_str, 0);
    if (i < 0) {
        return;
    }

    // the text is made anew in one pass: a change in place would move the rest of the text for each occurrence
    size_t new_len = ::strlen(new_str);
    QoreString text(priv->encoding);
    size_t start = 0;
    do {
        const char* b = priv->effective_buf();
        text.concat(b + start, i - start);
        text.concat(new_str, new_len);
        start = i + old_len;
    } while (start < priv->len && (i = bindex(old_str, start)) >= 0);
    text.concat(priv->effective_buf() + start, priv->len - start);
    size_t size = text.size();
    takeAndTerminate(text.giveBuffer(), size);
}

void QoreString::replace(size_t offset, size_t dlen, const char* str) {
    QORE_ASSERT_MUTABLE(this);
    // an offset past the end of the string is the end of the string
    if (offset > priv->len) {
        offset = priv->len;
    }
    if (str && str[0])
        priv->splice_simple(offset, dlen, str, ::strlen(str));
    else
        priv->splice_simple(offset, dlen);
}

void QoreString::replace(size_t offset, size_t dlen, const QoreString* str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    // an offset past the end of the string is the end of the string
    if (offset > priv->len) {
        offset = priv->len;
    }
    const QoreEncoding* eff_enc = priv->getEffectiveEncoding();
    if (str && str->strlen()) {
        TempEncodingHelper tmp(str, eff_enc, xsink);
        if (!tmp)
            return;
        const bool keep_bom = offset > 0 && priv->startsWithGenericBom();
        priv->splice_simple(offset, dlen, tmp->c_str(), tmp->strlen());
        priv->resolveGenericAfterMutation(eff_enc, keep_bom);
        return;
    }

    const bool keep_bom = (offset > 0 || dlen == 0) && priv->startsWithGenericBom();
    priv->splice_simple(offset, dlen);
    priv->resolveGenericAfterMutation(eff_enc, keep_bom);
}

void QoreString::replaceChar(size_t offset, char c) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->len <= offset)
        return;

    priv->mutableBuffer()[offset] = c;
    // the bytes before the offset do not change
    priv->lowerOwnedAsciiPrefix(offset);
}

void QoreString::splice(qore_offset_t offset, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, 0, true, nullptr, nullptr, xsink);
        return;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset = priv->check_offset(offset);
        if (n_offset == priv->len)
            return;

        priv->splice_simple(n_offset, priv->len - n_offset, 0);
        return;
    }
    priv->splice_complex(offset, xsink, 0);
}

void QoreString::splice(qore_offset_t offset, qore_offset_t num, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, nullptr, nullptr, xsink);
        return;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset, n_num;
        priv->check_offset(offset, num, n_offset, n_num);
        if (n_offset == priv->len || !n_num)
            return;

        priv->splice_simple(n_offset, n_num, 0);
        return;
    }
    priv->splice_complex(offset, num, xsink, 0);
}

void QoreString::splice(qore_offset_t offset, qore_offset_t num, const QoreString& str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, &str, nullptr, xsink);
        return;
    }
    TempEncodingHelper tmp(&str, priv->getEffectiveEncoding(), xsink);
    if (!tmp)
        return;

    if (priv->getEncoding()->isMultiByte()) {
        priv->splice_complex(offset, num, *tmp, xsink, 0);
        return;
    }

    size_t n_offset, n_num;
    priv->check_offset(offset, num, n_offset, n_num);
    if (n_offset == priv->len) {
        if (!tmp->priv->len)
            return;
        n_num = 0;
    }
    priv->splice_simple(n_offset, n_num, tmp->c_str(), tmp->strlen(), 0);
}

void QoreString::splice(qore_offset_t offset, qore_offset_t num, QoreValue strn, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    QoreStringNodeValueHelper sv(strn);

    if (!sv->strlen()) {
        splice(offset, num, xsink);
        return;
    }

    splice(offset, num, **sv, xsink);
}

QoreString* QoreString::extract(qore_offset_t offset, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    QoreString* str = new QoreString(priv->getEncoding());
    if (priv->isStateful()) {
        priv->statefulSplice(offset, 0, true, nullptr, str, xsink);
        return str;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset = priv->check_offset(offset);
        if (n_offset != priv->len)
            priv->splice_simple(n_offset, priv->len - n_offset, str);
    } else
        priv->splice_complex(offset, xsink, str);
    return str;
}

QoreString* QoreString::extract(qore_offset_t offset, qore_offset_t num, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    QoreString* str = new QoreString(priv->getEncoding());
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, nullptr, str, xsink);
        return str;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset, n_num;
        priv->check_offset(offset, num, n_offset, n_num);
        if (n_offset != priv->len && n_num)
            priv->splice_simple(n_offset, n_num, str);
    } else
        priv->splice_complex(offset, num, xsink, str);
    return str;
}

QoreString* QoreString::extract(qore_offset_t offset, qore_offset_t num, QoreValue strn, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    QoreStringValueHelper tmp(strn, priv->getEffectiveEncoding(), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (!tmp->strlen())
        return extract(offset, num, xsink);

    QoreString* rv = new QoreString(priv->getEncoding());
    if (priv->isStateful()) {
        priv->statefulSplice(offset, num, false, *tmp, rv, xsink);
        return rv;
    }
    if (!priv->getEncoding()->isMultiByte()) {
        size_t n_offset, n_num;
        priv->check_offset(offset, num, n_offset, n_num);
        if (n_offset == priv->len) {
            if (!tmp->priv->len)
                return rv;
            n_num = 0;
        }
        priv->splice_simple(n_offset, n_num, tmp->c_str(), tmp->strlen(), rv);
    } else
        priv->splice_complex(offset, num, *tmp, xsink, rv);
    return rv;
}

QoreString* QoreString::regexSubst(QoreString& match, QoreString& subst, int opts, ExceptionSink* xsink) const {
    QoreRegexSubst regex;
    priv->setRegexOpts(regex, opts);
    if (regex.parseRT(&match, xsink)) {
        assert(*xsink);
        return nullptr;
    }
    QoreStringNodeHolder rv(regex.exec(this, &subst, xsink));
    if (*xsink) {
        return nullptr;
    }
    size_t len = rv->priv->len;
    size_t allocated = rv->priv->allocated;
    const QoreEncoding* enc = rv->priv->encoding;
    return new QoreString(rv->giveBuffer(), len, allocated, enc);
}

int QoreString::regexSubst(QoreString& output, QoreString& match, QoreString& subst, int opts,
        ExceptionSink* xsink) const {
    QoreRegexSubst regex;
    priv->setRegexOpts(regex, opts);
    if (regex.parseRT(&match, xsink)) {
        assert(*xsink);
        return -1;
    }
    QoreStringNodeHolder rv(regex.exec(this, &subst, xsink));
    if (*xsink) {
        return -1;
    }
    output.concat(*rv, xsink);
    if (*xsink) {
        return -1;
    }
    return 0;
}

int QoreString::regexSubstInPlace(QoreString& match, QoreString& subst, int opts, ExceptionSink* xsink) const {
    QoreRegexSubst regex;
    priv->setRegexOpts(regex, opts);
    if (regex.parseRT(&match, xsink)) {
        assert(*xsink);
        return -1;
    }
    QoreStringNodeHolder rv(regex.exec(this, &subst, xsink));
    if (*xsink) {
        return -1;
    }

    size_t len = rv->priv->len;
    size_t allocated = rv->priv->allocated;
    const QoreEncoding* enc = rv->priv->encoding;

    // A complete replacement drops the view without copying it and frees an old owned buffer.
    const_cast<QoreString*>(this)->set(rv->giveBuffer(), len, allocated, enc);
    return 0;
}

//! removes the given trailing character from the string if present
/** @param str the string to check
    @param cp the code point of the character to remove
    @param removed the number of bytes removed is returned here

    @return true if the character was found and removed
 */
static bool qore_chomp_char(QoreString& str, unsigned cp, size_t& removed) {
    QoreString eol(qore_string_private::get(str)->getEffectiveEncoding());
    if (eol.concatUnicode(cp)) {
        // the character cannot be represented in the string's encoding, so it cannot be present
        return false;
    }
    // the bytes written at the start of text in a stateful encoding are not at the end of the string
    qore_string_private::get(eol)->removeStatefulPrefix();
    removed = eol.size();
    if (!removed || str.size() < removed
        || memcmp(str.c_str() + str.size() - removed, eol.c_str(), removed)) {
        return false;
    }
    str.terminate(str.size() - removed);
    return true;
}

// removes a single trailing newline
size_t QoreString::chomp() {
    QORE_ASSERT_MUTABLE(this);
    if (!priv->len) {
        return 0;
    }
    if (priv->view_parent) {
        priv->materialize();
    }
    // encodings that are not backwards-compatible with ASCII (UTF-16*) do not represent "\n" and
    // "\r" as single bytes, so the end-of-line characters have to be encoded before comparing
    if (!priv->getEncoding()->isAsciiCompat()) {
        size_t removed;
        if (!qore_chomp_char(*this, '\n', removed)) {
            return 0;
        }
        return qore_chomp_char(*this, '\r', removed) ? 2 : 1;
    }
    if (priv->ownedBuffer()[priv->len - 1] == '\n') {
        terminate(priv->len - 1);
        if (priv->len && priv->ownedBuffer()[priv->len - 1] == '\r') {
            terminate(priv->len - 1);
            return 2;
        }
        return 1;
    }
    return 0;
}

QoreString* QoreString::convertEncoding(const QoreEncoding* nccs, ExceptionSink* xsink) const {
    printd(5, "QoreString::convertEncoding() from \"%s\" to \"%s\"\n", priv->getEncoding()->getCode(), nccs->getCode());

    // text in a generic Unicode encoding that starts with a byte order mark is converted to its own encoding too
    // (qore#8709)
    if (!priv->needsEncodingConversion(nccs)) {
        return copy();
    }

    std::unique_ptr<QoreString> targ(new QoreString(nccs));

    if (priv->len) {
        if (qore_string_private::convert_encoding_intern(priv->effective_buf(), priv->len, priv->getEncoding(), *targ, nccs, xsink))
            return 0;

        // generic BOMs are already stripped by convert_encoding_intern(); any U+FEFF in targ is a literal character,
        // matching QoreStringNode::convertEncoding(); tag generic UTF-16/UTF-32 BOM look-alikes with explicit BE (only
        // a generic target can have one)
        if (nccs != QCS_UTF8 && targ->priv->len && qore_encoding_private::get(*nccs)->isGenericUnicode()) {
            targ->priv->encoding = qore_encoding_private::get(*nccs)->getPartEncoding(
                nccs, nullptr, 0, targ->c_str(), targ->priv->len, false);
        }
    }

    return targ.release();
}

// not inlined in the library: TempEncodingHelper, which is inlined into each of its callers, calls it for a string that
// is already in the encoding asked for when that is not UTF-8, so the check is not copied into every caller (qore#8722)
QORE_INTERN_NOINLINE bool QoreString::needsEncodingConversion(const QoreEncoding* nccs) const {
    return priv->needsEncodingConversion(nccs);
}

// endian-agnostic binary object -> base64 string function
// NOTE: not very high-performance - high-performance versions
//       would likely be endian-aware and operate directly on 32-bit words
// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatBase64(const char* bbuf, size_t size, size_t maxlinelen) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64(bbuf, size, maxlinelen);
}

void QoreString::concatBase64(const BinaryNode *b, size_t maxlinelen) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64((char*)b->getPtr(), b->size(), maxlinelen);
}

void QoreString::concatBase64(const QoreString* str, size_t maxlinelen) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64(str->priv->effective_buf(), str->priv->len, maxlinelen);
}

void QoreString::concatBase64(const BinaryNode *b) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64((char*)b->getPtr(), b->size(), -1);
}

void QoreString::concatBase64(const QoreString* str) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64(str->priv->effective_buf(), str->priv->len, -1);
}

void QoreString::concatBase64(const char* bbuf, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64(bbuf, size, -1);
}

void QoreString::concatBase64Url(const BinaryNode& b) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64((char*)b.getPtr(), b.size(), -1, true);
}

void QoreString::concatBase64Url(const QoreString& str) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatBase64(str.priv->effective_buf(), str.priv->len, -1, true);
}

#define DO_HEX_CHAR(b) ((b) + (((b) > 9) ? 87 : 48))

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatHex(const char* binbuf, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, binbuf, size);
    binbuf = src.get();
    if (!src.ok()) {
        return;
    }
    //printf("priv->buf=%p, size=" QSD "\n", binbuf, size);
    if (!size)
        return;

    unsigned char* p = (unsigned char*)binbuf;
    unsigned char* endbuf = p + size;
    while (p < endbuf) {
        char c = (*p & 0xf0) >> 4;
        concat(DO_HEX_CHAR(c));
        c = *p & 0x0f;
        concat(DO_HEX_CHAR(c));
        p++;
    }
}

int QoreString::concatEncode(ExceptionSink* xsink, const QoreString& str, unsigned code) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *str.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&str));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatEncode(xsink, *own_copy, code);
    }
    return priv->concatEncode(xsink, str, code);
}

int QoreString::concatDecode(ExceptionSink* xsink, const QoreString& str, unsigned code) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *str.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&str));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatDecode(xsink, *own_copy, code);
    }
    return priv->concatDecode(xsink, str, code);
}

void QoreString::concatAndHTMLEncode(const QoreString* str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (str && qore_string_private::isOwnSource(*priv, *str->priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(str));
        if (!own_copy) {
            xsink->outOfMemory();
            return;
        }
        concatAndHTMLEncode(own_copy.get(), xsink);
        return;
    }
    priv->concatEncode(xsink, str, CE_HTML);
}

// FIXME: this is slow, each concatenated character gets terminated as well
// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatAndHTMLEncode(const char* str) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, str);
    str = src.get();
    if (!src.ok()) {
        return;
    }
    // if it's not a null string
    if (str) {
        size_t i = 0;
        // iterate through new string
        while (str[i]) {
            // concatenate translated character
            size_t j;
            for (j = 0; j < NUM_HTML_CODES; j++)
                if (str[i] == html_codes[j].symbol) {
                    concat(html_codes[j].code);
                    break;
                }
            // otherwise concatenate untranslated symbol
            if (j == NUM_HTML_CODES)
                concat(str[i]);
            ++i;
        }
    }
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatAndHTMLDecode(const QoreString* str) {
    QORE_ASSERT_MUTABLE(this);
    if (!str || !str->priv->len)
        return;

    concatAndHTMLDecode(str->c_str(), str->priv->len);
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatAndHTMLDecode(const char* str) {
    QORE_ASSERT_MUTABLE(this);
    if (str)
        concatAndHTMLDecode(str, ::strlen(str));
}

// FIXME: this is slow, each concatenated character gets terminated as well
// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatAndHTMLDecode(const char* str, size_t slen) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, str, slen);
    str = src.get();
    if (!src.ok()) {
        return;
    }
    if (!slen)
        return;

    allocate(priv->len + slen); // avoid reallocations within the loop

    size_t i = 0;
    while (str[i]) {
        if (str[i] != '&') {
            concat(str[i++]);
            continue;
        }

        // concatenate translated character
        const char* s = str + i;
        // check for unicode character references
        if (*(s + 1) == '#') {
            s += 2;
            // find end of character sequence
            const char* e = strchr(s, ';');
            // if not found or the number is too big, then don't try to decode it
            if (e && (e - s) < 8) {
                unsigned code;
                if (*s == 'x')
                    code = strtoul(s + 1, 0, 16);
                else
                    code = strtoul(s, 0, 10);

                if (!concatUnicode(code)) {
                    i = e - str + 1;
                    continue;
                }
                // error occurred, so back out
                s -= 2;
            }
        } else if (isascii(*(s + 1))) {
            s += 1;
            // find end of character sequence
            const char* e = strchr(s, ';');
            // if not found or the number is too big, then don't try to decode it
            if (e && (e - s) < 16) {
                // find unicode code point
                std::string entity(s, e - s);
                //printd(0, "entity: %s\n", entity.c_str());
                emap_t::iterator it = emap.find(entity);
                if (it != emap.end() && !concatUnicode(it->second)) {
                    i = e - str + 1;
                    continue;
                }
            }
            // not found or error occurred concatenating char, so back out
            s -= 1;
        }
        concat(str[i++]);
    }
}

// deprecated, does not support RFC-3986
// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatDecodeUrl(const char* url) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, url);
    url = src.get();
    if (!src.ok()) {
        return;
    }
    if (!url)
        return;

    while (*url) {
        if (*url == '%' && qore_isxdigit(*(url + 1))
                && qore_isxdigit(*(url + 2))) {
            char x[3] = { *(url + 1), *(url + 2), '\0' };
            char code = strtol(x, 0, 16);
            concat(code);
            url += 3;
            continue;
        }
        concat(*url);
        ++url;
    }
}

// assume encoding according to http://tools.ietf.org/html/rfc3986#section-2.1
int QoreString::concatDecodeUrl(const QoreString& url_str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *url_str.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&url_str));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatDecodeUrl(*own_copy, xsink);
    }
   assert(xsink);
   if (!priv->getEncoding()->isAsciiCompat()) {
       // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
       // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
       // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
       QoreString utf8(QCS_UTF8);
       if (utf8.concatDecodeUrl(url_str, xsink)) {
           return -1;
       }
       concat(&utf8, xsink);
       return *xsink ? -1 : 0;
   }

   TempEncodingHelper str(url_str, priv->getEncoding(), xsink);
   if (*xsink)
      return -1;

   return priv->concatDecodeUriIntern(xsink, *str->priv);
}

// assume encoding according to http://tools.ietf.org/html/rfc3986#section-2.1
int QoreString::concatEncodeUrl(ExceptionSink* xsink, const QoreString& url, bool encode_all) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *url.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&url));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatEncodeUrl(xsink, *own_copy, encode_all);
    }
    assert(xsink);
    if (!url.size())
        return 0;

    if (!priv->getEncoding()->isAsciiCompat()) {
        // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
        // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
        // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
        QoreString utf8(QCS_UTF8);
        if (utf8.concatEncodeUrl(xsink, url, encode_all)) {
            return -1;
        }
        concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }

    TempEncodingHelper str(url, QCS_UTF8, xsink);
    if (*xsink)
        return -1;

    // the whole string is encoded, including any part after a NUL character, which is encoded as a control character
    const unsigned char* p = (const unsigned char*)str->c_str();
    const unsigned char* end = p + str->size();
    while (p < end) {
        if ((*p) == '%') {
            concat("%25");
        } else if ((*p) == ' ') {
            concat("%20");
        } else if ((*p) == '"') {
            concat("%22");
        } else if (*p > 127) {
            // a negative length means an incomplete character at the end of the string
            qore_offset_t len = q_UTF8_get_char_len((const char*)p, end - p);
            if (len <= 0) {
                xsink->raiseException("INVALID-ENCODING", "invalid UTF-8 encoding found in string");
                return -1;
            }
            // add UTF-8 percent-encoded characters
            for (qore_offset_t i = 0; i < len; ++i) {
                sprintf("%%%X", (unsigned)p[i]);
            }
            p += len;
            continue;
        // issue #4917 always encode control characters
        } else if ((*p) < 32) {
            sprintf("%%%02X", (unsigned)*p);
        } else if (encode_all && url_reserved.find(*p) != url_reserved.end()) {
            sprintf("%%%02X", (unsigned)*p);
        } else {
            concat(*p);
        }

        ++p;
    }

    return 0;
}

int QoreString::concatEncodeUriRequest(ExceptionSink* xsink, const QoreString& url) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *url.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&url));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatEncodeUriRequest(xsink, *own_copy);
    }
    assert(xsink);
    if (!url.size())
        return 0;

    if (!priv->getEncoding()->isAsciiCompat()) {
        // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
        // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
        // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
        QoreString utf8(QCS_UTF8);
        if (utf8.concatEncodeUriRequest(xsink, url)) {
            return -1;
        }
        concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }

    // non-ASCII characters are percent-encoded in UTF-8
    TempEncodingHelper str(url, QCS_UTF8, xsink);
    if (*xsink)
        return -1;

    return priv->concatEncodeUriRequest(xsink, *str->priv);
}

int QoreString::concatDecodeUriRequest(const QoreString& url_str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (qore_string_private::isOwnSource(*priv, *url_str.priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(&url_str));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return concatDecodeUriRequest(*own_copy, xsink);
    }
    assert(xsink);
    if (!priv->getEncoding()->isAsciiCompat()) {
        // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
        // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
        // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
        QoreString utf8(QCS_UTF8);
        if (utf8.concatDecodeUriRequest(url_str, xsink)) {
            return -1;
        }
        concat(&utf8, xsink);
        return *xsink ? -1 : 0;
    }
    TempEncodingHelper str(url_str, priv->getEncoding(), xsink);
    if (*xsink)
        return -1;

    return priv->concatDecodeUriIntern(xsink, *str->priv, true);
}

// return 0 for success
int QoreString::vsprintf(const char* fmt, va_list args) {
    QORE_ASSERT_MUTABLE(this);
    return priv->vsprintf(fmt, args);
}

void QoreString::concat(const char* str) {
    QORE_ASSERT_MUTABLE(this);
    priv->concat(str);
}

void QoreString::concat(const std::string& str) {
    QORE_ASSERT_MUTABLE(this);
    priv->check_char(priv->len + str.size());
    memcpy(priv->ownedBuffer() + priv->len, str.c_str(), str.size());
    priv->len += str.size();
    priv->ownedBuffer()[priv->len] = '\0';
}

void QoreString::concat(const char* str, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    // only growth or a view moves the text (the test is the one that check_char() makes)
    if (priv->view_parent || priv->len + size >= priv->allocated) {
        str = priv->growKeepingSource(priv->len + size, str);
    }
    if (size) {
        memcpy(priv->ownedBuffer() + priv->len, str, size);
    }
    priv->len += size;
    priv->ownedBuffer()[priv->len] = '\0';
}


/*
void QoreString::concat(const QoreString* str, size_t size) {
    QORE_ASSERT_MUTABLE(this);
    // if it's not a null string
    if (str && str->priv->len) {
        // if priv->buffer needs to be resized
        priv->check_char(str->priv->len + size);
        // concatenate new string (source may be a view)
        memcpy(priv->ownedBuffer() + priv->len, str->priv->effective_buf(), size);
        priv->len += size;
        priv->ownedBuffer()[priv->len] = '\0';
    }
}
*/

void QoreString::concat(const QoreString* str, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    priv->concat(str, xsink);
}

void QoreString::concat(const QoreString* str, size_t size, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    assert(xsink);
    // if it's not a null string
    if (str && str->priv->len) {
        const QoreEncoding* eff_enc = priv->getEffectiveEncoding();
        // only text appended to an empty string starts it
        const bool was_empty = !priv->len;
        TempEncodingHelper cstr(str, eff_enc, xsink);
        if (*xsink)
            return;

        if (priv->isStateful()) {
            // the first characters are taken from the text in UTF-8
            if (size) {
                qore_offset_t num = static_cast<qore_offset_t>(size);
                priv->concatStateful(*cstr->priv, 0, &num, xsink);
            }
            return;
        }

        // adjust size for number of characters if this is a multi-byte character set
        const char* src = cstr->priv->effective_buf();
        if (priv->getEncoding()->isMultiByte()) {
            size = cstr->priv->getByteLenFrom(src, 0, size, xsink);
            if (*xsink)
                return;
        } else if (size > cstr->priv->len) {
            // there are no more characters than bytes
            size = cstr->priv->len;
        }

        // if priv->buffer needs to be resized; the new length is the current length plus the bytes appended; a
        // source that is part of the string is found again after it grows
        if (priv->view_parent || priv->len + size + STR_CLASS_EXTRA >= priv->allocated) {
            src = priv->growKeepingSource(priv->len + size + STR_CLASS_EXTRA, src);
        }
        // concatenate new string (source may be a view)
        memcpy(priv->ownedBuffer() + priv->len, src, size);
        priv->len += size;
        priv->ownedBuffer()[priv->len] = '\0';
        // the converted text can start a generic Unicode string with a U+FEFF or U+FFFE character, which is not a
        // byte order mark (qore#8722)
        if (was_empty) {
            priv->resolveGenericAfterMutation(eff_enc);
        }
    }
}

int QoreString::concat(const QoreString& str, qore_offset_t pos, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    assert(xsink);
    if (str.empty()) {
        return 0;
    }

    const QoreEncoding* eff_enc = priv->getEffectiveEncoding();
    // only text appended to an empty string starts it
    const bool was_empty = !priv->len;
    TempEncodingHelper cstr(str, eff_enc, xsink);
    if (*xsink) {
        return -1;
    }

    if (priv->concat(*(cstr->priv), pos, xsink)) {
        return -1;
    }
    // the converted text can start a generic Unicode string with a U+FEFF or U+FFFE character, which is not a byte
    // order mark (qore#8722)
    if (was_empty) {
        priv->resolveGenericAfterMutation(eff_enc);
    }
    return 0;
}

int QoreString::concat(const QoreString& str, qore_offset_t pos, qore_offset_t len, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    assert(xsink);
    if (str.empty() || !len) {
        return 0;
    }

    const QoreEncoding* eff_enc = priv->getEffectiveEncoding();
    // only text appended to an empty string starts it
    const bool was_empty = !priv->len;
    TempEncodingHelper cstr(str, eff_enc, xsink);
    if (*xsink) {
        return -1;
    }

    if (priv->concat(*(cstr->priv), pos, len, xsink)) {
        return -1;
    }
    // the converted text can start a generic Unicode string with a U+FEFF or U+FFFE character, which is not a byte
    // order mark (qore#8722)
    if (was_empty) {
        priv->resolveGenericAfterMutation(eff_enc);
    }
    return 0;
}

void QoreString::concat(char c) {
    QORE_ASSERT_MUTABLE(this);
    priv->concat(c);
}


// returns 0 for success
int QoreString::sprintf(const char* fmt, ...) {
    QORE_ASSERT_MUTABLE(this);
    va_list args;
    while (true) {
        va_start(args, fmt);
        int rc = vsprintf(fmt, args);
        va_end(args);
        if (!rc)
            break;
    }
    return 0;
}

// NULL values sorted at end
int QoreString::compareSoft(const QoreString* str, ExceptionSink* xsink) const {
    // empty strings are always equal even if the character encoding is different; an empty string is less than any
    // other string
    if (!priv->len) {
        return str->priv->len ? -1 : 0;
    }
    if (!str->priv->len) {
        return 1;
    }

    if (priv->isStateful() || str->priv->isStateful()
            || priv->startsWithGenericBom() || str->priv->startsWithGenericBom()) {
        StatefulCompareHelper ch(*this, *str, xsink);
        return ch ? ch.compare() : 1;
    }

    TempEncodingHelper t(str, priv->getEncoding(), xsink);
    if (xsink && *xsink)
        return 1;

    int rc = memcmp(priv->effective_buf(), t->priv->effective_buf(), QORE_MIN(priv->len, t->size()));
    if (rc) {
        return rc < 0 ? -1 : 1;
    }
    // a string that is a prefix of the other is less than it
    return priv->len < t->size() ? -1 : (priv->len > t->size() ? 1 : 0);
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatEscape(const char* str, char c, char esc_char) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, str);
    str = src.get();
    if (!src.ok()) {
        return;
    }
    // if it's not a null string
    if (str) {
        size_t i = 0;
        // iterate through new string
        while (str[i]) {
            if (str[i] == c || str[i] == esc_char) {
                // check for space in priv->buffer
                priv->check_char(priv->len + 1);
                priv->ownedBuffer()[priv->len++] = esc_char;
            } else
                priv->check_char(priv->len);
            // concatenate one character at a time
            priv->ownedBuffer()[priv->len++] = str[i++];
        }
        // see if priv->buffer needs to be resized for '\0'
        priv->check_char(priv->len);
        // terminate string
        priv->ownedBuffer()[priv->len] = '\0';
    }
}

void QoreString::concatEscape(const QoreString* str, char c, char esc_char, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (str && qore_string_private::isOwnSource(*priv, *str->priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(str));
        if (!own_copy) {
            xsink->outOfMemory();
            return;
        }
        concatEscape(own_copy.get(), c, esc_char, xsink);
        return;
    }
    if (!priv->getEncoding()->isAsciiCompat()) {
        // the result is made in UTF-8 and converted to the encoding of this string: the characters that the operation
        // writes are not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC), and the
        // characters of a stateful encoding (ex: ISO-2022-JP) have no bytes of their own
        QoreString utf8(QCS_UTF8);
        utf8.concatEscape(str, c, esc_char, xsink);
        if (!*xsink) {
            concat(&utf8, xsink);
        }
        return;
    }

    // if it's not a null string
    if (str && str->priv->len) {
        TempEncodingHelper cstr(str, priv->getEffectiveEncoding(), xsink);
        if (xsink && *xsink)
            return;

        // if priv->buffer needs to be resized
        priv->check_char(cstr->priv->len + priv->len);

        // the whole string is escaped: the variant for a C string stops at the first NUL character, so a string with
        // a NUL character was cut there (ex: when serialized as a JSON string or formatted with "%y")
        const char* p = cstr->priv->effective_buf();
        for (size_t i = 0, e = cstr->priv->len; i < e; ++i) {
            if (p[i] == c || p[i] == esc_char) {
                // check for space in priv->buffer
                priv->check_char(priv->len + 1);
                priv->ownedBuffer()[priv->len++] = esc_char;
            } else {
                priv->check_char(priv->len);
            }
            priv->ownedBuffer()[priv->len++] = p[i];
        }
        // see if priv->buffer needs to be resized for '\0'
        priv->check_char(priv->len);
        // terminate string
        priv->ownedBuffer()[priv->len] = '\0';
    }
}

namespace {
//! the size of the buffer for the longest escape written by q_yaml_escape() with its terminating NUL character
constexpr size_t q_yaml_escape_max = 8;

//! returns the number of bytes of the text at \a p that are written as an escape in the YAML formats (qore#301)
/** the escapes are those of a %Qore string literal and also those of a YAML double-quoted scalar, so that the text
    reads the same in both

    @param p the text
    @param rem the number of bytes left in the text from \a p, at least 1
    @param quote the quote character that surrounds the text in the output
    @param utf8 true if the text is in UTF-8, in which case the C1 control characters and the line and paragraph
    separators are escaped as well
    @param esc the escape is written here, terminated with a NUL character, if the return value is not 0

    @return the number of bytes of the text written as the escape, 0 if the byte at \a p is written as it is
*/
static size_t q_yaml_escape(const char* p, size_t rem, char quote, bool utf8, char (&esc)[q_yaml_escape_max]) {
    assert(rem);
    static const char hex[] = "0123456789ABCDEF";
    unsigned char c = static_cast<unsigned char>(*p);
    if (c == static_cast<unsigned char>(quote) || c == '\\') {
        esc[0] = '\\';
        esc[1] = static_cast<char>(c);
        esc[2] = '\0';
        return 1;
    }
    if (c < 0x20 || c == 0x7f) {
        esc[0] = '\\';
        char name = '\0';
        switch (c) {
            case '\a': name = 'a'; break;
            case '\b': name = 'b'; break;
            case '\t': name = 't'; break;
            case '\n': name = 'n'; break;
            case '\v': name = 'v'; break;
            case '\f': name = 'f'; break;
            case '\r': name = 'r'; break;
            case 0x1b: name = 'e'; break;
            default: break;
        }
        if (name) {
            esc[1] = name;
            esc[2] = '\0';
        } else {
            // always two digits, so that a hexadecimal digit after the escape is not read as part of it
            esc[1] = 'x';
            esc[2] = hex[c >> 4];
            esc[3] = hex[c & 0xf];
            esc[4] = '\0';
        }
        return 1;
    }
    if (utf8) {
        // the C1 control characters U+0080 - U+009F: C2 80 - C2 9F
        if (c == 0xc2 && rem >= 2) {
            unsigned char c1 = static_cast<unsigned char>(p[1]);
            if (c1 >= 0x80 && c1 <= 0x9f) {
                memcpy(esc, "\\u00", 4);
                esc[4] = hex[c1 >> 4];
                esc[5] = hex[c1 & 0xf];
                esc[6] = '\0';
                return 2;
            }
        }
        // the line separator U+2028 and the paragraph separator U+2029: E2 80 A8 and E2 80 A9
        if (c == 0xe2 && rem >= 3 && static_cast<unsigned char>(p[1]) == 0x80
            && (static_cast<unsigned char>(p[2]) == 0xa8 || static_cast<unsigned char>(p[2]) == 0xa9)) {
            memcpy(esc, static_cast<unsigned char>(p[2]) == 0xa8 ? "\\u2028" : "\\u2029", 7);
            return 3;
        }
    }
    return 0;
}

//! writes the escaped form of the given text to the given string (qore#301)
/** @param str the string to write to; must not hold the text
    @param p the text
    @param len the length of the text in bytes
    @param quote the quote character that surrounds the text in the output
    @param utf8 true if the text is in UTF-8
*/
static void q_concat_yaml_escaped(QoreString& str, const char* p, size_t len, char quote, bool utf8) {
    char esc[q_yaml_escape_max];
    // the runs of bytes without escapes are written as they are
    size_t start = 0;
    size_t i = 0;
    while (i < len) {
        size_t n = q_yaml_escape(p + i, len - i, quote, utf8, esc);
        if (!n) {
            ++i;
            continue;
        }
        if (i > start) {
            str.concat(p + start, i - start);
        }
        str.concat(esc);
        i += n;
        start = i;
    }
    if (len > start) {
        str.concat(p + start, len - start);
    }
}

//! returns true if the given hash key has to be quoted in the YAML formats (qore#301)
/** a key is quoted if it has a character that is written as an escape other than the quote character and \c "\\",
    or if it starts with the quote character, so that it cannot be read as a quoted key
*/
static bool q_yaml_key_needs_quotes(const char* key, size_t len, bool utf8) {
    if (*key == '"') {
        return true;
    }
    char esc[q_yaml_escape_max];
    for (size_t i = 0; i < len; ++i) {
        if (key[i] != '"' && key[i] != '\\' && q_yaml_escape(key + i, len - i, '"', utf8, esc)) {
            return true;
        }
    }
    return false;
}
}

int q_concat_yaml_quoted(QoreString& str, const QoreString& val, char quote, ExceptionSink* xsink) {
    if (!str.getEncoding()->isAsciiCompat()) {
        // the output is made in UTF-8 and converted to the encoding of the string: the characters written here are
        // not ASCII bytes in an encoding that is not ASCII-compatible (UTF-16*, EBCDIC, stateful encodings)
        QoreString utf8(QCS_UTF8);
        if (q_concat_yaml_quoted(utf8, val, quote, xsink)) {
            return -1;
        }
        str.concat(&utf8, xsink);
        return xsink && *xsink ? -1 : 0;
    }

    TempEncodingHelper cstr(val, str.getEncoding(), xsink);
    if (!cstr) {
        return -1;
    }
    bool utf8 = str.getEncoding() == QCS_UTF8;
    // the whole string is escaped, including any NUL character
    const char* p = cstr->c_str();
    size_t len = cstr->size();
    std::string own_copy;
    if (*cstr == &str) {
        // the string is written to itself: its text is copied first, as the text moves when the string grows
        own_copy.assign(p, len);
        p = own_copy.data();
    }
    str.concat(quote);
    q_concat_yaml_escaped(str, p, len, quote, utf8);
    str.concat(quote);
    return 0;
}

void q_concat_yaml_key(QoreString& str, const char* key) {
    size_t len = strlen(key);
    bool utf8 = str.getEncoding() == QCS_UTF8;
    if (!q_yaml_key_needs_quotes(key, len, utf8)) {
        str.concat(key, len);
        return;
    }
    str.concat('"');
    q_concat_yaml_escaped(str, key, len, '"', utf8);
    str.concat('"');
}

QoreString* QoreString::substr(qore_offset_t offset, ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        QoreString utf8(QCS_UTF8);
        if (priv->statefulToUtf8(utf8, xsink)) {
            return nullptr;
        }
        TempString part(utf8.substr(offset, xsink));
        if (!part) {
            return nullptr;
        }
        TempString str(new QoreString(priv->getEncoding()));
        return priv->statefulFromUtf8(**part, **str, xsink) ? nullptr : str.release();
    }
    TempString str(new QoreString(priv->getEncoding()));

    int rc;
    if (!priv->getEncoding()->isMultiByte())
        rc = priv->substr_simple(*str, offset);
    else
        rc = priv->substr_complex(*str, offset, xsink);

    return rc ? 0 : str.release();
}

QoreString* QoreString::substr(qore_offset_t offset, qore_offset_t length, ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        QoreString utf8(QCS_UTF8);
        if (priv->statefulToUtf8(utf8, xsink)) {
            return nullptr;
        }
        TempString part(utf8.substr(offset, length, xsink));
        if (!part) {
            return nullptr;
        }
        TempString str(new QoreString(priv->getEncoding()));
        return priv->statefulFromUtf8(**part, **str, xsink) ? nullptr : str.release();
    }
    TempString str(new QoreString(priv->getEncoding()));

    int rc;
    if (!priv->getEncoding()->isMultiByte())
        rc = priv->substr_simple(*str, offset, length);
    else
        rc = priv->substr_complex(*str, offset, length, xsink);

    return rc ? 0 : str.release();
}

size_t QoreString::length() const {
    if (priv->isStateful() && priv->len) {
        // the number of characters of the text in UTF-8; text that is not valid in the encoding has one character per
        // byte, as this function cannot raise an exception
        ExceptionSink xsink;
        QoreString utf8(QCS_UTF8);
        if (priv->statefulToUtf8(utf8, &xsink)) {
            xsink.clear();
            return priv->len;
        }
        return utf8.length();
    }
    if (priv->getEncoding()->isMultiByte() && priv->len) {
        bool invalid;
        const char* b = priv->effective_buf();
        size_t rc = priv->getLengthFrom(b, 0, invalid);
        // text that is not valid in the encoding has one character per byte, as this function cannot raise an
        // exception: the count of the characters before the first invalid byte sequence is not the length of the
        // string (qore#6597)
        return invalid ? priv->getLengthCountingInvalidBytes(b) : rc;
    }
    return priv->len;
}

size_t qore_string_private::characterCount(const QoreString& str, ExceptionSink* xsink) {
    const qore_string_private* p = str.priv;
    const QoreEncoding* enc = p->getEncoding();
    if (enc == QCS_UTF8) {
        const char* b = p->effective_buf();
        size_t prefix = p->getAsciiPrefix(b, p->len);
        if (prefix == p->len) {
            return prefix;
        }
        QORE_DBG_STRING_SCAN(p->len - prefix);
        size_t count = q_utf8_count_chars(b + prefix, b + p->len);
        if (count == Q_UTF8_INVALID_COUNT) [[unlikely]] {
            p->raiseInvalidEncoding(xsink);
            return 0;
        }
        return prefix + count;
    }
    const QoreEncoding* eff_enc = p->getEffectiveEncoding();
    const qore_encoding_private* ep = qore_encoding_private::get(*eff_enc);
    if (!p->len || enc == QCS_ISO_8859_1 || ep->opaque_single_byte) {
        return p->len;
    }
    if (enc == QCS_USASCII) {
        if (!str.isDataAscii()) {
            p->raiseInvalidEncoding(xsink);
            return 0;
        }
        return p->len;
    }

    if (ep->fcharlen && !p->isStateful()) {
        // Qore defines the byte sequences in these encodings. In particular musl iconv accepts a Shift_JIS
        // lead followed by an apostrophe, which the Qore scanner rejects.
        bool utf16 = ep->fcharlen == q_UTF16BE_get_char_len || ep->fcharlen == q_UTF16LE_get_char_len;
        const char* b = p->effective_buf();
        size_t count = 0;
        for (size_t i = 0; i < p->len; ++count) {
            if (!(count % 1024) && qore_check_cancel(xsink, "counting string characters")) {
                return 0;
            }
            qore_offset_t width = ep->fcharlen(b + i, p->len - i);
            if (width <= 0) {
                p->raiseInvalidEncoding(xsink);
                return 0;
            }
            if (utf16) {
                // The width alone does not verify the trailing surrogate. The decoder returns the leading
                // surrogate itself if it cannot form a scalar.
                unsigned cp = ep->getUnicode(b + i);
                if (cp >= 0xd800 && cp <= 0xdfff) {
                    p->raiseInvalidEncoding(xsink);
                    return 0;
                }
            }
            i += width;
        }
        return count;
    }

    // Decode stateful text and encodings without a character scanner (including single-byte encodings
    // with undefined bytes). Only an illegal input sequence is a domain error.
    QoreString utf8(QCS_UTF8);
    size_t bad_offset = SIZE_MAX;
    if (convert_encoding_intern(p->effective_buf(), p->len, enc, utf8, QCS_UTF8, xsink, false, false,
            &bad_offset)) {
        if (bad_offset != SIZE_MAX) {
            xsink->clear();
            p->raiseInvalidEncoding(xsink);
        }
        return 0;
    }
    return p->isStateful() ? utf8.length() : str.length();
}

size_t qore_string_private::getLengthCountingInvalidBytes(const char* b) const {
    const QoreEncoding* enc = getEffectiveEncoding();
    // an encoding made of units of more than one byte (UTF-16) skips an invalid unit, so that the text after it is
    // read in whole units; a byte is skipped where a whole unit does not remain
    size_t unit = enc->getMinCharWidth();
    const char* p = b;
    const char* end = b + len;
    size_t n = 0;
    while (p < end) {
        qore_offset_t l = enc->getCharLen(p, end - p);
        if (l > 0) {
            p += l;
        } else {
            p += unit > 1 && static_cast<size_t>(end - p) >= unit ? unit : 1;
        }
        ++n;
    }
    return n;
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concat(const DateTime *d) {
    QORE_ASSERT_MUTABLE(this);
    qore_tm info;
    d->getInfo(info);
    int64 year = info.year;
    sprintf("%s" QLLDx(04) "%02d%02d%02d%02d%02d", year < 0 ? "-" : "", year < 0 ? -year : year,
        info.month, info.day, info.hour, info.minute, info.second);
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::concatISO8601DateTime(const DateTime *d) {
    qore_tm info;
    d->getInfo(currentTZ(), info);
    int64 year = info.year;
    sprintf("%s" QLLDx(04) "%02d%02dT%02d:%02d:%02d", year < 0 ? "-" : "", year < 0 ? -year : year,
        info.month, info.day, info.hour, info.minute, info.second);
}

void QoreString::concatHex(const BinaryNode *b) {
    QORE_ASSERT_MUTABLE(this);
    concatHex((char*)b->getPtr(), b->size());
}

void QoreString::concatHex(const QoreString* str) {
    QORE_ASSERT_MUTABLE(this);
    concatHex(str->priv->effective_buf(), str->priv->len);
}

// endian-agnostic base64 string -> binary object function
BinaryNode *QoreString::parseBase64(ExceptionSink* xsink) const {
    return qore_parse_base64(priv->effective_buf(), priv->len, xsink);
}

QoreString* QoreString::parseBase64ToString(const QoreEncoding* qe, ExceptionSink* xsink) const {
    SimpleRefHolder<BinaryNode> b(qore_parse_base64(priv->effective_buf(), priv->len, xsink));
    return binary_to_string<QoreString>(b.release(), qe);
}

QoreString* QoreString::parseBase64ToString(ExceptionSink* xsink) const {
    return parseBase64ToString(QCS_DEFAULT, xsink);
}

// endian-agnostic base64 URL-encoded string -> binary object function
BinaryNode *QoreString::parseBase64Url(ExceptionSink* xsink) const {
    return qore_parse_base64_url(priv->effective_buf(), priv->len, xsink);
}

QoreString* QoreString::parseBase64UrlToString(const QoreEncoding* qe, ExceptionSink* xsink) const {
    SimpleRefHolder<BinaryNode> b(qore_parse_base64_url(priv->effective_buf(), priv->len, xsink));
    return binary_to_string<QoreString>(b.release(), qe);
}

QoreString* QoreString::parseBase64UrlToString(ExceptionSink* xsink) const {
    return parseBase64UrlToString(QCS_DEFAULT, xsink);
}

BinaryNode *QoreString::parseHex(ExceptionSink* xsink) const {
    return ::parseHex(priv->effective_buf(), priv->len, xsink);
}

void QoreString::allocate(unsigned requested_size) {
    QORE_ASSERT_MUTABLE(this);
    priv->allocate(requested_size);
}

const QoreEncoding* QoreString::getEncoding() const {
    return priv->getEncoding();
}

static QORE_INTERN_NOINLINE QoreString* qore_own_source_copy(const QoreString* str) {
    // every allocation is checked: a copy that cannot be made fails the operation
    size_t n = str->size();
    std::unique_ptr<char, QoreFreeDeleter> buf(static_cast<char*>(malloc(n + 1)));
    if (!buf) {
        return nullptr;
    }
    memcpy(buf.get(), str->c_str(), n);
    buf.get()[n] = '\0';
    try {
        // the string adopts the buffer
        QoreString* rv = new QoreString(buf.get(), n, n + 1, str->getEncoding());
        buf.release();
        return rv;
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QORE_INTERN_NOINLINE void qore_string_private::concatOwnText(const char* str) {
    size_t slen = ::strlen(str);
    if (slen) {
        concat_intern(str, slen);
    }
}

QORE_INTERN_NOINLINE const char* qore_string_private::growKeepingSource(size_t i, const char* src) {
    qore_offset_t own = ownDataOffset(src);
    check_char(i);
    return own >= 0 ? ownedBuffer() + own : src;
}

qore_offset_t qore_string_private::ownDataOffsetViewPath(const char* p) const {
    assert(view_parent);
    if (!len) {
        return -1;
    }
    // the view's text starts at view_offset in the parent's buffer; the offsets are kept when the buffer changes
    const qore_string_private* parent = qore_string_private::get(view_parent);
    if (!parent->buffer) {
        return -1;
    }
    uintptr_t b = reinterpret_cast<uintptr_t>(parent->buffer + view_offset);
    uintptr_t q = reinterpret_cast<uintptr_t>(p);
    return (q >= b && q < b + len) ? static_cast<qore_offset_t>(q - b) : -1;
}

const char* qore_string_private::effective_buf_view_path() const {
    assert(view_parent);
    // a view reaches the end of its parent (QoreStringNode::makeView()), so its bytes are terminated by the parent's
    // own terminator, and a read never has to copy them: reads of a view shared between threads only read the
    // parent's bytes, which do not change while the view exists (issue #6239)
    const qore_string_private* parent_priv = qore_string_private::get(view_parent);
    assert(view_offset + len == parent_priv->len);
    return parent_priv->buffer + view_offset;
}

void qore_string_private::dec_view_parent() {
    view_parent->deref();
    view_parent = nullptr;
    // in an owned string, view_offset is the ASCII prefix cache
    view_offset = 0;
}

#ifdef DEBUG
thread_local constinit int64 qore_dbg_string_scan_bytes = 0;
std::atomic<bool> qore_dbg_ascii_prefix_disabled{false};
#endif

size_t qore_string_private::extendAsciiPrefix(const char* b, size_t prefix, size_t need) const {
    assert(prefix < len);
    assert(prefix < need);
    // the scan goes past the bytes needed by up to the length of the known prefix, so a loop over the characters of a
    // string scans each byte about once (and publishes about log n times), while the first character offset in a long
    // string costs no more than the walk that it replaces
    size_t end = std::max(need, prefix * 2 + 64);
    if (end > len) {
        end = len;
    }
    size_t i = qore_ascii_prefix_end(b, prefix, end);
    QORE_DBG_STRING_SCAN(i - prefix);
    if (i > prefix) {
        // the string can be shared with other threads that read it, and that publish the same value
        std::atomic_ref<size_t>(asciiPrefixStorage()).store(i, std::memory_order_relaxed);
    }
    return i;
}

#ifndef NDEBUG
void qore_string_private::checkAsciiPrefix(const char* b, size_t prefix) const {
    assert(prefix <= len);
    // a debug build checks the whole prefix of a short string and the ends of a long one, which keeps character
    // offsets O(1)
    constexpr size_t full_len = 256;
    constexpr size_t check_len = 16;
    size_t i = 0;
    size_t head_end = prefix > full_len ? check_len : prefix;
    for (; i < head_end; ++i) {
        assert(static_cast<unsigned char>(b[i]) < 0x80);
    }
    for (i = prefix - (prefix - head_end > check_len ? check_len : prefix - head_end); i < prefix; ++i) {
        assert(static_cast<unsigned char>(b[i]) < 0x80);
    }
}
#endif

void qore_string_private::raiseInvalidEncoding(ExceptionSink* xsink) const {
    // the exception that QoreEncoding raises for text that is not valid in a multi-byte encoding
    xsink->raiseException("INVALID-ENCODING", "invalid %s encoding encountered in string", getEncoding()->getCode());
}

int qore_string_private::checkValidEncodingIntern(const QoreString& str, const char* func, const char* what,
        ExceptionSink* xsink) {
    const qore_string_private* p = str.priv;
    if (p->getEncoding() == QCS_UTF8) {
        const char* b = p->effective_buf();
        // the bytes of an ASCII prefix are valid characters in UTF-8
        size_t start = p->getAsciiPrefix(b, p->len);
        if (start == p->len) {
            return 0;
        }
        bool incomplete;
        size_t valid = start + IconvHelper::validUtf8Prefix(b + start, p->len - start, incomplete);
        if (valid == p->len) {
            return 0;
        }
        xsink->raiseException("INVALID-ENCODING", "%s: the %s string is not valid UTF-8: invalid byte sequence at "
            "byte offset %zu", func, what, valid);
        return -1;
    }
    if (qore_string_encoding_valid(str)) {
        return 0;
    }
    xsink->raiseException("INVALID-ENCODING", "%s: the %s string is not valid %s", func, what,
        p->getEncoding()->getCode());
    return -1;
}

int64 qore_string_private::getCheckedUtf8Length(const QoreString& str, const char* op, ExceptionSink* xsink) {
    const qore_string_private* p = str.priv;
    assert(p->getEncoding() == QCS_UTF8);
    if (checkValidEncodingIntern(str, op, "subject", xsink)) {
        return -1;
    }
    // the ASCII prefix is known after the check; each character of valid UTF-8 after it has one byte that is not a
    // continuation byte
    const char* b = p->effective_buf();
    size_t start = p->getAsciiPrefix(b, p->len);
    size_t n = start;
    for (size_t i = start; i < p->len; ++i) {
        n += (static_cast<unsigned char>(b[i]) & 0xc0) != 0x80;
    }
    return static_cast<int64>(n);
}

void qore_string_private::prepareMutableBuffer() {
    assert(!buffer);
    if (view_parent) {
        materialize();
    } else {
        assert(!len);
        check_char(0);
        buffer[0] = '\0';
    }
}

void qore_string_private::adoptCopy(const char* src, size_t n, size_t ascii_prefix) {
    assert(!view_parent);
    assert(!buffer);
    assert(ascii_prefix <= n);
    size_t new_alloc = n + STR_CLASS_EXTRA;
    new_alloc = (new_alloc / 0x10 + 1) * 0x10;
    // memory that cannot be allocated fails with std::bad_alloc and leaves the string unchanged (qore#7466)
    buffer = static_cast<char*>(qore_malloc_or_throw(sizeof(char) * new_alloc));
    if (n) {
        memcpy(buffer, src, n);
    }
    buffer[n] = '\0';
    len = n;
    allocated = new_alloc;
    sb.sync(allocated);
    // in an owned string, view_offset is the ASCII prefix cache
    view_offset = ascii_prefix;
}

void qore_string_private::materialize() {
    assert(view_parent);
    assert(buffer == nullptr);
    // the ASCII prefix cache of the view; the bytes of the copy are the same
    size_t ascii_prefix = allocated;
    const qore_string_private* parent = qore_string_private::get(view_parent);
    size_t new_alloc = len + STR_CLASS_EXTRA;
    new_alloc = (new_alloc / 0x10 + 1) * 0x10;
    // memory that cannot be allocated fails with std::bad_alloc and leaves the view unchanged (qore#7466)
    buffer = static_cast<char*>(qore_malloc_or_throw(sizeof(char) * new_alloc));
    if (len) {
        memcpy(buffer, parent->buffer + view_offset, len);
    }
    buffer[len] = '\0';
    allocated = new_alloc;
    sb.sync(allocated);
    dec_view_parent();
    view_offset = ascii_prefix;
}

void qore_string_private::abandon_view() {
    assert(view_parent);
    assert(buffer == nullptr);
    // the ASCII prefix cache of the view; an owned string without storage has a capacity of 0
    allocated = 0;
    len = 0;
    // also resets the ASCII prefix cache of the owned string, which is view_offset
    dec_view_parent();
}

int qore_string_private::compute_substr_range(qore_offset_t offset, qore_offset_t length, size_t& byte_offset,
        size_t& byte_len, ExceptionSink* xsink) const {
    const char* b = effective_buf();
    if (!getEncoding()->isMultiByte()) {
        size_t n_offset = (offset < 0) ? ((size_t)std::max<qore_offset_t>((qore_offset_t)len + offset, 0))
                                       : (size_t)offset;
        if (n_offset >= len)
            return -1;
        size_t n_length;
        if (length < 0) {
            qore_offset_t l2 = (qore_offset_t)len - (qore_offset_t)n_offset + length;
            n_length = l2 < 0 ? 0 : (size_t)l2;
        } else if ((size_t)length > (len - n_offset)) {
            n_length = len - n_offset;
        } else {
            n_length = (size_t)length;
        }
        byte_offset = n_offset;
        byte_len = n_length;
        return 0;
    }
    // multibyte
    if (getEncoding() == QCS_UTF8 && (offset < 0 || length < 0)) {
        return resolveUtf8SubstrRange(b, offset, length, byte_offset, byte_len, xsink);
    }
    if (offset < 0) {
        int clength = getLengthFrom(b, 0, xsink);
        if (xsink && *xsink)
            return -1;
        offset = clength + offset;
        if ((offset < 0) || (offset >= clength))
            return -1;
    }
    size_t start = getByteLenFrom(b, 0, offset, xsink);
    if (xsink && *xsink)
        return -1;
    if (start >= len)
        return -1;
    if (length < 0) {
        qore_offset_t chars_after = getLengthFrom(b, start, xsink) + length;
        if (xsink && *xsink)
            return -1;
        if (chars_after < 0)
            chars_after = 0;
        length = chars_after;
    }
    size_t end_bytes = getByteLenFrom(b, start, length, xsink);
    if (xsink && *xsink)
        return -1;
    byte_offset = start;
    byte_len = end_bytes;
    return 0;
}

QoreString* QoreString::copy() const {
    return new QoreString(*this);
}

void QoreString::tolwr() {
    QORE_ASSERT_MUTABLE(this);
    ExceptionSink xsink;
    QoreString tmp(getEncoding());
    if (!do_tolower(tmp, *this, &xsink)) {
        *this = tmp;
    } else {
        // this API has no way to report an error, so the string is left unchanged; the exception
        // must be discarded rather than handled, otherwise it would be printed by ~ExceptionSink().
        // Thread cancellation and program interrupts leave their flag set, so the thread is still
        // cancelled at the next cancellation point
        xsink.clear();
    }
}

void QoreString::toupr() {
    QORE_ASSERT_MUTABLE(this);
    ExceptionSink xsink;
    QoreString tmp(getEncoding());
    if (!do_toupper(tmp, *this, &xsink)) {
        *this = tmp;
    } else {
        // see the comment in tolwr()
        xsink.clear();
    }
}

// returns number of bytes
size_t QoreString::strlen() const {
    return priv->len;
}

size_t QoreString::size() const {
    return priv->len;
}

size_t QoreString::capacity() const {
    // a view has no storage of its own; its allocated field holds its ASCII prefix cache
    return priv->view_parent ? 0 : priv->allocated;
}

const char* QoreString::getBuffer() const {
    return priv->effective_buf();
}

const char* QoreString::c_str() const {
    return priv->effective_buf();
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
void QoreString::addch(char c, unsigned times) {
    QORE_ASSERT_MUTABLE(this);
    priv->check_char(priv->len + times); // more data will follow the padding
    memset(priv->ownedBuffer() + priv->len, c, times);
    priv->len += times;
    priv->ownedBuffer()[priv->len] = 0;
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
int QoreString::insertch(char c, size_t pos, unsigned times) {
    QORE_ASSERT_MUTABLE(this);
    //printd(5, "QoreString::insertch(c: %c pos: " QLLD " times: %d) this: %p\n", c, pos, times, this);
    if (pos > priv->len || !times)
        return -1;

    priv->check_char(priv->len + times); // more data will follow the padding
    // the bytes before the position do not change
    priv->lowerOwnedAsciiPrefix(pos);
    if (pos < priv->len)
        memmove(priv->ownedBuffer() + pos + times, priv->ownedBuffer() + pos, priv->len - pos);
    memset(priv->ownedBuffer() + pos, c, times);
    priv->len += times;
    priv->ownedBuffer()[priv->len] = 0;
    return 0;
}

// FIXME: does not work with non-ASCII-compatible encodings such as UTF-16*
int QoreString::insert(const char* str, size_t pos) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the text moves
    QoreStringOwnSource src(*priv, str);
    str = src.get();
    if (!src.ok()) {
        return -1;
    }
    if (pos > priv->len)
        return -1;

    size_t sl = ::strlen(str);

    priv->check_char(priv->len + sl); // more data will follow the padding
    // the bytes before the position do not change
    priv->lowerOwnedAsciiPrefix(pos);
    if (pos < priv->len)
        memmove(priv->ownedBuffer() + pos + sl, priv->ownedBuffer() + pos, priv->len - pos);
    strncpy(priv->ownedBuffer() + pos, str, sl);
    priv->len += sl;
    priv->ownedBuffer()[priv->len] = 0;
    return 0;
}

int QoreString::concatUnicode(unsigned code, ExceptionSink* xsink) {
    QORE_ASSERT_MUTABLE(this);
    return priv->concatUnicode(code, xsink);
}

int QoreString::concatUnicode(unsigned code) {
    QORE_ASSERT_MUTABLE(this);
    return priv->concatUnicode(code);
}

void QoreString::concatUTF8FromUnicode(unsigned code) {
    QORE_ASSERT_MUTABLE(this);
    priv->concatUTF8FromUnicode(code);
}

unsigned int QoreString::getUnicodePointFromUTF8(qore_offset_t offset) const {
    // A negative offset clamps to the first character. There is none to decode in an empty string.
    if (!priv->len) {
        return 0;
    }

    bool invalid = false;
    const char* b = priv->effective_buf();
    // A forward UTF-8 lookup validates the prefix while locating the character. Negative offsets
    // need the character count, and other encodings keep their own length and end-of-string rules.
    bool forward_utf8 = offset >= 0 && priv->getEncoding() == QCS_UTF8;
    if (forward_utf8) {
        if (priv->getAsciiPrefix(b, priv->len) == priv->len) {
            return (size_t)offset < priv->len ? b[offset] : 0;
        }
    } else {
        size_t clen = priv->getLengthFrom(b, 0, invalid);
        if (invalid) {
            return -1;
        }
        if (offset < 0) {
            offset = clen + offset;
            if (offset < 0) {
                offset = 0;
            }
        } else if ((size_t)offset >= clen) {
            return 0;
        }
    }

    size_t pos = offset ? priv->getByteLenFrom(b, 0, offset, invalid) : 0;
    if (invalid) {
        return -1;
    }
    // The UTF-8 byte walk stops at the end even when fewer characters were available.
    if (forward_utf8 && pos == priv->len) {
        return 0;
    }
    size_t bl = priv->getByteLenFrom(b, pos, 1, invalid);
    if (invalid) {
        return -1;
    }
    // An invalid suffix must still fail the lookup, even for offset zero.
    if (forward_utf8 && pos + bl < priv->len) {
        priv->getLengthFrom(b, pos + bl, invalid);
        if (invalid) {
            return -1;
        }
    }
    return get_unicode_from_utf8(b + pos, bl);
}

unsigned int QoreString::getUnicodePoint(qore_offset_t offset, ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        QoreString utf8(QCS_UTF8);
        if (priv->statefulToUtf8(utf8, xsink)) {
            return -1;
        }
        return utf8.getUnicodePoint(offset, xsink);
    }
    const char* b = priv->effective_buf();
    size_t bl;
    if (offset < 0) {
        if (priv->getEncoding() == QCS_UTF8) {
            if (priv->getAsciiPrefix(b, 0) == priv->len) {
                qore_offset_t resolved = static_cast<qore_offset_t>(priv->len) + offset;
                bl = resolved < 0 ? 0 : static_cast<size_t>(resolved);
            } else {
                size_t back = qore_string_private::negOffsetMagnitude(offset);
                size_t walked = 0;
                bool invalid = false;
                bool span_validated;
                bl = priv->getUtf8ByteOffsetFromEnd(b, priv->len, 0, back, walked, invalid, &span_validated);
                if (invalid) {
                    priv->raiseInvalidEncoding(xsink);
                    return -1;
                }
                if (!span_validated && priv->validateUtf8Range(b, 0, bl, xsink)) {
                    return -1;
                }
            }
        } else {
            // get string length in characters
            qore_offset_t clen = (qore_offset_t)priv->getLengthFrom(b, 0, xsink);
            if (*xsink)
                return -1;
            offset = clen + offset;
            if (offset < 0)
                offset = 0;
            bl = priv->getByteLenFrom(b, 0, offset, xsink);
            if (*xsink)
                return -1;
        }
    } else {
        bl = priv->getByteLenFrom(b, 0, offset, xsink);
        if (*xsink)
            return -1;
    }

    unsigned len;
    return getUnicodePointFromBytePos(bl, len, xsink);
}

unsigned int QoreString::getUnicodePointFromBytePos(size_t offset, unsigned& len, ExceptionSink* xsink) const {
    return priv->getUnicodePointFromBytePos(offset, len, xsink);
}

QoreString* QoreString::reverse() const {
    QoreString* str = new QoreString(priv->getEncoding());
    // the reversed text starts with the last character of the text (qore#8762)
    str->priv->encoding = priv->concat_reverse_part(*str->priv);
    return str;
}

const QoreEncoding* qore_string_private::concat_reverse_generic_part(qore_string_private& targ) const {
    const QoreEncoding* enc = getEncoding();
    const qore_encoding_private* ep = qore_encoding_private::get(*enc);
    assert(ep->isGenericUnicode());
    // a byte order mark is a character of the text, as for length(): it ends the reversed text (qore#9024)
    concat_reverse(targ);
    const char* buf = effective_buf();
    // the reversed text starts with the last character of the text: it is a part of the text that does not start at
    // its start, tagged by the rule of a part of a string (qore#8762, qore#9024)
    return ep->getPartEncoding(enc, buf, len, targ.effective_buf(), targ.len, false);
}

int qore_string_private::concat_reverse_stateful(qore_string_private& targ) const {
    assert(isStateful());
    assert(targ.getEncoding() == getEncoding());
    assert(!targ.len);
    // the characters of the text in UTF-8 are reversed; text that is not valid in the encoding is reversed byte by
    // byte, as the reverse functions cannot raise an exception
    ExceptionSink xsink;
    QoreString utf8(QCS_UTF8);
    if (!statefulToUtf8(utf8, &xsink)) {
        QoreString rev(QCS_UTF8);
        utf8.priv->concat_reverse(*rev.priv);
        QoreString tmp(getEncoding());
        if (!statefulFromUtf8(rev, tmp, &xsink)) {
            targ.swapText(*tmp.priv);
            return 0;
        }
    }
    xsink.clear();
    return -1;
}

// remove trailing char
void QoreString::trim_trailing(char c) {
    QORE_ASSERT_MUTABLE(this);
    if (!priv->len)
        return;
    if (priv->view_parent) {
        priv->materialize();
    }

    char* p = priv->ownedBuffer() + priv->len - 1;
    while (p >= priv->ownedBuffer() && (*p) == c)
        --p;

    terminate(p + 1 - priv->ownedBuffer());
}

// remove single trailing char
void QoreString::trim_single_trailing(char c) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->len) {
        if (priv->view_parent) {
            priv->materialize();
        }
        if (priv->ownedBuffer()[priv->len - 1] == c) {
            terminate(priv->len - 1);
        }
    }
}

// remove leading char
void QoreString::trim_leading(char c) {
    QORE_ASSERT_MUTABLE(this);
    if (!priv->len)
        return;
    if (priv->view_parent) {
        priv->materialize();
    }

    size_t i = 0;
    while (i < priv->len && priv->ownedBuffer()[i] == c)
        ++i;
    if (!i)
        return;

    memmove(priv->ownedBuffer(), priv->ownedBuffer() + i, priv->len + 1 - i);
    priv->len -= i;
    priv->resetOwnedAsciiPrefix();
}

// remove single leading char
void QoreString::trim_single_leading(char c) {
    QORE_ASSERT_MUTABLE(this);
    if (priv->len) {
        if (priv->view_parent) {
            priv->materialize();
        }
        if (priv->ownedBuffer()[0] == c) {
            memmove(priv->ownedBuffer(), priv->ownedBuffer() + 1, priv->len);
            priv->len -= 1;
            priv->resetOwnedAsciiPrefix();
        }
    }
}

// remove leading and trailing char
void QoreString::trim(char c) {
    QORE_ASSERT_MUTABLE(this);
    trim_trailing(c);
    trim_leading(c);
}

int QoreString::trim(ExceptionSink* xsink, const QoreString* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (chars && qore_string_private::isOwnSource(*priv, *chars->priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(chars));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return trim(xsink, own_copy.get());
    }
    qore_string_private* pchars = chars ? chars->priv : nullptr;
    return priv->trimLeading(xsink, pchars) || priv->trimTrailing(xsink, pchars);
}

int QoreString::trimLeading(ExceptionSink* xsink, const QoreString* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (chars && qore_string_private::isOwnSource(*priv, *chars->priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(chars));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return trimLeading(xsink, own_copy.get());
    }
    return priv->trimLeading(xsink, chars ? chars->priv : nullptr);
}

int QoreString::trimTrailing(ExceptionSink* xsink, const QoreString* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is the string or part of its text is copied first, as the operation changes the text
    if (chars && qore_string_private::isOwnSource(*priv, *chars->priv)) {
        std::unique_ptr<QoreString> own_copy(qore_own_source_copy(chars));
        if (!own_copy) {
            xsink->outOfMemory();
            return -1;
        }
        return trimTrailing(xsink, own_copy.get());
    }
    return priv->trimTrailing(xsink, chars ? chars->priv : nullptr);
}

// remove trailing chars
void QoreString::trim_trailing(const char* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the operation changes the text
    QoreStringOwnSource own_chars(*priv, chars);
    chars = own_chars.get();
    if (!own_chars.ok()) {
        return;
    }
    if (!priv->len)
        return;
    if (priv->view_parent) {
        priv->materialize();
    }

    char* p = priv->ownedBuffer() + priv->len - 1;
    if (!chars) // use an alternate path here so we can check for embedded nulls as well
        while (p >= priv->ownedBuffer() && qore_string_private::inVector(*p, default_whitespace))
            --p;
    else
        while (p >= priv->ownedBuffer() && strchr(chars, *p))
            --p;

    terminate(p + 1 - priv->ownedBuffer());
}

// remove leading char
void QoreString::trim_leading(const char* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the operation changes the text
    QoreStringOwnSource own_chars(*priv, chars);
    chars = own_chars.get();
    if (!own_chars.ok()) {
        return;
    }
    if (!priv->len)
        return;
    if (priv->view_parent) {
        priv->materialize();
    }

    size_t i = 0;
    if (!chars)
        while (i < priv->len && qore_string_private::inVector(priv->ownedBuffer()[i], default_whitespace))
            ++i;
    else
        while (i < priv->len && strchr(chars, priv->ownedBuffer()[i]))
            ++i;
    if (!i)
        return;

    memmove(priv->ownedBuffer(), priv->ownedBuffer() + i, priv->len + 1 - i);
    priv->len -= i;
    priv->resetOwnedAsciiPrefix();
}

// remove leading and trailing blanks
void QoreString::trim(const char* chars) {
    QORE_ASSERT_MUTABLE(this);
    // a source that is part of the string's text is copied first, as the operation changes the text
    QoreStringOwnSource own_chars(*priv, chars);
    chars = own_chars.get();
    if (!own_chars.ok()) {
        return;
    }
    trim_trailing(chars);
    trim_leading(chars);
}


QoreString& QoreString::operator=(const QoreString& other) {
   set(other);
   return *this;
}

QoreString& QoreString::operator=(const char* other) {
   set(other);
   return *this;
}

QoreString& QoreString::operator=(const std::string& other) {
   set(other);
   return *this;
}

bool QoreString::operator==(const QoreString& other) const {
   if (other.priv->getEncoding() != priv->getEncoding() || other.priv->len != priv->len)
      return false;
   return !memcmp(other.priv->effective_buf(), priv->effective_buf(), priv->len);
}

bool QoreString::operator==(const std::string& other) const {
   if (other.size() != priv->len)
      return false;
   return !memcmp(other.c_str(), priv->effective_buf(), priv->len);
}

bool QoreString::operator==(const char* other) const {
    // NOTE: does not work with UTF-16 or other non-ASCII-compatible multi-byte encodings
    if (!other) {
        return !priv->len;
    }
    // the whole string is compared: with strcmp(), a string with a NUL character was equal to the C string that ends
    // at its first NUL character, so a keyword given as "connect\0x" matched "connect"
    size_t len = ::strlen(other);
    return len == priv->len && (!len || !memcmp(other, priv->effective_buf(), len));
}

QoreString& QoreString::operator+=(const char* str) {
   concat(str);
   return *this;
}

QoreString& QoreString::operator+=(const std::string& str) {
   concat(str);
   return *this;
}

int QoreString::operator[](qore_offset_t pos) const {
    if (pos < 0) {
        pos = priv->len + pos;
        if (pos < 0) {
            return -1;
        }
    } else if ((size_t)pos >= priv->len) {
        return -1;
    }

    return priv->effective_buf()[pos];
}

bool QoreString::empty() const {
   return !priv->len;
}

void QoreString::prepend(const char* str) {
    QORE_ASSERT_MUTABLE(this);
   prepend(str, ::strlen(str));
}

void QoreString::prepend(const char* str, size_t size) {
    QORE_ASSERT_MUTABLE(this);
   // a source that is part of the string is found again after it grows and its data moves forward
   qore_offset_t own = priv->ownDataOffset(str);
   priv->check_char(priv->len + size + 1);
   // move memory forward
   memmove((char*)priv->ownedBuffer() + size, priv->ownedBuffer(), priv->len + 1);
   if (own >= 0) {
      str = priv->ownedBuffer() + size + own;
   }
   // copy new memory to beginning
   memcpy((char*)priv->ownedBuffer(), str, size);
   priv->len += size;
   priv->resetOwnedAsciiPrefix();
}

qore_offset_t QoreString::index(const QoreString& needle, qore_offset_t pos, ExceptionSink* xsink) const {
   return priv->index(needle, pos, xsink);
}

qore_offset_t QoreString::bindex(const QoreString& needle, qore_offset_t pos) const {
   return priv->bindex(needle, pos);
}

qore_offset_t QoreString::bindex(const char* needle, qore_offset_t pos) const {
    return priv->bindex(needle, pos);
}

qore_offset_t QoreString::bindex(const std::string& needle, qore_offset_t pos) const {
    return priv->bindex(needle, pos);
}

qore_offset_t QoreString::rindex(const QoreString& needle, qore_offset_t pos, ExceptionSink* xsink) const {
    return priv->rindex(needle, pos, xsink);
}

qore_offset_t QoreString::brindex(const QoreString& needle, qore_offset_t pos) const {
    return priv->brindex(needle, pos);
}

qore_offset_t QoreString::brindex(const char* needle, qore_offset_t pos) const {
    return priv->brindex(needle, ::strlen(needle), pos);
}

qore_offset_t QoreString::brindex(const std::string& needle, qore_offset_t pos) const {
    return priv->brindex(needle, pos);
}

qore_offset_t QoreString::find(char c, qore_offset_t pos) const {
    return priv->find(c, pos);
}

qore_offset_t QoreString::rfind(char c, qore_offset_t pos) const {
    return priv->rfind(c, pos);
}

qore_offset_t QoreString::find(const char* str, qore_offset_t pos) const {
    return priv->bindex(str, pos);
}

qore_offset_t QoreString::rfind(const char* str, qore_offset_t pos) const {
    return priv->brindex(str, ::strlen(str), pos);
}

qore_offset_t QoreString::find(const std::string& str, qore_offset_t pos) const {
    return priv->bindex(str, pos);
}

qore_offset_t QoreString::rfind(const std::string& str, qore_offset_t pos) const {
    return priv->brindex(str, pos);
}

qore_offset_t QoreString::findAny(const char* str, qore_offset_t pos) const {
   return priv->findAny(str, pos);
}

qore_offset_t QoreString::rfindAny(const char* str, qore_offset_t pos) const {
   return priv->rfindAny(str, pos);
}

bool QoreString::startsWith(const char* str) const {
    return priv->startsWith(str, ::strlen(str));
}

bool QoreString::startsWith(const std::string& str) const {
    return priv->startsWith(str.c_str(), str.size());
}

bool QoreString::startsWith(const QoreString& str) const {
    // an empty string is a prefix of every string, even with a different character encoding
    if (!str.priv->len) {
        return true;
    }
    // the comparison is byte-wise, so it is only meaningful in the same character encoding;
    // matches the behavior of equal() and equalPartial() rather than asserting on a public API
    if (priv->getEffectiveEncoding() != str.priv->getEffectiveEncoding()) {
        return false;
    }
    if (priv->isStateful()) {
        // a character has no bytes of its own in a stateful encoding; the text is compared in UTF-8, and text that is
        // not valid in the encoding is not a prefix, as this function cannot raise an exception
        StatefulCompareHelper ch(*this, str, nullptr);
        return ch && ch.startsWith();
    }
    return priv->startsWith(str.c_str(), str.size());
}

bool QoreString::endsWith(const char* str) const {
    return priv->endsWith(str, ::strlen(str));
}

bool QoreString::endsWith(const std::string& str) const {
    return priv->endsWith(str.c_str(), str.size());
}

bool QoreString::endsWith(const QoreString& str) const {
    // an empty string is a suffix of every string, even with a different character encoding
    if (!str.priv->len) {
        return true;
    }
    // the comparison is byte-wise, so it is only meaningful in the same character encoding;
    // matches the behavior of equal() and equalPartial() rather than asserting on a public API
    if (priv->getEffectiveEncoding() != str.priv->getEffectiveEncoding()) {
        return false;
    }
    if (priv->isStateful()) {
        // see startsWith()
        StatefulCompareHelper ch(*this, str, nullptr);
        return ch && ch.endsWith();
    }
    return priv->endsWith(str.c_str(), str.size());
}

bool QoreString::isDataPrintableAscii() const {
   return priv->isDataPrintableAscii();
}

bool QoreString::isDataAscii() const {
   return priv->isDataAscii();
}

int64 QoreString::toBigInt() const {
   if (!priv->len) {
      return 0;
   }
   QoreAsciiCompatStringHelper str(*this);
   return strtoll(str.c_str(), 0, 10);
}

qore_offset_t QoreString::getByteOffset(size_t i, ExceptionSink* xsink) const {
   return priv->getByteOffset(i, xsink);
}

size_t QoreString::removeBytes(size_t len) {
    QORE_ASSERT_MUTABLE(this);
    return priv->removeBytes(len);
}

size_t QoreString::getCharWidth(ExceptionSink* xsink) const {
    if (priv->isStateful()) {
        QoreString utf8(QCS_UTF8);
        if (priv->statefulToUtf8(utf8, xsink)) {
            return 0;
        }
        return utf8.getCharWidth(xsink);
    }
    if (!priv->getEncoding()->isMultiByte()) {
        return priv->len;
    }
    size_t rc = 0;
    UnicodeCharacterIterator i(*this);
    while (i.next(xsink)) {
        rc += qore_get_unicode_character_width(i.getValue());
    }
    return *xsink ? 0 : rc;
}

void TempEncodingHelper::removeBom() {
    if (!str || str->getEncoding()->isAsciiCompat())
        return;
    if (!temp) {
        str = new QoreString(*str);
        temp = true;
    }
    qore_string_private* pstr = qore_string_private::get(str);
    assert(pstr->encoding);
    q_remove_bom(str, pstr->encoding);
}

// documented in qore_string_private.h
bool qore_string_encoding_valid(const QoreString& str) {
    if (!str.size()) {
        return true;
    }
    if (str.getEncoding() == QCS_UTF8) {
        bool incomplete = false;
        return IconvHelper::validUtf8Prefix(str.c_str(), str.size(), incomplete) == str.size();
    }
    const QoreEncoding* enc = str.getEncoding();
    // ASCII text in an encoding that represents every ASCII character as itself is valid; it needs no conversion
    if (enc->isAsciiCompat() && !qore_encoding_private::isStateful(enc) && str.isDataAscii()) {
        return true;
    }
    // a string in another encoding is valid if it can be converted to UTF-8; the conversion is made without an
    // exception sink, so that it raises nothing (also no cancellation or sandbox limit, which a later call raises)
    QoreString utf8(QCS_UTF8);
    return !qore_string_private::convert_encoding_intern(str.c_str(), str.size(), enc, utf8, QCS_UTF8, nullptr,
        false);
}

// documented in qore_string_private.h
QoreStringNode* qore_http_field_value_string(const char* p, size_t len) {
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(p, len, QCS_DEFAULT));
    qore_http_field_value_check(*str);
    return str.release();
}

// documented in qore_string_private.h
void qore_http_field_value_check(QoreStringNode* str) {
    if (!qore_string_encoding_valid(*str)) {
        str->setEncoding(QCS_ISO_8859_1);
    }
}

// documented in qore_string_private.h
bool qore_http_target_text_valid(const char* p, size_t len) {
    // a request target has no fragment (RFC 9112 section 3.2): the normal path refuses a target with a '#' (qore#9161)
    if (memchr(p, '#', len)) {
        return false;
    }
    // the common case: ASCII without percent encoding
    bool simple = true;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(p[i]);
        if (c == '%' || c > 0x7f || !c) {
            simple = false;
            break;
        }
    }
    if (simple) {
        return true;
    }
    // a raw byte above 0x7f (which RFC 3986 requires to be percent-encoded) or a NUL: the normal path decides, in the
    // encoding of the socket, which the glue does not know
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(p[i]);
        if (c > 0x7f || !c) {
            return false;
        }
    }
    // the path and the query are decoded as HttpServer decodes them (decodeRequestPath(): decode_url() of each), with
    // the same decoder, so that the result is the same; a NUL character is refused in the decoded path only
    const char* q = static_cast<const char*>(memchr(p, '?', len));
    size_t path_len = q ? static_cast<size_t>(q - p) : len;
    auto decode = [](const char* s, size_t l, bool no_nul) -> bool {
        QoreString src(s, l, QCS_UTF8);
        QoreString out(QCS_UTF8);
        ExceptionSink xsink;
        if (out.concatDecodeUrl(src, &xsink)) {
            xsink.clear();
            return false;
        }
        return !no_nul || !memchr(out.c_str(), 0, out.size());
    };
    if (!decode(p, path_len, true)) {
        return false;
    }
    return !q || decode(q + 1, len - path_len - 1, false);
}
