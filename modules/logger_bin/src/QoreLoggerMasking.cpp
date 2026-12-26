/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLoggerMasking.cpp

    Qore logger module

    Copyright (C) 2026 Qore Technologies s.r.o.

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
*/

#include "QoreLoggerMasking.h"

#include <cstdint>
#include <cstring>
#include <strings.h>
#include <unordered_map>
#include <vector>

namespace {

constexpr uint8_t LP_TAB   = 0x09;
constexpr uint8_t LP_LF    = 0x0a;
constexpr uint8_t LP_CR    = 0x0d;
constexpr uint8_t LP_SPACE = 0x20;
constexpr uint8_t LP_DQUOT = 0x22; // "
constexpr uint8_t LP_AMP   = 0x26; // &
constexpr uint8_t LP_SQUOT = 0x27; // '
constexpr uint8_t LP_LPAR  = 0x28; // (
constexpr uint8_t LP_RPAR  = 0x29; // )
constexpr uint8_t LP_COMMA = 0x2c; // ,
constexpr uint8_t LP_DASH  = 0x2d; // -
constexpr uint8_t LP_DOT   = 0x2e; // .
constexpr uint8_t LP_SLASH = 0x2f; // /
constexpr uint8_t LP_COLON = 0x3a; // :
constexpr uint8_t LP_SEMI  = 0x3b; // ;
constexpr uint8_t LP_LT    = 0x3c; // <
constexpr uint8_t LP_EQ    = 0x3d; // =
constexpr uint8_t LP_GT    = 0x3e; // >
constexpr uint8_t LP_AT    = 0x40; // @
constexpr uint8_t LP_LBRK  = 0x5b; // [
constexpr uint8_t LP_BSL   = 0x5c; // \ (backslash)
constexpr uint8_t LP_RBRK  = 0x5d; // ]
constexpr uint8_t LP_UNDER = 0x5f; // _
constexpr uint8_t LP_BQUOT = 0x60; // `
constexpr uint8_t LP_LBRC  = 0x7b; // {
constexpr uint8_t LP_RBRC  = 0x7d; // }

constexpr size_t LP_NPOS = static_cast<size_t>(-1);
constexpr const char* LP_MASKED_REPL = "<masked>...";
constexpr size_t LP_MASKED_REPL_LEN = 11;

inline bool lp_is_alpha(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline bool lp_is_digit(uint8_t c) {
    return c >= '0' && c <= '9';
}

inline bool lp_is_alnum(uint8_t c) {
    return lp_is_alpha(c) || lp_is_digit(c);
}

inline bool lp_is_tok_char(uint8_t c) {
    return lp_is_alnum(c) || c == LP_UNDER || c == LP_DASH || c == LP_DOT;
}

inline bool lp_is_wire_label_char(uint8_t c) {
    return lp_is_alnum(c) || c == LP_UNDER || c == LP_DOT || c == LP_AT
        || c == LP_LBRK || c == LP_RBRK || c == LP_DASH;
}

inline bool lp_is_ascii_ws(uint8_t c) {
    return c == LP_SPACE || c == LP_TAB || c == LP_LF || c == LP_CR || c == 0x0b || c == 0x0c;
}

inline bool lp_ieq_ascii(const uint8_t* p, size_t len, const char* lit, size_t lit_len) {
    if (len != lit_len) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = p[i];
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<uint8_t>(c | 0x20);
        }
        if (c != static_cast<uint8_t>(lit[i])) {
            return false;
        }
    }
    return true;
}

inline bool lp_is_excluded_segment(const uint8_t* p, size_t len) {
    switch (len) {
        case 6:
            return lp_ieq_ascii(p, len, "bypass", 6);
        case 7:
            return lp_ieq_ascii(p, len, "compass", 7)
                || lp_ieq_ascii(p, len, "surpass", 7)
                || lp_ieq_ascii(p, len, "outpass", 7);
        case 8:
            return lp_ieq_ascii(p, len, "trespass", 8)
                || lp_ieq_ascii(p, len, "overpass", 8);
        case 9:
            return lp_ieq_ascii(p, len, "encompass", 9)
                || lp_ieq_ascii(p, len, "underpass", 9);
        default:
            return false;
    }
}

inline bool lp_is_excluded_dot_dash_first(const uint8_t* p, size_t len) {
    switch (len) {
        case 2:
            return lp_ieq_ascii(p, len, "no", 2);
        case 5:
            return lp_ieq_ascii(p, len, "reset", 5);
        case 6:
            return lp_ieq_ascii(p, len, "forgot", 6)
                || lp_ieq_ascii(p, len, "change", 6);
        default:
            return false;
    }
}

inline bool lp_is_wire_bracket_tag(const uint8_t* p, size_t len) {
    if (len == 3) {
        return lp_ieq_ascii(p, len, "ftp", 3);
    }
    if (len == 4) {
        return lp_ieq_ascii(p, len, "sftp", 4)
            || lp_ieq_ascii(p, len, "pop3", 4)
            || lp_ieq_ascii(p, len, "imap", 4);
    }
    return false;
}

