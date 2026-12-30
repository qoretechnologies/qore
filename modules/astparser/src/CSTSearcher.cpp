/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  CSTSearcher.cpp

  Qore AST Parser — tree-sitter-based symbol search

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

#include "CSTSearcher.h"
#include "CSTWalk.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <sstream>
#include <unordered_set>

// --------------------------------------------------------------------------
// Node lookup helpers
// --------------------------------------------------------------------------

static TSNode make_null_node() {
    TSNode n = {};
    return n;
}

TSNode CSTSearcher::findNodeAtPosition(const AstParseResult* result,
                                       uint32_t line, uint32_t col) {
    if (!result) {
        return make_null_node();
    }
    TSNode root = result->getRootNode();
    TSPoint point = {line, col};
    TSNode node = ts_node_descendant_for_point_range(root, point, point);
    // Walk up to find a named node if we landed on an anonymous one
    while (!ts_node_is_null(node) && !ts_node_is_named(node)) {
        node = ts_node_parent(node);
    }
    return node;
}

std::vector<TSNode> CSTSearcher::findNodeAndParents(const AstParseResult* result,
                                                    uint32_t line, uint32_t col,
                                                    CSTCancelCheck& cancel) {
    std::vector<TSNode> ancestors;
    TSNode node = findNodeAtPosition(result, line, col);
    if (ts_node_is_null(node)) {
        return ancestors;
    }
    // ts_node_parent() searches from the root for each ancestor, so the path is built from the root down
    TSNode current = result->getRootNode();
    while (!ts_node_is_null(current)) {
        if (cancel()) {
            return std::vector<TSNode>();
        }
        ancestors.push_back(current);
        if (current.id == node.id) {
            break;
        }
        current = ts_node_child_with_descendant(current, node);
    }
    std::reverse(ancestors.begin(), ancestors.end());
    return ancestors;
}

// --------------------------------------------------------------------------
// Type classification
// --------------------------------------------------------------------------

ASTSymbolKind CSTSearcher::nodeTypeToSymbolKind(const char* type) {
    if (strcmp(type, "class_declaration") == 0) {
        return ASYK_Class;
    }
    if (strcmp(type, "method_declaration") == 0 || strcmp(type, "copy_method") == 0) {
        return ASYK_Method;
    }
    if (strcmp(type, "constructor_declaration") == 0) {
        return ASYK_Constructor;
    }
    if (strcmp(type, "destructor_declaration") == 0) {
        return ASYK_Function;
    }
    if (strcmp(type, "function_declaration") == 0) {
        return ASYK_Function;
    }
    if (strcmp(type, "namespace_declaration") == 0) {
        return ASYK_Namespace;
    }
    if (strcmp(type, "constant_declaration") == 0) {
        return ASYK_Constant;
    }
    if (strcmp(type, "hashdecl_declaration") == 0) {
        return ASYK_Interface;
    }
    if (strcmp(type, "hash_member_declaration") == 0 ||
        strcmp(type, "hashdecl_member") == 0 ||
        strcmp(type, "member_declaration") == 0) {
        return ASYK_Field;
    }
    if (strcmp(type, "variable_declaration") == 0 ||
        strcmp(type, "local_variable_declaration") == 0) {
        return ASYK_Variable;
    }
    if (strcmp(type, "global_variable_declaration") == 0) {
        return ASYK_Variable;
    }
    if (strcmp(type, "typedef_declaration") == 0) {
        return ASYK_TypeAlias;
    }
    if (strcmp(type, "enum_declaration") == 0) {
        return ASYK_Constant;
    }
    if (strcmp(type, "module_declaration") == 0) {
        return ASYK_Module;
    }
    return ASYK_None;
}

bool CSTSearcher::isDeclarationNode(const char* type) {
    return nodeTypeToSymbolKind(type) != ASYK_None;
}

// --------------------------------------------------------------------------
// Name extraction
// --------------------------------------------------------------------------

std::string CSTSearcher::getNodeName(TSNode node, const AstParseResult* result) {
    const char* type = ts_node_type(node);

    // Constructor, destructor and copy method don't have a "name" field — use the keyword
    if (strcmp(type, "constructor_declaration") == 0) {
        return "constructor";
    }
    if (strcmp(type, "destructor_declaration") == 0) {
        return "destructor";
    }
    if (strcmp(type, "copy_method") == 0) {
        return "copy";
    }

    // Try "name" field
    TSNode nameNode = ts_node_child_by_field_name(node, "name", 4);
    if (!ts_node_is_null(nameNode)) {
        return result->getNodeText(nameNode);
    }
    return std::string();
}

std::string CSTSearcher::getFieldText(TSNode node, const char* fieldName,
                                      const AstParseResult* result) {
    TSNode child = ts_node_child_by_field_name(node, fieldName, strlen(fieldName));
    if (!ts_node_is_null(child)) {
        return result->getNodeText(child);
    }
    return std::string();
}

// --------------------------------------------------------------------------
// Range/location builders
// --------------------------------------------------------------------------

QoreHashNode* CSTSearcher::makeRange(TSNode node, ExceptionSink* xsink) {
    return makeRange(ts_node_start_point(node), ts_node_end_point(node), xsink);
}

QoreHashNode* CSTSearcher::makeRange(TSPoint start, TSPoint end, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> startHash(new QoreHashNode, xsink);
    ReferenceHolder<QoreHashNode> endHash(new QoreHashNode, xsink);
    ReferenceHolder<QoreHashNode> range(new QoreHashNode, xsink);
    if (*xsink) {
        return nullptr;
    }

    startHash->setKeyValue("line", static_cast<int64>(start.row), xsink);
    startHash->setKeyValue("character", static_cast<int64>(start.column), xsink);
    if (*xsink) {
        return nullptr;
    }
    endHash->setKeyValue("line", static_cast<int64>(end.row), xsink);
    endHash->setKeyValue("character", static_cast<int64>(end.column), xsink);
    if (*xsink) {
        return nullptr;
    }
    range->setKeyValue("start", startHash.release(), xsink);
    range->setKeyValue("end", endHash.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    return range.release();
}

QoreHashNode* CSTSearcher::makeLocation(TSNode node, const std::string& uri,
                                        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> location(new QoreHashNode, xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* range = makeRange(node, xsink);
    if (!range || *xsink) {
        return nullptr;
    }

    location->setKeyValue("uri", new QoreStringNode(uri), xsink);
    location->setKeyValue("range", range, xsink);
    if (*xsink) {
        return nullptr;
    }
    return location.release();
}

// --------------------------------------------------------------------------
// Symbol collection
// --------------------------------------------------------------------------

//! Returns the name node of a variable_declarator or parameter, or the node itself if it has no name node
static TSNode getNameNode(TSNode node) {
    TSNode nameNode = ts_node_child_by_field_name(node, "name", 4);
    return ts_node_is_null(nameNode) ? node : nameNode;
}

//! Returns the node whose children are the parameters of a function, method or closure, or a null node
/** The grammar has the parameters of a copy method directly in the method.
*/
static TSNode getParameterList(TSNode callable, CSTCancelCheck& cancel) {
    return strcmp(ts_node_type(callable), "copy_method") == 0
        ? callable
        : cst_find_named_child(callable, "parameter_list", cancel);
}

//! Returns the parameter list of a function, method or closure as written in the source, with the parentheses
static std::string getParameterListText(TSNode callable, const AstParseResult* result, CSTCancelCheck& cancel) {
    TSNode params = getParameterList(callable, cancel);
    if (ts_node_is_null(params)) {
        return "()";
    }
    std::string text = result->getNodeText(params);
    if (!ts_node_eq(params, callable)) {
        return text;
    }
    // only the part from the opening to the closing parenthesis
    const uint32_t offset = ts_node_start_byte(callable);
    size_t start = 0;
    size_t end = 0;
    cst_for_each_child(callable, false, cancel, [&](TSNode child) {
        const char* type = ts_node_type(child);
        if (strcmp(type, "(") == 0) {
            start = ts_node_start_byte(child) - offset;
        } else if (strcmp(type, ")") == 0) {
            end = ts_node_end_byte(child) - offset;
            return false;
        }
        return true;
    });
    return end > start && end <= text.size() ? text.substr(start, end - start) : "()";
}

//! Returns true if the node type has parameters and a body with local variables: functions, methods and closures
static bool isCallableScope(const char* type) {
    return strcmp(type, "function_declaration") == 0
        || strcmp(type, "method_declaration") == 0
        || strcmp(type, "constructor_declaration") == 0
        || strcmp(type, "destructor_declaration") == 0
        || strcmp(type, "copy_method") == 0
        || strcmp(type, "closure_expression") == 0;
}

//! Returns true if a variable declaration declares symbols: global variables and variables of the top-level code
/** Local variables of functions and closures, and variables of statements such as loops, are not symbols.
*/
static bool isSymbolVariableDeclaration(TSNode node, const char* type, bool inCallable) {
    if (inCallable || (strcmp(type, "local_variable_declaration") && strcmp(type, "global_variable_declaration"))) {
        return false;
    }
    TSNode parent = ts_node_parent(node);
    if (ts_node_is_null(parent)) {
        return false;
    }
    const char* parentType = ts_node_type(parent);
    return strcmp(parentType, "source_file") == 0 || strstr(parentType, "namespace");
}

std::vector<CSTSymbolInfo>* CSTSearcher::collectSymbols(
    const AstParseResult* result,
    CSTCancelCheck& cancel,
    bool fixSymbols,
    bool bareNames) {
    if (!result) {
        return nullptr;
    }

    std::unique_ptr<std::vector<CSTSymbolInfo>> vec(new std::vector<CSTSymbolInfo>);

    // the scope prefix for the named children of the node at each depth of the walk, and the doc comments of its
    // children
    struct PathEntry {
        std::string childPrefix;
        CSTDocComments docComments;
        //! whether the children of the node are in a function, method or closure
        bool inCallable = false;
    };
    std::vector<PathEntry> path;
    bool ok = cst_walk(result->getRootNode(), cancel, [&](const TSTreeCursor*, TSNode node, uint32_t depth) {
        if (depth && (path[depth - 1].docComments.add(node) || !ts_node_is_named(node))) {
            // comments and anonymous nodes declare nothing
            return CSTWalkAction::Skip;
        }
        const std::string scopePrefix = depth ? path[depth - 1].childPrefix : std::string();
        std::string childPrefix = scopePrefix;
        const bool inCallable = depth && path[depth - 1].inCallable;

        const char* type = ts_node_type(node);
        ASTSymbolKind kind = nodeTypeToSymbolKind(type);

        // global variables and variables of the top-level code are named by their declarators; a declaration with
        // one declarator has the range of the declaration, like other declarations
        if (kind == ASYK_Variable && getNodeName(node, result).empty()
                && isSymbolVariableDeclaration(node, type, inCallable)) {
            std::vector<TSNode> declarators;
            cst_for_each_child(node, true, cancel, [&](TSNode child) {
                if (strcmp(ts_node_type(child), "variable_declarator") == 0) {
                    declarators.push_back(child);
                }
                return true;
            });
            std::string docComment = depth ? path[depth - 1].docComments.get(result) : std::string();
            for (const TSNode& declarator : declarators) {
                std::string name = result->getNodeText(getNameNode(declarator));
                if (name.empty()) {
                    continue;
                }
                CSTSymbolInfo si;
                si.kind = kind;
                si.name = (fixSymbols && !scopePrefix.empty() && !bareNames) ? scopePrefix + "::" + name : name;
                si.docComment = docComment;
                TSNode rangeNode = declarators.size() == 1 ? node : declarator;
                TSPoint start = ts_node_start_point(rangeNode);
                TSPoint end = ts_node_end_point(rangeNode);
                si.startLine = start.row;
                si.startCol = start.column;
                si.endLine = end.row;
                si.endCol = end.column;
                vec->push_back(std::move(si));
            }
        } else if (kind != ASYK_None) {
            std::string name = getNodeName(node, result);
            if (!name.empty()) {
                CSTSymbolInfo si;
                si.kind = kind;

                // For methods, use ASYK_Method (not ASYK_Function)
                // nodeTypeToSymbolKind already returns ASYK_Method for method_declaration

                if (fixSymbols && !scopePrefix.empty() && !bareNames) {
                    si.name = scopePrefix + "::" + name;
                } else {
                    si.name = name;
                }

                si.docComment = depth ? path[depth - 1].docComments.get(result) : std::string();

                TSPoint start = ts_node_start_point(node);
                TSPoint end = ts_node_end_point(node);
                si.startLine = start.row;
                si.startCol = start.column;
                si.endLine = end.row;
                si.endCol = end.column;

                // Build new scope prefix for nested declarations
                if (strcmp(type, "class_declaration") == 0 ||
                    strcmp(type, "namespace_declaration") == 0) {
                    if (fixSymbols && !bareNames) {
                        childPrefix = si.name;
                    } else {
                        childPrefix = scopePrefix.empty() ? name : scopePrefix + "::" + name;
                    }
                }

                vec->push_back(std::move(si));
            }
        }

        if (path.size() <= depth) {
            path.resize(depth + 1);
        }
        path[depth].childPrefix = std::move(childPrefix);
        path[depth].docComments.reset();
        path[depth].inCallable = inCallable || isCallableScope(type);
        return CSTWalkAction::Descend;
    });
    if (!ok) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// Query matching
// --------------------------------------------------------------------------

bool CSTSearcher::matchesQuery(const std::string& name, const std::string& query,
                               bool exactMatch) {
    if (exactMatch) {
        return name == query;
    }
    // Case-insensitive substring match
    std::string nameLower = name;
    std::string queryLower = query;
    std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(),
                   [](unsigned char c) { return qore_tolower(c); });
    std::transform(queryLower.begin(), queryLower.end(), queryLower.begin(),
                   [](unsigned char c) { return qore_tolower(c); });
    return nameLower.find(queryLower) != std::string::npos;
}

std::vector<CSTSymbolInfo>* CSTSearcher::findMatchingSymbols(
    const AstParseResult* result,
    const std::string& query,
    CSTCancelCheck& cancel,
    bool exactMatch,
    bool fixSymbols,
    bool bareNames) {

    std::unique_ptr<std::vector<CSTSymbolInfo>> allSyms(
        collectSymbols(result, cancel, fixSymbols, bareNames));
    if (!allSyms) {
        return nullptr;
    }

    std::unique_ptr<std::vector<CSTSymbolInfo>> filtered(new std::vector<CSTSymbolInfo>);
    for (auto& si : *allSyms) {
        if (cancel()) {
            return nullptr;
        }
        if (matchesQuery(si.name, query, exactMatch)) {
            filtered->push_back(std::move(si));
        }
    }
    return filtered.release();
}

// --------------------------------------------------------------------------
// Symbol info at position
// --------------------------------------------------------------------------

ASTSymbolUsageKind CSTSearcher::determineUsageKind(TSNode node, TSNode parent) {
    if (ts_node_is_null(parent)) {
        return ASUK_None;
    }

    const char* parentType = ts_node_type(parent);

    // Check if node is the "name" field of a declaration
    if (isNameOfDeclaration(node, parent)) {
        if (strcmp(parentType, "class_declaration") == 0) {
            return ASUK_ClassDeclName;
        }
        if (strcmp(parentType, "constant_declaration") == 0) {
            return ASUK_ConstantDeclName;
        }
        if (strcmp(parentType, "function_declaration") == 0 ||
            strcmp(parentType, "method_declaration") == 0 ||
            strcmp(parentType, "constructor_declaration") == 0 ||
            strcmp(parentType, "destructor_declaration") == 0) {
            return ASUK_FuncDeclName;
        }
        if (strcmp(parentType, "namespace_declaration") == 0) {
            return ASUK_NamespaceDeclName;
        }
        if (strcmp(parentType, "variable_declaration") == 0 ||
            strcmp(parentType, "global_variable_declaration") == 0) {
            return ASUK_VarDeclName;
        }
        if (strcmp(parentType, "hashdecl_declaration") == 0) {
            return ASUK_HashDeclName;
        }
        if (strcmp(parentType, "hash_member_declaration") == 0) {
            return ASUK_HashMemberName;
        }
        if (strcmp(parentType, "typedef_declaration") == 0) {
            return ASUK_TypedefDeclName;
        }
        if (strcmp(parentType, "module_declaration") == 0) {
            return ASUK_ModuleDeclName;
        }
    }

    // Check for type annotations
    TSNode typeChild = ts_node_child_by_field_name(parent, "type", 4);
    if (!ts_node_is_null(typeChild) && ts_node_eq(typeChild, node)) {
        if (strcmp(parentType, "variable_declaration") == 0 ||
            strcmp(parentType, "global_variable_declaration") == 0) {
            return ASUK_VarDeclTypeName;
        }
        if (strcmp(parentType, "function_declaration") == 0 ||
            strcmp(parentType, "method_declaration") == 0) {
            return ASUK_FuncReturnType;
        }
    }

    // Check for call targets
    if (strcmp(parentType, "call_expression") == 0) {
        TSNode funcChild = ts_node_child_by_field_name(parent, "function", 8);
        if (!ts_node_is_null(funcChild) && ts_node_eq(funcChild, node)) {
            return ASUK_CallTarget;
        }
        TSNode argsChild = ts_node_child_by_field_name(parent, "arguments", 9);
        if (!ts_node_is_null(argsChild) && ts_node_eq(argsChild, node)) {
            return ASUK_CallArgs;
        }
    }

    // Check for superclass references
    if (strcmp(parentType, "superclass") == 0) {
        return ASUK_SuperclassDeclName;
    }

    // Check for assignment
    if (strcmp(parentType, "assignment_expression") == 0) {
        TSNode left = ts_node_child_by_field_name(parent, "left", 4);
        if (!ts_node_is_null(left) && ts_node_eq(left, node)) {
            return ASUK_AssignmentLeft;
        }
        return ASUK_AssignmentRight;
    }

    // Check for binary expression
    if (strcmp(parentType, "binary_expression") == 0) {
        TSNode left = ts_node_child_by_field_name(parent, "left", 4);
        if (!ts_node_is_null(left) && ts_node_eq(left, node)) {
            return ASUK_BinaryLeft;
        }
        return ASUK_BinaryRight;
    }

    // Check for return statement
    if (strcmp(parentType, "return_statement") == 0) {
        return ASUK_ReturnStmtVal;
    }

    return ASUK_None;
}

bool CSTSearcher::isNameOfDeclaration(TSNode node, TSNode parent) {
    TSNode nameChild = ts_node_child_by_field_name(parent, "name", 4);
    if (ts_node_is_null(nameChild)) {
        return false;
    }
    // Direct match or node is a descendant of the name field
    if (ts_node_eq(nameChild, node)) {
        return true;
    }
    // For scoped identifiers, the identifier may be a child of the name field
    uint32_t start = ts_node_start_byte(node);
    uint32_t end = ts_node_end_byte(node);
    uint32_t nameStart = ts_node_start_byte(nameChild);
    uint32_t nameEnd = ts_node_end_byte(nameChild);
    return start >= nameStart && end <= nameEnd;
}

//! Returns the usage of a name in a type annotation, or ASUK_None if the node is not in one
/** @param ancestors the node at a position and its ancestors, from the innermost node

    A name in a type, such as the \c float of <tt>float x = 1.0;</tt> or the \c Item of
    <tt>hash<string, Item> h;</tt>, is the name of a type and not of a variable or a function; its usage is given by
    the outermost type, as types nest in the types of generics and typed hashes.
*/
static ASTSymbolUsageKind get_type_usage_kind(const std::vector<TSNode>& ancestors) {
    // the outermost type node in the ancestors
    size_t outer = ancestors.size();
    for (size_t i = 0; i < ancestors.size(); ++i) {
        if (strcmp(ts_node_type(ancestors[i]), "type") == 0) {
            outer = i;
        }
    }
    if (outer == ancestors.size()) {
        return ASUK_None;
    }
    if (outer + 1 >= ancestors.size()) {
        return ASUK_VarDeclTypeName;
    }
    TSNode type = ancestors[outer];
    TSNode parent = ancestors[outer + 1];
    const char* parentType = ts_node_type(parent);
    if (strcmp(parentType, "cast_expression") == 0) {
        return ASUK_CastType;
    }
    if (strcmp(parentType, "typedef_declaration") == 0) {
        return ASUK_TypedefTypeName;
    }
    // the return type before the name or after "returns"
    TSNode returnType = ts_node_child_by_field_name(parent, "return_type", 11);
    if (!ts_node_is_null(returnType) && ts_node_eq(returnType, type)) {
        return ASUK_FuncReturnType;
    }
    TSNode returns = ts_node_child_by_field_name(parent, "returns", 7);
    if (!ts_node_is_null(returns) && ts_node_eq(returns, type)) {
        return ASUK_ReturnsType;
    }
    // the types of variables, parameters, members and constants
    return ASUK_VarDeclTypeName;
}

CSTSymbolInfo CSTSearcher::findSymbolInfo(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    CSTSymbolInfo si;
    if (!result) {
        return si;
    }

    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return si;
    }

    TSNode node = ancestors[0];
    std::string text = result->getNodeText(node);

    // Walk up to find the nearest declaration context
    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return CSTSymbolInfo();
        }
        const char* type = ts_node_type(ancestors[i]);
        ASTSymbolKind kind = nodeTypeToSymbolKind(type);
        if (kind != ASYK_None) {
            si.kind = kind;
            si.name = text;

            TSPoint start = ts_node_start_point(node);
            TSPoint end = ts_node_end_point(node);
            si.startLine = start.row;
            si.startCol = start.column;
            si.endLine = end.row;
            si.endCol = end.column;

            // Determine usage kind from the innermost node's relationship to its parent; a name in a type is the
            // name of a type in any declaration
            if (i > 0) {
                si.usage = get_type_usage_kind(ancestors);
                if (si.usage == ASUK_None) {
                    si.usage = determineUsageKind(ancestors[0], ancestors[1]);
                }
            }
            // If the node itself is a declaration, get the name from the declaration
            if (i == 0) {
                std::string declName = getNodeName(ancestors[0], result);
                if (!declName.empty()) {
                    si.name = declName;
                }
            }
            return si;
        }
    }

    // No declaration found, but we still have node info
    si.name = text;
    TSPoint start = ts_node_start_point(node);
    TSPoint end = ts_node_end_point(node);
    si.startLine = start.row;
    si.startCol = start.column;
    si.endLine = end.row;
    si.endCol = end.column;

    // Try to determine usage from parent
    si.usage = get_type_usage_kind(ancestors);
    if (si.usage == ASUK_None && ancestors.size() >= 2) {
        si.usage = determineUsageKind(ancestors[0], ancestors[1]);
    }

    return si;
}

// --------------------------------------------------------------------------
// Find references
// --------------------------------------------------------------------------

bool CSTSearcher::isIdentifierLikeNode(const char* type) {
    return strcmp(type, "identifier") == 0
        || strcmp(type, "scoped_identifier") == 0
        || strcmp(type, "streaming_keyword_identifier") == 0;
}

