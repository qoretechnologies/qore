/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_encoding_private.h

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

#ifndef _QORE_INTERN_QORE_ENCODING_PRIVATE_H
#define _QORE_INTERN_QORE_ENCODING_PRIVATE_H

#include <atomic>
#include <functional>
#include <string>

struct form_functions;

struct qore_encoding_private {
    std::string code;
    std::string desc;

    unsigned char minwidth;
    unsigned char maxwidth;

    mbcs_length_t flength;
    mbcs_end_t fend;
    mbcs_pos_t fpos;
    mbcs_charlen_t fcharlen;

    mbcs_get_unicode_t get_unicode;
    bool ascii_compat;

    //! the name of the encoding that iconv knows; empty if it is the code of the encoding
    /** Set for an encoding created on the fly whose name has conversion flags after \c "//" (ex: \c "UTF-16LE//",
        \c "UTF-32//TRANSLIT") that the platform's iconv does not accept, when it accepts the name without them
        (musl rejects every such name, and GNU libiconv, which %Qore uses on macOS when it is built with MacPorts,
        rejects a name whose flags are empty, ex: \c "UTF-16LE//"; glibc takes the flags off itself): the encoding gets
        the properties and the conversions of the encoding that its name gives on every platform; see
        iconvCodeWithoutFlags() and probe()
    */
    std::string iconv_code;

    //! the name passed to iconv to convert text to this encoding; empty if it is the code of the encoding
    /** Set for an encoding created on the fly whose iconv conversion writes a byte order mark at the start of the
        output (ex: \c "UTF-32"), and for the built-in generic \c QCS_UTF16 (\c "UTF-16BE"); the character functions
        of the encoding decode text in the byte order of the characters that iconv writes, without a byte order mark,
        so text converted to the encoding is requested in that byte order explicitly (ex: \c "UTF-32BE")
    */
    std::string iconv_target_code;

    //! the name passed to iconv to convert text from this encoding; empty if it is the code of the encoding
    /** Set for a generic Unicode encoding (ex: \c "UTF-32" created on the fly, and the built-in \c QCS_UTF16), whose
        text without a byte order mark is big-endian on every platform: it is converted from with the explicit
        big-endian name (ex: \c "UTF-32BE"), as iconv implementations disagree on the byte order of such text; a byte
        order mark in either byte order at the start of the text is found with getBomEncoding() before the conversion
        (qore#8686)
    */
    std::string iconv_source_code;

    //! true if every Unicode character can be represented in the encoding (UTF-8, UTF-16*, UTF-32*, UCS-4*), for the
    //! built-in encodings as for the ones created on the fly
    bool unicode_complete = false;

    //! the byte order mark in the byte order of an encoding created on the fly with the characters of a Unicode form
    /** Also set for the built-in generic \c QCS_UTF16; empty for any other encoding (the byte order mark of the
        built-in \c QCS_UTF16BE and \c QCS_UTF16LE is handled with them)
    */
    std::string bom;

    //! the byte order mark in the other byte order, for an encoding created on the fly with a byte order mark
    /** Set when \c iconv_target_code is set (ex: for \c "UTF-32" and \c "UTF-16"): text in the encoding can start
        with a byte order mark in either byte order, which gives the byte order of the text
    */
    std::string swapped_bom;

    //! the encoding in the other byte order, if \c swapped_bom is set (ex: \c "UTF-32LE")
    std::string swapped_code;

    //! the encoding of \c iconv_target_code (ex: \c "UTF-32BE" for \c "UTF-32"); nullptr if it is not set
    /** Found or created once, with this encoding, so that the encoding of the byte order of its text is known without
        a lookup (see getFragmentEncoding() and getBomEncoding()); encodings are never freed (see
        QoreEncodingManager::~QoreEncodingManager()), and it does not change after this encoding is registered
    */
    const QoreEncoding* target_enc = nullptr;