inline bool lp_is_boundary_byte(const uint8_t* b, size_t after, size_t line_end, uint8_t enclosing_closer,
        bool allow_escaped_eol) {
    if (after >= line_end) {
        return true;
    }
    uint8_t c = b[after];
    if (c == LP_SPACE || c == LP_TAB || c == LP_COMMA || c == LP_SEMI || c == LP_AMP) {
        return true;
    }
    if (enclosing_closer != 0 && c == enclosing_closer) {
        return true;
    }
    if (allow_escaped_eol && c == LP_BSL && after + 1 < line_end) {
        uint8_t nxt = b[after + 1];
        if (nxt == 'r' || nxt == 'n') {
            return true;
        }
    }
    return false;
}

inline bool lp_is_already_masked(const uint8_t* b, size_t s, size_t e) {
    size_t len = e - s;
    if (len != 8 && len != 11) {
        return false;
    }
    if (memcmp(b + s, "<masked>", 8) != 0) {
        return false;
    }
    if (len == 8) {
        return true;
    }
    return b[s + 8] == LP_DOT && b[s + 9] == LP_DOT && b[s + 10] == LP_DOT;
}

inline bool lp_line_has_pass_hws(const uint8_t* b, size_t line_start, size_t line_end) {
    if (line_end - line_start < 5) {
        return false;
    }
    size_t limit = line_end - 4;
    for (size_t p = line_start; p < limit; ++p) {
        if ((b[p] | 0x20) == 'p' && (b[p + 1] | 0x20) == 'a'
                && (b[p + 2] | 0x20) == 's' && (b[p + 3] | 0x20) == 's') {
            uint8_t after4 = b[p + 4];
            if (after4 == LP_SPACE || after4 == LP_TAB) {
                return true;
            }
            if (p + 8 < line_end && (after4 | 0x20) == 'w' && (b[p + 5] | 0x20) == 'o'
                    && (b[p + 6] | 0x20) == 'r' && (b[p + 7] | 0x20) == 'd') {
                uint8_t after8 = b[p + 8];
                if (after8 == LP_SPACE || after8 == LP_TAB) {
                    return true;
                }
            }
        }
    }
    return false;
}

inline bool lp_is_user_at(const uint8_t* b, size_t pos, size_t line_end) {
    if (pos + 5 > line_end) {
        return false;
    }
    if ((b[pos] | 0x20) != 'u' || (b[pos + 1] | 0x20) != 's'
            || (b[pos + 2] | 0x20) != 'e' || (b[pos + 3] | 0x20) != 'r'
            || (b[pos + 4] != LP_SPACE && b[pos + 4] != LP_TAB)) {
        return false;
    }
    size_t q = pos + 4;
    while (q < line_end && (b[q] == LP_SPACE || b[q] == LP_TAB)) {
        ++q;
    }
    return q < line_end && !lp_is_ascii_ws(b[q]);
}

inline bool lp_is_reply_at(const uint8_t* b, size_t pos, size_t line_end) {
    return pos + 3 <= line_end
        && lp_is_digit(b[pos]) && lp_is_digit(b[pos + 1]) && lp_is_digit(b[pos + 2])
        && (pos + 3 == line_end
            || b[pos + 3] == LP_SPACE
            || b[pos + 3] == LP_TAB
            || b[pos + 3] == LP_DASH);
}

inline size_t lp_skip_hws(const uint8_t* b, size_t pos, size_t line_end) {
    while (pos < line_end && (b[pos] == LP_SPACE || b[pos] == LP_TAB)) {
        ++pos;
    }
    return pos;
}