void CSTSearcher::collectIdentifierRefs(
    TSNode root,
    const AstParseResult* result,
    const std::string& name,
    std::vector<TSNode>* vec,
    std::vector<TSNode>* parents,
    CSTCancelCheck& cancel) {

    std::vector<TSNode> path;
    cst_walk(root, cancel, [&](const TSTreeCursor*, TSNode node, uint32_t depth) {
        // Check identifier nodes
        if (isIdentifierLikeNode(ts_node_type(node))) {
            if (result->getNodeText(node) == name) {
                vec->push_back(node);
                if (parents) {
                    parents->push_back(depth ? path[depth - 1] : TSNode{});
                }
            }
            return CSTWalkAction::Skip; // Identifiers have no children
        }

        // Walk all children (including unnamed) for thorough coverage
        if (path.size() <= depth) {
            path.resize(depth + 1);
        }
        path[depth] = node;
        return CSTWalkAction::Descend;
    });
}

namespace {

enum class RefTargetKind {
    Local,
    Global,
    Member,
    TopLevel,
    Unresolved,
    HashKey,
    NamedArg,
};

struct RefTarget {
    RefTargetKind kind = RefTargetKind::Unresolved;
    std::string name;
    std::string scope = "global";   // "local", "module", "global"
    std::string ownerClass;         // class/hashdecl name for Member
    std::string enclosingClass;     // enclosing class/out-of-line class for bare Unresolved
    std::string scopedQualifier;    // immediate qualifier before :: for qualified Unresolved
    std::string namespacePath;      // namespace path for Global / TopLevel ("" = root)
    TSNode declIdNode = {};         // exact identifier node of local declaration
    TSNode scopeRoot = {};          // owning scope container for Local
    bool isCallableLocal = false;   // true when Local is inside a callable (strictly single-file)
    bool isPrivateInternal = false;
    bool isPublic = false;
    bool isHashdeclMember = false;
    bool isFunction = false;
};

static bool is_non_closure_callable_type(const char* t) {
    return strcmp(t, "function_declaration") == 0
        || strcmp(t, "method_declaration") == 0
        || strcmp(t, "constructor_declaration") == 0
        || strcmp(t, "destructor_declaration") == 0;
}

static bool is_callable_type(const char* t) {
    return is_non_closure_callable_type(t) || strcmp(t, "closure_expression") == 0;
}

static bool is_scope_container_type(const char* t) {
    return strcmp(t, "source_file") == 0
        || strcmp(t, "namespace_declaration") == 0
        || strcmp(t, "block") == 0
        || is_callable_type(t)
        || strcmp(t, "for_statement") == 0
        || strcmp(t, "foreach_statement") == 0
        || strcmp(t, "if_statement") == 0
        || strcmp(t, "while_statement") == 0
        || strcmp(t, "catch_clause") == 0
        || strcmp(t, "switch_statement") == 0
        || strcmp(t, "try_statement") == 0;
}

static bool is_block_or_callable_type(const char* t) {
    return strcmp(t, "block") == 0
        || is_callable_type(t)
        || strcmp(t, "for_statement") == 0
        || strcmp(t, "foreach_statement") == 0
        || strcmp(t, "if_statement") == 0
        || strcmp(t, "while_statement") == 0
        || strcmp(t, "catch_clause") == 0
        || strcmp(t, "switch_statement") == 0
        || strcmp(t, "try_statement") == 0;
}

static bool is_literal_hash_key_from_path(const TSNode* path, size_t len) {
    if (len < 3) {
        return false;
    }
    TSNode parent = path[len - 2];
    TSNode grand = path[len - 3];
    if (strcmp(ts_node_type(parent), "primary_expression") != 0
            || strcmp(ts_node_type(grand), "hash_entry") != 0) {
        return false;
    }
    TSNode keyField = ts_node_child_by_field_name(grand, "key", 3);
    return !ts_node_is_null(keyField) && ts_node_eq(keyField, parent);
}

static bool is_literal_hash_key_ancestors(const std::vector<TSNode>& ancestors) {
    if (ancestors.size() < 3) {
        return false;
    }
    TSNode parent = ancestors[1];
    TSNode grand = ancestors[2];
    if (strcmp(ts_node_type(parent), "primary_expression") != 0
            || strcmp(ts_node_type(grand), "hash_entry") != 0) {
        return false;
    }
    TSNode keyField = ts_node_child_by_field_name(grand, "key", 3);
    return !ts_node_is_null(keyField) && ts_node_eq(keyField, parent);
}

static bool is_named_arg_label(TSNode node, TSNode parent) {
    if (ts_node_is_null(parent) || strcmp(ts_node_type(parent), "named_argument") != 0) {
        return false;
    }
    TSNode nameField = ts_node_child_by_field_name(parent, "name", 4);
    return !ts_node_is_null(nameField) && ts_node_eq(nameField, node);
}

static bool is_member_access_rhs(TSNode node, TSNode parent) {
    if (ts_node_is_null(parent) || strcmp(ts_node_type(parent), "member_expression") != 0) {
        return false;
    }
    TSNode memberField = ts_node_child_by_field_name(parent, "member", 6);
    return !ts_node_is_null(memberField) && ts_node_eq(memberField, node);
}

static bool is_callable_use(const TSNode* path, size_t len) {
    size_t idx = len - 1;
    while (idx > 0) {
        TSNode parent = path[idx - 1];
        const char* pt = ts_node_type(parent);
        if (strcmp(pt, "scoped_identifier") == 0 || strcmp(pt, "generic_scoped_identifier") == 0
                || strcmp(pt, "generic_type") == 0 || strcmp(pt, "primary_expression") == 0) {
            --idx;
            continue;
        }
        if (strcmp(pt, "call_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(parent, "function", 8);
            return !ts_node_is_null(fn) && ts_node_eq(fn, path[idx]);
        }
        return false;
    }
    return false;
}

static std::string trim_type_modifiers(std::string s) {
    auto isWs = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    size_t b = 0, e = s.size();
    while (b < e && isWs(s[b])) ++b;
    while (e > b && isWs(s[e - 1])) --e;
    if (b < e && s[b] == '*') ++b;
    if (e > b && s[e - 1] == '!') --e;
    while (b < e && isWs(s[b])) ++b;
    while (e > b && isWs(s[e - 1])) --e;
    return s.substr(b, e - b);
}

static std::string strip_simple_type_name(const std::string& raw, bool* outIsHashdecl = nullptr) {
    std::string t = trim_type_modifiers(raw);
    if (t.size() > 6 && t.compare(0, 5, "hash<") == 0 && t.back() == '>') {
        std::string inner = trim_type_modifiers(t.substr(5, t.size() - 6));
        if (inner.find(',') != std::string::npos) return std::string();
        if (outIsHashdecl) *outIsHashdecl = true;
        t = std::move(inner);
    } else if (t.size() > 8 && t.compare(0, 7, "object<") == 0 && t.back() == '>') {
        t = trim_type_modifiers(t.substr(7, t.size() - 8));
    } else {
        size_t lt = t.find('<');
        if (lt != std::string::npos) t = trim_type_modifiers(t.substr(0, lt));
    }
    size_t colons = t.rfind("::");
    if (colons != std::string::npos) t = trim_type_modifiers(t.substr(colons + 2));
    static const std::unordered_set<std::string> builtins = {
        "auto", "any", "void", "nothing", "null", "int", "float", "number", "bool", "string",
        "date", "binary", "list", "hash", "object", "code", "closure", "callref", "reference",
        "data", "timeout", "softint", "softfloat", "softnumber", "softbool", "softstring",
        "softdate", "softlist", "softbinary", "int8", "int16", "int32", "int64",
    };
    return (t.empty() || builtins.count(t)) ? std::string() : t;
}

static bool is_leaf_identifier_node(const char* type) {
    return strcmp(type, "identifier") == 0 || strcmp(type, "streaming_keyword_identifier") == 0;
}

static bool is_last_named_child(TSNode node, TSNode parent) {
    TSNode last = make_null_node();
    TSTreeCursor c = ts_tree_cursor_new(parent);
    if (ts_tree_cursor_goto_first_child(&c)) {
        do {
            TSNode ch = ts_tree_cursor_current_node(&c);
            if (ts_node_is_named(ch)) {
                last = ch;
            }
        } while (ts_tree_cursor_goto_next_sibling(&c));
    }
    ts_tree_cursor_delete(&c);
    return !ts_node_is_null(last) && ts_node_eq(last, node);
}

static void extract_scoped_qualifiers(TSNode scopedNode, const AstParseResult* res,
        bool& leadingColons, std::string& fullQual, std::string& immediateQual) {
    leadingColons = false;
    fullQual.clear();
    immediateQual.clear();
    std::string text = res->getNodeText(scopedNode);
    if (text.size() >= 2 && text[0] == ':' && text[1] == ':') {
        leadingColons = true;
    }
    size_t lastSep = text.rfind("::");
    if (lastSep == std::string::npos) {
        return;
    }
    size_t start = leadingColons ? 2 : 0;
    if (lastSep > start) {
        fullQual = text.substr(start, lastSep - start);
        size_t prevSep = fullQual.rfind("::");
        std::string rawImm = (prevSep == std::string::npos) ? fullQual : fullQual.substr(prevSep + 2);
        size_t lt = rawImm.find('<');
        if (lt != std::string::npos) rawImm.resize(lt);
        immediateQual = trim_type_modifiers(std::move(rawImm));
    }
}

static std::string combine_ns_path(const std::string& ancNs, bool leadingColons, const std::string& fullQual) {
    if (leadingColons) return fullQual;
    if (ancNs.empty()) return fullQual;
    if (fullQual.empty()) return ancNs;
    return ancNs + "::" + fullQual;
}

static TSNode unwrap_expr_node(TSNode n) {
    for (int d = 0; d < 8 && !ts_node_is_null(n); ++d) {
        const char* nt = ts_node_type(n);
        if (strcmp(nt, "primary_expression") != 0 && strcmp(nt, "parenthesized_expression") != 0) break;
        TSTreeCursor c = ts_tree_cursor_new(n);
        TSNode inner = make_null_node();
        if (ts_tree_cursor_goto_first_child(&c)) {
            do {
                TSNode ch = ts_tree_cursor_current_node(&c);
                if (ts_node_is_named(ch)) { inner = ch; break; }
            } while (ts_tree_cursor_goto_next_sibling(&c));
        }
        ts_tree_cursor_delete(&c);
        if (ts_node_is_null(inner)) break;
        n = inner;
    }
    return n;
}

static std::string extract_hash_literal_cast_type(const TSNode* path, size_t len, const AstParseResult* res) {
    if (len < 5 || strcmp(ts_node_type(path[len - 4]), "hash_literal") != 0) {
        return std::string();
    }
    size_t childIdx = len - 4;
    for (size_t i = childIdx; i-- > 0;) {
        const char* t = ts_node_type(path[i]);
        if (strcmp(t, "cast_expression") == 0) {
            TSNode vf = ts_node_child_by_field_name(path[i], "value", 5);
            if (ts_node_is_null(vf) || !ts_node_eq(vf, path[childIdx])) {
                return std::string();
            }
            TSNode tf = ts_node_child_by_field_name(path[i], "type", 4);
            return ts_node_is_null(tf) ? std::string() : strip_simple_type_name(res->getNodeText(tf));
        }
        if (strcmp(t, "primary_expression") == 0 || strcmp(t, "parenthesized_expression") == 0) {
            childIdx = i;
            continue;
        }
        break;
    }
    return std::string();
}

static void collect_class_member_types(TSNode classNode, const AstParseResult* res, CSTCancelCheck& cancel,
        std::unordered_map<std::string, std::string>& outTypes) {
    auto addMem = [&](TSNode m) {
        if (strcmp(ts_node_type(m), "member_declaration") != 0) return;
        TSNode tf = ts_node_child_by_field_name(m, "type", 4);
        TSNode nf = ts_node_child_by_field_name(m, "name", 4);
        if (!ts_node_is_null(tf) && !ts_node_is_null(nf)) {
            std::string bt = strip_simple_type_name(res->getNodeText(tf));
            if (!bt.empty()) outTypes[res->getNodeText(nf)] = std::move(bt);
        }
    };
    TSTreeCursor c = ts_tree_cursor_new(classNode);
    if (ts_tree_cursor_goto_first_child(&c)) {
        do {
            if (cancel()) break;
            TSNode ch = ts_tree_cursor_current_node(&c);
            if (strcmp(ts_node_type(ch), "member_group") == 0) {
                TSTreeCursor mc = ts_tree_cursor_new(ch);
                if (ts_tree_cursor_goto_first_child(&mc)) {
                    do { addMem(ts_tree_cursor_current_node(&mc)); } while (ts_tree_cursor_goto_next_sibling(&mc));
                }
                ts_tree_cursor_delete(&mc);
            } else {
                addMem(ch);
            }
        } while (ts_tree_cursor_goto_next_sibling(&c));
    }
    ts_tree_cursor_delete(&c);
}

struct VarTypeEntry {
    uint32_t scopeDepth;
    uint32_t activeAfterByte;
    std::string varName;
    std::string typeName; //!< empty string acts as a shadowing sentinel (e.g. `auto x` shadowing outer `Base x`)
    bool isHashdecl = false;
    bool isGlobal = false;
};

static std::string get_storage_keyword(TSNode declNode, const AstParseResult* result, CSTCancelCheck& cancel);

static void record_var_type_decl(TSNode declNode, uint32_t scopeDepth, const AstParseResult* res,
        CSTCancelCheck& cancel, std::vector<VarTypeEntry>& varTypes) {
    const char* dt = ts_node_type(declNode);
    if (strcmp(dt, "list_assignment") == 0) {
        std::string kw = get_storage_keyword(declNode, res, cancel);
        bool hasStorageKw = (kw == "my" || kw == "our" || kw == "thread_local");
        bool isGlob = (kw == "our" || kw == "thread_local");
        uint32_t afterByte = ts_node_end_byte(declNode);
        bool hasPendingType = false;
        bool pendingHd = false;
        std::string pendingType;
        TSTreeCursor c = ts_tree_cursor_new(declNode);
        if (ts_tree_cursor_goto_first_child(&c)) {
            do {
                if (cancel()) break;
                TSNode ch = ts_tree_cursor_current_node(&c);
                const char* ct = ts_node_type(ch);
                if (strcmp(ct, ")") == 0) break;
                if (strcmp(ct, "type") == 0) {
                    pendingHd = false;
                    pendingType = strip_simple_type_name(res->getNodeText(ch), &pendingHd);
                    hasPendingType = true;
                } else if (is_leaf_identifier_node(ct)) {
                    if (hasStorageKw || hasPendingType) {
                        varTypes.push_back({scopeDepth, afterByte, res->getNodeText(ch),
                            hasPendingType ? pendingType : std::string(),
                            hasPendingType && pendingHd, isGlob});
                    }
                    hasPendingType = false;
                    pendingType.clear();
                    pendingHd = false;
                } else if (ts_node_is_named(ch)) {
                    hasPendingType = false;
                    pendingType.clear();
                    pendingHd = false;
                }
            } while (ts_tree_cursor_goto_next_sibling(&c));
        }
        ts_tree_cursor_delete(&c);
        return;
    }

    TSNode tf = ts_node_child_by_field_name(declNode, "type", 4);
    bool isHd = false;
    std::string bt = ts_node_is_null(tf) ? std::string() : strip_simple_type_name(res->getNodeText(tf), &isHd);

    const char* field = nullptr;
    if (strcmp(dt, "parameter") == 0 || strcmp(dt, "conditional_declaration") == 0) field = "name";
    else if (strcmp(dt, "foreach_statement") == 0) field = "variable";
    else if (strcmp(dt, "catch_clause") == 0) field = "parameter";
    if (field) {
        TSNode nf = ts_node_child_by_field_name(declNode, field, strlen(field));
        if (!ts_node_is_null(nf)) {
            uint32_t afterByte = ts_node_end_byte(nf);
            if (strcmp(dt, "foreach_statement") == 0) {
                TSNode bf = ts_node_child_by_field_name(declNode, "body", 4);
                if (!ts_node_is_null(bf)) afterByte = ts_node_start_byte(bf);
            }
            varTypes.push_back({scopeDepth, afterByte, res->getNodeText(nf), std::move(bt), isHd, false});
        }
    } else if (strcmp(dt, "local_variable_declaration") == 0 || strcmp(dt, "global_variable_declaration") == 0) {
        bool isGlob = false;
        if (strcmp(dt, "global_variable_declaration") == 0) {
            std::string kw = get_storage_keyword(declNode, res, cancel);
            isGlob = (kw == "our" || kw == "thread_local");
        }
        uint32_t afterByte = ts_node_end_byte(declNode);
        TSTreeCursor c = ts_tree_cursor_new(declNode);
        if (ts_tree_cursor_goto_first_child(&c)) {
            do {
                if (cancel()) break;
                TSNode ch = ts_tree_cursor_current_node(&c);
                if (strcmp(ts_node_type(ch), "variable_declarator") == 0) {
                    TSNode nf = ts_node_child_by_field_name(ch, "name", 4);
                    if (!ts_node_is_null(nf)) {
                        varTypes.push_back({scopeDepth, afterByte, res->getNodeText(nf), bt, isHd, isGlob});
                    }
                }
            } while (ts_tree_cursor_goto_next_sibling(&c));
        }
        ts_tree_cursor_delete(&c);
    }
}

static std::string resolve_receiver_type_from_node(TSNode objNode, uint32_t useByte, const AstParseResult* res,
        const std::vector<VarTypeEntry>& varTypes, const std::string& curClass,
        const std::unordered_map<std::string, std::string>* curMemberTypes,
        bool* outIsHashdecl = nullptr, uint32_t minLocalDepth = 0) {
    TSNode u = unwrap_expr_node(objNode);
    if (ts_node_is_null(u)) return std::string();
    const char* ut = ts_node_type(u);
    if (strcmp(ut, "self_expression") == 0) return curClass;
    if (strcmp(ut, "cast_expression") == 0 || strcmp(ut, "new_expression") == 0) {
        TSNode tf = ts_node_child_by_field_name(u, "type", 4);
        return ts_node_is_null(tf) ? std::string() : strip_simple_type_name(res->getNodeText(tf), outIsHashdecl);
    }
    if (CSTSearcher::isIdentifierLikeNode(ut)) {
        std::string vname = res->getNodeText(u);
        if (vname == "self") return curClass;
        for (auto it = varTypes.rbegin(); it != varTypes.rend(); ++it) {
            if (useByte < it->activeAfterByte) continue;
            if (!it->isGlobal && it->scopeDepth < minLocalDepth) continue;
            if (it->varName == vname) {
                if (it->typeName.empty()) return std::string();
                if (outIsHashdecl && it->isHashdecl) *outIsHashdecl = true;
                return it->typeName;
            }
        }
        if (curMemberTypes) {
            auto mit = curMemberTypes->find(vname);
            if (mit != curMemberTypes->end()) return mit->second;
        }
    }
    return std::string();
}

static std::string get_storage_keyword(TSNode declNode, const AstParseResult* result, CSTCancelCheck& cancel) {
    std::string kw;
    cst_for_each_child(declNode, false, cancel, [&](TSNode ch) {
        const char* t = ts_node_type(ch);
        if (strcmp(t, "our") == 0 || strcmp(t, "thread_local") == 0 || strcmp(t, "my") == 0) {
            kw = t;
            return false;
        }
        if (ts_node_is_named(ch) || strcmp(t, "(") == 0) {
            return false;
        }
        return true;
    });
    return kw;
}

static bool has_access_modifier_text(TSNode node, const char* target, const AstParseResult* result,
        CSTCancelCheck& cancel) {
    bool found = false;
    cst_for_each_child(node, true, cancel, [&](TSNode ch) {
        const char* t = ts_node_type(ch);
        if (strcmp(t, "access_modifier") == 0) {
            if (result->getNodeText(ch) == target) {
                found = true;
                return false;
            }
        } else if (strcmp(t, "modifiers") == 0) {
            cst_for_each_child(ch, true, cancel, [&](TSNode mod) {
                if (result->getNodeText(mod) == target) {
                    found = true;
                    return false;
                }
                return true;
            });
            if (found) {
                return false;
            }
        }
        return true;
    });
    return found;
}

static std::string get_out_of_line_class_name(TSNode funcDecl, const AstParseResult* result, CSTCancelCheck& cancel) {
    bool hasSub = false;
    cst_for_each_child(funcDecl, false, cancel, [&](TSNode ch) {
        const char* t = ts_node_type(ch);
        if (strcmp(t, "sub") == 0) {
            hasSub = true;
            return false;
        }
        if (strcmp(t, "parameter_list") == 0) {
            return false;
        }
        return true;
    });
    if (hasSub) {
        return "";
    }
    TSNode nameField = ts_node_child_by_field_name(funcDecl, "name", 4);
    if (ts_node_is_null(nameField) || strcmp(ts_node_type(nameField), "scoped_identifier") != 0) {
        return "";
    }
    std::string full = result->getNodeText(nameField);
    size_t pos = full.rfind("::");
    if (pos == std::string::npos || pos == 0) {
        return "";
    }
    std::string prefix = full.substr(0, pos);
    size_t prev = prefix.rfind("::");
    return prev == std::string::npos ? prefix : prefix.substr(prev + 2);
}

static bool class_declares_direct_member(TSNode classNode, const std::string& targetName,
        const AstParseResult* result, CSTCancelCheck& cancel, TSNode* outDeclNode = nullptr,
        bool* outPrivateInternal = nullptr, bool* outPublic = nullptr) {
    bool found = false;
    auto checkMemberNode = [&](TSNode m, bool groupPrivateInternal, bool groupPublic) {
        const char* mt = ts_node_type(m);
        if (strcmp(mt, "member_declaration") == 0
                || strcmp(mt, "method_declaration") == 0
                || strcmp(mt, "constant_declaration") == 0) {
            TSNode nf = ts_node_child_by_field_name(m, "name", 4);
            if (!ts_node_is_null(nf) && result->getNodeText(nf) == targetName) {
                found = true;
                if (outDeclNode) {
                    *outDeclNode = nf;
                }
                if (outPrivateInternal) {
                    *outPrivateInternal = groupPrivateInternal
                        || has_access_modifier_text(m, "private:internal", result, cancel);
                }
                if (outPublic) {
                    *outPublic = groupPublic
                        || has_access_modifier_text(m, "public", result, cancel)
                        || (!groupPrivateInternal
                            && !has_access_modifier_text(m, "private", result, cancel)
                            && !has_access_modifier_text(m, "private:internal", result, cancel)
                            && !has_access_modifier_text(m, "private:hierarchy", result, cancel));
                }
                return false;
            }
        }
        return true;
    };

    cst_for_each_child(classNode, true, cancel, [&](TSNode ch) {
        const char* ct = ts_node_type(ch);
        if (strcmp(ct, "member_group") == 0) {
            bool gpi = has_access_modifier_text(ch, "private:internal", result, cancel);
            bool gpub = has_access_modifier_text(ch, "public", result, cancel);
            cst_for_each_child(ch, true, cancel, [&](TSNode m) {
                return checkMemberNode(m, gpi, gpub);
            });
            return !found;
        }
        return checkMemberNode(ch, false, false);
    });
    return found;
}

static bool is_list_assignment_decl_name(TSNode node, TSNode parent) {
    if (ts_node_is_null(parent) || strcmp(ts_node_type(parent), "list_assignment") != 0) {
        return false;
    }
    if (!is_leaf_identifier_node(ts_node_type(node))) {
        return false;
    }
    bool hasStorageKw = false;
    bool prevNamedWasType = false;
    bool matched = false;
    bool first = true;
    TSTreeCursor c = ts_tree_cursor_new(parent);
    if (ts_tree_cursor_goto_first_child(&c)) {
        do {
            TSNode ch = ts_tree_cursor_current_node(&c);
            const char* ct = ts_node_type(ch);
            if (first) {
                first = false;
                if (strcmp(ct, "my") == 0 || strcmp(ct, "our") == 0 || strcmp(ct, "thread_local") == 0) {
                    hasStorageKw = true;
                }
            }
            if (strcmp(ct, ")") == 0) {
                break;
            }
            if (ts_node_eq(ch, node)) {
                matched = hasStorageKw || prevNamedWasType;
                break;
            }
            if (ts_node_is_named(ch)) {
                prevNamedWasType = (strcmp(ct, "type") == 0);
            }
        } while (ts_tree_cursor_goto_next_sibling(&c));
    }
    ts_tree_cursor_delete(&c);
    return matched;
}

static bool is_any_decl_name(TSNode node, TSNode parent) {
    if (ts_node_is_null(parent)) {
        return false;
    }
    const char* pt = ts_node_type(parent);
    if (strcmp(pt, "foreach_statement") == 0) {
        TSNode vf = ts_node_child_by_field_name(parent, "variable", 8);
        return !ts_node_is_null(vf) && ts_node_eq(vf, node);
    }
    if (strcmp(pt, "catch_clause") == 0) {
        TSNode pf = ts_node_child_by_field_name(parent, "parameter", 9);
        return !ts_node_is_null(pf) && ts_node_eq(pf, node);
    }
    if (is_list_assignment_decl_name(node, parent)) {
        return true;
    }
    TSNode nameChild = ts_node_child_by_field_name(parent, "name", 4);
    if (ts_node_is_null(nameChild)) {
        return false;
    }
    if (ts_node_eq(nameChild, node)) {
        return true;
    }
    uint32_t start = ts_node_start_byte(node);
    uint32_t end = ts_node_end_byte(node);
    return start >= ts_node_start_byte(nameChild) && end <= ts_node_end_byte(nameChild);
}

static void collect_var_decl_names(TSNode declNode, const std::string& targetName,
        const AstParseResult* result, CSTCancelCheck& cancel,
        std::vector<TSNode>& outIds) {
    const char* dt = ts_node_type(declNode);
    if (strcmp(dt, "parameter") == 0 || strcmp(dt, "conditional_declaration") == 0) {
        TSNode nf = ts_node_child_by_field_name(declNode, "name", 4);
        if (!ts_node_is_null(nf) && result->getNodeText(nf) == targetName) {
            outIds.push_back(nf);
        }
        return;
    }
    if (strcmp(dt, "foreach_statement") == 0) {
        TSNode vf = ts_node_child_by_field_name(declNode, "variable", 8);
        if (!ts_node_is_null(vf) && result->getNodeText(vf) == targetName) {
            outIds.push_back(vf);
        }
        return;
    }
    if (strcmp(dt, "catch_clause") == 0) {
        TSNode pf = ts_node_child_by_field_name(declNode, "parameter", 9);
        if (!ts_node_is_null(pf) && result->getNodeText(pf) == targetName) {
            outIds.push_back(pf);
        }
        return;
    }
    if (strcmp(dt, "local_variable_declaration") == 0 || strcmp(dt, "global_variable_declaration") == 0) {
        cst_for_each_child(declNode, true, cancel, [&](TSNode ch) {
            if (strcmp(ts_node_type(ch), "variable_declarator") == 0) {
                TSNode nf = ts_node_child_by_field_name(ch, "name", 4);
                if (!ts_node_is_null(nf) && result->getNodeText(nf) == targetName) {
                    outIds.push_back(nf);
                }
            }
            return true;
        });
        return;
    }
    if (strcmp(dt, "list_assignment") == 0) {
        cst_for_each_child(declNode, true, cancel, [&](TSNode ch) {
            if (is_list_assignment_decl_name(ch, declNode) && result->getNodeText(ch) == targetName) {
                outIds.push_back(ch);
            }
            return true;
        });
    }
}

struct TargetBinding {
    uint32_t scopeDepth;
    uint32_t activeAfterByte;
    TSNode declIdNode;
    TSNode scopeRoot;
    bool isGlobal;
    bool isCallableLocal;
    std::string globalNsPath;
};

struct ClassFrame {
    uint32_t depth;
    std::string className;
    bool hasMemberTargetName;
    std::unordered_map<std::string, std::string> memberTypes;
};

struct NsFrame {
    uint32_t depth;
    std::string name;
};

static std::string join_ns_stack_prefix(const std::vector<NsFrame>& nsStack, size_t count) {
    std::string out;
    if (count > nsStack.size()) count = nsStack.size();
    for (size_t i = 0; i < count; ++i) {
        if (nsStack[i].name.empty()) continue;
        if (!out.empty()) {
            out += "::";
        }
        out += nsStack[i].name;
    }
    return out;
}

static std::string join_ns_stack(const std::vector<NsFrame>& nsStack) {
    return join_ns_stack_prefix(nsStack, nsStack.size());
}

static bool resolve_bare_binding_in_file(const AstParseResult* result, const std::vector<TSNode>& ancestors,
        const std::string& targetName, TargetBinding& outBinding, CSTCancelCheck& cancel) {
    TSNode cursorNode = ancestors[0];
    uint32_t cursorByte = ts_node_start_byte(cursorNode);

    std::vector<uint32_t> scopeDepths;
    std::vector<TSNode> scopeNodes;
    std::vector<uint32_t> callableBarrierDepths = {0};
    std::vector<TargetBinding> bindings;
    std::vector<NsFrame> nsStack;
    std::vector<uint32_t> blockOrCallableDepths;
    bool found = false;

    cst_walk(result->getRootNode(), cancel,
        [&](const TSTreeCursor*, TSNode node, uint32_t depth) -> CSTWalkAction {
            if (ts_node_start_byte(node) > cursorByte) {
                return CSTWalkAction::Stop;
            }
            const char* type = ts_node_type(node);
            if (depth > 0 && (is_scope_container_type(type) || strcmp(type, "class_declaration") == 0)
                    && ts_node_end_byte(node) <= cursorByte) {
                return CSTWalkAction::Skip;
            }
            if (strcmp(type, "namespace_declaration") == 0) {
                TSNode nf = ts_node_child_by_field_name(node, "name", 4);
                nsStack.push_back({depth, ts_node_is_null(nf) ? std::string() : result->getNodeText(nf)});
            }
            if (is_scope_container_type(type)) {
                scopeDepths.push_back(depth);
                scopeNodes.push_back(node);
            }
            if (is_non_closure_callable_type(type)) {
                callableBarrierDepths.push_back(depth);
            }
            if (is_block_or_callable_type(type)) {
                blockOrCallableDepths.push_back(depth);
            }

            if (strcmp(type, "parameter") == 0 || strcmp(type, "foreach_statement") == 0
                    || strcmp(type, "catch_clause") == 0 || strcmp(type, "conditional_declaration") == 0
                    || strcmp(type, "local_variable_declaration") == 0
                    || strcmp(type, "global_variable_declaration") == 0
                    || strcmp(type, "list_assignment") == 0) {
                std::vector<TSNode> ids;
                collect_var_decl_names(node, targetName, result, cancel, ids);
                if (!ids.empty() && !scopeDepths.empty()) {
                    bool isGlob = false;
                    std::string nsPath;
                    if (strcmp(type, "global_variable_declaration") == 0 || strcmp(type, "list_assignment") == 0) {
                        std::string kw = get_storage_keyword(node, result, cancel);
                        if (kw == "our" || kw == "thread_local") {
                            isGlob = true;
                            nsPath = !blockOrCallableDepths.empty() ? std::string() : join_ns_stack(nsStack);
                        }
                    }
                    uint32_t activeAfter;
                    if (strcmp(type, "foreach_statement") == 0) {
                        TSNode bf = ts_node_child_by_field_name(node, "body", 4);
                        activeAfter = !ts_node_is_null(bf) ? ts_node_start_byte(bf) : ts_node_end_byte(ids.back());
                    } else if (strcmp(type, "parameter") == 0 || strcmp(type, "catch_clause") == 0) {
                        activeAfter = ts_node_end_byte(ids.back());
                    } else {
                        activeAfter = ts_node_end_byte(node);
                    }
                    bindings.push_back({
                        scopeDepths.back(),
                        activeAfter,
                        ids.back(),
                        scopeNodes.back(),
                        isGlob,
                        !isGlob && !ts_node_eq(scopeNodes.back(), result->getRootNode()),
                        nsPath,
                    });
                }
            }

            if (ts_node_eq(node, cursorNode)) {
                uint32_t minLocalDepth = callableBarrierDepths.back();
                for (auto it = bindings.rbegin(); it != bindings.rend(); ++it) {
                    if (cursorByte < it->activeAfterByte) continue;
                    if (!it->isGlobal && it->scopeDepth < minLocalDepth) continue;
                    outBinding = *it;
                    found = true;
                    break;
                }
                return CSTWalkAction::Stop;
            }
            return CSTWalkAction::Descend;
        },
        [&](TSNode, uint32_t depth) {
            while (!bindings.empty() && bindings.back().scopeDepth == depth) {
                bindings.pop_back();
            }
            if (!scopeDepths.empty() && scopeDepths.back() == depth) {
                scopeDepths.pop_back();
                scopeNodes.pop_back();
            }
            if (callableBarrierDepths.size() > 1 && callableBarrierDepths.back() == depth) {
                callableBarrierDepths.pop_back();
            }
            if (!nsStack.empty() && nsStack.back().depth == depth) {
                nsStack.pop_back();
            }
            if (!blockOrCallableDepths.empty() && blockOrCallableDepths.back() == depth) {
                blockOrCallableDepths.pop_back();
            }
        });

    return found;
}

static bool classify_reference_target(const AstParseResult* result, uint32_t line, uint32_t col,
        RefTarget& target, CSTCancelCheck& cancel) {
    if (!result) {
        return false;
    }
    if (qore_check_cancel(cancel.getSink(), "searching an astparser syntax tree")) {
        return false;
    }
    TSNode node = CSTSearcher::findNodeAtPosition(result, line, col);
    if (ts_node_is_null(node) || !CSTSearcher::isIdentifierLikeNode(ts_node_type(node))) {
        return false;
    }
    std::string name = result->getNodeText(node);
    if (name.empty()) {
        return false;
    }
    std::vector<TSNode> ancestors = CSTSearcher::findNodeAndParents(result, line, col, cancel);
    if (cancel.failed() || ancestors.empty()) {
        return false;
    }

    target.name = name;

    if (is_literal_hash_key_ancestors(ancestors)) {
        std::vector<TSNode> revPath(ancestors.rbegin(), ancestors.rend());
        std::string castType = extract_hash_literal_cast_type(revPath.data(), revPath.size(), result);
        if (!castType.empty()) {
            target.kind = RefTargetKind::Member;
            target.ownerClass = std::move(castType);
            target.isHashdeclMember = true;
            target.isPublic = true;
            target.scope = "global";
            return true;
        }
        target.kind = RefTargetKind::HashKey;
        target.scope = "local";
        return true;
    }

    if (ancestors.size() >= 2 && is_named_arg_label(ancestors[0], ancestors[1])) {
        target.kind = RefTargetKind::NamedArg;
        target.scope = "local";
        return true;
    }

    if (ancestors.size() >= 2 && is_member_access_rhs(ancestors[0], ancestors[1])) {
        target.kind = RefTargetKind::Member;
        target.scope = "global";
        target.isPublic = true;
        TSNode objNode = ts_node_child_by_field_name(ancestors[1], "object", 6);
        std::string curClass;
        std::unordered_map<std::string, std::string> curMemberTypes;
        for (size_t i = 2; i < ancestors.size(); ++i) {
            const char* at = ts_node_type(ancestors[i]);
            if (strcmp(at, "class_declaration") == 0) {
                TSNode cf = ts_node_child_by_field_name(ancestors[i], "name", 4);
                if (!ts_node_is_null(cf)) curClass = strip_simple_type_name(result->getNodeText(cf));
                collect_class_member_types(ancestors[i], result, cancel, curMemberTypes);
                break;
            }
            if (strcmp(at, "function_declaration") == 0) {
                curClass = get_out_of_line_class_name(ancestors[i], result, cancel);
                if (!curClass.empty()) break;
            }
        }
        TSNode u = unwrap_expr_node(objNode);
        std::vector<VarTypeEntry> localTypes;
        uint32_t recvMinLocalDepth = 0;
        if (!ts_node_is_null(u) && CSTSearcher::isIdentifierLikeNode(ts_node_type(u))) {
            uint32_t objByte = ts_node_start_byte(u);
            std::vector<uint32_t> sds;
            std::vector<uint32_t> cbars = {0};
            cst_walk(result->getRootNode(), cancel,
                [&](const TSTreeCursor*, TSNode n, uint32_t d) -> CSTWalkAction {
                    if (ts_node_start_byte(n) > objByte) return CSTWalkAction::Stop;
                    const char* nt = ts_node_type(n);
                    if (d > 0 && (is_scope_container_type(nt) || strcmp(nt, "class_declaration") == 0)
                            && ts_node_end_byte(n) <= objByte) {
                        return CSTWalkAction::Skip;
                    }
                    if (is_scope_container_type(nt)) sds.push_back(d);
                    if (is_non_closure_callable_type(nt)) cbars.push_back(d);
                    if (!sds.empty()) record_var_type_decl(n, sds.back(), result, cancel, localTypes);
                    if (ts_node_eq(n, u)) {
                        recvMinLocalDepth = cbars.back();
                        return CSTWalkAction::Stop;
                    }
                    return CSTWalkAction::Descend;
                },
                [&](TSNode n, uint32_t d) {
                    if (ts_node_end_byte(n) <= objByte) {
                        while (!localTypes.empty() && localTypes.back().scopeDepth == d) localTypes.pop_back();
                    }
                    if (!sds.empty() && sds.back() == d) sds.pop_back();
                    if (cbars.size() > 1 && cbars.back() == d) cbars.pop_back();
                });
        }
        target.ownerClass = resolve_receiver_type_from_node(objNode, ts_node_start_byte(ancestors[0]),
            result, localTypes, curClass, curClass.empty() ? nullptr : &curMemberTypes,
            &target.isHashdeclMember, recvMinLocalDepth);
        return true;
    }

    auto computeAncNs = [&](size_t fromIdx) -> std::string {
        std::vector<std::string> parts;
        for (size_t i = ancestors.size(); i-- > fromIdx;) {
            if (strcmp(ts_node_type(ancestors[i]), "namespace_declaration") == 0) {
                TSNode nf = ts_node_child_by_field_name(ancestors[i], "name", 4);
                if (!ts_node_is_null(nf)) {
                    parts.push_back(result->getNodeText(nf));
                }
            }
        }
        std::string out;
        for (const auto& p : parts) {
            if (!out.empty()) {
                out += "::";
            }
            out += p;
        }
        return out;
    };

    auto hasBlockOrCallableAncestor = [&](size_t fromIdx) -> bool {
        for (size_t i = fromIdx; i < ancestors.size(); ++i) {
            if (is_block_or_callable_type(ts_node_type(ancestors[i]))) {
                return true;
            }
        }
        return false;
    };

    auto nearestScopeRoot = [&](size_t fromIdx) -> TSNode {
        for (size_t i = fromIdx; i < ancestors.size(); ++i) {
            if (is_scope_container_type(ts_node_type(ancestors[i]))) {
                return ancestors[i];
            }
        }
        return result->getRootNode();
    };

    // Handle identifiers inside scoped_identifier / generic_scoped_identifier before declaration/local checks
    size_t declNameIdx = 0;
    bool inScoped = false;
    bool scopedLeadingColons = false;
    std::string scopedFullQual;
    std::string scopedImmQual;
    if (ancestors.size() >= 2) {
        const char* p1 = ts_node_type(ancestors[1]);
        if (strcmp(p1, "scoped_identifier") == 0 || strcmp(p1, "generic_scoped_identifier") == 0) {
            inScoped = true;
            if (!is_last_named_child(ancestors[0], ancestors[1])) {
                // Qualifier segment (namespace/class/enum name): never a local variable or declaration of itself
                target.kind = RefTargetKind::Unresolved;
                target.scope = "global";
                return true;
            }
            extract_scoped_qualifiers(ancestors[1], result, scopedLeadingColons, scopedFullQual, scopedImmQual);
            declNameIdx = 1;
        }
    }

    if (ancestors.size() >= declNameIdx + 2
            && is_any_decl_name(ancestors[declNameIdx], ancestors[declNameIdx + 1])) {
        size_t parentIdx = declNameIdx + 1;
        TSNode parent = ancestors[parentIdx];
        const char* pt = ts_node_type(parent);

        if (strcmp(pt, "parameter") == 0) {
            target.kind = RefTargetKind::Local;
            target.declIdNode = ancestors[0];
            target.scopeRoot = nearestScopeRoot(parentIdx + 1);
            target.isCallableLocal = true;
            target.scope = "local";
            return true;
        }
        if (strcmp(pt, "foreach_statement") == 0 || strcmp(pt, "catch_clause") == 0) {
            target.kind = RefTargetKind::Local;
            target.declIdNode = ancestors[0];
            target.scopeRoot = parent;
            target.isCallableLocal = !ts_node_eq(target.scopeRoot, result->getRootNode());
            target.scope = target.isCallableLocal ? "local" : "global";
            return true;
        }
        if (strcmp(pt, "conditional_declaration") == 0) {
            target.kind = RefTargetKind::Local;
            target.declIdNode = ancestors[0];
            target.scopeRoot = nearestScopeRoot(parentIdx + 1);
            target.isCallableLocal = !ts_node_eq(target.scopeRoot, result->getRootNode());
            target.scope = target.isCallableLocal ? "local" : "global";
            return true;
        }
        if (strcmp(pt, "variable_declarator") == 0 && ancestors.size() >= parentIdx + 2) {
            TSNode decl = ancestors[parentIdx + 1];
            const char* dt = ts_node_type(decl);
            if (strcmp(dt, "global_variable_declaration") == 0) {
                std::string kw = get_storage_keyword(decl, result, cancel);
                if (kw == "our" || kw == "thread_local") {
                    target.kind = RefTargetKind::Global;
                    std::string ancNs = hasBlockOrCallableAncestor(parentIdx + 2)
                        ? std::string() : computeAncNs(parentIdx + 2);
                    target.namespacePath = inScoped
                        ? combine_ns_path(ancNs, scopedLeadingColons, scopedFullQual) : ancNs;
                    target.scope = "global";
                    return true;
                }
            }
            target.kind = RefTargetKind::Local;
            target.declIdNode = ancestors[0];
            target.scopeRoot = nearestScopeRoot(parentIdx + 2);
            target.isCallableLocal = !ts_node_eq(target.scopeRoot, result->getRootNode());
            target.scope = target.isCallableLocal ? "local" : "global";
            return true;
        }
        if (strcmp(pt, "list_assignment") == 0) {
            std::string kw = get_storage_keyword(parent, result, cancel);
            if (kw == "our" || kw == "thread_local") {
                target.kind = RefTargetKind::Global;
                target.namespacePath = hasBlockOrCallableAncestor(parentIdx + 1)
                    ? std::string() : computeAncNs(parentIdx + 1);
                target.scope = "global";
                return true;
            }
            target.kind = RefTargetKind::Local;
            target.declIdNode = ancestors[0];
            target.scopeRoot = nearestScopeRoot(parentIdx + 1);
            target.isCallableLocal = !ts_node_eq(target.scopeRoot, result->getRootNode());
            target.scope = target.isCallableLocal ? "local" : "global";
            return true;
        }
        if (strcmp(pt, "member_declaration") == 0 || strcmp(pt, "method_declaration") == 0
                || strcmp(pt, "hashdecl_member") == 0
                || (strcmp(pt, "constant_declaration") == 0 && ancestors.size() >= parentIdx + 2
                    && (strcmp(ts_node_type(ancestors[parentIdx + 1]), "class_declaration") == 0
                        || strcmp(ts_node_type(ancestors[parentIdx + 1]), "member_group") == 0))) {
            target.kind = RefTargetKind::Member;
            target.isHashdeclMember = (strcmp(pt, "hashdecl_member") == 0);
            bool pi = has_access_modifier_text(parent, "private:internal", result, cancel);
            bool pub = has_access_modifier_text(parent, "public", result, cancel);
            bool priv = has_access_modifier_text(parent, "private", result, cancel)
                || has_access_modifier_text(parent, "private:hierarchy", result, cancel);
            for (size_t i = parentIdx + 1; i < ancestors.size(); ++i) {
                const char* at = ts_node_type(ancestors[i]);
                if (strcmp(at, "member_group") == 0) {
                    if (has_access_modifier_text(ancestors[i], "private:internal", result, cancel)) {
                        pi = true;
                    }
                    if (has_access_modifier_text(ancestors[i], "public", result, cancel)) {
                        pub = true;
                    }
                    if (has_access_modifier_text(ancestors[i], "private", result, cancel)
                            || has_access_modifier_text(ancestors[i], "private:hierarchy", result, cancel)) {
                        priv = true;
                    }
                } else if (strcmp(at, "class_declaration") == 0 || strcmp(at, "hashdecl_declaration") == 0) {
                    TSNode cf = ts_node_child_by_field_name(ancestors[i], "name", 4);
                    if (!ts_node_is_null(cf)) {
                        target.ownerClass = strip_simple_type_name(result->getNodeText(cf));
                    }
                    break;
                }
            }
            target.isPrivateInternal = pi;
            target.isPublic = target.isHashdeclMember || pub || (!pi && !priv);
            target.scope = pi ? "module" : "global";
            return true;
        }
        if (strcmp(pt, "function_declaration") == 0) {
            std::string oolClass = get_out_of_line_class_name(parent, result, cancel);
            if (!oolClass.empty()) {
                target.kind = RefTargetKind::Member;
                target.ownerClass = oolClass;
                target.isPublic = true;
                target.scope = "global";
                return true;
            }
        }
        if (CSTSearcher::isDeclarationNode(pt)) {
            target.kind = RefTargetKind::TopLevel;
            target.isFunction = (strcmp(pt, "function_declaration") == 0);
            std::string ancNs = computeAncNs(parentIdx + 1);
            target.namespacePath = inScoped
                ? combine_ns_path(ancNs, scopedLeadingColons, scopedFullQual) : ancNs;
            target.scope = "global";
            return true;
        }
    }

    // Qualified non-declaration reference (e.g. Ns::x, ::x, Foo::bar()): never binds to a local variable
    if (inScoped) {
        target.kind = RefTargetKind::Unresolved;
        target.scopedQualifier = scopedImmQual;
        target.scope = "global";
        return true;
    }

    TargetBinding b;
    if (resolve_bare_binding_in_file(result, ancestors, name, b, cancel)) {
        if (cancel.failed()) {
            return false;
        }
        if (b.isGlobal) {
            target.kind = RefTargetKind::Global;
            target.namespacePath = b.globalNsPath;
            target.scope = "global";
            return true;
        }
        target.kind = RefTargetKind::Local;
        target.declIdNode = b.declIdNode;
        target.scopeRoot = b.scopeRoot;
        target.isCallableLocal = b.isCallableLocal;
        target.scope = b.isCallableLocal ? "local" : "global";
        return true;
    }
    if (cancel.failed()) {
        return false;
    }

    for (size_t i = 1; i < ancestors.size(); ++i) {
        const char* at = ts_node_type(ancestors[i]);
        if (strcmp(at, "class_declaration") == 0) {
            bool pi = false;
            bool pub = false;
            TSNode cf = ts_node_child_by_field_name(ancestors[i], "name", 4);
            std::string cname = ts_node_is_null(cf) ? std::string() : strip_simple_type_name(result->getNodeText(cf));
            if (class_declares_direct_member(ancestors[i], name, result, cancel, nullptr, &pi, &pub)) {
                target.kind = RefTargetKind::Member;
                target.ownerClass = std::move(cname);
                target.isPrivateInternal = pi;
                target.isPublic = pub;
                target.scope = pi ? "module" : "global";
                return true;
            }
            target.enclosingClass = std::move(cname);
            break;
        }
        if (strcmp(at, "function_declaration") == 0) {
            std::string oolClass = get_out_of_line_class_name(ancestors[i], result, cancel);
            if (!oolClass.empty()) {
                target.enclosingClass = std::move(oolClass);
                break;
            }
        }
    }

    target.kind = RefTargetKind::Unresolved;
    target.scope = "global";
    return true;
}

static void collect_filtered_refs_in_doc(
        const AstParseResult* docResult,
        const AstParseResult* originResult,
        const std::string& uri,
        const RefTarget& target,
        bool includeDecl,
        std::vector<DefinitionResult>& out,
        CSTCancelCheck& cancel,
        const CSTSearcher::MemberRefContext* memberCtx = nullptr) {
    if (!docResult || cancel.failed()) {
        return;
    }
    if (target.kind == RefTargetKind::HashKey || target.kind == RefTargetKind::NamedArg) {
        return;
    }
    if (target.kind == RefTargetKind::Local && target.isCallableLocal && docResult != originResult) {
        return;
    }

    TSNode walkRoot = (target.kind == RefTargetKind::Local && docResult == originResult
            && !ts_node_is_null(target.scopeRoot))
        ? target.scopeRoot
        : docResult->getRootNode();

    std::vector<TSNode> nodePath;
    std::vector<uint32_t> scopeDepths;
    std::vector<uint32_t> callableBarrierDepths = {0};
    std::vector<TargetBinding> bindings;
    std::vector<VarTypeEntry> varTypes;
    std::vector<ClassFrame> classStack;
    const bool filterMemberOwner = (target.kind == RefTargetKind::Member && !target.ownerClass.empty());
    auto typeMatches = [&](const std::string& t) -> bool {
        return !t.empty() && (t == target.ownerClass || (memberCtx && memberCtx->relatedTypes.count(t)));
    };
    std::vector<NsFrame> nsStack;
    std::vector<uint32_t> blockOrCallableDepths;

    cst_walk(walkRoot, cancel,
        [&](const TSTreeCursor* cursor, TSNode node, uint32_t depth) -> CSTWalkAction {
            nodePath.push_back(node);
            const char* type = ts_node_type(node);

            if (strcmp(type, "namespace_declaration") == 0) {
                TSNode nf = ts_node_child_by_field_name(node, "name", 4);
                nsStack.push_back({depth, ts_node_is_null(nf) ? std::string() : docResult->getNodeText(nf)});
            }
            if (is_scope_container_type(type)) {
                scopeDepths.push_back(depth);
            }
            if (is_non_closure_callable_type(type)) {
                callableBarrierDepths.push_back(depth);
            }
            if (is_block_or_callable_type(type)) {
                blockOrCallableDepths.push_back(depth);
            }
            if (strcmp(type, "class_declaration") == 0 || strcmp(type, "hashdecl_declaration") == 0) {
                TSNode cf = ts_node_child_by_field_name(node, "name", 4);
                std::string cname = ts_node_is_null(cf) ? std::string() : strip_simple_type_name(docResult->getNodeText(cf));
                bool isCls = (strcmp(type, "class_declaration") == 0);
                ClassFrame frame{depth, std::move(cname),
                    isCls ? class_declares_direct_member(node, target.name, docResult, cancel) : false, {}};
                if (filterMemberOwner && isCls) {
                    collect_class_member_types(node, docResult, cancel, frame.memberTypes);
                }
                classStack.push_back(std::move(frame));
            } else if (strcmp(type, "function_declaration") == 0) {
                std::string ool = get_out_of_line_class_name(node, docResult, cancel);
                if (!ool.empty()) {
                    classStack.push_back({depth, std::move(ool), false, {}});
                }
            }

            if (strcmp(type, "parameter") == 0 || strcmp(type, "foreach_statement") == 0
                    || strcmp(type, "catch_clause") == 0 || strcmp(type, "conditional_declaration") == 0
                    || strcmp(type, "local_variable_declaration") == 0
                    || strcmp(type, "global_variable_declaration") == 0
                    || strcmp(type, "list_assignment") == 0) {
                if (filterMemberOwner && !scopeDepths.empty()) {
                    record_var_type_decl(node, scopeDepths.back(), docResult, cancel, varTypes);
                }
                std::vector<TSNode> ids;
                collect_var_decl_names(node, target.name, docResult, cancel, ids);
                if (!ids.empty() && !scopeDepths.empty()) {
                    bool isGlob = false;
                    std::string nsPath;
                    if (strcmp(type, "global_variable_declaration") == 0 || strcmp(type, "list_assignment") == 0) {
                        std::string kw = get_storage_keyword(node, docResult, cancel);
                        if (kw == "our" || kw == "thread_local") {
                            isGlob = true;
                            nsPath = !blockOrCallableDepths.empty() ? std::string() : join_ns_stack(nsStack);
                        }
                    }
                    uint32_t activeAfter;
                    if (strcmp(type, "foreach_statement") == 0) {
                        TSNode bf = ts_node_child_by_field_name(node, "body", 4);
                        activeAfter = !ts_node_is_null(bf) ? ts_node_start_byte(bf) : ts_node_end_byte(ids.back());
                    } else if (strcmp(type, "parameter") == 0 || strcmp(type, "catch_clause") == 0) {
                        activeAfter = ts_node_end_byte(ids.back());
                    } else {
                        activeAfter = ts_node_end_byte(node);
                    }
                    bindings.push_back({
                        scopeDepths.back(),
                        activeAfter,
                        ids.back(),
                        node,
                        isGlob,
                        false,
                        nsPath,
                    });
                }
            }

            if (is_leaf_identifier_node(type)) {
                if (ts_node_end_byte(node) - ts_node_start_byte(node) == target.name.size()
                        && docResult->getNodeText(node) == target.name) {
                    TSNode parent = nodePath.size() >= 2 ? nodePath[nodePath.size() - 2] : make_null_node();
                    const char* parentType = ts_node_is_null(parent) ? "" : ts_node_type(parent);

                    if (strcmp(parentType, "scoped_identifier") == 0
                            || strcmp(parentType, "generic_scoped_identifier") == 0) {
                        bool isRightmost = is_last_named_child(node, parent);
                        if (!isRightmost) {
                            if (target.kind == RefTargetKind::TopLevel || target.kind == RefTargetKind::Unresolved) {
                                out.push_back({node, uri});
                            }
                            return CSTWalkAction::Skip;
                        }
                        bool leadingColons = false;
                        std::string fullQual, immQual;
                        extract_scoped_qualifiers(parent, docResult, leadingColons, fullQual, immQual);
                        TSNode grand = nodePath.size() >= 3 ? nodePath[nodePath.size() - 3] : make_null_node();
                        if (!ts_node_is_null(grand) && is_any_decl_name(parent, grand)) {
                            if (!includeDecl) {
                                return CSTWalkAction::Skip;
                            }
                            const char* gt = ts_node_type(grand);
                            if (strcmp(gt, "function_declaration") == 0) {
                                std::string ool = get_out_of_line_class_name(grand, docResult, cancel);
                                if (!ool.empty()) {
                                    if (target.kind == RefTargetKind::Member
                                            && (!filterMemberOwner || typeMatches(ool))) {
                                        out.push_back({node, uri});
                                    }
                                    return CSTWalkAction::Skip;
                                }
                            } else if (strcmp(gt, "variable_declarator") == 0 && nodePath.size() >= 4) {
                                TSNode gg = nodePath[nodePath.size() - 4];
                                if (strcmp(ts_node_type(gg), "global_variable_declaration") == 0) {
                                    std::string kw = get_storage_keyword(gg, docResult, cancel);
                                    if (kw == "our" || kw == "thread_local") {
                                        std::string ancNs = !blockOrCallableDepths.empty()
                                            ? std::string() : join_ns_stack(nsStack);
                                        std::string declNs = combine_ns_path(ancNs, leadingColons, fullQual);
                                        if ((target.kind == RefTargetKind::Global && declNs == target.namespacePath)
                                                || target.kind == RefTargetKind::Unresolved) {
                                            out.push_back({node, uri});
                                        }
                                        return CSTWalkAction::Skip;
                                    }
                                }
                            }
                            if (target.kind == RefTargetKind::TopLevel) {
                                size_t nsCount = (strcmp(gt, "namespace_declaration") == 0 && !nsStack.empty())
                                    ? nsStack.size() - 1 : nsStack.size();
                                std::string ancNs = join_ns_stack_prefix(nsStack, nsCount);
                                std::string declNs = combine_ns_path(ancNs, leadingColons, fullQual);
                                if (declNs == target.namespacePath) {
                                    out.push_back({node, uri});
                                }
                            } else if (target.kind == RefTargetKind::Unresolved) {
                                out.push_back({node, uri});
                            }
                            return CSTWalkAction::Skip;
                        }
                        // Non-declaration rightmost segment of a scoped_identifier (e.g. Foo::bar, Ns::g, ::g)
                        auto nsMatches = [&](const std::string& targetNs) -> bool {
                            if (leadingColons) return fullQual == targetNs;
                            if (fullQual == targetNs) return true;
                            std::string curNs = join_ns_stack(nsStack);
                            if (!curNs.empty()) {
                                std::string combined = fullQual.empty() ? curNs : (curNs + "::" + fullQual);
                                if (combined == targetNs) return true;
                            }
                            if (!fullQual.empty() && targetNs.size() > fullQual.size() + 2
                                    && targetNs.compare(targetNs.size() - fullQual.size() - 2, 2, "::") == 0
                                    && targetNs.compare(targetNs.size() - fullQual.size(), fullQual.size(), fullQual) == 0) {
                                return true;
                            }
                            return false;
                        };
                        if (target.kind == RefTargetKind::Member) {
                            if (!immQual.empty() && (!filterMemberOwner || typeMatches(immQual))) {
                                out.push_back({node, uri});
                            }
                        } else if (target.kind == RefTargetKind::Global) {
                            if (nsMatches(target.namespacePath)) {
                                out.push_back({node, uri});
                            }
                        } else if (target.kind == RefTargetKind::TopLevel) {
                            if (nsMatches(target.namespacePath)) {
                                out.push_back({node, uri});
                            }
                        } else if (target.kind == RefTargetKind::Unresolved) {
                            out.push_back({node, uri});
                        }
                        return CSTWalkAction::Skip;
                    }

                    if (is_literal_hash_key_from_path(nodePath.data(), nodePath.size())) {
                        if (filterMemberOwner && target.isHashdeclMember
                                && typeMatches(extract_hash_literal_cast_type(nodePath.data(), nodePath.size(), docResult))) {
                            out.push_back({node, uri});
                        }
                        return CSTWalkAction::Skip;
                    }
                    if (is_named_arg_label(node, parent)) {
                        return CSTWalkAction::Skip;
                    }
                    if (is_member_access_rhs(node, parent)) {
                        if (target.kind == RefTargetKind::Member) {
                            if (!filterMemberOwner) {
                                out.push_back({node, uri});
                            } else {
                                TSNode objNode = ts_node_child_by_field_name(parent, "object", 6);
                                std::string curCls = classStack.empty() ? std::string() : classStack.back().className;
                                const auto* curMems = classStack.empty() ? nullptr : &classStack.back().memberTypes;
                                std::string rtype = resolve_receiver_type_from_node(
                                    objNode, ts_node_start_byte(node), docResult, varTypes, curCls, curMems,
                                    nullptr, callableBarrierDepths.back());
                                if (!rtype.empty()) {
                                    if (typeMatches(rtype)) out.push_back({node, uri});
                                } else if (memberCtx && memberCtx->skippedUntyped) {
                                    (*memberCtx->skippedUntyped)[uri]++;
                                }
                            }
                        }
                        return CSTWalkAction::Skip;
                    }
                    if (is_any_decl_name(node, parent)) {
                        if (!includeDecl) {
                            return CSTWalkAction::Skip;
                        }
                        bool isLocalDecl = false;
                        bool isGlobalDecl = false;
                        bool isMemberDecl = false;
                        std::string declGlobalNs;

                        if (strcmp(parentType, "parameter") == 0
                                || strcmp(parentType, "foreach_statement") == 0
                                || strcmp(parentType, "catch_clause") == 0
                                || strcmp(parentType, "conditional_declaration") == 0) {
                            isLocalDecl = true;
                        } else if (strcmp(parentType, "variable_declarator") == 0 && nodePath.size() >= 3) {
                            TSNode grand = nodePath[nodePath.size() - 3];
                            const char* gt = ts_node_type(grand);
                            if (strcmp(gt, "global_variable_declaration") == 0) {
                                std::string kw = get_storage_keyword(grand, docResult, cancel);
                                if (kw == "our" || kw == "thread_local") {
                                    isGlobalDecl = true;
                                    declGlobalNs = !blockOrCallableDepths.empty() ? std::string() : join_ns_stack(nsStack);
                                } else {
                                    isLocalDecl = true;
                                }
                            } else {
                                isLocalDecl = true;
                            }
                        } else if (strcmp(parentType, "list_assignment") == 0) {
                            std::string kw = get_storage_keyword(parent, docResult, cancel);
                            if (kw == "our" || kw == "thread_local") {
                                isGlobalDecl = true;
                                declGlobalNs = !blockOrCallableDepths.empty() ? std::string() : join_ns_stack(nsStack);
                            } else {
                                isLocalDecl = true;
                            }
                        } else if (strcmp(parentType, "member_declaration") == 0
                                || strcmp(parentType, "method_declaration") == 0
                                || strcmp(parentType, "hashdecl_member") == 0
                                || (strcmp(parentType, "constant_declaration") == 0 && !classStack.empty())) {
                            isMemberDecl = true;
                        }

                        if (isLocalDecl) {
                            if (target.kind == RefTargetKind::Local && docResult == originResult
                                    && ts_node_eq(node, target.declIdNode)) {
                                out.push_back({node, uri});
                            }
                        } else if (isGlobalDecl) {
                            if (target.kind == RefTargetKind::Global && declGlobalNs == target.namespacePath) {
                                out.push_back({node, uri});
                            } else if (target.kind == RefTargetKind::Unresolved) {
                                out.push_back({node, uri});
                            }
                        } else if (isMemberDecl) {
                            if (target.kind == RefTargetKind::Member
                                    && (!filterMemberOwner
                                        || (!classStack.empty() && typeMatches(classStack.back().className)))) {
                                out.push_back({node, uri});
                            }
                        } else {
                            if (target.kind == RefTargetKind::TopLevel) {
                                size_t nsCount = (strcmp(parentType, "namespace_declaration") == 0 && !nsStack.empty())
                                    ? nsStack.size() - 1 : nsStack.size();
                                std::string declNs = join_ns_stack_prefix(nsStack, nsCount);
                                if (declNs == target.namespacePath) {
                                    out.push_back({node, uri});
                                }
                            } else if (target.kind == RefTargetKind::Unresolved) {
                                out.push_back({node, uri});
                            }
                        }
                        return CSTWalkAction::Skip;
                    }

                    uint32_t nodeByte = ts_node_start_byte(node);
                    uint32_t minLocalDepth = callableBarrierDepths.back();
                    const TargetBinding* active = nullptr;
                    for (auto it = bindings.rbegin(); it != bindings.rend(); ++it) {
                        if (nodeByte < it->activeAfterByte) continue;
                        if (!it->isGlobal && it->scopeDepth < minLocalDepth) continue;
                        active = &(*it);
                        break;
                    }

                    if (target.kind == RefTargetKind::Local) {
                        if (target.isCallableLocal) {
                            if (active && !active->isGlobal && docResult == originResult
                                    && ts_node_eq(active->declIdNode, target.declIdNode)) {
                                out.push_back({node, uri});
                            }
                        } else {
                            if (docResult == originResult) {
                                if (active && !active->isGlobal && ts_node_eq(active->declIdNode, target.declIdNode)) {
                                    out.push_back({node, uri});
                                }
                            } else {
                                if (callableBarrierDepths.size() == 1 && !active
                                        && (classStack.empty() || !classStack.back().hasMemberTargetName)) {
                                    out.push_back({node, uri});
                                }
                            }
                        }
                    } else if (target.kind == RefTargetKind::Global) {
                        if (active) {
                            if (active->isGlobal && active->globalNsPath == target.namespacePath) {
                                out.push_back({node, uri});
                            }
                        } else if (classStack.empty() || !classStack.back().hasMemberTargetName) {
                            std::string curNs = join_ns_stack(nsStack);
                            bool nsOk = target.namespacePath.empty()
                                || curNs == target.namespacePath
                                || (curNs.size() > target.namespacePath.size() + 2
                                    && curNs.compare(0, target.namespacePath.size(), target.namespacePath) == 0
                                    && curNs.compare(target.namespacePath.size(), 2, "::") == 0);
                            if (nsOk) {
                                out.push_back({node, uri});
                            }
                        }
                    } else if (target.kind == RefTargetKind::Member) {
                        if ((!active || active->isGlobal) && !classStack.empty()
                                && (!filterMemberOwner || typeMatches(classStack.back().className))) {
                            out.push_back({node, uri});
                        }
                    } else {
                        if ((!active || active->isGlobal)
                                && (classStack.empty() || !classStack.back().hasMemberTargetName)
                                && !(target.isFunction && !classStack.empty()
                                    && !is_callable_use(nodePath.data(), nodePath.size()))) {
                            out.push_back({node, uri});
                        }
                    }
                }
                return CSTWalkAction::Skip;
            }

            return CSTWalkAction::Descend;
        },
        [&](TSNode, uint32_t depth) {
            while (!bindings.empty() && bindings.back().scopeDepth == depth) {
                bindings.pop_back();
            }
            while (!varTypes.empty() && varTypes.back().scopeDepth == depth) {
                varTypes.pop_back();
            }
            if (!scopeDepths.empty() && scopeDepths.back() == depth) {
                scopeDepths.pop_back();
            }
            if (callableBarrierDepths.size() > 1 && callableBarrierDepths.back() == depth) {
                callableBarrierDepths.pop_back();
            }
            if (!classStack.empty() && classStack.back().depth == depth) {
                classStack.pop_back();
            }
            if (!nsStack.empty() && nsStack.back().depth == depth) {
                nsStack.pop_back();
            }
            if (!blockOrCallableDepths.empty() && blockOrCallableDepths.back() == depth) {
                blockOrCallableDepths.pop_back();
            }
            nodePath.pop_back();
        });
}

} // namespace

static void resolve_local_class_context(const AstParseResult* result, RefTarget& target,
        CSTSearcher::MemberRefContext& localCtx, CSTCancelCheck& cancel) {
    if (!result) return;
    bool needPromote = (target.kind == RefTargetKind::Unresolved
        && (!target.enclosingClass.empty() || !target.scopedQualifier.empty()));
    bool needFamily = (target.kind == RefTargetKind::Member && !target.ownerClass.empty());
    if (!needPromote && !needFamily) return;

    std::unordered_map<std::string, std::vector<std::string>> parents;
    std::unordered_map<std::string, std::vector<std::string>> children;
    std::unordered_set<std::string> knownClasses;
    std::unordered_set<std::string> declaringClasses;

    cst_walk(result->getRootNode(), cancel,
        [&](const TSTreeCursor*, TSNode node, uint32_t) -> CSTWalkAction {
            const char* t = ts_node_type(node);
            if (is_callable_type(t)) return CSTWalkAction::Skip;
            if (strcmp(t, "class_declaration") == 0) {
                TSNode cf = ts_node_child_by_field_name(node, "name", 4);
                std::string cname = ts_node_is_null(cf)
                    ? std::string() : strip_simple_type_name(result->getNodeText(cf));
                if (!cname.empty()) {
                    knownClasses.insert(cname);
                    if (needPromote && class_declares_direct_member(node, target.name, result, cancel)) {
                        declaringClasses.insert(cname);
                    }
                    TSNode superList = cst_find_named_child(node, "superclass_list", cancel);
                    if (!ts_node_is_null(superList)) {
                        cst_for_each_child(superList, true, cancel, [&](TSNode superNode) {
                            if (strcmp(ts_node_type(superNode), "superclass") != 0) return true;
                            cst_for_each_child(superNode, true, cancel, [&](TSNode sc) {
                                const char* sct = ts_node_type(sc);
                                if (strcmp(sct, "identifier") == 0 || strcmp(sct, "scoped_identifier") == 0
                                        || strcmp(sct, "generic_type") == 0) {
                                    std::string pname = strip_simple_type_name(result->getNodeText(sc));
                                    if (!pname.empty() && pname != cname) {
                                        parents[cname].push_back(pname);
                                        children[pname].push_back(cname);
                                    }
                                    return false;
                                }
                                return true;
                            });
                            return !cancel.failed();
                        });
                    }
                }
                return CSTWalkAction::Skip;
            }
            return CSTWalkAction::Descend;
        }, [](TSNode, uint32_t) {});

    if (cancel.failed()) return;

    if (needPromote) {
        std::string seed = !target.enclosingClass.empty() ? target.enclosingClass : target.scopedQualifier;
        std::vector<std::string> q = {seed};
        std::unordered_set<std::string> seen = {seed};
        std::string foundDecl;
        for (size_t qi = 0; qi < q.size(); ++qi) {
            if (declaringClasses.count(q[qi])) {
                foundDecl = q[qi];
                break;
            }
            auto it = parents.find(q[qi]);
            if (it != parents.end()) {
                for (const auto& p : it->second) {
                    if (seen.insert(p).second) q.push_back(p);
                }
            }
        }
        if (!foundDecl.empty()) {
            target.kind = RefTargetKind::Member;
            target.ownerClass = foundDecl;
        } else if (!target.scopedQualifier.empty() && knownClasses.count(target.scopedQualifier)) {
            target.kind = RefTargetKind::Member;
            target.ownerClass = target.scopedQualifier;
        }
    }

    if (target.kind == RefTargetKind::Member && !target.ownerClass.empty()) {
        // Directed ancestors union descendants (never sibling subclasses)
        localCtx.relatedTypes.insert(target.ownerClass);
        std::vector<std::string> up = {target.ownerClass};
        std::unordered_set<std::string> upSeen = {target.ownerClass};
        for (size_t qi = 0; qi < up.size(); ++qi) {
            auto it = parents.find(up[qi]);
            if (it != parents.end()) {
                for (const auto& p : it->second) {
                    if (upSeen.insert(p).second) {
                        up.push_back(p);
                        localCtx.relatedTypes.insert(p);
                    }
                }
            }
        }
        std::vector<std::string> down = {target.ownerClass};
        std::unordered_set<std::string> downSeen = {target.ownerClass};
        for (size_t qi = 0; qi < down.size(); ++qi) {
            auto it = children.find(down[qi]);
            if (it != children.end()) {
                for (const auto& ch : it->second) {
                    if (downSeen.insert(ch).second) {
                        down.push_back(ch);
                        localCtx.relatedTypes.insert(ch);
                    }
                }
            }
        }
    }
}

bool CSTSearcher::getReferenceScope(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    ReferenceScopeInfo& info,
    CSTCancelCheck& cancel) {
    RefTarget target;
    if (!classify_reference_target(result, line, col, target, cancel) || cancel.failed()) {
        return false;
    }
    info.name = target.name;
    info.scope = target.scope;
    info.owner = target.ownerClass;
    info.enclosingClass = target.enclosingClass;
    info.qualifier = target.scopedQualifier;
    info.isPublic = target.isPublic;
    info.isHashKey = (target.kind == RefTargetKind::HashKey);
    switch (target.kind) {
        case RefTargetKind::Local: info.kind = "local"; break;
        case RefTargetKind::Global: info.kind = "global"; break;
        case RefTargetKind::Member: info.kind = "member"; break;
        case RefTargetKind::TopLevel: info.kind = "top_level"; break;
        case RefTargetKind::HashKey: info.kind = "hash_key"; break;
        case RefTargetKind::NamedArg: info.kind = "named_arg"; break;
        default: info.kind = "unresolved"; break;
    }
    return true;
}

std::vector<TSNode>* CSTSearcher::findReferences(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    bool includeDecl,
    CSTCancelCheck& cancel) {

    RefTarget target;
    if (!classify_reference_target(result, line, col, target, cancel) || cancel.failed()) {
        return nullptr;
    }

    MemberRefContext localCtx;
    resolve_local_class_context(result, target, localCtx, cancel);
    if (cancel.failed()) {
        return nullptr;
    }
    const MemberRefContext* ctxPtr = localCtx.relatedTypes.empty() ? nullptr : &localCtx;

    std::vector<DefinitionResult> crossRefs;
    collect_filtered_refs_in_doc(result, result, "", target, includeDecl, crossRefs, cancel, ctxPtr);
    if (cancel.failed()) {
        return nullptr;
    }

    std::unique_ptr<std::vector<TSNode>> refs(new std::vector<TSNode>);
    refs->reserve(crossRefs.size());
    for (const auto& dr : crossRefs) {
        refs->push_back(dr.node);
    }
    return refs.release();
}

// --------------------------------------------------------------------------
// Scope symbols
// --------------------------------------------------------------------------

//! Returns the location of a node as symbol info of the given kind and name
static CSTSymbolInfo make_symbol_info(TSNode node, ASTSymbolKind kind, std::string name) {
    CSTSymbolInfo si;
    si.kind = kind;
    si.name = std::move(name);
    TSPoint start = ts_node_start_point(node);
    TSPoint end = ts_node_end_point(node);
    si.startLine = start.row;
    si.startCol = start.column;
    si.endLine = end.row;
    si.endCol = end.column;
    return si;
}

void CSTSearcher::collectParameters(
    TSNode funcNode,
    const AstParseResult* result,
    int scopeLevel,
    std::vector<CSTScopeSymbolInfo>* vec,
    CSTCancelCheck& cancel) {

    TSNode params = getParameterList(funcNode, cancel);
    if (ts_node_is_null(params)) {
        return;
    }

    cst_for_each_child(params, true, cancel, [&](TSNode param) {
        if (strcmp(ts_node_type(param), "parameter") == 0) {
            std::string name = getFieldText(param, "name", result);
            if (!name.empty()) {
                vec->push_back(CSTScopeSymbolInfo(make_symbol_info(param, ASYK_Variable, std::move(name)),
                    scopeLevel, param, params));
            }
        }
        return true;
    });
}

void CSTSearcher::collectLocalsBeforePosition(
    TSNode blockNode,
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    int scopeLevel,
    std::vector<CSTScopeSymbolInfo>* vec,
    CSTCancelCheck& cancel) {

    // Adds each name declared by the variable_declarator children of a local_variable_declaration
    auto addDeclarators = [&](TSNode decl) {
        return cst_for_each_child(decl, true, cancel, [&](TSNode declChild) {
            if (strcmp(ts_node_type(declChild), "variable_declarator") == 0) {
                std::string name = getFieldText(declChild, "name", result);
                if (!name.empty()) {
                    vec->push_back(CSTScopeSymbolInfo(make_symbol_info(declChild, ASYK_Variable, std::move(name)),
                        scopeLevel, declChild, decl));
                }
            }
            return true;
        });
    };

    cst_for_each_child(blockNode, true, cancel, [&](TSNode child) {
        TSPoint childStart = ts_node_start_point(child);

        // Only include declarations before the cursor position
        if (childStart.row > line || (childStart.row == line && childStart.column > col)) {
            return false;
        }

        const char* childType = ts_node_type(child);
        if (strcmp(childType, "local_variable_declaration") == 0 && !addDeclarators(child)) {
            return false;
        }
        // Also check expression statements that contain local variable declarations
        if (strcmp(childType, "expression_statement") == 0) {
            return cst_for_each_child(child, true, cancel, [&](TSNode exprChild) {
                return strcmp(ts_node_type(exprChild), "local_variable_declaration") != 0
                    || addDeclarators(exprChild);
            });
        }
        return true;
    });
}

void CSTSearcher::collectDeclarationsInScope(
    TSNode scopeNode,
    const AstParseResult* result,
    int scopeLevel,
    std::vector<CSTScopeSymbolInfo>* vec,
    CSTCancelCheck& cancel) {

    CSTDocComments docComments;
    cst_for_each_child(scopeNode, false, cancel, [&](TSNode child) {
        if (docComments.add(child) || !ts_node_is_named(child)) {
            return true;
        }
        const char* childType = ts_node_type(child);
        ASTSymbolKind kind = nodeTypeToSymbolKind(childType);

        if (kind != ASYK_None) {
            std::string name = getNodeName(child, result);
            if (!name.empty()) {
                CSTSymbolInfo si = make_symbol_info(child, kind, std::move(name));
                si.docComment = docComments.get(result);
                vec->push_back(CSTScopeSymbolInfo(std::move(si), scopeLevel, child, scopeNode));
            }
        }

        // Look for declarations inside member groups (public { }, private { })
        if (strcmp(childType, "member_group") == 0) {
            collectDeclarationsInScope(child, result, scopeLevel, vec, cancel);
        }
        return !cancel.failed();
    });
}

void CSTSearcher::collectScopeSymbolsFromAncestors(
    const std::vector<TSNode>& ancestors,
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    std::vector<CSTScopeSymbolInfo>* vec,
    CSTCancelCheck& cancel) {

    int scopeLevel = 0;
    bool inFunction = false;
    // whether the position is in a declaration of a function, method, class or namespace, where the local variables
    // of the top-level code are not visible
    bool inDeclaration = false;

    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return;
        }
        const char* type = ts_node_type(ancestors[i]);