    //! the encoding of \c swapped_code (ex: \c "UTF-32LE" for \c "UTF-32"); nullptr if it is not set
    /** Found or created once, with this encoding, as \c target_enc is
    */
    const QoreEncoding* swapped_enc = nullptr;

    //! true for a variable-width encoding whose multi-byte characters can contain bytes that are other characters
    /** (ex: Shift_JIS, GBK, Big5, EUC-JP); a byte-oriented search must check that a match starts at a character
        boundary; see qore_char_boundary
    */
    bool needs_boundary_check = false;

    //! true for an encoding created on the fly with the characters of a Unicode form whose iconv conversion accepts
    //! code unit sequences that its character functions reject
    /** (ex: glibc's \c "UCS-4", which converts values up to 0x7fffffff); text in it is validated with the character
        functions before it is converted, as on a platform whose iconv accepts invalid UTF-16 or UTF-32 (see
        IconvHelper::rejectsInvalidUnicodeForms()), so that the encoding is as strict as the built-in UTF-16 encodings
    */
    bool iconv_accepts_invalid = false;

    //! true for a multi-byte encoding whose character functions are those of its definition
    /** (the Shift_JIS forms, the encodings of the named multi-byte families of charset.cpp by any of their names, and
        the built-in \c "WINDOWS-936"), not those of a family found by probing its conversions, which are an
        approximation (ex: glibc's \c "T.61", whose diacritic prefixes make it look like a double-byte encoding, and
        whose C1 control characters the family refuses), or those given to QoreEncodingManager::add() by a module;
        the input of a conversion from such an encoding is checked with its character functions (see
        IconvHelper::isStructuredMultiByte()) (qore#6796)
    */
    bool defined_multibyte = false;

    //! A tag unknown to iconv has the historical single-byte character semantics.
    bool opaque_single_byte = false;

    //! true if iconv decodes the "-" that ends a UTF-7 base64 run as a character at the end of its input
    /** (Apple's libiconv: "+AOk-" gives "é-"); see IconvHelper::iconvUtf7()
    */
    bool utf7_final_dash_literal = false;

    //! true for a stateful encoding: one whose bytes for a character depend on the characters before it
    /** (ex: UTF-7, ISO-2022-JP, ISO-2022-KR, the mixed EBCDIC code pages such as IBM930); a character has no byte
        sequence of its own, as shift sequences switch between character sets, so text in the encoding cannot be
        decoded, cut, or searched one byte or character at a time.  Character operations on a string in such an
        encoding are made on its text in UTF-8, and text results are converted back to the encoding; see
        qore_string_private::isStateful().  Such an encoding is not ASCII-compatible.
    */
    bool stateful = false;

    //! 1 if every ASCII character is the same byte in the encoding, 0 if not, -1 if not determined yet
    /** Stricter than \c ascii_compat, which tolerates ASCII punctuation that the encoding does not have (ex: \c "\\" in
        ISO646-FR, whose byte 0x5c is U+00E7) and is left set for an encoding that iconv does not know.  Only with this
        property are the bytes of text in the encoding that are the same as an ASCII string the same characters
        as it; see isAsciiIdentical().
    */
    mutable std::atomic<signed char> ascii_identical{-1};

    //! the bytes that iconv writes at the start of text converted to a stateful encoding, if any
    /** (ex: the designation of the character set that glibc writes at the start of ISO-2022-KR text); a character
        or a separator converted on its own has them, but they are not in the middle of text in the encoding, so they
        are removed from a sequence that is searched for in text (an end-of-line marker); see
        qore_string_private::removeStatefulPrefix()
    */
    std::string stateful_prefix;

