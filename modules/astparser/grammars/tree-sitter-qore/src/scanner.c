/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * Brace-delimited regex and keyword tokens follow lib/scanner.lpp.
 */
#include "tree_sitter/parser.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum TokenType {
    BRACE_REGEX_MATCH,
    BRACE_REGEX_SUBST,
    BRACE_REGEX_TRANS,
    BRACE_REGEX_EXTRACT,
    KEYWORD_IDENTIFIER,
    CLASS_KEYWORD,
    MODULE_KEYWORD,
    SOFT_IDENTIFIER,
    FIND_MODIFIER,
    DEPRECATED_MESSAGE,
    // matched by the generated lexer
    NEWLINE,
    DIRECTIVE_ARGUMENT,
    DEFINE_VALUE,
    SAME_LINE,
    BINARY_LITERAL,
    GENERIC_OPEN,
    TOKEN_COUNT,
};

typedef enum {
    // KW_IDENTIFIER_OPENPAREN when "(" follows immediately
    KEYWORD_CALL,
    // KW_IDENTIFIER_OPENPAREN when {WS}* and "(" follow
    KEYWORD_SPACED_CALL,
    // a streaming operator: KW_IDENTIFIER_OPENPAREN when "(" follows immediately; IDENTIFIER when
    // SOFT_IDENTIFIER_FOLLOW follows
    KEYWORD_STREAMING,
    // a class declaration when {WS}+ and {WORD} or (::{WORD})+ follow; otherwise IDENTIFIER
    KEYWORD_CLASS,
    // a module declaration when {WS}+ and {WORD} follow; otherwise IDENTIFIER
    KEYWORD_MODULE,
} KeywordKind;

typedef struct {
    const char* name;
    KeywordKind kind;
} Keyword;

// The keywords that lib/scanner.lpp reads depending on the following characters, sorted by name
static const Keyword keywords[] = {
    {"all", KEYWORD_STREAMING},
    {"any", KEYWORD_STREAMING},
    {"background", KEYWORD_CALL},
    {"case", KEYWORD_CALL},
    {"chomp", KEYWORD_CALL},
    {"class", KEYWORD_CLASS},
    {"count", KEYWORD_STREAMING},
    {"default", KEYWORD_SPACED_CALL},
    {"delete", KEYWORD_CALL},
    {"deprecated", KEYWORD_SPACED_CALL},
    {"drop", KEYWORD_STREAMING},
    {"exists", KEYWORD_CALL},
    {"final", KEYWORD_CALL},
    {"find", KEYWORD_CALL},
    {"first", KEYWORD_STREAMING},
    {"foldl", KEYWORD_CALL},
    {"foldr", KEYWORD_CALL},
    {"inherits", KEYWORD_CALL},
    {"iterate", KEYWORD_STREAMING},
    {"map", KEYWORD_CALL},
    {"module", KEYWORD_MODULE},
    {"new", KEYWORD_CALL},
    {"pop", KEYWORD_CALL},
    {"private", KEYWORD_CALL},
    {"public", KEYWORD_SPACED_CALL},
    {"push", KEYWORD_CALL},
    {"returns", KEYWORD_SPACED_CALL},
    {"select", KEYWORD_CALL},
    {"shift", KEYWORD_CALL},
    {"splice", KEYWORD_CALL},
    {"static", KEYWORD_SPACED_CALL},
    {"take", KEYWORD_STREAMING},
    {"takeuntil", KEYWORD_STREAMING},
    {"takewhile", KEYWORD_STREAMING},
    {"trim", KEYWORD_CALL},
    {"unshift", KEYWORD_CALL},
};

enum {
    KEYWORD_COUNT = sizeof(keywords) / sizeof(keywords[0]),
    // strlen("background") and strlen("deprecated")
    KEYWORD_MAX = 10,
};