        if (strcmp(type, "block") == 0 && i + 1 < ancestors.size()
                && strcmp(ts_node_type(ancestors[i + 1]), "closure_expression") == 0) {
            // a closure has its own locals and parameters, and the locals of the enclosing code stay visible
            collectLocalsBeforePosition(ancestors[i], result, line, col, scopeLevel, vec, cancel);
            collectParameters(ancestors[i + 1], result, scopeLevel, vec, cancel);
            scopeLevel++;
        } else if (strcmp(type, "closure_expression") == 0
                && (!i || strcmp(ts_node_type(ancestors[i - 1]), "block") != 0)) {
            // a position in a closure outside of its body, such as in its parameter list, has its parameters in
            // scope, like a function's
            collectParameters(ancestors[i], result, scopeLevel, vec, cancel);
            scopeLevel++;
        } else if (strcmp(type, "block") == 0 && !inFunction) {
            // Check if parent is a function/method/constructor
            if (i + 1 < ancestors.size()) {
                const char* parentType = ts_node_type(ancestors[i + 1]);
                if (strcmp(parentType, "function_declaration") == 0 ||
                    strcmp(parentType, "method_declaration") == 0 ||
                    strcmp(parentType, "constructor_declaration") == 0 ||
                    strcmp(parentType, "destructor_declaration") == 0 ||
                    strcmp(parentType, "copy_method") == 0) {
                    // Collect locals from this block
                    collectLocalsBeforePosition(ancestors[i], result, line, col,
                                                scopeLevel, vec, cancel);
                    // Collect parameters
                    collectParameters(ancestors[i + 1], result, scopeLevel, vec, cancel);
                    inFunction = true;
                    scopeLevel++;
                } else {
                    // the block of a statement, such as an if or a loop, has its own locals, and the locals of the
                    // enclosing code stay visible
                    collectLocalsBeforePosition(ancestors[i], result, line, col, scopeLevel, vec, cancel);
                    scopeLevel++;
                }
            }
        } else if (strcmp(type, "function_declaration") == 0 ||
                   strcmp(type, "method_declaration") == 0 ||
                   strcmp(type, "constructor_declaration") == 0 ||
                   strcmp(type, "destructor_declaration") == 0 ||
                   strcmp(type, "copy_method") == 0) {
            // Already handled via block above, but add the function itself
            // at this scope level if not already in function scope
            if (!inFunction) {
                collectParameters(ancestors[i], result, scopeLevel, vec, cancel);
                inFunction = true;
                scopeLevel++;
            }
            inDeclaration = true;
        } else if (strcmp(type, "class_declaration") == 0) {
            // Collect class members
            collectDeclarationsInScope(ancestors[i], result, scopeLevel, vec, cancel);
            scopeLevel++;
            inDeclaration = true;
        } else if (strcmp(type, "namespace_declaration") == 0) {
            // Collect namespace declarations
            collectDeclarationsInScope(ancestors[i], result, scopeLevel, vec, cancel);
            scopeLevel++;
            inDeclaration = true;
        } else if (strcmp(type, "source_file") == 0) {
            // the local variables of the top-level code are visible in the top-level code after their declarations,
            // also in its closures, but not in functions, methods and classes
            if (!inDeclaration) {
                collectLocalsBeforePosition(ancestors[i], result, line, col, scopeLevel, vec, cancel);
            }
            // Collect top-level declarations
            collectDeclarationsInScope(ancestors[i], result, scopeLevel, vec, cancel);
        }
    }
}