    DLLLOCAL qore_encoding_private(const char* code, const char* desc = nullptr, unsigned char minwidth = 1,
            unsigned char maxwidth = 1, mbcs_length_t flength = nullptr, mbcs_end_t fend = nullptr,
            mbcs_pos_t fpos = nullptr, mbcs_charlen_t fcharlen = nullptr, mbcs_get_unicode_t get_unicode = nullptr,
            bool ascii_compat = true)
            : code(code), desc(desc ? desc : ""), minwidth(minwidth), maxwidth(maxwidth), flength(flength), fend(fend),
            fpos(fpos), fcharlen(fcharlen), get_unicode(get_unicode), ascii_compat(ascii_compat) {
    }

    //! determines and stores \c ascii_identical with iconv and returns it
    DLLLOCAL bool probeAsciiIdentical() const;

    DLLLOCAL unsigned getMinCharWidth() const {
        return minwidth;
    }

    DLLLOCAL bool isAsciiCompat() const {
        return ascii_compat;
    }

    //! returns true if every ASCII character is known to be the same byte in the encoding, without determining it
    /** for a lookup that compares bytes when this is true and converts text otherwise, which is correct for any
        encoding; see isAsciiIdentical()
    */
    DLLLOCAL bool isKnownAsciiIdentical() const {
        return ascii_identical.load(std::memory_order_relaxed) == 1;
    }

    //! returns true if every ASCII character is the same byte in the encoding and iconv can convert all of them
    /** determined with iconv on the first call for the encoding
    */
    DLLLOCAL bool isAsciiIdentical() const {
        signed char v = ascii_identical.load(std::memory_order_relaxed);
        return v < 0 ? probeAsciiIdentical() : (v != 0);
    }

    //! returns true if the encoding is stateful; see \c stateful
    DLLLOCAL bool isStateful() const {
        return stateful;
    }

    //! returns true if the given encoding is stateful; see \c stateful
    DLLLOCAL static bool isStateful(const QoreEncoding* enc) {
        return enc->priv->stateful;
    }

    //! returns the name of the encoding that iconv knows; see \c iconv_code
    DLLLOCAL const char* getIconvCode() const {
        return iconv_code.empty() ? code.c_str() : iconv_code.c_str();
    }

    //! returns the name to pass to iconv to convert text to this encoding
    DLLLOCAL const char* getIconvTargetCode() const {
        return iconv_target_code.empty() ? getIconvCode() : iconv_target_code.c_str();
    }

    //! returns the name to pass to iconv to convert text from this encoding
    DLLLOCAL const char* getIconvSourceCode() const {
        return iconv_source_code.empty() ? getIconvCode() : iconv_source_code.c_str();
    }

    //! returns the name without its iconv conversion flags if iconv knows only that, otherwise an empty string
    /** iconv takes the text of a name from \c "//" as conversion flags (ex: \c "//TRANSLIT"), which are not part of
        the name of the encoding: glibc takes them off, while musl does not know any name that has them, and GNU
        libiconv (as on macOS with MacPorts) does not know a name whose flags are empty (ex: \c "UTF-16LE//").  An
        encoding created on the fly from such a name gets the name without the flags for iconv where iconv does not
        know the whole name, so that it is the same encoding on every platform.

        @param code the name of the encoding
        @param knows returns true if iconv knows the encoding with the given name: if it can convert text from it,
        and to it unless it cannot encode it at all (an encoding that iconv can only decode, as musl's EUC-KR, GBK,
        GB2312, GB18030 and Big5; qore#6812)

        @return the name without the flags if iconv does not know \a code and knows the name without the flags;
        otherwise an empty string: the name is given to iconv as it is
    */
    template <typename Knows>
    DLLLOCAL static std::string iconvCodeWithoutFlags(const std::string& code, Knows&& knows) {
        size_t flags = code.find("//");
        if (flags == std::string::npos || !flags || knows(code)) {
            return std::string();
        }
        std::string name = code.substr(0, flags);
        return knows(name) ? name : std::string();
    }

    //! converts UTF-8 text to the encoding when it is probed; returns false if the text cannot be represented in it
    typedef std::function<bool(const std::string&, std::string&)> probe_convert_t;

