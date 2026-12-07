/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    WhitespacePreTokenizer.cpp

    Whitespace pre-tokenizer implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "pretokenizers/WhitespacePreTokenizer.h"

#include <utf8proc.h>

namespace QoreTokenizer {

WhitespacePreTokenizer::WhitespacePreTokenizer(bool split_only)
    : split_only(split_only) {
}

size_t WhitespacePreTokenizer::utf8CharLen(const std::string& s, size_t pos) {
    if (pos >= s.size()) {
        return 0;
    }
    unsigned char c = s[pos];
    if (c < 0x80) {
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        return 2;
    }
    if ((c & 0xF0) == 0xE0) {
        return 3;
    }
    if ((c & 0xF8) == 0xF0) {
        return 4;
    }
    return 1;
}

int32_t WhitespacePreTokenizer::decodeUtf8Codepoint(const std::string& s, size_t pos,
        size_t len) {
    if (len == 0 || pos + len > s.size()) {
        return -1;
    }
    unsigned char c0 = s[pos];
    if (len == 1) {
        return c0;
    }
    if (len == 2) {
        return ((c0 & 0x1F) << 6) | (s[pos + 1] & 0x3F);
    }
    if (len == 3) {
        return ((c0 & 0x0F) << 12) | ((s[pos + 1] & 0x3F) << 6) | (s[pos + 2] & 0x3F);
    }
    if (len == 4) {
        return ((c0 & 0x07) << 18) | ((s[pos + 1] & 0x3F) << 12)
            | ((s[pos + 2] & 0x3F) << 6) | (s[pos + 3] & 0x3F);
    }
    return -1;
}

bool WhitespacePreTokenizer::isWordChar(int32_t codepoint) {
    // defensive: the text given to a tokenizer is checked as UTF-8, so an incomplete sequence at the end of the input
    // is not expected here; one counts as a word character, as before
    if (codepoint < 0) {
        return true;
    }
    switch (utf8proc_category(codepoint)) {
        case UTF8PROC_CATEGORY_LU:
        case UTF8PROC_CATEGORY_LL:
        case UTF8PROC_CATEGORY_LT:
        case UTF8PROC_CATEGORY_LM:
        case UTF8PROC_CATEGORY_LO:
        case UTF8PROC_CATEGORY_MN:
        case UTF8PROC_CATEGORY_MC:
        case UTF8PROC_CATEGORY_ME:
        case UTF8PROC_CATEGORY_ND:
        case UTF8PROC_CATEGORY_NL:
        case UTF8PROC_CATEGORY_PC:
            return true;
        default:
            break;
    }
    // the word characters of other categories: the joiners ZWNJ and ZWJ (Join_Control) and the circled and squared
    // Latin letters (symbols with the Alphabetic property)
    return codepoint == 0x200C || codepoint == 0x200D
        || (codepoint >= 0x24B6 && codepoint <= 0x24E9)
        || (codepoint >= 0x1F130 && codepoint <= 0x1F149)
        || (codepoint >= 0x1F150 && codepoint <= 0x1F169)
        || (codepoint >= 0x1F170 && codepoint <= 0x1F189);
}

bool WhitespacePreTokenizer::isUnicodeWhitespace(int32_t codepoint) {
    if (codepoint < 0) {
        return false;
    }
    // the ASCII whitespace controls (tab to carriage return) and NEL (U+0085), as in Rust's char::is_whitespace()
    // and the \s of Oniguruma
    if (codepoint == ' ' || (codepoint >= '\t' && codepoint <= '\r') || codepoint == 0x85) {
        return true;
    }
    utf8proc_category_t cat = utf8proc_category(codepoint);
    return cat == UTF8PROC_CATEGORY_ZS || cat == UTF8PROC_CATEGORY_ZL
        || cat == UTF8PROC_CATEGORY_ZP;
}

std::vector<PreToken> WhitespacePreTokenizer::pretokenize(const std::string& input) const {
    std::vector<PreToken> result;
    if (input.empty()) {
        return result;
    }

    if (split_only) {
        // WhitespaceSplit mode: just split on whitespace, removing whitespace tokens
        size_t i = 0;
        while (i < input.size()) {
            size_t char_len = utf8CharLen(input, i);
            if (char_len == 0) {
                break;
            }
            int32_t cp = decodeUtf8Codepoint(input, i, char_len);

            // Skip whitespace
            if (isUnicodeWhitespace(cp)) {
                i += char_len;
                continue;
            }

            // Accumulate non-whitespace characters
            size_t start = i;
            i += char_len;
            while (i < input.size()) {
                char_len = utf8CharLen(input, i);
                if (char_len == 0) {
                    break;
                }
                cp = decodeUtf8Codepoint(input, i, char_len);
                if (isUnicodeWhitespace(cp)) {
                    break;
                }
                i += char_len;
            }
            result.push_back({input.substr(start, i - start), start, i});
        }
    } else {
        // Whitespace mode: the matches of Hugging Face's \w+|[^\w\s]+, runs of word characters and runs of the
        // other characters that are not whitespace; whitespace is removed
        size_t i = 0;
        while (i < input.size()) {
            size_t char_len = utf8CharLen(input, i);
            if (char_len == 0) {
                break;
            }
            int32_t cp = decodeUtf8Codepoint(input, i, char_len);

            // Skip whitespace
            if (isUnicodeWhitespace(cp)) {
                i += char_len;
                continue;
            }

            // accumulate the following characters of the same class, word or not
            bool word = isWordChar(cp);
            size_t start = i;
            i += char_len;
            while (i < input.size()) {
                char_len = utf8CharLen(input, i);
                if (char_len == 0) {
                    break;
                }
                cp = decodeUtf8Codepoint(input, i, char_len);
                if (isUnicodeWhitespace(cp) || isWordChar(cp) != word) {
                    break;
                }
                i += char_len;
            }
            result.push_back({input.substr(start, i - start), start, i});
        }
    }

    return result;
}

} // namespace QoreTokenizer