std::vector<CSTScopeSymbolInfo>* CSTSearcher::findScopeSymbols(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    if (!result) {
        return nullptr;
    }

    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return nullptr;
    }

    std::unique_ptr<std::vector<CSTScopeSymbolInfo>> vec(
        new std::vector<CSTScopeSymbolInfo>);
    collectScopeSymbolsFromAncestors(ancestors, result, line, col, vec.get(), cancel);

    if (vec->empty() || cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// Detailed symbol helpers
// --------------------------------------------------------------------------

std::string CSTSearcher::extractAccessModifier(TSNode node, TSNode parent, const AstParseResult* result,
        CSTCancelCheck& cancel) {
    std::string access;
    bool found = false;
    // Check inline modifiers on the node itself
    // Grammar: modifiers → modifier → access_modifier
    cst_for_each_child(node, false, cancel, [&](TSNode child) {
        const char* childType = ts_node_type(child);
        if (strcmp(childType, "modifiers") == 0) {
            // Walk all children of modifiers (including anonymous)
            cst_for_each_child(child, false, cancel, [&](TSNode mod) {
                const char* modType = ts_node_type(mod);
                if (strcmp(modType, "access_modifier") == 0) {
                    access = result->getNodeText(mod);
                    found = true;
                    return false;
                }
                // modifier wraps access_modifier — check its children
                if (strcmp(modType, "modifier") == 0) {
                    TSNode inner = cst_find_named_child(mod, "access_modifier", cancel);
                    if (!ts_node_is_null(inner)) {
                        access = result->getNodeText(inner);
                        found = true;
                        return false;
                    }
                }
                return true;
            });
            if (found) {
                return false;
            }
        }
        if (strcmp(childType, "access_modifier") == 0) {
            access = result->getNodeText(child);
            found = true;
            return false;
        }
        return !cancel.failed();
    });
    if (found || cancel.failed()) {
        return access;
    }

    // Check parent member_group for its access modifier
    if (!ts_node_is_null(parent) && strcmp(ts_node_type(parent), "member_group") == 0) {
        TSNode groupAccess = cst_find_named_child(parent, "access_modifier", cancel);
        if (!ts_node_is_null(groupAccess)) {
            access = result->getNodeText(groupAccess);
        }
    }

    return access;
}

bool CSTSearcher::hasStaticModifier(TSNode node, const AstParseResult* result, CSTCancelCheck& cancel) {
    bool found = false;
    cst_for_each_child(node, false, cancel, [&](TSNode child) {
        const char* childType = ts_node_type(child);
        if (strcmp(childType, "modifiers") == 0) {
            // modifiers → modifier → "static" (anonymous leaf)
            // Check all children (including anonymous) of modifiers
            cst_for_each_child(child, false, cancel, [&](TSNode mod) {
                const char* modType = ts_node_type(mod);
                // modifier wraps the keyword — check its text
                found = strcmp(modType, "static") == 0
                    || (strcmp(modType, "modifier") == 0 && result->getNodeText(mod) == "static");
                return !found;
            });
        }
        if (strcmp(childType, "static") == 0) {
            found = true;
        }
        return !found;
    });
    return found && !cancel.failed();
}

bool CSTSearcher::hasConstMethodQualifier(TSNode node, const AstParseResult* result, CSTCancelCheck& cancel) {
    TSNode qualifier = cst_find_named_child(node, "method_qualifier", cancel);
    return !ts_node_is_null(qualifier) && result->getNodeText(qualifier) == "const";
}

std::vector<CSTParamInfo> CSTSearcher::extractParameters(TSNode funcNode,
                                                          const AstParseResult* result,
                                                          CSTCancelCheck& cancel) {
    std::vector<CSTParamInfo> params;

    TSNode paramList = getParameterList(funcNode, cancel);
    if (ts_node_is_null(paramList)) {
        return params;
    }

    cst_for_each_child(paramList, true, cancel, [&](TSNode param) {
        if (strcmp(ts_node_type(param), "parameter") == 0) {
            CSTParamInfo pi;
            pi.name = getFieldText(param, "name", result);
            pi.typeName = getFieldText(param, "type", result);
            pi.defaultVal = getFieldText(param, "default", result);
            params.push_back(std::move(pi));
        }
        return true;
    });
    return params;
}

std::string CSTSearcher::extractReturnType(TSNode funcNode, const AstParseResult* result) {
    // Check field 'return_type' first (before name)
    std::string rt = getFieldText(funcNode, "return_type", result);
    if (!rt.empty()) {
        return rt;
    }
    // Check 'returns' clause (after parameter_list)
    return getFieldText(funcNode, "returns", result);
}

std::string CSTSearcher::extractTypeName(TSNode node, TSNode parent, const AstParseResult* result) {
    const char* type = ts_node_type(node);

    // For variable_declarator, the type is on the parent local/global_variable_declaration
    if (strcmp(type, "variable_declarator") == 0) {
        if (!ts_node_is_null(parent)) {
            return getFieldText(parent, "type", result);
        }
        return std::string();
    }

    // For parameter, member_declaration, hashdecl_member — 'type' field
    return getFieldText(node, "type", result);
}

bool CSTSearcher::fillDeclarationDetail(CSTSymbolDetail& detail, TSNode node, TSNode parent,
        const AstParseResult* result, CSTCancelCheck& cancel) {
    const char* type = ts_node_type(node);
    ASTSymbolKind kind = nodeTypeToSymbolKind(type);

    if (kind == ASYK_Function || kind == ASYK_Method || kind == ASYK_Constructor) {
        detail.returnType = extractReturnType(node, result);
        detail.params = extractParameters(node, result, cancel);
        detail.access = extractAccessModifier(node, parent, result, cancel);
        detail.isStatic = hasStaticModifier(node, result, cancel);
        detail.isConstMethod = hasConstMethodQualifier(node, result, cancel);
        return true;
    }

    if (strcmp(type, "member_declaration") == 0) {
        detail.typeName = extractTypeName(node, parent, result);
        detail.access = extractAccessModifier(node, parent, result, cancel);
        detail.isStatic = hasStaticModifier(node, result, cancel);
        return true;
    }

    if (strcmp(type, "variable_declarator") == 0 || strcmp(type, "hashdecl_member") == 0) {
        detail.typeName = extractTypeName(node, parent, result);
        return true;
    }

    if (strcmp(type, "local_variable_declaration") == 0 ||
        strcmp(type, "global_variable_declaration") == 0 ||
        strcmp(type, "parameter") == 0) {
        detail.typeName = getFieldText(node, "type", result);
        return true;
    }

    if (kind == ASYK_Class || kind == ASYK_Namespace || kind == ASYK_Interface ||
        kind == ASYK_Constant || kind == ASYK_TypeAlias) {
        detail.access = extractAccessModifier(node, parent, result, cancel);
        return true;
    }

    return false;
}

CSTSymbolDetail CSTSearcher::enrichSymbol(const CSTScopeSymbolInfo& ssi,
                                           const AstParseResult* result,
                                           CSTCancelCheck& cancel) {
    CSTSymbolDetail detail;
    detail.symbol = ssi.symbol;
    detail.scopeLevel = ssi.scopeLevel;

    // The details are those of the nearest declaration that contains the start of the symbol, which is the
    // declaration of the symbol itself if it has details
    if (!ts_node_is_null(ssi.node) && fillDeclarationDetail(detail, ssi.node, ssi.parent, result, cancel)) {
        return detail;
    }

    // Find the declaration node at the symbol's start position
    std::vector<TSNode> ancestors = findNodeAndParents(
        result, ssi.symbol.startLine, ssi.symbol.startCol, cancel);

    // Find the nearest declaration/named node
    for (size_t i = 0; i < ancestors.size(); ++i) {
        if (cancel()) {
            break;
        }
        TSNode parent = i + 1 < ancestors.size() ? ancestors[i + 1] : TSNode{};
        if (fillDeclarationDetail(detail, ancestors[i], parent, result, cancel)) {
            break;
        }
    }

    return detail;
}

std::vector<CSTSymbolDetail>* CSTSearcher::findScopeSymbolsDetailed(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    if (!result) {
        return nullptr;
    }

    // Get basic scope symbols first
    std::unique_ptr<std::vector<CSTScopeSymbolInfo>> basic(
        findScopeSymbols(result, line, col, cancel));
    if (!basic) {
        return nullptr;
    }

    std::unique_ptr<std::vector<CSTSymbolDetail>> vec(
        new std::vector<CSTSymbolDetail>);
    vec->reserve(basic->size());

    for (const auto& ssi : *basic) {
        if (cancel()) {
            return nullptr;
        }
        vec->push_back(enrichSymbol(ssi, result, cancel));
    }

    if (vec->empty() || cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// Type resolution and member listing
// --------------------------------------------------------------------------

std::string CSTSearcher::getSymbolType(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    if (!result) {
        return std::string();
    }

    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return std::string();
    }

    // Resolve symbol use sites through the lexical scope before considering
    // enclosing declarations.  For example, the `obj` in
    // `int value = obj.getValue()` is nested under the declaration of
    // `value`; the enclosing declaration's type must not mask `obj`'s type.
    CSTSymbolInfo symbolInfo = findSymbolInfo(result, line, col, cancel);
    if (!symbolInfo.name.empty()) {
        std::string typeName = getVariableType(result, line, col, symbolInfo.name, cancel);
        if (!typeName.empty()) {
            return typeName;
        }
    }
    if (cancel.failed()) {
        return std::string();
    }

    // Check the leaf node and its ancestors
    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return std::string();
        }
        const char* type = ts_node_type(ancestors[i]);
        // "self" → find enclosing class; it is an identifier in the grammar
        if (strcmp(type, "self") == 0
                || (strcmp(type, "identifier") == 0 && result->getNodeText(ancestors[i]) == "self")) {
            for (size_t j = i + 1; j < ancestors.size(); j++) {
                if (strcmp(ts_node_type(ancestors[j]), "class_declaration") == 0) {
                    return getNodeName(ancestors[j], result);
                }
            }
            return std::string();
        }

        // Check variable_declarator for type from parent
        if (strcmp(type, "variable_declarator") == 0) {
            std::string typeName = extractTypeName(ancestors[i],
                i + 1 < ancestors.size() ? ancestors[i + 1] : TSNode{}, result);
            if (!typeName.empty()) {
                return typeName;
            }
            // A bare identifier expression can be represented by a
            // variable_declarator during error recovery.  Continue inspecting
            // the remaining ancestors when the node has no declaration type.
            continue;
        }

        // Check local/global variable declaration
        if (strcmp(type, "local_variable_declaration") == 0 ||
            strcmp(type, "global_variable_declaration") == 0) {
            std::string typeName = getFieldText(ancestors[i], "type", result);
            if (!typeName.empty()) {
                return typeName;
            }
            continue;
        }

        // Check parameter
        if (strcmp(type, "parameter") == 0) {
            std::string typeName = getFieldText(ancestors[i], "type", result);
            if (!typeName.empty()) {
                return typeName;
            }
            continue;
        }

        // Check member_declaration
        if (strcmp(type, "member_declaration") == 0) {
            std::string typeName = getFieldText(ancestors[i], "type", result);
            if (!typeName.empty()) {
                return typeName;
            }
            continue;
        }

        // For identifiers, check if they match a known type name
        if (strcmp(type, "identifier") == 0 || strcmp(type, "scoped_identifier") == 0) {
            // Check if parent is a type node or simple_type
            if (i + 1 < ancestors.size()) {
                const char* parentType = ts_node_type(ancestors[i + 1]);
                if (strcmp(parentType, "simple_type") == 0 ||
                    strcmp(parentType, "type") == 0) {
                    return result->getNodeText(ancestors[i]);
                }
            }
        }
    }

    return std::string();
}