    //! sets the properties of an encoding created on the fly from its name from the encoding itself
    /** The properties are determined by converting sample text to the encoding with iconv; see
        lib/charset.cpp.  If iconv does not know the encoding, the properties are not changed: text in the encoding
        cannot be converted, so it is handled as single-byte, ASCII-compatible text, as before.
    */
    DLLLOCAL void probe();

    //! sets the properties of an encoding that is not stateful; see probe()
    DLLLOCAL void probeProperties(const probe_convert_t& convert);

    //! marks the encoding as stateful; see probe()
    DLLLOCAL void setStateful(const probe_convert_t& convert);

    //! returns the encoding given by a byte order mark at the start of text in an encoding created on the fly
    /** @param enc the encoding of the text; this object must be its private implementation
        @param p the text
        @param len the byte length of the text
        @param bom_len set to the byte length of the byte order mark found

        @return the encoding of the text after the byte order mark: the encoding itself, or for an encoding with a
        byte order mark (ex: \c "UTF-32"), the encoding in the byte order of the mark (ex: \c "UTF-32BE" or
        \c "UTF-32LE"); nullptr if the text does not start with a byte order mark of the encoding
    */
    DLLLOCAL const QoreEncoding* getBomEncoding(const QoreEncoding* enc, const char* p, size_t len,
            size_t& bom_len) const;

    //! returns the encoding of text in the given encoding that is not at the start of a text
    /** A byte order mark is resolved only at the start of a text: text read after it, such as a line or a chunk
        after the first of a stream, is in the byte order already known, and U+FEFF at its start is a character.
        For a generic Unicode encoding (ex: \c "UTF-16", \c "UTF-32"), whose text is big-endian without a byte order
        mark, this is the explicit big-endian encoding (ex: \c "UTF-16BE", \c "UTF-32BE"), so that a conversion of
        such text does not take a U+FEFF or U+FFFE at its start for a byte order mark; any other encoding is
        returned as it is.  No lookup is made: the explicit encoding is found when the generic one is created (see
        target_enc)

        Inline, as inline code of the headers that code outside libqore can include calls it (ex: StreamReader in
        the stream test program \c qore-stream-peek-test); it uses only this object

        @param enc the encoding; this object must be its private implementation
    */
    DLLLOCAL const QoreEncoding* getFragmentEncoding(const QoreEncoding* enc) const {
        assert(get(*enc) == this);
        if (iconv_source_code.empty()) {
            return enc;
        }
        assert(target_enc);
        return target_enc;
    }

    //! returns the encoding of a part of text in \a enc: the one rule of every operation that makes a part of a
    //! string (qore#9024, qore#8762)
    /** For a generic Unicode encoding (\c "UTF-16", \c "UTF-32"; see @ref generic_unicode_string_parts):
        - if the source text starts with the swapped (little-endian) byte order mark, a non-empty part that does not
          keep the mark at its start is tagged \c swapped_enc (ex: \c "UTF-16LE"), so that little-endian bytes are
          never left without a mark under the generic encoding;
        - otherwise, a part that does not start at the start of the text (\a at_start false) and whose first bytes
          are those of a byte order mark (\c U+FEFF or \c U+FFFE) is tagged getFragmentEncoding(\a enc) (ex:
          \c "UTF-16BE"), so that the character is not read as a byte order mark;
        - any other part keeps the generic encoding.

        Any other encoding is returned unchanged.

        @param enc the encoding of the source text
        @param src the source text, which the part is taken from
        @param src_len the length of the source text in bytes
        @param part the bytes of the part, in the byte order of the source text (a slice of \a src, or text made from
        it, such as its reversed characters)
        @param part_len the length of the part in bytes
        @param at_start true if the part starts at the start of the source text (with its byte order mark, if any)
    */
    DLLLOCAL const QoreEncoding* getPartEncoding(const QoreEncoding* enc, const char* src, size_t src_len,
            const char* part, size_t part_len, bool at_start) const {
        assert(get(*enc) == this);
        if (!part_len || !isGenericUnicode()) {
            return enc;
        }
        if (hasSwappedBom(src, src_len)) {
            return (!at_start || part_len < swapped_bom.size()) ? swapped_enc : enc;
        }
        return (!at_start && startsWithBom(part, part_len)) ? getFragmentEncoding(enc) : enc;
    }