// Matches LogPassUserLineRe and LogPassReplyLineRe:
// ^[ \t]*+(?:(?:>++|-++>|=++>|(?:[A-Za-z]++)?+<<|[A-Za-z0-9_.@\[\]-]++[:>]|\[[A-Za-z0-9]{1,5}\])[ \t]*+){0,8}
// followed by USER[ \t]++\S (case-insensitive) or [0-9]{3}(?:[ \t-]|$).
// Tests for USER / reply at the start and after each prefix (since {0,8} is not possessive), and explores both
// "[...]:" / "[...]>" and "[alnum{1,5}]" when a prefix starts with '[' (qore#9755).
void lp_match_line_user_or_reply_rec(const uint8_t* b, size_t pos, size_t line_end, int rep,
        bool& is_user_line, bool& is_reply_line) {
    if (!is_user_line && lp_is_user_at(b, pos, line_end)) {
        is_user_line = true;
    }
    if (!is_reply_line && lp_is_reply_at(b, pos, line_end)) {
        is_reply_line = true;
    }
    if ((is_user_line && is_reply_line) || rep >= 8 || pos >= line_end) {
        return;
    }

    uint8_t c = b[pos];
    if (c == LP_GT) {
        // >++
        size_t next = pos;
        while (next < line_end && b[next] == LP_GT) {
            ++next;
        }
        lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, next, line_end), line_end, rep + 1,
            is_user_line, is_reply_line);
        return;
    }
    if (c == LP_DASH) {
        // -++> or [A-Za-z0-9_.@\[\]-]++[:>]
        size_t k = pos;
        while (k < line_end && b[k] == LP_DASH) {
            ++k;
        }
        if (k < line_end && b[k] == LP_GT) {
            lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, k + 1, line_end), line_end, rep + 1,
                is_user_line, is_reply_line);
            return;
        }
        while (k < line_end && lp_is_wire_label_char(b[k])) {
            ++k;
        }
        if (k < line_end && (b[k] == LP_COLON || b[k] == LP_GT)) {
            lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, k + 1, line_end), line_end, rep + 1,
                is_user_line, is_reply_line);
        }
        return;
    }
    if (c == LP_EQ) {
        // =++>
        size_t k = pos;
        while (k < line_end && b[k] == LP_EQ) {
            ++k;
        }
        if (k < line_end && b[k] == LP_GT) {
            lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, k + 1, line_end), line_end, rep + 1,
                is_user_line, is_reply_line);
        }
        return;
    }
    if (c == LP_LT) {
        // <<
        if (pos + 1 < line_end && b[pos + 1] == LP_LT) {
            lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, pos + 2, line_end), line_end, rep + 1,
                is_user_line, is_reply_line);
        }
        return;
    }

    // (?:[A-Za-z]++)?+<<
    if (lp_is_alpha(c)) {
        size_t k = pos;
        while (k < line_end && lp_is_alpha(b[k])) {
            ++k;
        }
        if (k + 1 < line_end && b[k] == LP_LT && b[k + 1] == LP_LT) {
            lp_match_line_user_or_reply_rec(b, lp_skip_hws(b, k + 2, line_end), line_end, rep + 1,
                is_user_line, is_reply_line);
            return;
        }
    }

    // [A-Za-z0-9_.@\[\]-]++[:>]
    size_t label_next = LP_NPOS;
    if (lp_is_wire_label_char(c)) {
        size_t k = pos;
        while (k < line_end && lp_is_wire_label_char(b[k])) {
            ++k;
        }
        if (k < line_end && (b[k] == LP_COLON || b[k] == LP_GT)) {
            label_next = lp_skip_hws(b, k + 1, line_end);
        }
    }

    // \[[A-Za-z0-9]{1,5}\]
    size_t bracket_next = LP_NPOS;
    if (c == LP_LBRK) {
        size_t k = pos + 1;
        while (k < line_end && k - pos <= 5 && lp_is_alnum(b[k])) {
            ++k;
        }
        if (k > pos + 1 && k < line_end && b[k] == LP_RBRK) {
            bracket_next = lp_skip_hws(b, k + 1, line_end);
        }
    }

    if (label_next != LP_NPOS) {
        lp_match_line_user_or_reply_rec(b, label_next, line_end, rep + 1, is_user_line, is_reply_line);
    }
    if (bracket_next != LP_NPOS && bracket_next != label_next && !(is_user_line && is_reply_line)) {
        lp_match_line_user_or_reply_rec(b, bracket_next, line_end, rep + 1, is_user_line, is_reply_line);
    }
}

inline int lp_quote_index(uint8_t c) {
    if (c == LP_DQUOT) {
        return 0;
    }
    if (c == LP_SQUOT) {
        return 1;
    }
    return 2; // LP_BQUOT
}

inline int lp_bracket_index(uint8_t c) {
    if (c == LP_LPAR) {
        return 0;
    }
    if (c == LP_LBRK) {
        return 1;
    }
    return 2; // LP_LBRC
}

} // anonymous namespace