std::string CSTSearcher::getVariableType(const AstParseResult* result, uint32_t line, uint32_t col,
        const std::string& name, CSTCancelCheck& cancel) {
    std::unique_ptr<std::vector<CSTScopeSymbolInfo>> symbols(findScopeSymbols(result, line, col, cancel));
    if (!symbols) {
        return std::string();
    }
    for (const auto& symbol : *symbols) {
        if (cancel()) {
            return std::string();
        }
        if (symbol.symbol.name == name) {
            // Enrich only the matching symbol instead of every symbol
            // in scope; large scopes otherwise make a single type
            // lookup unnecessarily expensive.
            CSTSymbolDetail detail = enrichSymbol(symbol, result, cancel);
            if (!detail.typeName.empty()) {
                return detail.typeName;
            }
        }
    }
    return std::string();
}

// --------------------------------------------------------------------------
// Expression chains
// --------------------------------------------------------------------------

//! The maximum nesting of the receivers of an expression; deeper receivers are unknown
static constexpr unsigned MaxExpressionChainDepth = 64;

//! Returns true if a node is the given field of its parent
static bool isFieldOf(TSNode parent, const char* field, TSNode node) {
    TSNode child = ts_node_child_by_field_name(parent, field, strlen(field));
    return !ts_node_is_null(child) && ts_node_eq(child, node);
}

