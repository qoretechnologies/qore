/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  AstParser.cpp

  Qore AST Parser — tree-sitter backend

  Copyright (C) 2023 - 2026 Qore Technologies, s.r.o.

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

#include "AstParser.h"
#include "CSTWalk.h"

#include <qore/QoreFdStreambuf.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <stack>

// The tree-sitter Qore language function, defined in the generated parser.c
extern "C" const TSLanguage* tree_sitter_qore();

// the parent and the previous named sibling are known in the error walk; ts_node_parent() would search from the root
static bool isPositionalAfterNamedArgError(TSNode parent, TSNode previous) {
    return !ts_node_is_null(parent) && !std::strcmp(ts_node_type(parent), "argument_list")
        && !ts_node_is_null(previous) && !std::strcmp(ts_node_type(previous), "named_argument");
}

AstParser::AstParser() {
    parser = ts_parser_new();
    ts_parser_set_language(parser, tree_sitter_qore());
}

AstParser::~AstParser() {
    if (parser) {
        ts_parser_delete(parser);
    }
}

AstParseResult* AstParser::parseFile(const char* filename, CSTCancelCheck& cancel) {
    if (!filename) {
        return nullptr;
    }

    // Read file into string without taking a closed standard descriptor (qore#8639)
    QoreFdIStream file(filename);
    if (!file.is_open()) {
        return nullptr;
    }

    std::string source((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    file.close();

    return parse(source, cancel);
}

AstParseResult* AstParser::parseString(const char* str, CSTCancelCheck& cancel) {
    if (!str) {
        return nullptr;
    }

    return parse(std::string(str), cancel);
}

namespace {
// the input of a parse: the preprocessed source
struct ParseInput {
    const std::string& source;
    CSTCancelCheck& cancel;
};

const char* read_parse_input(void* payload, uint32_t byte_index, TSPoint, uint32_t* bytes_read) {
    const std::string& source = static_cast<ParseInput*>(payload)->source;
    if (byte_index >= source.size()) {
        *bytes_read = 0;
        return "";
    }
    *bytes_read = static_cast<uint32_t>(source.size() - byte_index);
    return source.data() + byte_index;
}

// returns true to cancel the parse
bool check_parse_progress(TSParseState* state) {
    return static_cast<ParseInput*>(state->payload)->cancel();
}
}

AstParseResult* AstParser::parse(const std::string& source, CSTCancelCheck& cancel) {
    // Clear previous errors
    clear();

    // Preprocess conditional directives; without conditional parsing, the code of every branch is parsed, and the
    // directives are extras of the grammar
    std::string preprocessed = conditionalParsing ? preprocessConditionals(source, cancel) : source;
    if (cancel.failed()) {
        return nullptr;
    }

    // Parse with tree-sitter; the progress callback checks for cancellation
    ParseInput input = {preprocessed, cancel};
    TSInput tsInput = {&input, read_parse_input, TSInputEncodingUTF8, nullptr};
    TSParseOptions options = {&input, check_parse_progress};
    TSTree* tree = ts_parser_parse_with_options(parser, nullptr, tsInput, options);
    if (!tree) {
        // a cancelled parse would otherwise be resumed by the next one
        ts_parser_reset(parser);
        return nullptr;
    }
    std::unique_ptr<AstParseResult> result(new AstParseResult(tree, std::move(preprocessed)));

    // Collect parse errors from ERROR/MISSING nodes
    collectErrors(result->getRootNode(), result->getSource(), cancel);
    if (cancel.failed()) {
        return nullptr;
    }

    return result.release();
}

void AstParser::setConditionalParsing(bool enabled) {
    conditionalParsing = enabled;
}

void AstParser::clearDefines() {
    defines.clear();
}

void AstParser::addDefine(const std::string& name) {
    if (!name.empty()) {
        defines.push_back(name);
    }
}

void AstParser::setDefines(const std::vector<std::string>& names) {
    defines = names;
}

bool AstParser::isDefined(const std::string& name) const {
    return std::find(defines.begin(), defines.end(), name) != defines.end();
}

// Evaluator for %if/%elif conditions with a custom lookup function
//
// Grammar, evaluated from left to right:
//   expr    := and ('||' and)*
//   and     := unary ('&&' unary)*
//   unary   := '!' unary | primary
//   primary := 'defined' '(' IDENT ')' | '(' expr ')' | IDENT
// A directive line may nest any number of parentheses and negations, so the parenthesized expressions are kept on
// an explicit stack; an operand that cannot be parsed is false, and any text after the expression is ignored
bool AstParser::evaluateCondition(const std::string& expr,
        const std::function<bool(const std::string&)>& isDefinedFn, CSTCancelCheck& cancel) {
    size_t pos = 0;
    size_t len = expr.size();

    auto skipWS = [&]() {
        while (pos < len && (expr[pos] == ' ' || expr[pos] == '\t')) {
            ++pos;
        }
    };
    auto isIdentStart = [&]() {
        return pos < len && (qore_isalpha(expr[pos]) || expr[pos] == '_');
    };

    // an expression: the whole condition or a parenthesized expression
    struct Level {
        // the value of the "||" operands so far
        bool orValue = false;
        bool hasOr = false;
        // the value of the "&&" operands so far in the current "||" operand
        bool andValue = false;
        bool hasAnd = false;
        // the number of negations before the parenthesis that opened the expression
        size_t negations = 0;
    };
    std::vector<Level> levels(1);

    while (true) {
        if (cancel()) {
            return false;
        }
        // unary: the negations before a primary
        size_t negations = 0;
        while (true) {
            skipWS();
            if (pos < len && expr[pos] == '!') {
                ++pos;
                ++negations;
            } else {
                break;
            }
        }

        // primary
        bool value = false;
        skipWS();
        if (pos < len && expr.compare(pos, 7, "defined") == 0 && pos + 7 < len) {
            // defined(X)
            pos += 7;
            skipWS();
            if (pos < len && expr[pos] == '(') {
                ++pos;
                skipWS();
                size_t nameStart = pos;
                while (pos < len && expr[pos] != ')' && expr[pos] != ' ') {
                    ++pos;
                }
                std::string name = expr.substr(nameStart, pos - nameStart);
                skipWS();
                if (pos < len && expr[pos] == ')') {
                    ++pos;
                }
                value = isDefinedFn(name);
            }
        } else if (pos < len && expr[pos] == '(') {
            // (expr)
            ++pos;
            levels.emplace_back();
            levels.back().negations = negations;
            continue;
        } else if (isIdentStart()) {
            // Identifier (treat as defined check)
            size_t nameStart = pos;
            while (pos < len && (qore_isalnum(expr[pos]) || expr[pos] == '_')) {
                ++pos;
            }
            value = isDefinedFn(expr.substr(nameStart, pos - nameStart));
        }

        // apply the operand and the operators that follow it, completing parenthesized expressions
        while (true) {
            if (negations & 1) {
                value = !value;
            }
            Level& level = levels.back();
            level.andValue = level.hasAnd ? (value && level.andValue) : value;
            skipWS();
            if (pos + 1 < len && expr[pos] == '&' && expr[pos + 1] == '&') {
                pos += 2;
                level.hasAnd = true;
                break;
            }
            level.orValue = level.hasOr ? (level.andValue || level.orValue) : level.andValue;
            level.hasAnd = false;
            skipWS();
            if (pos + 1 < len && expr[pos] == '|' && expr[pos + 1] == '|') {
                pos += 2;
                level.hasOr = true;
                break;
            }

            // the expression is complete
            value = level.orValue;
            negations = level.negations;
            if (levels.size() == 1) {
                return value;
            }
            levels.pop_back();
            skipWS();
            if (pos < len && expr[pos] == ')') {
                ++pos;
            }
        }
    }
}

std::string AstParser::preprocessConditionals(const std::string& source, CSTCancelCheck& cancel) const {
    std::string result;
    result.reserve(source.size());

    // Local defines from %define directives in the source
    std::set<std::string> localDefines;

    // Helper: check if a name is defined (either in parser defines or local defines)
    auto isDefinedLocal = [&](const std::string& name) -> bool {
        return isDefined(name) || localDefines.count(name) > 0;
    };

    // Local version of evaluateCondition that uses both parser defines and local defines
    auto evalCondLocal = [&](const std::string& expr) -> bool {
        return evaluateCondition(expr, isDefinedLocal, cancel);
    };

    // Track nested conditional state: each level has (active, seen_true_branch)
    struct CondState {
        bool active;       // Is this branch currently active?
        bool parentActive; // Was the parent level active?
        bool seenTrue;     // Has a true branch been seen in this if/elif/else chain?
    };
    std::stack<CondState> condStack;

    // Helper: is the current position active?
    auto isActive = [&]() -> bool {
        if (condStack.empty()) {
            return true;
        }
        return condStack.top().active && condStack.top().parentActive;
    };

    bool inDoubleQuote = false;
    bool inSingleQuote = false;
    bool inBackquote = false;
    bool inBlockComment = false;
    // Regex literal state across lines:
    // - expectRegex: true after =~, !~, or keyword 'case' (cleared on non-whitespace non-regex token)
    // - slashRegexParts: remaining '/' delimiters to close (1 for /../, m/../, x/../; 2 for s/../../, tr/../../)
    // - braceRegexBodies: remaining '{...}' bodies to close (1 for m{..}, x{..}; 2 for s{..}{..}, tr{..}{..})
    // - braceRegexDepth: nesting depth inside the current '{...}' regex body (0 when between body 1 and body 2)
    bool expectRegex = false;
    int slashRegexParts = 0;
    int braceRegexBodies = 0;
    int braceRegexDepth = 0;

    auto isWordChar = [](char c) -> bool {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };

    size_t pos = 0;
    while (pos < source.size()) {
        if (cancel()) {
            return std::string();
        }
        // Find end of current line
        size_t lineEnd = source.find('\n', pos);
        if (lineEnd == std::string::npos) {
            lineEnd = source.size();
        }

        std::string line = source.substr(pos, lineEnd - pos);

        // Trim leading whitespace for directive detection (only outside strings, backquotes, regexes, and block comments)
        bool inLexical = inDoubleQuote || inSingleQuote || inBackquote || inBlockComment
            || slashRegexParts > 0 || braceRegexBodies > 0;
        size_t firstNonSpace = line.find_first_not_of(" \t");
        std::string trimmed;
        if (!inLexical && firstNonSpace != std::string::npos) {
            trimmed = line.substr(firstNonSpace);
        }

        bool isDirective = false;

        if (trimmed.compare(0, 6, "%ifdef") == 0 && trimmed.size() > 6 && (trimmed[6] == ' ' || trimmed[6] == '\t')) {
            isDirective = true;
            std::string name = trimmed.substr(7);
            // Trim whitespace from name
            size_t ns = name.find_first_not_of(" \t");
            size_t ne = name.find_last_not_of(" \t\r");
            if (ns != std::string::npos) {
                name = name.substr(ns, ne - ns + 1);
            }
            bool condTrue = isActive() && isDefinedLocal(name);
            condStack.push({condTrue, isActive(), condTrue});
        } else if (trimmed.compare(0, 7, "%ifndef") == 0 && trimmed.size() > 7 && (trimmed[7] == ' ' || trimmed[7] == '\t')) {
            isDirective = true;
            std::string name = trimmed.substr(8);
            size_t ns = name.find_first_not_of(" \t");
            size_t ne = name.find_last_not_of(" \t\r");
            if (ns != std::string::npos) {
                name = name.substr(ns, ne - ns + 1);
            }
            bool condTrue = isActive() && !isDefinedLocal(name);
            condStack.push({condTrue, isActive(), condTrue});
        } else if (trimmed.compare(0, 3, "%if") == 0 && trimmed.size() > 3 && (trimmed[3] == ' ' || trimmed[3] == '\t')) {
            isDirective = true;
            std::string condExpr = trimmed.substr(4);
            // Trim trailing \r for CRLF line endings
            if (!condExpr.empty() && condExpr.back() == '\r') {
                condExpr.pop_back();
            }
            bool condTrue = isActive() && evalCondLocal(condExpr);
            condStack.push({condTrue, isActive(), condTrue});
        } else if (trimmed.compare(0, 5, "%elif") == 0 && trimmed.size() > 5 && (trimmed[5] == ' ' || trimmed[5] == '\t')) {
            isDirective = true;
            if (!condStack.empty()) {
                std::string condExpr = trimmed.substr(6);
                // Trim trailing \r for CRLF line endings
                if (!condExpr.empty() && condExpr.back() == '\r') {
                    condExpr.pop_back();
                }
                bool condTrue = condStack.top().parentActive && !condStack.top().seenTrue
                    && evalCondLocal(condExpr);
                condStack.top().active = condTrue;
                if (condTrue) {
                    condStack.top().seenTrue = true;
                }
            }
        } else if (trimmed.compare(0, 5, "%else") == 0 && (trimmed.size() == 5 || trimmed[5] == ' ' || trimmed[5] == '\t' || trimmed[5] == '\r')) {
            isDirective = true;
            if (!condStack.empty()) {
                condStack.top().active = condStack.top().parentActive && !condStack.top().seenTrue;
                condStack.top().seenTrue = true;
            }
        } else if (trimmed.compare(0, 6, "%endif") == 0 && (trimmed.size() == 6 || trimmed[6] == ' ' || trimmed[6] == '\t' || trimmed[6] == '\r')) {
            isDirective = true;
            if (!condStack.empty()) {
                condStack.pop();
            }
        } else if (trimmed.compare(0, 7, "%define") == 0 && trimmed.size() > 7 && (trimmed[7] == ' ' || trimmed[7] == '\t')) {
            isDirective = true;
            if (isActive()) {
                // as in lib/scanner.lpp, the definition ends before a carriage return, surrounding whitespace is
                // ignored, and the name ends at the first space, before any value
                size_t start = trimmed.find_first_not_of(" \t\r", 8);
                if (start != std::string::npos) {
                    size_t end = trimmed.find('\r', start);
                    std::string text = trimmed.substr(start, end == std::string::npos ? std::string::npos : end - start);
                    size_t ns = text.find_first_not_of(" \t\v");
                    if (ns != std::string::npos) {
                        size_t ne = std::min(text.find(' ', ns), text.find_last_not_of(" \t\v") + 1);
                        localDefines.insert(text.substr(ns, ne - ns));
                    }
                }
            }
        }

        if (isDirective || !isActive()) {
            // Replace the line content with spaces (preserve column positions for error messages)
            // but keep the newline; one space for each UTF-8 character keeps the character offsets of the source,
            // as returned by AstTree::getHighlights() and AstTree::getErrorRanges()
            for (size_t i = pos; i < lineEnd && i < source.size(); ++i) {
                if ((static_cast<unsigned char>(source[i]) & 0xC0) != 0x80) {
                    result.push_back(' ');
                }
            }
        } else {
            // Update multi-line string / backquote / regex / block-comment state across active code lines
            // so directives embedded inside literals are not preprocessed, and quotes or '/*' inside regexes
            // do not falsely open strings or comments.
            for (size_t i = pos; i < lineEnd && i < source.size(); ++i) {
                char c = source[i];
                if (inBlockComment) {
                    if (c == '*' && i + 1 < lineEnd && source[i + 1] == '/') {
                        inBlockComment = false;
                        ++i;
                    }
                } else if (inDoubleQuote) {
                    if (c == '\\') {
                        ++i;
                    } else if (c == '"') {
                        inDoubleQuote = false;
                    }
                } else if (inSingleQuote) {
                    if (c == '\\' && i + 1 < lineEnd && source[i + 1] == '\\') {
                        ++i;
                    } else if (c == '\'') {
                        inSingleQuote = false;
                    }
                } else if (inBackquote) {
                    if (c == '`') {
                        inBackquote = false;
                    }
                } else if (slashRegexParts > 0) {
                    if (c == '\\') {
                        ++i;
                    } else if (c == '/') {
                        --slashRegexParts;
                    }
                } else if (braceRegexBodies > 0) {
                    if (braceRegexDepth == 0) {
                        if (c == ' ' || c == '\t' || c == '\r') {
                            continue;
                        } else if (c == '{') {
                            braceRegexDepth = 1;
                        } else {
                            // Malformed second body; bail out of brace regex state
                            braceRegexBodies = 0;
                            --i;
                        }
                    } else if (c == '\\') {
                        ++i;
                    } else if (c == '{') {
                        ++braceRegexDepth;
                    } else if (c == '}') {
                        --braceRegexDepth;
                        if (braceRegexDepth == 0) {
                            --braceRegexBodies;
                        }
                    }
                } else {
                    if (c == ' ' || c == '\t' || c == '\r') {
                        continue;
                    }
                    if (c == '#') {
                        break;
                    }
                    if (c == '/' && i + 1 < lineEnd && source[i + 1] == '*') {
                        inBlockComment = true;
                        ++i;
                        continue;
                    }
                    if (expectRegex) {
                        if (c == '/') {
                            expectRegex = false;
                            slashRegexParts = 1;
                            continue;
                        }
                        if ((c == 'm' || c == 'x') && i + 1 < lineEnd
                                && (source[i + 1] == '/' || source[i + 1] == '{')) {
                            expectRegex = false;
                            if (source[i + 1] == '/') {
                                slashRegexParts = 1;
                            } else {
                                braceRegexBodies = 1;
                                braceRegexDepth = 1;
                            }
                            ++i;
                            continue;
                        }
                        if (c == 's' && i + 1 < lineEnd
                                && (source[i + 1] == '/' || source[i + 1] == '{')) {
                            expectRegex = false;
                            if (source[i + 1] == '/') {
                                slashRegexParts = 2;
                            } else {
                                braceRegexBodies = 2;
                                braceRegexDepth = 1;
                            }
                            ++i;
                            continue;
                        }
                        if (c == 't' && i + 2 < lineEnd && source[i + 1] == 'r'
                                && (source[i + 2] == '/' || source[i + 2] == '{')) {
                            expectRegex = false;
                            if (source[i + 2] == '/') {
                                slashRegexParts = 2;
                            } else {
                                braceRegexBodies = 2;
                                braceRegexDepth = 1;
                            }
                            i += 2;
                            continue;
                        }
                        // Any other token clears expectRegex (except '=~'/'!~' right after 'case')
                        if (!((c == '=' || c == '!') && i + 1 < lineEnd && source[i + 1] == '~')) {
                            expectRegex = false;
                        }
                    }
                    if ((c == '=' || c == '!') && i + 1 < lineEnd && source[i + 1] == '~') {
                        expectRegex = true;
                        ++i;
                    } else if (c == 'c' && i + 4 <= lineEnd
                            && source.compare(i, 4, "case") == 0
                            && (i == pos || !isWordChar(source[i - 1]))
                            && (i + 4 == lineEnd || !isWordChar(source[i + 4]))) {
                        expectRegex = true;
                        i += 3;
                    } else if (c == '"') {
                        inDoubleQuote = true;
                    } else if (c == '\'') {
                        inSingleQuote = true;
                    } else if (c == '`') {
                        inBackquote = true;
                    }
                }
            }
            result.append(source, pos, lineEnd - pos);
        }

        // Add the newline if present
        if (lineEnd < source.size()) {
            result.push_back('\n');
            pos = lineEnd + 1;
        } else {
            pos = lineEnd;
        }
    }

    return result;
}

// tree-sitter uses 0-indexed lines/columns; ASTParseLocation uses 1-indexed
static ASTParseLocation getNodeLocation(TSNode node) {
    TSPoint startPt = ts_node_start_point(node);
    TSPoint endPt = ts_node_end_point(node);
    return ASTParseLocation(static_cast<ast_loc_t>(startPt.row + 1), static_cast<ast_loc_t>(startPt.column + 1),
        static_cast<ast_loc_t>(endPt.row + 1), static_cast<ast_loc_t>(endPt.column + 1));
}

void AstParser::collectErrors(TSNode root, const std::string& source, CSTCancelCheck& cancel) {
    // the state of each node on the path from the root, indexed by depth
    struct PathEntry {
        TSNode node;
        // the last named child entered so far
        TSNode lastNamedChild;
        // true once a child with an error has been entered
        bool childError;
    };
    std::vector<PathEntry> path;

    cst_walk(root, cancel, [&](const TSTreeCursor*, TSNode node, uint32_t depth) {
        TSNode parent = {};
        TSNode previous = {};
        if (depth) {
            PathEntry& parentEntry = path[depth - 1];
            parent = parentEntry.node;
            previous = parentEntry.lastNamedChild;
            if (ts_node_is_named(node)) {
                parentEntry.lastNamedChild = node;
            }
        }

        // an error, a missing node and each of their ancestors report an error
        if (!ts_node_has_error(node)) {
            return CSTWalkAction::Skip;
        }
        if (depth) {
            path[depth - 1].childError = true;
        }
        path.resize(depth + 1);
        path[depth] = {node, {}, false};

        if (ts_node_is_missing(node)) {
            std::string msg = "Missing ";
            msg += ts_node_type(node);
            reportError(getNodeLocation(node), msg.c_str());
        } else if (ts_node_is_error(node)) {
            ASTParseLocation loc = getNodeLocation(node);
            if (isPositionalAfterNamedArgError(parent, previous)) {
                reportError(loc, "positional argument cannot follow a named argument in a named call; put all "
                    "positional arguments before the first named argument");
            } else {
                // Extract a snippet of the source around the error for context
                uint32_t start = ts_node_start_byte(node);
                uint32_t end = ts_node_end_byte(node);
                if (end > start + 50) {
                    end = start + 50;
                }
                std::string snippet;
                if (start < source.size()) {
                    snippet = source.substr(start, end - start);
                    // Replace newlines with spaces for single-line error messages
                    for (char& c : snippet) {
                        if (c == '\n' || c == '\r') {
                            c = ' ';
                        }
                    }
                }
                std::string msg = "Syntax error";
                if (!snippet.empty()) {
                    msg += " near: " + snippet;
                }
                reportError(loc, msg.c_str());
            }
        }
        return CSTWalkAction::Descend;
    }, [&](TSNode node, uint32_t depth) {
        // The node API does not return hidden nodes, such as the name token of a variable_name or the empty token
        // that requires a directive argument on the same line; a missing hidden token is therefore only visible as
        // an error in its nearest visible ancestor
        if (ts_node_has_error(node) && !path[depth].childError && !ts_node_is_error(node)
            && !ts_node_is_missing(node)) {
            std::string msg = "Missing token in ";
            msg += ts_node_type(node);
            reportError(getNodeLocation(node), msg.c_str());
        }
    });
}