QoreValue qore_log_mask_pass_commands(const QoreStringNode* msg, ExceptionSink* xsink) {
    const QoreEncoding* orig_enc = msg->getEncoding();
    const char* enc_code = orig_enc->getCode();
    bool is_ascii_superset = (orig_enc == QCS_UTF8 || orig_enc == QCS_USASCII
        || (enc_code && strncasecmp(enc_code, "ISO-8859-", 9) == 0));
    bool convert = !is_ascii_superset;

    TempEncodingHelper work(msg, convert ? QCS_UTF8 : orig_enc, xsink);
    if (*xsink) {
        return QoreValue();
    }

    const uint8_t* b = reinterpret_cast<const uint8_t*>(work->c_str());
    size_t n = work->size();
    if (n == 0) {
        return msg->stringRefSelf();
    }

    SimpleRefHolder<QoreStringNode> out;
    size_t copy_from = 0;
    bool changed = false;
    bool after_user = false;

    std::vector<uint8_t> bracket_stack;
    std::vector<size_t> match_stk;

    size_t line_start = 0;
    while (line_start < n) {
        // find end of current line once forward
        size_t line_end = line_start;
        while (line_end < n && b[line_end] != LP_LF && b[line_end] != LP_CR) {
            ++line_end;
        }
        size_t next_line = line_end;
        if (next_line < n) {
            if (b[next_line] == LP_CR && next_line + 1 < n && b[next_line + 1] == LP_LF) {
                next_line += 2;
            } else {
                ++next_line;
            }
        }

        // for multi-line messages, skip the byte-by-byte scanner on lines without pass/password + horizontal space;
        // only update cross-line USER state (USER line, empty line, or 3-digit reply)
        if ((line_start > 0 || line_end < n) && !lp_line_has_pass_hws(b, line_start, line_end)) {
            size_t p = lp_skip_hws(b, line_start, line_end);
            if (p == line_end) {
                // empty/whitespace line preserves after_user
            } else {
                bool is_user_line = false;
                bool is_reply_line = false;
                lp_match_line_user_or_reply_rec(b, p, line_end, 0, is_user_line, is_reply_line);
                if (is_user_line) {
                    after_user = true;
                } else if (!is_reply_line) {
                    after_user = false;
                }
            }
            line_start = next_line;
            continue;
        }

        uint8_t open_quote = 0;
        bracket_stack.clear();
        bool has_escaped_eol = false;
        bool at_seg_start = true;
        bool saw_wire_prefix = false;
        bool seg_is_user = false;
        bool seg_is_3digit = false;
        bool line_nonempty = false;
        size_t next_quote_pos[3] = {0, 0, 0};
        bool next_quote_valid[3] = {false, false, false};
        std::unordered_map<size_t, size_t> bracket_matches[3];
        bool bracket_built[3] = {false, false, false};

        size_t i = line_start;
        while (i < line_end) {
            uint8_t c = b[i];
            if (c == LP_SPACE || c == LP_TAB) {
                ++i;
                while (i < line_end && (b[i] == LP_SPACE || b[i] == LP_TAB)) {
                    ++i;
                }
                continue;
            }
            if (c == LP_BSL) {
                if (i + 1 < line_end) {
                    uint8_t nxt = b[i + 1];
                    // written \r or \n as a logical line end, excluding Windows drive paths like "D:\reports"
                    bool is_drive_path = (i >= line_start + 2 && b[i - 1] == LP_COLON && lp_is_alpha(b[i - 2])
                        && !(nxt == 'r' && i + 3 < line_end && b[i + 2] == LP_BSL && b[i + 3] == 'n'));
                    if ((nxt == 'r' || nxt == 'n') && !is_drive_path) {
                        has_escaped_eol = true;
                        if (seg_is_user) {
                            after_user = true;
                        } else if (line_nonempty && !seg_is_3digit) {
                            after_user = false;
                        }
                        at_seg_start = true;
                        saw_wire_prefix = false;
                        seg_is_user = false;
                        seg_is_3digit = false;
                        line_nonempty = false;
                        i += 2;
                        continue;
                    }
                    if (i + 4 < line_end && b[i + 1] == 'P' && b[i + 2] == 'A'
                            && b[i + 3] == 'S' && b[i + 4] == 'S') {
                        // single backslash immediately before uppercase PASS (e.g. "log\PASS x"): advance by 1
                        line_nonempty = true;
                        at_seg_start = false;
                        saw_wire_prefix = false;
                        ++i;
                        continue;
                    }
                    line_nonempty = true;
                    at_seg_start = false;
                    saw_wire_prefix = false;
                    i += 2;
                    continue;
                }
                line_nonempty = true;
                at_seg_start = false;
                saw_wire_prefix = false;
                ++i;
                continue;
            }
            if (c == LP_DQUOT || c == LP_SQUOT || c == LP_BQUOT) {
                line_nonempty = true;
                if (open_quote != 0) {
                    if (c == open_quote) {
                        open_quote = 0;
                    }
                } else {
                    // apostrophe inside a word ("can't", "user's") does not open a quote
                    if (c != LP_SQUOT || i == line_start || !lp_is_alnum(b[i - 1])) {
                        open_quote = c;
                    }
                }
                at_seg_start = false;
                saw_wire_prefix = false;
                ++i;
                continue;
            }
            if (c == LP_LBRK && open_quote == 0 && at_seg_start) {
                // check for short wire-protocol bracket tags like [ftp], [sftp], [pop3], [imap]
                size_t k = i + 1;
                while (k < line_end && k - i <= 5 && lp_is_alnum(b[k])) {
                    ++k;
                }
                if (k < line_end && b[k] == LP_RBRK && k > i + 1
                        && lp_is_wire_bracket_tag(b + i + 1, k - i - 1)) {
                    line_nonempty = true;
                    saw_wire_prefix = true;
                    at_seg_start = false;
                    i = k + 1;
                    continue;
                }
            }
            if (c == LP_LPAR || c == LP_LBRK || c == LP_LBRC) {
                line_nonempty = true;
                at_seg_start = false;
                saw_wire_prefix = false;
                if (open_quote == 0) {
                    bracket_stack.push_back(c == LP_LPAR ? LP_RPAR : (c == LP_LBRK ? LP_RBRK : LP_RBRC));
                }
                ++i;
                continue;
            }
            if (c == LP_RPAR || c == LP_RBRK || c == LP_RBRC) {
                line_nonempty = true;
                at_seg_start = false;
                saw_wire_prefix = false;
                if (open_quote == 0 && !bracket_stack.empty() && bracket_stack.back() == c) {
                    bracket_stack.pop_back();
                }
                if (c == LP_RBRK && open_quote == 0 && bracket_stack.empty() && i + 1 < line_end
                        && b[i + 1] == LP_COLON
                        && (i + 2 == line_end || b[i + 2] == LP_SPACE || b[i + 2] == LP_TAB)) {
                    // syslog-style prefix such as "ftp[123]: pass ..."
                    saw_wire_prefix = true;
                    i += 2;
                    continue;
                }
                ++i;
                continue;
            }
            if (c == LP_GT) {
                // wire prefix ">" / ">>"
                bool after_ws_or_start = at_seg_start || i == line_start
                    || b[i - 1] == LP_SPACE || b[i - 1] == LP_TAB;
                while (i < line_end && b[i] == LP_GT) {
                    ++i;
                }
                line_nonempty = true;
                if (after_ws_or_start && (i == line_end || b[i] == LP_SPACE || b[i] == LP_TAB)) {
                    saw_wire_prefix = true;
                    at_seg_start = false;
                } else {
                    at_seg_start = false;
                    saw_wire_prefix = false;
                }
                continue;
            }
            if (c == LP_EQ) {
                bool after_ws_or_start = at_seg_start || i == line_start
                    || b[i - 1] == LP_SPACE || b[i - 1] == LP_TAB;
                size_t j = i;
                while (j < line_end && b[j] == LP_EQ) {
                    ++j;
                }
                line_nonempty = true;
                if (after_ws_or_start && j < line_end && b[j] == LP_GT) {
                    i = j + 1;
                    saw_wire_prefix = true;
                    at_seg_start = false;
                } else {
                    i = j;
                    at_seg_start = false;
                    saw_wire_prefix = false;
                }
                continue;
            }
            if (c == LP_LT && i + 1 < line_end && b[i + 1] == LP_LT) {
                bool after_ws_or_start = at_seg_start || i == line_start
                    || b[i - 1] == LP_SPACE || b[i - 1] == LP_TAB;
                i += 2;
                line_nonempty = true;
                if (after_ws_or_start && (i == line_end || b[i] == LP_SPACE || b[i] == LP_TAB)) {
                    saw_wire_prefix = true;
                    at_seg_start = false;
                } else {
                    at_seg_start = false;
                    saw_wire_prefix = false;
                }
                continue;
            }
            bool leading_slash = (c == LP_SLASH
                && (at_seg_start || i == line_start || b[i - 1] == LP_SPACE || b[i - 1] == LP_TAB)
                && i + 1 < line_end && lp_is_tok_char(b[i + 1]));
            if (!lp_is_tok_char(c) && !leading_slash) {
                line_nonempty = true;
                at_seg_start = false;
                saw_wire_prefix = false;
                ++i;
                continue;
            }

            // forward-only token scan: read [A-Za-z0-9_.-]+ (with optional leading '/') once, recording structure
            size_t tok_start = i;
            bool leading_dash = (c == LP_DASH);
            size_t j = leading_slash ? i + 1 : i;
            if (leading_dash) {
                while (j < line_end && b[j] == LP_DASH) {
                    ++j;
                }
                if (j < line_end && b[j] == LP_GT) {
                    // wire arrow "->" / "-->"
                    bool after_ws_or_start = at_seg_start || tok_start == line_start
                        || b[tok_start - 1] == LP_SPACE || b[tok_start - 1] == LP_TAB;
                    i = j + 1;
                    line_nonempty = true;
                    if (after_ws_or_start) {
                        saw_wire_prefix = true;
                        at_seg_start = false;
                    } else {
                        at_seg_start = false;
                        saw_wire_prefix = false;
                    }
                    continue;
                }
            }
            size_t body_start = j;
            bool has_dot_or_dash = false;
            size_t first_sep = LP_NPOS;
            size_t last_sep = LP_NPOS;
            bool all_digits = !leading_dash;
            while (j < line_end && lp_is_tok_char(b[j])) {
                uint8_t bj = b[j];
                if (bj == LP_DOT || bj == LP_DASH) {
                    has_dot_or_dash = true;
                    if (first_sep == LP_NPOS) {
                        first_sep = j;
                    }
                    last_sep = j;
                    all_digits = false;
                } else if (bj == LP_UNDER) {
                    if (first_sep == LP_NPOS) {
                        first_sep = j;
                    }
                    last_sep = j;
                    all_digits = false;
                } else if (all_digits && !lp_is_digit(bj)) {
                    all_digits = false;
                }
                ++j;
            }
            size_t tok_end = j;
            size_t tok_len = tok_end - tok_start;

            // check trailing wire/prompt marker ":", ">", or "<<" immediately after token
            if (tok_end < line_end) {
                uint8_t after_tok = b[tok_end];
                if (after_tok == LP_COLON) {
                    if (tok_end + 1 == line_end || b[tok_end + 1] == LP_SPACE || b[tok_end + 1] == LP_TAB) {
                        bool is_wire_lbl = (tok_len == 1 && (b[tok_start] == 'C' || b[tok_start] == 'c'))
                            || lp_is_wire_bracket_tag(b + tok_start, tok_len);
                        bool after_ws_or_start = at_seg_start || tok_start == line_start
                            || b[tok_start - 1] == LP_SPACE || b[tok_start - 1] == LP_TAB;
                        line_nonempty = true;
                        if (at_seg_start || (is_wire_lbl && after_ws_or_start)) {
                            saw_wire_prefix = true;
                            at_seg_start = false;
                        } else {
                            at_seg_start = false;
                            saw_wire_prefix = false;
                        }
                        i = tok_end + 1;
                        continue;
                    } else if (at_seg_start && lp_is_tok_char(b[tok_end + 1])) {
                        // chained prefix segment such as "127.0.0.1:21:"
                        line_nonempty = true;
                        i = tok_end + 1;
                        continue;
                    }
                }
                if (after_tok == LP_GT && (tok_end + 1 == line_end
                        || b[tok_end + 1] == LP_SPACE || b[tok_end + 1] == LP_TAB
                        || lp_is_alpha(b[tok_end + 1]))) {
                    // prompt such as "ftp> pass ..." or "ftp>pass ..."
                    bool after_ws_or_start = at_seg_start || tok_start == line_start
                        || b[tok_start - 1] == LP_SPACE || b[tok_start - 1] == LP_TAB;
                    line_nonempty = true;
                    if (after_ws_or_start) {
                        saw_wire_prefix = true;
                        at_seg_start = false;
                    } else {
                        at_seg_start = false;
                        saw_wire_prefix = false;
                    }
                    i = tok_end + 1;
                    continue;
                }
                if (after_tok == LP_LT && tok_end + 1 < line_end && b[tok_end + 1] == LP_LT
                        && (tok_end + 2 == line_end
                            || b[tok_end + 2] == LP_SPACE || b[tok_end + 2] == LP_TAB)) {
                    // wire marker such as "S<<", "C<<"
                    bool after_ws_or_start = at_seg_start || tok_start == line_start
                        || b[tok_start - 1] == LP_SPACE || b[tok_start - 1] == LP_TAB;
                    line_nonempty = true;
                    if (after_ws_or_start) {
                        saw_wire_prefix = true;
                        at_seg_start = false;
                    } else {
                        at_seg_start = false;
                        saw_wire_prefix = false;
                    }
                    i = tok_end + 2;
                    continue;
                }
            }

            // check for 3-digit FTP/POP3 reply code at segment start (or after wire prefix)
            if ((at_seg_start || saw_wire_prefix) && all_digits && tok_len == 3
                    && (tok_end == line_end || b[tok_end] == LP_SPACE || b[tok_end] == LP_TAB)) {
                seg_is_3digit = true;
            } else if ((at_seg_start || saw_wire_prefix) && first_sep == tok_start + 3
                    && b[first_sep] == LP_DASH && lp_is_digit(b[tok_start])
                    && lp_is_digit(b[tok_start + 1]) && lp_is_digit(b[tok_start + 2])) {
                // continuation reply "331-need password"
                seg_is_3digit = true;
            }

            // scan horizontal whitespace immediately after the token (forward only)
            size_t val_start = tok_end;
            while (val_start < line_end && (b[val_start] == LP_SPACE || b[val_start] == LP_TAB)) {
                ++val_start;
            }
            bool has_hws = (val_start > tok_end);

            // check for USER <arg> at segment start (or after wire prefix)
            if (has_hws && val_start < line_end && (at_seg_start || saw_wire_prefix) && tok_len == 4
                    && (b[tok_start] | 0x20) == 'u' && (b[tok_start + 1] | 0x20) == 's'
                    && (b[tok_start + 2] | 0x20) == 'e' && (b[tok_start + 3] | 0x20) == 'r') {
                seg_is_user = true;
            }

            // determine whether token is a Rule 1, 2, or 3 command
            bool is_cmd = false;
            bool used_after_user = false;
            if (has_hws && val_start < line_end && tok_len >= 4) {
                size_t b4 = tok_end - 4;
                bool ends_pass_ci = ((b[b4] | 0x20) == 'p' && (b[b4 + 1] | 0x20) == 'a'
                    && (b[b4 + 2] | 0x20) == 's' && (b[b4 + 3] | 0x20) == 's');
                bool ends_password_ci = false;
                if (!ends_pass_ci && tok_len >= 8) {
                    size_t b8 = tok_end - 8;
                    ends_password_ci = ((b[b8] | 0x20) == 'p' && (b[b8 + 1] | 0x20) == 'a'
                        && (b[b8 + 2] | 0x20) == 's' && (b[b8 + 3] | 0x20) == 's'
                        && (b[b8 + 4] | 0x20) == 'w' && (b[b8 + 5] | 0x20) == 'o'
                        && (b[b8 + 6] | 0x20) == 'r' && (b[b8 + 7] | 0x20) == 'd');
                }
                bool exact_upper_pass = ends_pass_ci && b[b4] == 'P' && b[b4 + 1] == 'A'
                    && b[b4 + 2] == 'S' && b[b4 + 3] == 'S';
                if (exact_upper_pass && (tok_len == 4 || b[b4 - 1] == LP_DOT || b[b4 - 1] == LP_DASH)) {
                    // Rule 1: exact uppercase PASS anywhere not preceded by [A-Za-z0-9_] (including after '.' or '-')
                    is_cmd = true;
                } else if (tok_len == 4 && ends_pass_ci) {
                    if (saw_wire_prefix) {
                        // Rule 2a: case-insensitive pass after wire/prompt prefix
                        is_cmd = true;
                    } else if (at_seg_start && after_user) {
                        // Rule 2b: case-insensitive pass after USER line (over empty / 3-digit lines)
                        is_cmd = true;
                        used_after_user = true;
                    }
                } else if (ends_pass_ci || ends_password_ci) {
                    // Rule 3: CLI options (--password, -pass, --db-password, /password, /pass) and setting names
                    size_t seg_start = (last_sep != LP_NPOS) ? (last_sep + 1) : body_start;
                    if (!lp_is_excluded_segment(b + seg_start, tok_end - seg_start)) {
                        if (leading_dash || leading_slash) {
                            if (tok_end - body_start <= 72) {
                                is_cmd = true;
                            }
                        } else if (!has_dot_or_dash) {
                            if (tok_len > 4 && tok_len != 8 && tok_len <= 72) {
                                is_cmd = true;
                            } else if (tok_len == 8 && !ends_password_ci) {
                                is_cmd = true;
                            }
                        } else if (ends_password_ci && tok_len > 8 && tok_len <= 72) {
                            if (!lp_is_excluded_dot_dash_first(b + tok_start, first_sep - tok_start)) {
                                is_cmd = true;
                            }
                        }
                    }
                }
            }

            if (!is_cmd) {
                line_nonempty = true;
                at_seg_start = false;
                saw_wire_prefix = false;
                i = tok_end;
                continue;
            }

            // Command matched: compute val_end in O(1) amortized using carried state
            uint8_t enclosing_closer = open_quote != 0 ? open_quote
                : (!bracket_stack.empty() ? bracket_stack.back() : 0);
            uint8_t next_outer = open_quote != 0
                ? (!bracket_stack.empty() ? bracket_stack.back() : 0)
                : (bracket_stack.size() >= 2 ? bracket_stack[bracket_stack.size() - 2] : 0);
            bool allow_esc_eol = (open_quote != 0 || has_escaped_eol);
            uint8_t ch0 = b[val_start];
            size_t val_end = val_start;
            bool skip_val = (ch0 == LP_EQ || ch0 == LP_COLON || ch0 == LP_GT)
                || (allow_esc_eol && ch0 == LP_BSL && val_start + 1 < line_end
                    && (b[val_start + 1] == 'r' || b[val_start + 1] == 'n'))
                || (enclosing_closer != 0 && ch0 == enclosing_closer
                    && lp_is_boundary_byte(b, val_start + 1, line_end, next_outer, allow_esc_eol));

            if (!skip_val) {
                bool found = false;
                // Case A: value begins with an opening quote (", ', `) — monotonic forward pointer per quote type
                if (ch0 == LP_DQUOT || ch0 == LP_SQUOT || ch0 == LP_BQUOT) {
                    int qi = lp_quote_index(ch0);
                    size_t qpos = next_quote_valid[qi] ? next_quote_pos[qi] : 0;
                    if (!next_quote_valid[qi] || qpos <= val_start) {
                        qpos = line_end;
                        for (size_t k = val_start + 1; k < line_end; ++k) {
                            uint8_t bk = b[k];
                            if (bk == LP_BSL && k + 1 < line_end) {
                                ++k;
                                continue;
                            }
                            if (bk == ch0) {
                                if ((ch0 == LP_DQUOT || ch0 == LP_SQUOT) && k + 1 < line_end && b[k + 1] == ch0) {
                                    ++k;
                                    continue;
                                }
                                qpos = k;
                                break;
                            }
                        }
                        next_quote_pos[qi] = qpos;
                        next_quote_valid[qi] = true;
                    }
                    if (qpos < line_end
                            && lp_is_boundary_byte(b, qpos + 1, line_end, enclosing_closer, allow_esc_eol)) {
                        val_end = qpos + 1;
                        found = true;
                    }
                } else if (ch0 == LP_LPAR || ch0 == LP_LBRK || ch0 == LP_LBRC) {
                    // Case B: value begins with an opening bracket ((, [, {) — on-demand O(line_len) match table
                    int bi = lp_bracket_index(ch0);
                    if (!bracket_built[bi]) {
                        uint8_t close_ch = ch0 == LP_LPAR ? LP_RPAR : (ch0 == LP_LBRK ? LP_RBRK : LP_RBRC);
                        match_stk.clear();
                        for (size_t k = val_start; k < line_end; ++k) {
                            uint8_t ck = b[k];
                            if (ck == ch0) {
                                match_stk.push_back(k);
                            } else if (ck == close_ch && !match_stk.empty()) {
                                size_t op = match_stk.back();
                                match_stk.pop_back();
                                bracket_matches[bi][op] = k;
                            }
                        }
                        bracket_built[bi] = true;
                    }
                    auto it = bracket_matches[bi].find(val_start);
                    if (it != bracket_matches[bi].end()
                            && lp_is_boundary_byte(b, it->second + 1, line_end, enclosing_closer, allow_esc_eol)) {
                        val_end = it->second + 1;
                        found = true;
                    }
                }

                // Case C: regular value (or unclosed / non-boundary value-initial quote or bracket)
                if (!found) {
                    size_t local_depth = 0;
                    uint8_t enclosing_opener = enclosing_closer == LP_RPAR ? LP_LPAR
                        : (enclosing_closer == LP_RBRK ? LP_LBRK
                            : (enclosing_closer == LP_RBRC ? LP_LBRC : 0));
                    size_t k = val_start;
                    while (k < line_end) {
                        uint8_t ck = b[k];
                        if (open_quote != 0) {
                            if (ck == LP_BSL && k + 1 < line_end) {
                                uint8_t nxt = b[k + 1];
                                if (nxt == 'r' || nxt == 'n') {
                                    break;
                                }
                                k += 2;
                                continue;
                            }
                            if (ck == open_quote && lp_is_boundary_byte(b, k + 1, line_end,
                                    !bracket_stack.empty() ? bracket_stack.back() : 0, allow_esc_eol)) {
                                break;
                            }
                        } else {
                            if (has_escaped_eol && ck == LP_BSL && k + 1 < line_end
                                    && (b[k + 1] == 'r' || b[k + 1] == 'n')) {
                                break;
                            }
                            if (enclosing_opener != 0) {
                                if (ck == enclosing_opener) {
                                    ++local_depth;
                                } else if (ck == enclosing_closer) {
                                    if (local_depth > 0) {
                                        --local_depth;
                                    } else if (lp_is_boundary_byte(b, k + 1, line_end,
                                            bracket_stack.size() >= 2 ? bracket_stack[bracket_stack.size() - 2] : 0,
                                            allow_esc_eol)) {
                                        break;
                                    }
                                }
                            }
                        }
                        ++k;
                    }
                    val_end = k;
                }
            }

            line_nonempty = true;
            at_seg_start = false;
            saw_wire_prefix = false;
            if (val_end > val_start) {
                if (!lp_is_already_masked(b, val_start, val_end)) {
                    if (!out) {
                        out = new QoreStringNode(convert ? QCS_UTF8 : orig_enc);
                        out->reserve(n);
                    }
                    if (val_start > copy_from) {
                        out->concat(reinterpret_cast<const char*>(b + copy_from), val_start - copy_from);
                    }
                    out->concat(LP_MASKED_REPL, LP_MASKED_REPL_LEN);
                    copy_from = val_end;
                    changed = true;
                }
                if (used_after_user) {
                    after_user = false;
                }
                i = val_end;
            } else {
                i = val_start;
            }
        }

        // update cross-line USER state at end of real line
        if (seg_is_user) {
            after_user = true;
        } else if (line_nonempty && !seg_is_3digit) {
            after_user = false;
        }
        line_start = next_line;
    }

    if (!changed) {
        return msg->stringRefSelf();
    }
    if (copy_from < n) {
        out->concat(reinterpret_cast<const char*>(b + copy_from), n - copy_from);
    }
    if (convert) {
        QoreStringNode* res = out->convertEncoding(orig_enc, xsink);
        if (*xsink) {
            return QoreValue();
        }
        return res;
    }
    return out.release();
}