//! Returns true if the node type is a scoped name
static bool isScopedName(const char* type) {
    return strcmp(type, "scoped_identifier") == 0 || strcmp(type, "generic_scoped_identifier") == 0;
}

//! Returns the type of a literal or a literal data structure, or nullptr
static const char* getLiteralTypeName(TSNode node, CSTCancelCheck& cancel) {
    const char* type = ts_node_type(node);
    if (strcmp(type, "string") == 0 || strcmp(type, "string_concatenation") == 0) {
        return "string";
    }
    if (strcmp(type, "list_literal") == 0) {
        return "list";
    }
    if (strcmp(type, "hash_literal") == 0 || strcmp(type, "paren_hash_literal") == 0) {
        return "hash";
    }
    if (strcmp(type, "literal") || !ts_node_named_child_count(node)) {
        return nullptr;
    }
    TSNode value = {};
    cst_for_each_child(node, true, cancel, [&](TSNode child) {
        value = child;
        return false;
    });
    if (ts_node_is_null(value)) {
        return nullptr;
    }
    const char* valueType = ts_node_type(value);
    if (strcmp(valueType, "integer") == 0) {
        return "int";
    }
    if (strcmp(valueType, "float") == 0 || strcmp(valueType, "special_float") == 0) {
        return "float";
    }
    if (strcmp(valueType, "number") == 0) {
        return "number";
    }
    if (strcmp(valueType, "boolean") == 0) {
        return "bool";
    }
    if (strcmp(valueType, "date") == 0 || strcmp(valueType, "relative_date") == 0
            || strcmp(valueType, "time") == 0) {
        return "date";
    }
    if (strcmp(valueType, "binary") == 0) {
        return "binary";
    }
    return nullptr;
}

bool CSTSearcher::appendExpressionChain(TSNode expr, const AstParseResult* result,
        std::vector<CSTExpressionLink>& chain, unsigned depth, CSTCancelCheck& cancel) {
    if (cancel()) {
        return false;
    }
    CSTExpressionLink link;
    link.setRange(expr);
    const char* type = ts_node_type(expr);
    if (depth > MaxExpressionChainDepth) {
        chain.push_back(std::move(link));
        return true;
    }

    if (strcmp(type, "parenthesized_expression") == 0 || strcmp(type, "primary_expression") == 0) {
        // the value of a parenthesized expression or of an expression wrapper is the value of its expression
        TSNode inner = {};
        if (!cst_for_each_child(expr, true, cancel, [&](TSNode child) {
                    if (cst_is_comment(ts_node_type(child))) {
                        return true;
                    }
                    inner = child;
                    return false;
                }) && cancel.failed()) {
            return false;
        }
        if (ts_node_is_null(inner)) {
            chain.push_back(std::move(link));
            return true;
        }
        return appendExpressionChain(inner, result, chain, depth + 1, cancel);
    }

    if (strcmp(type, "call_expression") == 0) {
        TSNode callee = ts_node_child_by_field_name(expr, "function", 8);
        if (ts_node_is_null(callee)) {
            chain.push_back(std::move(link));
            return true;
        }
        if (!appendExpressionChain(callee, result, chain, depth + 1, cancel)) {
            return false;
        }
        CSTExpressionLink& last = chain.back();
        if (last.call || (last.kind != CELK_Name && last.kind != CELK_Member)) {
            // the result of calling the result of a call or of another expression is unknown
            chain.push_back(std::move(link));
        } else {
            last.call = true;
        }
        return true;
    }

    if (strcmp(type, "member_expression") == 0) {
        TSNode object = ts_node_child_by_field_name(expr, "object", 6);
        TSNode member = ts_node_child_by_field_name(expr, "member", 6);
        if (ts_node_is_null(object) || ts_node_is_null(member)) {
            chain.push_back(std::move(link));
            return true;
        }
        if (!appendExpressionChain(object, result, chain, depth + 1, cancel)) {
            return false;
        }
        const char* memberType = ts_node_type(member);
        link.setRange(member);
        if (strcmp(memberType, "identifier") == 0 || strcmp(memberType, "streaming_keyword_identifier") == 0) {
            link.kind = CELK_Member;
            link.name = result->getNodeText(member);
        }
        chain.push_back(std::move(link));
        return true;
    }

    if (strcmp(type, "identifier") == 0 || strcmp(type, "variable_name") == 0 || strcmp(type, "self") == 0) {
        link.kind = CELK_Name;
        link.name = result->getNodeText(expr);
        if (!link.name.empty() && link.name[0] == '$') {
            link.name.erase(0, 1);
        }
        TSPoint start = ts_node_start_point(expr);
        if (link.name == "self") {
            // the type of self is the class of the method
            for (TSNode parent = ts_node_parent(expr); !ts_node_is_null(parent); parent = ts_node_parent(parent)) {
                if (cancel()) {
                    return false;
                }
                if (strcmp(ts_node_type(parent), "class_declaration") == 0) {
                    link.typeName = getNodeName(parent, result);
                    break;
                }
            }
        } else {
            link.typeName = getVariableType(result, start.row, start.column, link.name, cancel);
            if (cancel.failed()) {
                return false;
            }
        }
        chain.push_back(std::move(link));
        return true;
    }

    if (isScopedName(type)) {
        link.kind = CELK_Name;
        link.name = result->getNodeText(expr);
        chain.push_back(std::move(link));
        return true;
    }

    if (strcmp(type, "new_expression") == 0 || strcmp(type, "cast_expression") == 0) {
        link.typeName = getFieldText(expr, "type", result);
        if (!link.typeName.empty()) {
            link.kind = CELK_Type;
        }
        chain.push_back(std::move(link));
        return true;
    }

    if (const char* literalType = getLiteralTypeName(expr, cancel)) {
        link.kind = CELK_Type;
        link.typeName = literalType;
    }
    if (cancel.failed()) {
        return false;
    }
    chain.push_back(std::move(link));
    return true;
}

std::vector<CSTExpressionLink> CSTSearcher::getExpressionChain(const AstParseResult* result,
        uint32_t line, uint32_t col, CSTCancelCheck& cancel) {
    std::vector<CSTExpressionLink> chain;
    if (!result) {
        return chain;
    }
    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return chain;
    }

    size_t i = 0;
    TSNode expr = ancestors[0];
    const char* type = ts_node_type(expr);
    if (strcmp(type, "argument_list") == 0) {
        // the parentheses of an argument list belong to the call
        if (i + 1 >= ancestors.size() || strcmp(ts_node_type(ancestors[i + 1]), "call_expression")) {
            return chain;
        }
        expr = ancestors[++i];
    } else if (strcmp(type, "identifier") == 0 && i + 1 < ancestors.size()
            && isScopedName(ts_node_type(ancestors[i + 1]))) {
        TSNode scoped = ancestors[i + 1];
        TSNode last = {};
        if (!cst_for_each_child(scoped, true, cancel, [&](TSNode child) {
                last = child;
                return true;
            })) {
            return chain;
        }
        if (!ts_node_is_null(last) && !ts_node_eq(last, expr)) {
            // a component before the last one of a scoped name names a namespace or class: "Qore::Thread" in
            // "Qore::Thread::Mutex"
            CSTExpressionLink link;
            link.kind = CELK_Name;
            uint32_t start = ts_node_start_byte(scoped);
            link.name = result->getSource().substr(start, ts_node_end_byte(expr) - start);
            link.start = ts_node_start_point(scoped);
            link.end = ts_node_end_point(expr);
            chain.push_back(std::move(link));
            return chain;
        }
        expr = ancestors[++i];
    }

    // the member of a member expression and the callee of a call are part of their expressions
    while (i + 1 < ancestors.size()) {
        TSNode parent = ancestors[i + 1];
        const char* parentType = ts_node_type(parent);
        if ((strcmp(parentType, "member_expression") == 0 && isFieldOf(parent, "member", expr))
                || (strcmp(parentType, "call_expression") == 0 && isFieldOf(parent, "function", expr))) {
            expr = parent;
            ++i;
            continue;
        }
        break;
    }

    if (!appendExpressionChain(expr, result, chain, 0, cancel)
            || (chain.size() == 1 && chain[0].kind == CELK_Unknown)) {
        // a position that is not in an expression has no chain
        chain.clear();
    }
    return chain;
}

bool CSTSearcher::findDeclarationByName(TSNode root, const AstParseResult* result,
                                          const std::string& name, const char* nodeType,
                                          TSNode* outNode, CSTCancelCheck& cancel) {
    bool found = false;
    cst_walk(root, cancel, [&](const TSTreeCursor*, TSNode node, uint32_t depth) {
        if (!depth) {
            return CSTWalkAction::Descend;
        }
        if (!ts_node_is_named(node)) {
            return CSTWalkAction::Skip;
        }

        const char* type = ts_node_type(node);
        if ((nodeType == nullptr || strcmp(type, nodeType) == 0) && getNodeName(node, result) == name) {
            *outNode = node;
            found = true;
            return CSTWalkAction::Stop;
        }

        // Search containers
        if (strcmp(type, "namespace_declaration") == 0 ||
            strcmp(type, "class_declaration") == 0 ||
            strcmp(type, "source_file") == 0 ||
            strcmp(type, "member_group") == 0) {
            return CSTWalkAction::Descend;
        }
        return CSTWalkAction::Skip;
    });
    return found;
}

//! Returns the names of the parent classes of a class declaration in declaration order
static std::vector<std::string> getParentClassNames(TSNode classNode, const AstParseResult* result,
        CSTCancelCheck& cancel) {
    std::vector<std::string> names;
    cst_for_each_child(classNode, true, cancel, [&](TSNode child) {
        if (strcmp(ts_node_type(child), "superclass_list") != 0) {
            return true;
        }

        return cst_for_each_child(child, true, cancel, [&](TSNode superclass) {
            if (strcmp(ts_node_type(superclass), "superclass") == 0) {
                // the parent class name is the first identifier or scoped_identifier
                cst_for_each_child(superclass, true, cancel, [&](TSNode sc) {
                    const char* scType = ts_node_type(sc);
                    if (strcmp(scType, "identifier") == 0 || strcmp(scType, "scoped_identifier") == 0) {
                        names.push_back(result->getNodeText(sc));
                        return false;
                    }
                    return true;
                });
            }
            return !cancel.failed();
        });
    });
    return names;
}

//! Returns true if the class has already been visited and otherwise records it
/** A class without a name is never recorded.
*/
static bool checkVisitedClass(TSNode classNode, const AstParseResult* result, std::vector<std::string>& visited) {
    std::string className = CSTSearcher::getNodeName(classNode, result);
    if (className.empty()) {
        return false;
    }
    if (std::find(visited.begin(), visited.end(), className) != visited.end()) {
        return true;
    }
    visited.push_back(className);
    return false;
}

void CSTSearcher::addOwnClassMembers(TSNode classNode, const AstParseResult* result,
                                      std::vector<CSTSymbolDetail>* vec, CSTCancelCheck& cancel) {
    // Iterate all children
    CSTDocComments docComments;
    cst_for_each_child(classNode, false, cancel, [&](TSNode child) {
        if (docComments.add(child) || !ts_node_is_named(child)) {
            return true;
        }
        const char* type = ts_node_type(child);

        if (strcmp(type, "member_group") == 0) {
            // Get access modifier from the group
            std::string groupAccess;
            TSNode groupModifier = cst_find_named_child(child, "access_modifier", cancel);
            if (!ts_node_is_null(groupModifier)) {
                groupAccess = result->getNodeText(groupModifier);
            }

            CSTDocComments memberDocComments;
            cst_for_each_child(child, false, cancel, [&](TSNode member) {
                if (memberDocComments.add(member) || !ts_node_is_named(member)) {
                    return true;
                }
                const char* mtype = ts_node_type(member);
                ASTSymbolKind kind = nodeTypeToSymbolKind(mtype);

                if (kind != ASYK_None) {
                    CSTSymbolDetail detail;
                    detail.symbol = make_symbol_info(member, kind, getNodeName(member, result));
                    detail.symbol.docComment = memberDocComments.get(result);
                    detail.access = groupAccess;
                    detail.isStatic = hasStaticModifier(member, result, cancel);

                    if (kind == ASYK_Method || kind == ASYK_Function || kind == ASYK_Constructor) {
                        detail.returnType = extractReturnType(member, result);
                        detail.params = extractParameters(member, result, cancel);
                        detail.isConstMethod = hasConstMethodQualifier(member, result, cancel);
                    } else if (kind == ASYK_Field) {
                        detail.typeName = extractTypeName(member, child, result);
                    }

                    vec->push_back(std::move(detail));
                }
                return !cancel.failed();
            });
        }

        // Direct children (method_declaration, constructor_declaration, etc.)
        ASTSymbolKind kind = nodeTypeToSymbolKind(type);
        if (kind == ASYK_Method || kind == ASYK_Function || kind == ASYK_Constructor) {
            CSTSymbolDetail detail;
            detail.symbol = make_symbol_info(child, kind, getNodeName(child, result));
            detail.symbol.docComment = docComments.get(result);
            detail.access = extractAccessModifier(child, classNode, result, cancel);
            detail.isStatic = hasStaticModifier(child, result, cancel);
            detail.returnType = extractReturnType(child, result);
            detail.params = extractParameters(child, result, cancel);
            detail.isConstMethod = hasConstMethodQualifier(child, result, cancel);
            vec->push_back(std::move(detail));
        } else if (kind == ASYK_Field) {
            // a member outside a member group
            CSTSymbolDetail detail;
            detail.symbol = make_symbol_info(child, kind, getNodeName(child, result));
            detail.symbol.docComment = docComments.get(result);
            detail.access = extractAccessModifier(child, classNode, result, cancel);
            detail.isStatic = hasStaticModifier(child, result, cancel);
            detail.typeName = extractTypeName(child, classNode, result);
            vec->push_back(std::move(detail));
        } else if (strcmp(type, "constant_declaration") == 0) {
            CSTSymbolDetail detail;
            detail.symbol = make_symbol_info(child, ASYK_Constant, getNodeName(child, result));
            detail.symbol.docComment = docComments.get(result);
            detail.access = extractAccessModifier(child, classNode, result, cancel);
            vec->push_back(std::move(detail));
        }

        return !cancel.failed();
    });
}

void CSTSearcher::collectClassMembers(TSNode classNode, const AstParseResult* result,
                                       std::vector<CSTSymbolDetail>* vec,
                                       bool includeInherited,
                                       CSTCancelCheck& cancel) {
    // Prevent infinite loops in inheritance; the name of each class is recorded before its parents are visited
    std::vector<std::string> visited;
    auto enterClass = [&](TSNode cls) -> bool {
        std::string className = getNodeName(cls, result);
        if (std::find(visited.begin(), visited.end(), className) != visited.end()) {
            return false;
        }
        visited.push_back(std::move(className));
        return true;
    };
    enterClass(classNode);

    // The members of the parent classes, depth-first in declaration order, precede the members of each class,
    // whose superclass_list precedes its body; the stack holds each class with the parent classes still to visit
    struct ClassFrame {
        TSNode cls;
        std::vector<std::string> parents;
        size_t nextParent;
    };
    std::vector<ClassFrame> stack;
    stack.push_back({classNode, includeInherited ? getParentClassNames(classNode, result, cancel)
        : std::vector<std::string>(), 0});
    TSNode rootNode = ts_tree_root_node(result->getTree());
    while (!stack.empty()) {
        if (cancel()) {
            return;
        }
        ClassFrame& frame = stack.back();
        if (frame.nextParent < frame.parents.size()) {
            // Find parent class in tree and collect its members
            std::string parentName = frame.parents[frame.nextParent++];
            TSNode parentClass = rootNode;  // initialized; overwritten by findDeclarationByName
            if (findDeclarationByName(rootNode, result, parentName, "class_declaration", &parentClass, cancel)
                && enterClass(parentClass)) {
                stack.push_back({parentClass, getParentClassNames(parentClass, result, cancel), 0});
            }
            continue;
        }
        addOwnClassMembers(frame.cls, result, vec, cancel);
        stack.pop_back();
    }
}

void CSTSearcher::collectNamespaceMembers(TSNode nsNode, const AstParseResult* result,
                                           std::vector<CSTSymbolDetail>* vec, CSTCancelCheck& cancel) {
    CSTDocComments docComments;
    cst_for_each_child(nsNode, false, cancel, [&](TSNode child) {
        if (docComments.add(child) || !ts_node_is_named(child)) {
            return true;
        }
        ASTSymbolKind kind = nodeTypeToSymbolKind(ts_node_type(child));

        if (kind != ASYK_None) {
            CSTSymbolDetail detail;
            detail.symbol = make_symbol_info(child, kind, getNodeName(child, result));
            detail.symbol.docComment = docComments.get(result);
            detail.access = extractAccessModifier(child, nsNode, result, cancel);

            if (kind == ASYK_Function) {
                detail.returnType = extractReturnType(child, result);
                detail.params = extractParameters(child, result, cancel);
                detail.isConstMethod = hasConstMethodQualifier(child, result, cancel);
            }

            vec->push_back(std::move(detail));
        }
        return !cancel.failed();
    });
}

void CSTSearcher::collectHashdeclMembers(TSNode hdNode, const AstParseResult* result,
                                          std::vector<CSTSymbolDetail>* vec, CSTCancelCheck& cancel) {
    CSTDocComments docComments;
    cst_for_each_child(hdNode, false, cancel, [&](TSNode child) {
        if (docComments.add(child) || strcmp(ts_node_type(child), "hashdecl_member") != 0) {
            return true;
        }
        CSTSymbolDetail detail;
        detail.symbol = make_symbol_info(child, ASYK_Field, getFieldText(child, "name", result));
        detail.symbol.docComment = docComments.get(result);
        detail.typeName = getFieldText(child, "type", result);
        vec->push_back(std::move(detail));
        return true;
    });
}

void CSTSearcher::collectEnumMembers(TSNode enumNode, const AstParseResult* result,
                                      std::vector<CSTSymbolDetail>* vec, CSTCancelCheck& cancel) {
    CSTDocComments docComments;
    cst_for_each_child(enumNode, false, cancel, [&](TSNode child) {
        if (docComments.add(child) || strcmp(ts_node_type(child), "enum_member") != 0) {
            return true;
        }
        CSTSymbolDetail detail;
        detail.symbol = make_symbol_info(child, ASYK_Constant, getFieldText(child, "name", result));
        detail.symbol.docComment = docComments.get(result);
        // Store enum value if present
        std::string val = getFieldText(child, "value", result);
        if (!val.empty()) {
            detail.typeName = val;
        }
        vec->push_back(std::move(detail));
        return true;
    });
}