    //! sets the character functions and widths of the encoding
    DLLLOCAL void setCharFunctions(const form_functions& f);

    DLLLOCAL unsigned getUnicode(const char* p) const {
        assert(get_unicode);
        return get_unicode(p);
    }

    DLLLOCAL static qore_encoding_private* get(QoreEncoding& enc) {
        return enc.priv;
    }

    DLLLOCAL static const qore_encoding_private* get(const QoreEncoding& enc) {
        return enc.priv;
    }

    //! returns true for a generic Unicode encoding (ex: \c "UTF-16", \c "UTF-32"), whose text can start with a byte
    //! order mark in either byte order (see getBomEncoding())
    DLLLOCAL bool isGenericUnicode() const {
        return !iconv_source_code.empty();
    }

    //! returns true if text in this generic Unicode encoding starts with a byte order mark in either byte order
    /** Such text is converted even to its own encoding, which resolves the byte order mark as a conversion from
        another encoding does, so that the result is big-endian text without a byte order mark (qore#8709).  The
        bytes are compared here rather than with memcmp(), as most text has no byte order mark, and its first or
        second byte differs from both marks.

        @pre isGenericUnicode()
    */
    DLLLOCAL bool startsWithBom(const char* p, size_t len) const {
        assert(isGenericUnicode());
        assert(!bom.empty() && bom.size() == swapped_bom.size());
        size_t bl = bom.size();
        if (len < bl) {
            return false;
        }
        auto match = [p, bl](const std::string& mark) -> bool {
            for (size_t i = 0; i < bl; ++i) {
                if (p[i] != mark[i]) {
                    return false;
                }
            }
            return true;
        };
        return match(bom) || match(swapped_bom);
    }

    //! returns true if text in this generic Unicode encoding starts with the swapped (little-endian) byte order mark
    /** Returns false immediately for every encoding that has no \c swapped_enc (including UTF-8 and all
        explicit-endian encodings).
    */
    DLLLOCAL bool hasSwappedBom(const char* p, size_t len) const {
        if (!swapped_enc) {
            return false;
        }
        const size_t bl = swapped_bom.size();
        if (len < bl) {
            return false;
        }
        for (size_t i = 0; i < bl; ++i) {
            if (p[i] != swapped_bom[i]) {
                return false;
            }
        }
        return true;
    }

    //! returns the effective encoding of the text: \c swapped_enc (ex: \c "UTF-16LE", \c "UTF-32LE") when this is a
    //! generic Unicode encoding and the text starts with \c swapped_bom, \c target_enc (ex: \c "UTF-16BE",
    //! \c "UTF-32BE") when this is a generic Unicode encoding without a swapped BOM, or \a enc itself otherwise
    DLLLOCAL const QoreEncoding* getEffectiveEncoding(const QoreEncoding* enc, const char* p, size_t len) const {
        assert(get(*enc) == this);
        if (!swapped_enc) {
            return enc;
        }
        assert(target_enc);
        return hasSwappedBom(p, len) ? swapped_enc : target_enc;
    }

    //! Result of resolving a leading BOM in a generic Unicode encoding (UTF-16/UTF-32)
    struct GenericBomResolution {
        const QoreEncoding* out_enc = nullptr;
        const QoreEncoding* eff_enc = nullptr;
        size_t bom_len = 0;
    };