static bool whitespace(int32_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// The grammar's /\s/ extras, as compiled into the generated lexer
static bool extra_space(int32_t c) {
    return c == ' ' || ('\t' <= c && c <= '\r');
}

/* Skips extras before a word. Returns false before a line break that the generated lexer must read as a
 * newline token instead.
 */
static bool skip_extras(TSLexer* lexer, bool newline) {
    while (extra_space(lexer->lookahead)) {
        if (newline && lexer->lookahead == '\n') {
            return false;
        }
        bool cr = lexer->lookahead == '\r';
        lexer->advance(lexer, true);
        if (newline && cr && lexer->lookahead == '\n') {
            return false;
        }
    }
    return true;
}

// {WS} in lib/scanner.lpp
static bool keyword_space(int32_t c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static bool word_start(int32_t c) {
    return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') || c == '_';
}

static bool word_char(int32_t c) {
    return word_start(c) || ('0' <= c && c <= '9');
}

static const Keyword* find_keyword(const char* word) {
    size_t low = 0;
    size_t high = KEYWORD_COUNT;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        int cmp = strcmp(word, keywords[mid].name);
        if (!cmp) {
            return &keywords[mid];
        }
        if (cmp < 0) {
            high = mid;
        } else {
            low = mid + 1;
        }
    }
    return NULL;
}

/* Returns true if SOFT_IDENTIFIER_FOLLOW in lib/scanner.lpp matches: the characters after a streaming operator
 * keyword that make the keyword a name, as in "count - 1", "count;" or "first in l"
 */
static bool soft_identifier_follows(TSLexer* lexer) {
    if (lexer->lookahead == '+' || lexer->lookahead == '-') {
        return true;
    }
    bool space = false;
    while (whitespace(lexer->lookahead)) {
        space = true;
        lexer->advance(lexer, false);
    }
    int32_t c = lexer->lookahead;
    switch (c) {
        case '=': case ';': case ',': case ')': case ']': case '}': case '{': case '*': case '/': case '%':
        case '&': case '|': case '^': case '<': case '>': case '?': case ':': case '.': case '[': case '~':
            return true;
        // ++, --, +=, -=, or the operator followed by whitespace
        case '+':
        case '-':
            lexer->advance(lexer, false);
            return lexer->lookahead == c || lexer->lookahead == '=' || whitespace(lexer->lookahead);
        case '!':
            lexer->advance(lexer, false);
            return lexer->lookahead == '=';
        // "in" or "instanceof" as a complete word
        case 'i': {
            if (!space) {
                return false;
            }
            static const char instanceof[] = "instanceof";
            size_t len = 0;
            while (instanceof[len] && lexer->lookahead == instanceof[len]) {
                lexer->advance(lexer, false);
                ++len;
            }
            return (len == 2 || !instanceof[len]) && !word_char(lexer->lookahead) && !lexer->eof(lexer);
        }
    }
    return false;
}

static void skip_keyword_space(TSLexer* lexer) {
    while (keyword_space(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }
}

// Returns true if {WS}+ and a declaration name follow
static bool declaration_follows(TSLexer* lexer, bool scoped) {
    if (!keyword_space(lexer->lookahead)) {
        return false;
    }
    skip_keyword_space(lexer);
    if (scoped && lexer->lookahead == ':') {
        lexer->advance(lexer, false);
        if (lexer->lookahead != ':') {
            return false;
        }
        lexer->advance(lexer, false);
    }
    return word_start(lexer->lookahead);
}

/* Skips white space and comments between the tokens of "deprecated" with a message, as DEPR_SKIP in lib/scanner.lpp
 * does. Returns false at a '/' that does not start a block comment or in a block comment that does not end.
 */
static bool skip_deprecated_space(TSLexer* lexer) {
    for (;;) {
        if (whitespace(lexer->lookahead)) {
            lexer->advance(lexer, false);
        } else if (lexer->lookahead == '#') {
            while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
                lexer->advance(lexer, false);
            }
            if (lexer->eof(lexer)) {
                return false;
            }
            lexer->advance(lexer, false);
        } else if (lexer->lookahead == '/') {
            lexer->advance(lexer, false);
            if (lexer->lookahead != '*') {
                return false;
            }
            lexer->advance(lexer, false);
            bool star = false;
            for (;;) {
                if (lexer->eof(lexer)) {
                    return false;
                }
                int32_t c = lexer->lookahead;
                lexer->advance(lexer, false);
                if (star && c == '/') {
                    break;
                }
                star = c == '*';
            }
        } else {
            return true;
        }
    }
}

// Matches a string literal as DEPR_STR in lib/scanner.lpp does
static bool deprecated_string(TSLexer* lexer) {
    int32_t quote = lexer->lookahead;
    if (quote != '"' && quote != '\'') {
        return false;
    }
    lexer->advance(lexer, false);
    for (;;) {
        if (lexer->eof(lexer)) {
            return false;
        }
        int32_t c = lexer->lookahead;
        lexer->advance(lexer, false);
        if (c == quote) {
            return true;
        }
        if (c == '\\' && quote == '"') {
            if (lexer->eof(lexer)) {
                return false;
            }
            lexer->advance(lexer, false);
        }
    }
}

/* Returns true if the characters after "deprecated" and '(' are those of a deprecated modifier with a message, as the
 * rule of lib/scanner.lpp that returns TOK_DEPRECATED_MSG matches them: string literals, ')' and, optionally after '*',
 * "::" and a word or a word that is not "instanceof", "in" or "where" (qore#96); otherwise "deprecated(" is a call
 */
static bool deprecated_message_follows(TSLexer* lexer) {
    if (!skip_deprecated_space(lexer) || !deprecated_string(lexer)) {
        return false;
    }
    for (;;) {
        if (!skip_deprecated_space(lexer)) {
            return false;
        }
        if (lexer->lookahead == ')') {
            break;
        }
        if (!deprecated_string(lexer)) {
            return false;
        }
    }
    lexer->advance(lexer, false);
    if (!skip_deprecated_space(lexer)) {
        return false;
    }
    // '*' and a word or "::" and a word: an or-nothing type; '*' before anything else is a multiplication after a
    // call
    if (lexer->lookahead == '*') {
        lexer->advance(lexer, false);
        if (!skip_deprecated_space(lexer)) {
            return false;
        }
    }
    // "::" and a word: the name of a type in the root namespace
    if (lexer->lookahead == ':') {
        lexer->advance(lexer, false);
        if (lexer->lookahead != ':') {
            return false;
        }
        lexer->advance(lexer, false);
        return word_start(lexer->lookahead);
    }
    if (!word_start(lexer->lookahead)) {
        return false;
    }
    char word[11];
    size_t len = 0;
    do {
        if (len < sizeof(word) - 1) {
            word[len] = (char)lexer->lookahead;
        }
        ++len;
        lexer->advance(lexer, false);
    } while (word_char(lexer->lookahead));
    if (len >= sizeof(word)) {
        return true;
    }
    word[len] = '\0';
    return strcmp(word, "in") && strcmp(word, "instanceof") && strcmp(word, "where");
}

static bool hex_digit(int32_t c) {
    return ('0' <= c && c <= '9') || ('a' <= c && c <= 'f') || ('A' <= c && c <= 'F');
}

/* Matches a binary literal <hex-pairs> (lib/scanner.lpp: BINARY = <({HEX_DIGIT}{HEX_DIGIT})+>,
 * requiring an even, non-zero number of hex digits) ONLY when not immediately followed by '{'
 * (where <Name>{ is a typed hashdecl literal, e.g. <D2>{}).
 */
static bool binary_literal(TSLexer* lexer) {
    if (lexer->lookahead != '<') {
        return false;
    }
    lexer->advance(lexer, false);
    size_t digits = 0;
    while (hex_digit(lexer->lookahead)) {
        lexer->advance(lexer, false);
        ++digits;
    }
    if (digits == 0 || (digits & 1) != 0 || lexer->lookahead != '>') {
        return false;
    }
    lexer->advance(lexer, false);
    lexer->mark_end(lexer);
    // If followed by '{' (with optional whitespace), this is a typed hashdecl literal <D2>{...}, not binary
    while (keyword_space(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }
    if (digits > 0 && lexer->lookahead == '{') {
        return false;
    }
    lexer->result_symbol = BINARY_LITERAL;
    return true;
}

/* Matches '<' immediately after an identifier (no preceding whitespace) ONLY when it starts a
 * balanced type-argument list <type, ...> as lib/scanner.lpp's {WORD}{TYPE_ARGS} does.
 * Rejects comparisons with whitespace ('a < b > (c)'), numeric RHS ('i<10'), or expressions
 * containing '.', '-', '+', ';', etc. ('i<l2.size()-2').
 */
static bool generic_open(TSLexer* lexer) {
    if (lexer->lookahead != '<') {
        return false;
    }
    lexer->advance(lexer, false);
    lexer->mark_end(lexer);
    while (keyword_space(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }
    // Empty type args <>
    if (lexer->lookahead == '>') {
        lexer->result_symbol = GENERIC_OPEN;
        return true;
    }
    // First char of a type argument: identifier, '*', ':', or '?'
    int32_t first = lexer->lookahead;
    if (!word_start(first) && first != '*' && first != ':' && first != '?') {
        return false;
    }
    size_t depth = 1;
    while (!lexer->eof(lexer) && depth > 0) {
        int32_t c = lexer->lookahead;
        if (c == '<') {
            ++depth;
        } else if (c == '>') {
            --depth;
            if (depth == 0) {
                lexer->result_symbol = GENERIC_OPEN;
                return true;
            }
        } else if (!(word_char(c) || c == ':' || c == '*' || c == '!' || c == ',' || c == '?'
                || c == '(' || c == ')' || c == '.' || keyword_space(c))) {
            // Note: '.' is only allowed in '...' (varargs in code<int(...)>), not member access
            return false;
        } else if (c == '.') {
            lexer->advance(lexer, false);
            if (lexer->lookahead != '.') {
                return false;
            }
            lexer->advance(lexer, false);
            if (lexer->lookahead != '.') {
                return false;
            }
        }
        lexer->advance(lexer, false);
    }
    return false;
}

/* Matches a complete keyword word, as flex's longest match does, when lib/scanner.lpp reads it as the
 * valid token given the following characters. The token ends with the word, so that the grammar reads
 * the following characters normally. Otherwise the generated lexer reads the word: class and module
 * as identifiers, the other keywords as keywords where they are valid.
 */
static bool keyword_token(TSLexer* lexer, const bool* valid_symbols) {
    if (!skip_extras(lexer, valid_symbols[NEWLINE]) || !word_start(lexer->lookahead)) {
        return false;
    }
    char word[KEYWORD_MAX + 1];
    size_t len = 0;
    do {
        if (len == KEYWORD_MAX) {
            return false;
        }
        word[len++] = (char)lexer->lookahead;
        lexer->advance(lexer, false);
    } while (word_char(lexer->lookahead));
    word[len] = '\0';

    // the find_state start condition after "find"
    if (valid_symbols[FIND_MODIFIER] && whitespace(lexer->lookahead)
        && (!strcmp(word, "first") || !strcmp(word, "last") || !strcmp(word, "one"))) {
        lexer->mark_end(lexer);
        lexer->result_symbol = FIND_MODIFIER;
        return true;
    }

    const Keyword* keyword = find_keyword(word);
    if (!keyword) {
        return false;
    }
    lexer->mark_end(lexer);
    // "deprecated" with a message, or a call to a function named "deprecated" (qore#96)
    if (!strcmp(word, "deprecated")
        && (valid_symbols[DEPRECATED_MESSAGE] || valid_symbols[KEYWORD_IDENTIFIER])) {
        skip_keyword_space(lexer);
        if (lexer->lookahead != '(') {
            return false;
        }
        lexer->advance(lexer, false);
        if (deprecated_message_follows(lexer)) {
            if (!valid_symbols[DEPRECATED_MESSAGE]) {
                return false;
            }
            lexer->result_symbol = DEPRECATED_MESSAGE;
            return true;
        }
        if (!valid_symbols[KEYWORD_IDENTIFIER]) {
            return false;
        }
        lexer->result_symbol = KEYWORD_IDENTIFIER;
        return true;
    }
    switch (keyword->kind) {
        case KEYWORD_STREAMING:
            if (lexer->lookahead == '(') {
                if (!valid_symbols[KEYWORD_IDENTIFIER]) {
                    return false;
                }
                lexer->result_symbol = KEYWORD_IDENTIFIER;
                return true;
            }
            if (!valid_symbols[SOFT_IDENTIFIER] || !soft_identifier_follows(lexer)) {
                return false;
            }
            lexer->result_symbol = SOFT_IDENTIFIER;
            return true;
        case KEYWORD_CALL:
        case KEYWORD_SPACED_CALL:
            if (!valid_symbols[KEYWORD_IDENTIFIER]) {
                return false;
            }
            if (keyword->kind == KEYWORD_SPACED_CALL) {
                skip_keyword_space(lexer);
            }
            if (lexer->lookahead != '(') {
                return false;
            }
            lexer->result_symbol = KEYWORD_IDENTIFIER;
            return true;
        case KEYWORD_CLASS:
            if (!valid_symbols[CLASS_KEYWORD] || !declaration_follows(lexer, true)) {
                return false;
            }
            lexer->result_symbol = CLASS_KEYWORD;
            return true;
        case KEYWORD_MODULE:
            if (!valid_symbols[MODULE_KEYWORD] || !declaration_follows(lexer, false)) {
                return false;
            }
            lexer->result_symbol = MODULE_KEYWORD;
            return true;
    }
    return false;
}

/* Matches the rest of a directive line after spaces and tabs, as lib/scanner.lpp reads directive arguments, ending
 * the token after the last character that is not a space or tab. A directive argument may not start with a quote,
 * which starts a string instead, and neither argument may start with a comment.
 */
static bool rest_of_line(TSLexer* lexer, bool quote) {
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        lexer->advance(lexer, true);
    }
    int32_t c = lexer->lookahead;
    if (lexer->eof(lexer) || c == '\n' || c == '\r' || c == '#' || (!quote && (c == '"' || c == '\''))) {
        return false;
    }
    while (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != '\r') {
        bool blank = lexer->lookahead == ' ' || lexer->lookahead == '\t';
        lexer->advance(lexer, false);
        if (!blank) {
            lexer->mark_end(lexer);
        }
    }
    return true;
}

/* The grammar has already consumed the opening brace. No allocation or shared
 * state is needed; every successful iteration consumes source input.
 */
static bool body(TSLexer* lexer) {
    size_t depth = 1;
    while (!lexer->eof(lexer)) {
        int32_t c = lexer->lookahead;
        lexer->advance(lexer, false);
        if (c == '\\') {
            if (lexer->eof(lexer)) {
                return false;
            }
            lexer->advance(lexer, false);
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (!--depth) {
                return true;
            }
        }
    }
    return false;
}

void* tree_sitter_qore_external_scanner_create(void) {
    return NULL;
}

void tree_sitter_qore_external_scanner_destroy(void* payload) {
    (void)payload;
}

unsigned tree_sitter_qore_external_scanner_serialize(void* payload, char* buffer) {
    (void)payload;
    (void)buffer;
    return 0;
}

void tree_sitter_qore_external_scanner_deserialize(void* payload, const char* buffer, unsigned length) {
    (void)payload;
    (void)buffer;
    (void)length;
}

bool tree_sitter_qore_external_scanner_scan(void* payload, TSLexer* lexer, const bool* valid_symbols) {
    (void)payload;
    enum TokenType type = TOKEN_COUNT;
    for (unsigned i = BRACE_REGEX_MATCH; i <= BRACE_REGEX_EXTRACT; ++i) {
        if (valid_symbols[i]) {
            if (type != TOKEN_COUNT) {
                // Tree-sitter enables every token during error recovery; matching declaration keywords there
                // lets recovery resume at a class or module declaration
                bool recovery_symbols[TOKEN_COUNT] = {false};
                recovery_symbols[CLASS_KEYWORD] = valid_symbols[CLASS_KEYWORD];
                recovery_symbols[MODULE_KEYWORD] = valid_symbols[MODULE_KEYWORD];
                recovery_symbols[NEWLINE] = valid_symbols[NEWLINE];
                return keyword_token(lexer, recovery_symbols);
            }
            type = (enum TokenType)i;
        }
    }
    if (type == TOKEN_COUNT) {
        // an empty token before a directive argument, which lib/scanner.lpp reads from the same line
        if (valid_symbols[SAME_LINE]) {
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                lexer->advance(lexer, true);
            }
            if (lexer->eof(lexer) || lexer->lookahead == '\n' || lexer->lookahead == '\r') {
                return false;
            }
            lexer->mark_end(lexer);
            lexer->result_symbol = SAME_LINE;
            return true;
        }
        // a directive argument is only valid right after its directive, where no brace token is valid
        if (valid_symbols[DIRECTIVE_ARGUMENT] || valid_symbols[DEFINE_VALUE]) {
            bool define = valid_symbols[DEFINE_VALUE];
            if (rest_of_line(lexer, define)) {
                lexer->result_symbol = define ? DEFINE_VALUE : DIRECTIVE_ARGUMENT;
                return true;
            }
        }
        // GENERIC_OPEN requires NO preceding whitespace (immediate '<' after identifier)
        if (valid_symbols[GENERIC_OPEN] && lexer->lookahead == '<') {
            if (generic_open(lexer)) {
                return true;
            }
        }
        if (valid_symbols[BINARY_LITERAL]) {
            if (skip_extras(lexer, valid_symbols[NEWLINE]) && lexer->lookahead == '<') {
                return binary_literal(lexer);
            }
        }
        return keyword_token(lexer, valid_symbols);
    }
    if (!body(lexer)) {
        return false;
    }
    if (type == BRACE_REGEX_SUBST || type == BRACE_REGEX_TRANS) {
        while (whitespace(lexer->lookahead)) {
            lexer->advance(lexer, false);
        }
        if (lexer->lookahead != '{') {
            return false;
        }
        lexer->advance(lexer, false);
        if (!body(lexer)) {
            return false;
        }
    }
    if (type != BRACE_REGEX_TRANS) {
        while (lexer->lookahead == 'i' || lexer->lookahead == 'm' || lexer->lookahead == 's'
                || lexer->lookahead == 'x' || lexer->lookahead == 'u' || lexer->lookahead == 'U'
                || (type != BRACE_REGEX_MATCH && lexer->lookahead == 'g')) {
            lexer->advance(lexer, false);
        }
    }
    lexer->mark_end(lexer);
    lexer->result_symbol = type;
    return true;
}