std::vector<CSTSymbolDetail>* CSTSearcher::findTypeMembers(
    const AstParseResult* result,
    const std::string& typeName,
    CSTCancelCheck& cancel,
    bool includeInherited) {

    if (!result || typeName.empty()) {
        return nullptr;
    }

    TSNode root = ts_tree_root_node(result->getTree());
    std::unique_ptr<std::vector<CSTSymbolDetail>> vec(new std::vector<CSTSymbolDetail>);

    TSNode found = root;  // initialized; overwritten by findDeclarationByName
    if (findDeclarationByName(root, result, typeName, "class_declaration", &found, cancel)) {
        collectClassMembers(found, result, vec.get(), includeInherited, cancel);
    } else if (findDeclarationByName(root, result, typeName, "namespace_declaration", &found, cancel)) {
        collectNamespaceMembers(found, result, vec.get(), cancel);
    } else if (findDeclarationByName(root, result, typeName, "hashdecl_declaration", &found, cancel)) {
        collectHashdeclMembers(found, result, vec.get(), cancel);
    } else if (findDeclarationByName(root, result, typeName, "enum_declaration", &found, cancel)) {
        collectEnumMembers(found, result, vec.get(), cancel);
    }

    if (vec->empty() || cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// Resolve definition
// --------------------------------------------------------------------------

//! Check if a usage kind is a declaration name (already at definition).
static bool isDeclNameUsage(ASTSymbolUsageKind usage) {
    switch (usage) {
        case ASUK_ClassDeclName:
        case ASUK_ConstantDeclName:
        case ASUK_FuncDeclName:
        case ASUK_NamespaceDeclName:
        case ASUK_VarDeclName:
        case ASUK_HashDeclName:
        case ASUK_HashMemberName:
        case ASUK_TypedefDeclName:
        case ASUK_ModuleDeclName:
            return true;
        default:
            return false;
    }
}

//! Returns true if a node declares a class member that definitions resolve to
static bool isClassMemberDeclaration(const char* type) {
    return strcmp(type, "method_declaration") == 0 ||
        strcmp(type, "constructor_declaration") == 0 ||
        strcmp(type, "destructor_declaration") == 0 ||
        strcmp(type, "copy_method") == 0 ||
        strcmp(type, "member_declaration") == 0 ||
        strcmp(type, "constant_declaration") == 0;
}

//! Search direct members of a class body (no inheritance walk).
bool CSTSearcher::findMemberInClassBody(TSNode classNode, const AstParseResult* result,
                                         const std::string& name, TSNode* outNode, CSTCancelCheck& cancel) {
    bool found = false;
    // returns false when the member is found
    auto check = [&](TSNode member) {
        if (isClassMemberDeclaration(ts_node_type(member)) && CSTSearcher::getNodeName(member, result) == name) {
            *outNode = member;
            found = true;
            return false;
        }
        return true;
    };
    cst_for_each_child(classNode, true, cancel, [&](TSNode child) {
        // Direct children: method, constructor, destructor, member, constant
        if (!check(child)) {
            return false;
        }
        // member_group: walk its children
        if (strcmp(ts_node_type(child), "member_group") == 0) {
            cst_for_each_child(child, true, cancel, check);
        }
        return !found && !cancel.failed();
    });
    return found;
}

//! Search a class body for a member matching a name, walking the inheritance chain.
bool CSTSearcher::findMemberInClass(TSNode classNode, const AstParseResult* result,
                                     const std::string& name, TSNode* outNode, CSTCancelCheck& cancel) {
    std::vector<std::string> visited;
    // the classes whose parent classes are still to be searched, depth-first in declaration order
    struct ClassFrame {
        std::vector<std::string> parents;
        size_t nextParent;
    };
    std::vector<ClassFrame> stack;
    TSNode root = ts_tree_root_node(result->getTree());
    TSNode cls = classNode;
    while (true) {
        // Cycle detection
        if (!checkVisitedClass(cls, result, visited)) {
            // Search direct members
            if (findMemberInClassBody(cls, result, name, outNode, cancel)) {
                return true;
            }
            stack.push_back({getParentClassNames(cls, result, cancel), 0});
        }

        // Find the next parent class to search
        bool next = false;
        while (!next && !stack.empty()) {
            if (cancel()) {
                return false;
            }
            ClassFrame& frame = stack.back();
            if (frame.nextParent == frame.parents.size()) {
                stack.pop_back();
                continue;
            }
            const std::string& parentName = frame.parents[frame.nextParent++];
            TSNode parentClass = root;
            if (CSTSearcher::findDeclarationByName(root, result, parentName, "class_declaration", &parentClass,
                    cancel)) {
                cls = parentClass;
                next = true;
            }
        }
        if (!next) {
            return false;
        }
    }
}

//! Finds a variable declared by the variable_declarator children of a local_variable_declaration
/** @return true if the variable was found or the search was cancelled
*/
static bool findDeclarator(TSNode decl, const AstParseResult* result, const std::string& name, TSNode* outNode,
        bool& found, CSTCancelCheck& cancel) {
    return !cst_for_each_child(decl, true, cancel, [&](TSNode declChild) {
        if (strcmp(ts_node_type(declChild), "variable_declarator") == 0) {
            TSNode nameNode = ts_node_child_by_field_name(declChild, "name", 4);
            if (!ts_node_is_null(nameNode) && result->getNodeText(nameNode) == name) {
                *outNode = nameNode;
                found = true;
                return false;
            }
        }
        return true;
    });
}

bool CSTSearcher::findLocalDeclaration(
    const std::vector<TSNode>& ancestors,
    const AstParseResult* result,
    const std::string& name,
    uint32_t line, uint32_t col,
    TSNode* outNode,
    CSTCancelCheck& cancel) {

    bool found = false;
    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return false;
        }
        const char* type = ts_node_type(ancestors[i]);

        // Check foreach_statement: iterator variable
        if (strcmp(type, "foreach_statement") == 0) {
            TSNode varNode = ts_node_child_by_field_name(ancestors[i], "variable", 8);
            if (!ts_node_is_null(varNode)) {
                // The variable field might be an identifier or a typed declaration
                // Check if the variable field's text contains the name
                std::string varText = result->getNodeText(varNode);
                // For "int item", the variable field includes the type — find the
                // identifier within it
                if (varText == name) {
                    *outNode = varNode;
                    return true;
                }
                // Try to find the name child within the variable node
                TSNode nameChild = ts_node_child_by_field_name(varNode, "name", 4);
                if (!ts_node_is_null(nameChild)) {
                    std::string nameText = result->getNodeText(nameChild);
                    if (nameText == name) {
                        *outNode = nameChild;
                        return true;
                    }
                }
            }
        }

        // Check any block ancestor: search locals declared before cursor position.
        // This handles locals in function bodies, if/while/for blocks, etc.
        if (strcmp(type, "block") == 0) {
            // Search local_variable_declaration children before position
            cst_for_each_child(ancestors[i], true, cancel, [&](TSNode child) {
                TSPoint childStart = ts_node_start_point(child);
                if (childStart.row > line ||
                    (childStart.row == line && childStart.column > col)) {
                    return false;
                }

                const char* childType = ts_node_type(child);

                // Check local_variable_declaration directly
                if (strcmp(childType, "local_variable_declaration") == 0
                    && findDeclarator(child, result, name, outNode, found, cancel)) {
                    return false;
                }

                // Also check expression_statement containing local_variable_declaration
                if (strcmp(childType, "expression_statement") == 0) {
                    return cst_for_each_child(child, true, cancel, [&](TSNode exprChild) {
                        return strcmp(ts_node_type(exprChild), "local_variable_declaration") != 0
                            || !findDeclarator(exprChild, result, name, outNode, found, cancel);
                    });
                }
                return true;
            });
            if (found || cancel.failed()) {
                return found;
            }

            // If this block is the body of a function, method or closure, also search its parameters
            if (i + 1 < ancestors.size()) {
                const char* parentType = ts_node_type(ancestors[i + 1]);
                if (isCallableScope(parentType)) {
                    TSNode params = getParameterList(ancestors[i + 1], cancel);
                    if (!ts_node_is_null(params)) {
                        cst_for_each_child(params, true, cancel, [&](TSNode param) {
                            if (strcmp(ts_node_type(param), "parameter") == 0
                                && getFieldText(param, "name", result) == name) {
                                *outNode = getNameNode(param);
                                found = true;
                                return false;
                            }
                            return true;
                        });
                        if (found || cancel.failed()) {
                            return found;
                        }
                    }
                }
            }
        }
    }

    return false;
}

//! Finds a variable declared at the top level of a document
static bool findTopLevelVariable(TSNode root, const AstParseResult* result, const std::string& name,
        TSNode* outNode, CSTCancelCheck& cancel) {
    bool found = false;
    cst_for_each_child(root, true, cancel, [&](TSNode child) {
        return strcmp(ts_node_type(child), "local_variable_declaration") != 0
            || !findDeclarator(child, result, name, outNode, found, cancel);
    });
    return found;
}

std::vector<TSNode>* CSTSearcher::resolveDefinition(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    if (!result) {
        return nullptr;
    }

    // 1. Get symbol info at position
    CSTSymbolInfo si = findSymbolInfo(result, line, col, cancel);

    // 2. Get ancestors for context analysis
    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return nullptr;
    }

    // If findSymbolInfo didn't find a name (no declaration ancestor), fall back
    // to the leaf node text (handles bare identifiers in expression contexts)
    if (si.name.empty()) {
        std::string nodeText = result->getNodeText(ancestors[0]);
        if (nodeText.empty()) {
            return nullptr;
        }
        si.name = nodeText;
    }

    // 3. If already at a declaration name, return nullptr
    if (isDeclNameUsage(si.usage)) {
        return nullptr;
    }

    TSNode root = result->getRootNode();
    TSNode foundNode = make_null_node();
    // returns the definition that was found, unless the search was cancelled
    auto found = [&](TSNode node) -> std::vector<TSNode>* {
        if (cancel.failed()) {
            return nullptr;
        }
        std::unique_ptr<std::vector<TSNode>> rv(new std::vector<TSNode>);
        rv->push_back(node);
        return rv.release();
    };

    // 4. MEMBER ACCESS: Check if parent is member_expression
    if (ancestors.size() >= 2) {
        TSNode parentNode = ancestors[1];
        const char* parentType = ts_node_type(parentNode);
        if (strcmp(parentType, "member_expression") == 0) {
            // Check if we're the "member" field (right side of the dot)
            TSNode memberField = ts_node_child_by_field_name(parentNode, "member", 6);
            if (!ts_node_is_null(memberField) && ts_node_eq(memberField, ancestors[0])) {
                // Get the "object" field's type
                TSNode objNode = ts_node_child_by_field_name(parentNode, "object", 6);
                if (!ts_node_is_null(objNode)) {
                    TSPoint objPos = ts_node_start_point(objNode);
                    std::string typeName = getSymbolType(result, objPos.row, objPos.column, cancel);
                    if (!typeName.empty()) {
                        // Find the class declaration and search for the member
                        TSNode classNode = make_null_node();
                        if (findDeclarationByName(root, result, typeName,
                                                   "class_declaration", &classNode, cancel)) {
                            TSNode memberNode = make_null_node();
                            if (findMemberInClass(classNode, result, si.name, &memberNode, cancel)) {
                                return found(memberNode);
                            }
                        }
                    }
                }
            }
        }
    }

    // 5. SCOPE ACCESS: Check if we're inside a scoped_identifier
    for (size_t i = 1; i < ancestors.size(); i++) {
        if (cancel()) {
            return nullptr;
        }
        const char* ancType = ts_node_type(ancestors[i]);
        if (strcmp(ancType, "scoped_identifier") == 0) {
            // Extract the scope part (everything before the last ::)
            std::string fullText = result->getNodeText(ancestors[i]);
            size_t lastColon = fullText.rfind("::");
            if (lastColon != std::string::npos) {
                std::string scopeName = fullText.substr(0, lastColon);
                // Try to find as a class
                TSNode scopeNode = make_null_node();
                if (findDeclarationByName(root, result, scopeName,
                                           "class_declaration", &scopeNode, cancel)) {
                    TSNode memberNode = make_null_node();
                    if (findMemberInClass(scopeNode, result, si.name, &memberNode, cancel)) {
                        return found(memberNode);
                    }
                }
                // Try to find as a namespace
                if (findDeclarationByName(root, result, scopeName,
                                           "namespace_declaration", &scopeNode, cancel)) {
                    // Search namespace body for the declaration
                    if (findDeclarationByName(scopeNode, result, si.name,
                                               nullptr, &foundNode, cancel)) {
                        return found(foundNode);
                    }
                }
            }
            break;
        }
        // Only walk through simple ancestors, not past declarations
        if (CSTSearcher::isDeclarationNode(ancType)) {
            break;
        }
    }

    // 6. LOCAL VARIABLE / PARAMETER
    if (findLocalDeclaration(ancestors, result, si.name, line, col, &foundNode, cancel)) {
        return found(foundNode);
    }

    // 6.5. CLASS MEMBER (bare identifier inside a method)
    // When inside a method body, check the enclosing class for a matching member
    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return nullptr;
        }
        const char* atype = ts_node_type(ancestors[i]);
        if (strcmp(atype, "class_declaration") == 0) {
            if (findMemberInClass(ancestors[i], result, si.name, &foundNode, cancel)) {
                return found(foundNode);
            }
            break;
        }
    }

    // 7. TOP-LEVEL DECLARATION (named declarations like class, function, etc.)
    if (findDeclarationByName(root, result, si.name, nullptr, &foundNode, cancel)) {
        return found(foundNode);
    }

    // 7.5. TOP-LEVEL VARIABLE DECLARATION (local_variable_declaration → variable_declarator)
    // findDeclarationByName doesn't find these because getNodeName returns empty for
    // local_variable_declaration (name is in variable_declarator child)
    if (findTopLevelVariable(root, result, si.name, &foundNode, cancel)) {
        return found(foundNode);
    }

    // 8. Not found in this document
    return nullptr;
}

// --------------------------------------------------------------------------
// Cross-document definition resolution
// --------------------------------------------------------------------------

bool CSTSearcher::findDeclarationByNameCrossDoc(
    TSNode root, const AstParseResult* result,
    const std::string& name, const char* nodeType,
    TSNode* outNode, const AstParseResult** outResult,
    const std::vector<DocumentRef>& otherDocs,
    CSTCancelCheck& cancel) {

    // Try current document first
    if (findDeclarationByName(root, result, name, nodeType, outNode, cancel)) {
        *outResult = result;
        return true;
    }

    // Search other documents
    for (const auto& doc : otherDocs) {
        if (cancel()) {
            return false;
        }
        if (!doc.result) {
            continue;
        }
        TSNode otherRoot = doc.result->getRootNode();
        if (findDeclarationByName(otherRoot, doc.result, name, nodeType, outNode, cancel)) {
            *outResult = doc.result;
            return true;
        }
    }

    return false;
}

bool CSTSearcher::findMemberInClassCrossDoc(
    TSNode classNode, const AstParseResult* result,
    const std::string& name, TSNode* outNode,
    const AstParseResult** outResult,
    const std::vector<DocumentRef>& otherDocs,
    CSTCancelCheck& cancel) {

    std::vector<std::string> visited;
    // the classes whose parent classes are still to be searched, depth-first in declaration order; parent classes
    // are looked up from the document of the class that names them
    struct ClassFrame {
        const AstParseResult* result;
        std::vector<std::string> parents;
        size_t nextParent;
    };
    std::vector<ClassFrame> stack;
    TSNode cls = classNode;
    const AstParseResult* clsResult = result;
    while (true) {
        // Cycle detection
        if (!checkVisitedClass(cls, clsResult, visited)) {
            // Search direct members using shared helper
            if (findMemberInClassBody(cls, clsResult, name, outNode, cancel)) {
                *outResult = clsResult;
                return true;
            }
            stack.push_back({clsResult, getParentClassNames(cls, clsResult, cancel), 0});
        }

        // Find the next parent class to search across all documents
        bool next = false;
        while (!next && !stack.empty()) {
            if (cancel()) {
                return false;
            }
            ClassFrame& frame = stack.back();
            if (frame.nextParent == frame.parents.size()) {
                stack.pop_back();
                continue;
            }
            const std::string& parentName = frame.parents[frame.nextParent++];
            TSNode parentClass = make_null_node();
            const AstParseResult* parentResult = nullptr;
            if (findDeclarationByNameCrossDoc(frame.result->getRootNode(), frame.result, parentName,
                    "class_declaration", &parentClass, &parentResult, otherDocs, cancel)) {
                cls = parentClass;
                clsResult = parentResult;
                next = true;
            }
        }
        if (!next) {
            return false;
        }
    }
}

//! Look up the URI for a found result — empty string means current document.
static std::string lookupUri(const AstParseResult* foundResult,
                             const AstParseResult* currentResult,
                             const std::vector<DocumentRef>& otherDocs) {
    if (foundResult == currentResult) {
        return "";
    }
    for (const auto& doc : otherDocs) {
        if (doc.result == foundResult) {
            return doc.uri;
        }
    }
    return "";
}

std::vector<DefinitionResult>* CSTSearcher::resolveDefinitionCrossDoc(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    const std::vector<DocumentRef>& otherDocs,
    CSTCancelCheck& cancel) {

    if (!result) {
        return nullptr;
    }

    // 1. Get symbol info at position
    CSTSymbolInfo si = findSymbolInfo(result, line, col, cancel);

    // 2. Get ancestors for context analysis
    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    if (ancestors.empty()) {
        return nullptr;
    }

    // Fall back to leaf node text if findSymbolInfo didn't find a name
    if (si.name.empty()) {
        std::string nodeText = result->getNodeText(ancestors[0]);
        if (nodeText.empty()) {
            return nullptr;
        }
        si.name = nodeText;
    }

    // 3. If already at a declaration name, return nullptr
    if (isDeclNameUsage(si.usage)) {
        return nullptr;
    }

    TSNode root = result->getRootNode();
    TSNode foundNode = make_null_node();
    const AstParseResult* foundResult = nullptr;
    // returns the definition that was found, unless the search was cancelled
    auto found = [&](TSNode node, const AstParseResult* nodeResult) -> std::vector<DefinitionResult>* {
        if (cancel.failed()) {
            return nullptr;
        }
        std::unique_ptr<std::vector<DefinitionResult>> rv(new std::vector<DefinitionResult>);
        rv->push_back({node, lookupUri(nodeResult, result, otherDocs)});
        return rv.release();
    };

    // 4. MEMBER ACCESS: Check if parent is member_expression
    if (ancestors.size() >= 2) {
        TSNode parentNode = ancestors[1];
        const char* parentType = ts_node_type(parentNode);
        if (strcmp(parentType, "member_expression") == 0) {
            TSNode memberField = ts_node_child_by_field_name(parentNode, "member", 6);
            if (!ts_node_is_null(memberField) && ts_node_eq(memberField, ancestors[0])) {
                TSNode objNode = ts_node_child_by_field_name(parentNode, "object", 6);
                if (!ts_node_is_null(objNode)) {
                    TSPoint objPos = ts_node_start_point(objNode);
                    std::string typeName = getSymbolType(result, objPos.row, objPos.column, cancel);
                    if (!typeName.empty()) {
                        TSNode classNode = make_null_node();
                        const AstParseResult* classResult = nullptr;
                        if (findDeclarationByNameCrossDoc(root, result, typeName,
                                "class_declaration", &classNode, &classResult, otherDocs, cancel)) {
                            if (findMemberInClassCrossDoc(classNode, classResult,
                                    si.name, &foundNode, &foundResult, otherDocs, cancel)) {
                                return found(foundNode, foundResult);
                            }
                        }
                    }
                }
            }
        }
    }

    // 5. SCOPE ACCESS: Check if we're inside a scoped_identifier
    for (size_t i = 1; i < ancestors.size(); i++) {
        if (cancel()) {
            return nullptr;
        }
        const char* ancType = ts_node_type(ancestors[i]);
        if (strcmp(ancType, "scoped_identifier") == 0) {
            std::string fullText = result->getNodeText(ancestors[i]);
            size_t lastColon = fullText.rfind("::");
            if (lastColon != std::string::npos) {
                std::string scopeName = fullText.substr(0, lastColon);
                // Try as a class
                TSNode scopeNode = make_null_node();
                const AstParseResult* scopeResult = nullptr;
                if (findDeclarationByNameCrossDoc(root, result, scopeName,
                        "class_declaration", &scopeNode, &scopeResult, otherDocs, cancel)) {
                    if (findMemberInClassCrossDoc(scopeNode, scopeResult,
                            si.name, &foundNode, &foundResult, otherDocs, cancel)) {
                        return found(foundNode, foundResult);
                    }
                }
                // Try as a namespace — search only within the namespace node
                if (findDeclarationByNameCrossDoc(root, result, scopeName,
                        "namespace_declaration", &scopeNode, &scopeResult, otherDocs, cancel)) {
                    if (findDeclarationByName(scopeNode, scopeResult,
                            si.name, nullptr, &foundNode, cancel)) {
                        return found(foundNode, scopeResult);
                    }
                }
            }
            break;
        }
        if (CSTSearcher::isDeclarationNode(ancType)) {
            break;
        }
    }

    // 6. LOCAL VARIABLE / PARAMETER (always local — no cross-doc needed)
    if (findLocalDeclaration(ancestors, result, si.name, line, col, &foundNode, cancel)) {
        return found(foundNode, result);
    }

    // 6.5. CLASS MEMBER (bare identifier inside a method)
    for (size_t i = 0; i < ancestors.size(); i++) {
        if (cancel()) {
            return nullptr;
        }
        const char* atype = ts_node_type(ancestors[i]);
        if (strcmp(atype, "class_declaration") == 0) {
            if (findMemberInClassCrossDoc(ancestors[i], result,
                    si.name, &foundNode, &foundResult, otherDocs, cancel)) {
                return found(foundNode, foundResult);
            }
            break;
        }
    }

    // 7. TOP-LEVEL DECLARATION (cross-doc aware)
    {
        const AstParseResult* topResult = nullptr;
        if (findDeclarationByNameCrossDoc(root, result, si.name, nullptr,
                &foundNode, &topResult, otherDocs, cancel)) {
            return found(foundNode, topResult);
        }
    }

    // 7.5. TOP-LEVEL VARIABLE DECLARATION (always local)
    if (findTopLevelVariable(root, result, si.name, &foundNode, cancel)) {
        return found(foundNode, result);
    }

    // 8. Not found
    return nullptr;
}

// --------------------------------------------------------------------------
// Hover info
// --------------------------------------------------------------------------

std::string CSTSearcher::buildClassSignature(TSNode node, const AstParseResult* result, CSTCancelCheck& cancel) {
    std::ostringstream ss;

    // Collect modifiers before "class" keyword
    cst_for_each_child(node, false, cancel, [&](TSNode child) {
        const char* childType = ts_node_type(child);
        if (strcmp(childType, "class") == 0) {
            return false; // Stop before "class" keyword
        }
        if (strcmp(childType, "access_modifier") == 0 ||
            strcmp(childType, "public") == 0 ||
            strcmp(childType, "private") == 0) {
            std::string text = result->getNodeText(child);
            ss << text << " ";
        }
        return true;
    });

    ss << "class " << getNodeName(node, result);

    // Superclasses
    TSNode inherits = ts_node_child_by_field_name(node, "superclasses", 12);
    if (!ts_node_is_null(inherits)) {
        ss << " inherits " << result->getNodeText(inherits);
    }

    return ss.str();
}

std::string CSTSearcher::buildFunctionSignature(TSNode node, const AstParseResult* result, CSTCancelCheck& cancel) {
    std::ostringstream ss;

    const char* nodeType = ts_node_type(node);

    // Collect modifiers
    cst_for_each_child(node, false, cancel, [&](TSNode child) {
        const char* childType = ts_node_type(child);
        // Stop at function name or keyword
        if (strcmp(childType, "identifier") == 0 ||
            strcmp(childType, "scoped_identifier") == 0 ||
            strcmp(childType, "constructor") == 0 ||
            strcmp(childType, "destructor") == 0 ||
            strcmp(childType, "sub") == 0 ||
            strcmp(childType, "parameter_list") == 0) {
            return false;
        }
        // the grammar groups the modifiers in a "modifiers" node
        if (strcmp(childType, "modifiers") == 0) {
            cst_for_each_child(child, true, cancel, [&](TSNode modifier) {
                ss << result->getNodeText(modifier) << " ";
                return true;
            });
            return true;
        }
        if (strcmp(childType, "access_modifier") == 0 ||
            strcmp(childType, "static") == 0 ||
            strcmp(childType, "abstract") == 0 ||
            strcmp(childType, "@override") == 0 ||
            strcmp(childType, "synchronized") == 0 ||
            strcmp(childType, "deprecated") == 0) {
            ss << result->getNodeText(child) << " ";
        }
        // Return type; the grammar wraps it in a "type" node
        if (strcmp(childType, "type") == 0 ||
            strcmp(childType, "simple_type") == 0 ||
            strcmp(childType, "complex_type") == 0 ||
            strcmp(childType, "nothing_type") == 0) {
            ss << result->getNodeText(child) << " ";
        }
        return true;
    });

    if (strcmp(nodeType, "constructor_declaration") == 0) {
        ss << "constructor";
    } else if (strcmp(nodeType, "destructor_declaration") == 0) {
        ss << "destructor";
    } else if (strcmp(nodeType, "function_declaration") == 0) {
        ss << "sub " << getNodeName(node, result);
    } else {
        ss << getNodeName(node, result);
    }

    ss << getParameterListText(node, result, cancel);

    if (hasConstMethodQualifier(node, result, cancel)) {
        ss << " const";
    }

    // the attribute list (ex: [dom=PROCESS_CONTROL]), which declares the functional domains of the code
    TSNode attrs = cst_find_named_child(node, "callable_attributes", cancel);
    if (!ts_node_is_null(attrs)) {
        ss << " " << result->getNodeText(attrs);
    }

    // Returns clause
    TSNode returns = ts_node_child_by_field_name(node, "returns", 7);
    if (!ts_node_is_null(returns)) {
        ss << " returns " << result->getNodeText(returns);
    }

    return ss.str();
}