    //! Resolves a leading BOM in a generic Unicode encoding (UTF-16/UTF-32)
    /** For UTF-8 or non-generic encodings, sets \c out_enc and \c eff_enc to \a enc and \c bom_len to 0.
        For a generic Unicode encoding with a leading BOM, sets \c eff_enc to the BOM's explicit byte-order
        encoding, \c out_enc to \c swapped_enc for a little-endian BOM or \a enc for a big-endian BOM (so BE-BOM
        parts stay generic unless promoted by getPartEncoding() for a leading BOM look-alike), and \c bom_len to
        the BOM byte length; when \a validate_after_bom is true and the remaining byte length is not a multiple of
        \c bom_enc->getMinCharWidth(), raises \c ENCODING-CONVERSION-ERROR and returns false.  For a BOM-less generic
        Unicode string, keeps \c out_enc = \a enc and sets \c eff_enc to \c getFragmentEncoding(enc).
    */
    DLLLOCAL static bool resolveGenericBom(const QoreEncoding* enc, const char* data, size_t len,
            GenericBomResolution& out, bool validate_after_bom = false, ExceptionSink* xsink = nullptr) {
        assert(!validate_after_bom || xsink);
        out.out_enc = enc;
        out.eff_enc = enc;
        out.bom_len = 0;
        if (enc != QCS_UTF8) {
            const qore_encoding_private* ep = get(*enc);
            if (ep->isGenericUnicode()) {
                if (const QoreEncoding* bom_enc = ep->getBomEncoding(enc, data, len, out.bom_len)) {
                    out.eff_enc = bom_enc;
                    out.out_enc = (bom_enc == ep->swapped_enc) ? bom_enc : enc;
                    if (validate_after_bom && (len - out.bom_len) % bom_enc->getMinCharWidth()) {
                        xsink->raiseException("ENCODING-CONVERSION-ERROR",
                            "invalid truncated %s byte sequence of length %zu after BOM",
                            bom_enc->getCode(), len - out.bom_len);
                        return false;
                    }
                } else {
                    out.eff_enc = ep->getFragmentEncoding(enc);
                }
            }
        }
        return true;
    }
};

//! Returns the encoding that a character encoding name from untrusted data selects, or nullptr (qore#6460)
/** The name selects an encoding that Qore knows already (a built-in encoding, an alias, or an encoding registered
    before; the name is matched in any case), or the encoding of a label in a fixed table of standard character set
    names and their common labels (ex: \c "Shift_JIS", \c "x-sjis", \c "EUC-KR", \c "ks_c_5601-1987",
    \c "GB18030"), which is registered then if it is not built in; any other name, and a name with a NUL
    character, selects none and registers nothing.  Names from data that Qore does not control (HTTP headers and
    bodies, MIME messages) are looked up with it instead of QoreEncodingManager::findCreate(), which registers every
    name that it does not know for the life of the process: iconv accepts an unbounded number of spellings of one
    encoding, so that such data could make the registry grow without limit.

    @param name the character encoding name, NUL-terminated after \a len bytes; may be nullptr or empty, in which
    case nullptr is returned
    @param len the length of the name in bytes
*/
DLLLOCAL const QoreEncoding* qore_find_untrusted_encoding(const char* name, size_t len);

//! Returns the encoding that a NUL-terminated character encoding name from untrusted data selects, or nullptr
/** See qore_find_untrusted_encoding(const char*, size_t)
*/
DLLLOCAL const QoreEncoding* qore_find_untrusted_encoding(const char* name);

//! Returns true if path functions must convert \a enc via UTF-8 (UTF-16*, UTF-32*, stateful, EBCDIC)
/** ASCII-compatible multi-byte encodings (Shift_JIS, CP932, GBK, Big5, EUC-*) have needs_boundary_check == true
    and keep their raw bytes without a lossy UTF-8 round trip (qore#9026).
*/
static inline bool q_path_needs_utf8_roundtrip(const QoreEncoding* enc) {
    return enc != QCS_UTF8 && !enc->isAsciiCompat() && !qore_encoding_private::get(*enc)->needs_boundary_check;
}

#endif