std::string CSTSearcher::buildConstantSignature(TSNode node, const AstParseResult* result) {
    std::ostringstream ss;
    ss << "const " << getNodeName(node, result);

    TSNode value = ts_node_child_by_field_name(node, "value", 5);
    if (!ts_node_is_null(value)) {
        std::string valText = result->getNodeText(value);
        // Truncate long values
        if (valText.size() > 60) {
            valText = valText.substr(0, 57) + "...";
        }
        ss << " = " << valText;
    }

    return ss.str();
}

std::string CSTSearcher::buildVariableSignature(TSNode node, const AstParseResult* result, CSTCancelCheck& cancel) {
    std::ostringstream ss;

    const char* nodeType = ts_node_type(node);
    if (strcmp(nodeType, "global_variable_declaration") == 0) {
        // Check for our/my/thread_local
        cst_for_each_child(node, false, cancel, [&](TSNode child) {
            const char* childType = ts_node_type(child);
            if (strcmp(childType, "our") == 0 || strcmp(childType, "my") == 0 ||
                strcmp(childType, "thread_local") == 0) {
                ss << result->getNodeText(child) << " ";
                return false;
            }
            return true;
        });
    }

    std::string typeText = getFieldText(node, "type", result);
    if (!typeText.empty()) {
        ss << typeText << " ";
    }

    ss << getNodeName(node, result);

    return ss.str();
}

std::string CSTSearcher::buildHashdeclSignature(TSNode node, const AstParseResult* result) {
    std::ostringstream ss;
    ss << "hashdecl " << getNodeName(node, result);

    TSNode inherits = ts_node_child_by_field_name(node, "superclasses", 12);
    if (!ts_node_is_null(inherits)) {
        ss << " inherits " << result->getNodeText(inherits);
    }

    return ss.str();
}

std::string CSTSearcher::buildTypedefSignature(TSNode node, const AstParseResult* result) {
    std::ostringstream ss;
    ss << "typedef " << getNodeName(node, result);

    TSNode typeNode = ts_node_child_by_field_name(node, "type", 4);
    if (!ts_node_is_null(typeNode)) {
        ss << " = " << result->getNodeText(typeNode);
    }

    return ss.str();
}

std::string CSTSearcher::buildHashMemberSignature(TSNode node, const AstParseResult* result) {
    std::ostringstream ss;

    std::string typeText = getFieldText(node, "type", result);
    if (!typeText.empty()) {
        ss << typeText << " ";
    }

    ss << getNodeName(node, result);

    return ss.str();
}

std::string CSTSearcher::buildHoverInfo(
    const AstParseResult* result,
    ASTSymbolKind kind,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel,
    std::string* docComment) {

    if (!result) {
        return std::string();
    }

    // Map Method and Constructor to Function for lookup (matching old behavior)
    if (kind == ASYK_Method) {
        kind = ASYK_Function;
    }
    if (kind == ASYK_Constructor) {
        kind = ASYK_Function;
    }

    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);

    // Find the nearest ancestor matching the requested kind
    for (const auto& node : ancestors) {
        if (cancel()) {
            return std::string();
        }
        const char* type = ts_node_type(node);
        ASTSymbolKind nodeKind = nodeTypeToSymbolKind(type);

        std::string signature;
        // Constructor/destructor/method all match ASYK_Function (after mapping)
        if (kind == ASYK_Function &&
            (nodeKind == ASYK_Function || nodeKind == ASYK_Method ||
             nodeKind == ASYK_Constructor)) {
            signature = buildFunctionSignature(node, result, cancel);
        } else if (nodeKind == kind) {
            switch (kind) {
                case ASYK_Class:
                    signature = buildClassSignature(node, result, cancel);
                    break;
                case ASYK_Constant:
                    signature = buildConstantSignature(node, result);
                    break;
                case ASYK_Interface:
                    signature = buildHashdeclSignature(node, result);
                    break;
                case ASYK_Field:
                    signature = buildHashMemberSignature(node, result);
                    break;
                case ASYK_Variable:
                    signature = buildVariableSignature(node, result, cancel);
                    break;
                case ASYK_TypeAlias:
                    signature = buildTypedefSignature(node, result);
                    break;
                case ASYK_Module:
                    signature = "module " + getNodeName(node, result);
                    break;
                default:
                    // other kinds have no hover; the search continues with the ancestors
                    continue;
            }
        } else {
            continue;
        }
        if (docComment && !signature.empty()) {
            *docComment = cst_get_doc_comment(node, result, cancel);
        }
        return signature;
    }

    return std::string();
}

// --------------------------------------------------------------------------
// findReferencesCrossDoc
// --------------------------------------------------------------------------

std::vector<DefinitionResult>* CSTSearcher::findReferencesCrossDoc(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    bool includeDecl,
    const std::vector<DocumentRef>& otherDocs,
    CSTCancelCheck& cancel,
    const MemberRefContext* memberCtx) {

    RefTarget target;
    if (!classify_reference_target(result, line, col, target, cancel) || cancel.failed()) {
        return nullptr;
    }

    MemberRefContext localCtx;
    const MemberRefContext* effectiveCtx = memberCtx;
    if (target.kind == RefTargetKind::Unresolved && memberCtx && !memberCtx->resolvedMemberOwner.empty()) {
        target.kind = RefTargetKind::Member;
        target.ownerClass = memberCtx->resolvedMemberOwner;
    } else if (!memberCtx || (memberCtx->relatedTypes.empty() && memberCtx->resolvedMemberOwner.empty())) {
        resolve_local_class_context(result, target, localCtx, cancel);
        if (cancel.failed()) {
            return nullptr;
        }
        if (!localCtx.relatedTypes.empty()) {
            localCtx.skippedUntyped = memberCtx ? memberCtx->skippedUntyped : nullptr;
            effectiveCtx = &localCtx;
        }
    }

    std::unique_ptr<std::vector<DefinitionResult>> vec(new std::vector<DefinitionResult>());
    collect_filtered_refs_in_doc(result, result, "", target, includeDecl, *vec, cancel, effectiveCtx);
    if (!(target.kind == RefTargetKind::Local && target.isCallableLocal)) {
        for (const auto& docRef : otherDocs) {
            if (cancel.failed()) break;
            if (docRef.result) {
                collect_filtered_refs_in_doc(docRef.result, result, docRef.uri, target, includeDecl, *vec, cancel, effectiveCtx);
            }
        }
    }

    if (cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// getSuperclassNames
// --------------------------------------------------------------------------

std::vector<std::string>* CSTSearcher::getSuperclassNames(
    const AstParseResult* result,
    uint32_t line, uint32_t col,
    CSTCancelCheck& cancel) {

    if (!result) {
        return nullptr;
    }

    // Find the node at position and walk up to find a class_declaration
    std::vector<TSNode> ancestors = findNodeAndParents(result, line, col, cancel);
    TSNode classNode = make_null_node();
    for (const auto& node : ancestors) {
        const char* type = ts_node_type(node);
        if (strcmp(type, "class_declaration") == 0) {
            classNode = node;
            break;
        }
    }

    if (ts_node_is_null(classNode)) {
        return nullptr;
    }

    // Find the superclass_list child
    TSNode superList = cst_find_named_child(classNode, "superclass_list", cancel);
    if (ts_node_is_null(superList)) {
        return nullptr;
    }

    // Collect superclass names
    std::unique_ptr<std::vector<std::string>> vec(new std::vector<std::string>());
    cst_for_each_child(superList, true, cancel, [&](TSNode superNode) {
        if (strcmp(ts_node_type(superNode), "superclass") != 0) {
            return true;
        }
        // The superclass has optional access_modifier + identifier/scoped_identifier
        // Find the identifier or scoped_identifier child
        cst_for_each_child(superNode, true, cancel, [&](TSNode scChild) {
            const char* scType = ts_node_type(scChild);
            if (strcmp(scType, "identifier") == 0 || strcmp(scType, "scoped_identifier") == 0) {
                uint32_t start = ts_node_start_byte(scChild);
                uint32_t end = ts_node_end_byte(scChild);
                const std::string& src = result->getSource();
                if (start < end && end <= src.size()) {
                    vec->push_back(src.substr(start, end - start));
                }
                return false;
            }
            return true;
        });
        return !cancel.failed();
    });

    if (vec->empty() || cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

// --------------------------------------------------------------------------
// Semantic tokens
// --------------------------------------------------------------------------

//! Set of Qore keywords for semantic token classification.
static const std::unordered_set<std::string>& getQoreKeywords() {
    static const QoreNeverDestroyed<std::unordered_set<std::string>> kw(std::initializer_list<std::string>{
        "abstract", "background", "break", "case", "catch", "class", "const",
        "constructor", "continue", "default", "delete", "deprecated", "destructor",
        "do", "else", "enum", "exists", "final", "foldl", "foldr", "for",
        "foreach", "hashdecl", "if", "in", "inherits", "instanceof", "keys",
        "map", "module", "my", "namespace", "new", "on_error", "on_exit",
        "on_success", "our", "pop", "private", "private:hierarchy",
        "private:internal", "public", "push", "rethrow", "return", "returns",
        "select", "shift", "splice", "static", "sub", "switch", "synchronized",
        "thread_exit", "thread_local", "throw", "trim", "try", "typedef",
        "unshift", "where", "while",
    });
    return kw.value;
}

//! Check if a node type string is a Qore keyword.
static bool isKeyword(const char* type) {
    return getQoreKeywords().count(type) > 0;
}

//! Emit semantic token(s) for a potentially multi-line node.
static void emitToken(TSNode node, uint32_t tokenType, uint32_t tokenModifiers,
                       uint32_t startLine, uint32_t endLine,
                       const AstParseResult* result,
                       std::vector<SemanticToken>* vec) {
    TSPoint start = ts_node_start_point(node);
    TSPoint end = ts_node_end_point(node);

    if (start.row > endLine || end.row < startLine) {
        return;
    }

    if (start.row == end.row) {
        // Single-line token
        uint32_t len = end.column - start.column;
        if (len > 0) {
            vec->push_back({start.row, start.column, len, tokenType, tokenModifiers});
        }
    } else {
        // Multi-line token: emit one token per line
        const std::string& src = result->getSource();
        uint32_t byteStart = ts_node_start_byte(node);
        uint32_t byteEnd = ts_node_end_byte(node);

        if (byteEnd > src.size()) {
            byteEnd = (uint32_t)src.size();
        }

        // Find line boundaries
        uint32_t lineStart = start.row;
        uint32_t col = start.column;
        uint32_t pos = byteStart;

        while (pos < byteEnd && lineStart <= endLine) {
            // Find end of this line
            uint32_t lineEnd = pos;
            while (lineEnd < byteEnd && src[lineEnd] != '\n') {
                ++lineEnd;
            }

            if (lineStart >= startLine) {
                uint32_t len = lineEnd - pos;
                if (len > 0) {
                    vec->push_back({lineStart, col, len, tokenType, tokenModifiers});
                }
            }

            // Move to next line
            if (lineEnd < byteEnd && src[lineEnd] == '\n') {
                ++lineEnd;
            }
            pos = lineEnd;
            col = 0;
            ++lineStart;
        }
    }
}

std::vector<SemanticToken>* CSTSearcher::collectSemanticTokens(
        const AstParseResult* result,
        CSTCancelCheck& cancel,
        uint32_t startLine, uint32_t endLine) {
    if (!result) {
        return nullptr;
    }
    TSTree* tree = result->getTree();
    if (!tree) {
        return nullptr;
    }

    std::unique_ptr<std::vector<SemanticToken>> vec(new std::vector<SemanticToken>());
    TSNode root = ts_tree_root_node(tree);
    collectSemanticTokens(root, result, startLine, endLine, vec.get(), cancel);

    // Sort by position
    std::sort(vec->begin(), vec->end(),
        [](const SemanticToken& a, const SemanticToken& b) {
            if (a.line != b.line) {
                return a.line < b.line;
            }
            return a.startChar < b.startChar;
        });

    if (vec->empty() || cancel.failed()) {
        return nullptr;
    }
    return vec.release();
}

void CSTSearcher::collectSemanticTokens(
        TSNode root, const AstParseResult* result,
        uint32_t startLine, uint32_t endLine,
        std::vector<SemanticToken>* vec,
        CSTCancelCheck& cancel) {
    // the node at each depth of the walk, and whether a child of the node with the "name" field has been entered;
    // only the first such child is the name of its parent
    struct PathEntry {
        TSNode node;
        bool nameSeen;
    };
    std::vector<PathEntry> path;
    cst_walk(root, cancel, [&](const TSTreeCursor* cursor, TSNode node, uint32_t depth) {
        if (depth) {
            bool isNameField = false;
            const char* field = ts_tree_cursor_current_field_name(cursor);
            if (field && strcmp(field, "name") == 0 && !path[depth - 1].nameSeen) {
                path[depth - 1].nameSeen = true;
                isNameField = true;
            }
            uint32_t tokenType = 0;
            uint32_t tokenModifiers = 0;
            if (classifyNode(node, path[depth - 1].node, isNameField, result, tokenType, tokenModifiers, cancel)) {
                emitToken(node, tokenType, tokenModifiers, startLine, endLine, result, vec);
                // Don't walk into classified leaf tokens
                return CSTWalkAction::Skip;
            }
        }

        // Quick range check for structural nodes
        if (ts_node_end_point(node).row < startLine || ts_node_start_point(node).row > endLine) {
            return CSTWalkAction::Skip;
        }
        if (path.size() <= depth) {
            path.resize(depth + 1);
        }
        path[depth] = {node, false};
        return CSTWalkAction::Descend;
    });
}

//! Returns the last named child of a node, or a null node
static TSNode last_named_child(TSNode node, CSTCancelCheck& cancel) {
    TSNode last = {};
    cst_for_each_child(node, true, cancel, [&](TSNode child) {
        last = child;
        return true;
    });
    return last;
}

bool CSTSearcher::classifyNode(TSNode node, TSNode parent, bool isNameField,
                                const AstParseResult* result,
                                uint32_t& tokenType,
                                uint32_t& tokenModifiers,
                                CSTCancelCheck& cancel) {
    const char* type = ts_node_type(node);
    bool named = ts_node_is_named(node);

    if (!named) {
        // Anonymous node — check if it's a keyword
        if (isKeyword(type)) {
            tokenType = STT_Keyword;
            tokenModifiers = 0;
            return true;
        }
        // Operators
        if (strcmp(type, "+") == 0 || strcmp(type, "-") == 0
                || strcmp(type, "*") == 0 || strcmp(type, "/") == 0
                || strcmp(type, "%") == 0 || strcmp(type, "=") == 0
                || strcmp(type, "==") == 0 || strcmp(type, "!=") == 0
                || strcmp(type, "<") == 0 || strcmp(type, ">") == 0
                || strcmp(type, "<=") == 0 || strcmp(type, ">=") == 0
                || strcmp(type, "&&") == 0 || strcmp(type, "||") == 0
                || strcmp(type, "!") == 0 || strcmp(type, "&") == 0
                || strcmp(type, "|") == 0 || strcmp(type, "^") == 0
                || strcmp(type, "~") == 0 || strcmp(type, "<<") == 0
                || strcmp(type, ">>") == 0 || strcmp(type, ">>>") == 0
                || strcmp(type, "+=") == 0 || strcmp(type, "-=") == 0
                || strcmp(type, "*=") == 0 || strcmp(type, "/=") == 0
                || strcmp(type, "++") == 0 || strcmp(type, "--") == 0
                || strcmp(type, "?") == 0 || strcmp(type, ":") == 0
                || strcmp(type, "<=>") == 0 || strcmp(type, "??") == 0
                || strcmp(type, "=~") == 0 || strcmp(type, "!~") == 0
                || strcmp(type, "..") == 0 || strcmp(type, ".") == 0) {
            tokenType = STT_Operator;
            tokenModifiers = 0;
            return true;
        }
        return false;
    }

    // Named nodes
    // Comments (tree-sitter extras)
    if (strcmp(type, "comment") == 0 || strcmp(type, "line_comment") == 0
            || strcmp(type, "block_comment") == 0) {
        tokenType = STT_Comment;
        tokenModifiers = 0;
        return true;
    }

    // String literals
    if (strcmp(type, "string_literal") == 0
            || strcmp(type, "double_quoted_string") == 0
            || strcmp(type, "single_quoted_string") == 0
            || strcmp(type, "char_literal") == 0
            || strcmp(type, "backquote_string") == 0) {
        tokenType = STT_String;
        tokenModifiers = 0;
        return true;
    }

    // Number literals
    if (strcmp(type, "integer_literal") == 0
            || strcmp(type, "float_literal") == 0
            || strcmp(type, "number_literal") == 0) {
        tokenType = STT_Number;
        tokenModifiers = 0;
        return true;
    }

    // Regex
    if (strcmp(type, "regex_literal") == 0) {
        tokenType = STT_Regexp;
        tokenModifiers = 0;
        return true;
    }

    // Boolean/null constants
    if (strcmp(type, "true") == 0 || strcmp(type, "false") == 0
            || strcmp(type, "True") == 0 || strcmp(type, "False") == 0
            || strcmp(type, "NOTHING") == 0 || strcmp(type, "NULL") == 0) {
        tokenType = STT_Keyword;
        tokenModifiers = 0;
        return true;
    }

    // Type annotations
    if (strcmp(type, "simple_type") == 0 || strcmp(type, "scoped_type") == 0) {
        tokenType = STT_Type;
        tokenModifiers = 0;
        return true;
    }

    // Access modifier
    if (strcmp(type, "access_modifier") == 0) {
        tokenType = STT_Keyword;
        tokenModifiers = 0;
        return true;
    }

    // Parse directives (%modern, %requires, etc.)
    if (strcmp(type, "parse_directive") == 0) {
        tokenType = STT_Decorator;
        tokenModifiers = 0;
        return true;
    }

    // Relative date literals (P1D, PT5H, etc.)
    if (strcmp(type, "relative_date") == 0) {
        tokenType = STT_Number;
        tokenModifiers = 0;
        return true;
    }

    // Implicit arguments ($1, etc.)
    if (strcmp(type, "implicit_argument") == 0) {
        tokenType = STT_Variable;
        tokenModifiers = 0;
        return true;
    }

    // Variable name (e.g., $. prefixed)
    if (strcmp(type, "variable_name") == 0) {
        tokenType = STT_Variable;
        tokenModifiers = 0;
        return true;
    }

    // Identifiers — classify based on parent context
    if (isIdentifierLikeNode(type)) {
        const char* parentType = ts_node_type(parent);

        // A declaration's "name" field is given by the walk, which knows the field of each child
        if (isNameField) {
            // Declaration name
            if (strcmp(parentType, "class_declaration") == 0) {
                tokenType = STT_Class;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "function_declaration") == 0) {
                tokenType = STT_Function;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "method_declaration") == 0) {
                tokenType = STT_Method;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "namespace_declaration") == 0) {
                tokenType = STT_Namespace;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "enum_declaration") == 0) {
                tokenType = STT_Enum;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "hashdecl_declaration") == 0) {
                tokenType = STT_Struct;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "typedef_declaration") == 0) {
                tokenType = STT_Type;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "constant_declaration") == 0) {
                tokenType = STT_Variable;
                tokenModifiers = STM_Declaration | STM_Readonly;
                return true;
            }
            if (strcmp(parentType, "variable_declarator") == 0) {
                tokenType = STT_Variable;
                tokenModifiers = STM_Declaration;
                return true;
            }
            if (strcmp(parentType, "enum_member") == 0) {
                tokenType = STT_EnumMember;
                tokenModifiers = STM_Declaration;
                return true;
            }
        }

        // Parameter name
        if (strcmp(parentType, "parameter") == 0) {
            tokenType = STT_Parameter;
            tokenModifiers = STM_Declaration;
            return true;
        }

        // Member declaration name
        if (strcmp(parentType, "member_declaration") == 0) {
            // Check if this is the member name (not the type)
            TSNode typeChild = ts_node_child_by_field_name(parent, "type", 4);
            if (!ts_node_is_null(typeChild)
                    && ts_node_start_byte(typeChild) != ts_node_start_byte(node)) {
                tokenType = STT_Property;
                tokenModifiers = STM_Declaration;
                return true;
            }
            // If no type field, last identifier child is the name
            TSNode lastChild = last_named_child(parent, cancel);
            if (!ts_node_is_null(lastChild)) {
                if (ts_node_start_byte(lastChild) == ts_node_start_byte(node)) {
                    tokenType = STT_Property;
                    tokenModifiers = STM_Declaration;
                    return true;
                }
            }
        }

        // Call expression — function/method name
        if (strcmp(parentType, "call_expression") == 0) {
            tokenType = STT_Function;
            tokenModifiers = 0;
            return true;
        }

        // Member expression — method/property access
        if (strcmp(parentType, "member_expression") == 0) {
            // Last child is the member name
            TSNode lastNamed = last_named_child(parent, cancel);
            if (!ts_node_is_null(lastNamed)) {
                if (ts_node_start_byte(lastNamed) == ts_node_start_byte(node)) {
                    tokenType = STT_Property;
                    tokenModifiers = 0;
                    return true;
                }
            }
        }

        // Superclass name
        if (strcmp(parentType, "superclass") == 0) {
            tokenType = STT_Class;
            tokenModifiers = 0;
            return true;
        }

        // Hash member name (in hashdecl body)
        if (strcmp(parentType, "hash_member") == 0) {
            tokenType = STT_Property;
            tokenModifiers = STM_Declaration;
            return true;
        }

        // Default: treat as variable reference
        tokenType = STT_Variable;
        tokenModifiers = 0;
        return true;
    }

    // Constructor/destructor — don't emit for the structural node, let children emit
    if (strcmp(type, "constructor_declaration") == 0
            || strcmp(type, "destructor_declaration") == 0) {
        return false;
    }

    return false;
}
