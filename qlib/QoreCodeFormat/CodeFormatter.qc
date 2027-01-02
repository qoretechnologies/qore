# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file CodeFormatter.qc Main formatter class

/*  CodeFormatter.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main QoreCodeFormat namespace
public namespace QoreCodeFormat {

#! AST node type constants
public const ANT_Declaration = 1;
public const ANT_Expression = 2;
public const ANT_Name = 3;
public const ANT_ParseOption = 5;
public const ANT_Statement = 6;

#! Declaration kind constants
public const ADK_Class = 1;
public const ADK_Closure = 2;
public const ADK_Constant = 3;
public const ADK_Function = 4;
public const ADK_Hash = 5;
public const ADK_HashMember = 6;
public const ADK_MemberGroup = 7;
public const ADK_Namespace = 8;
public const ADK_Superclass = 9;
public const ADK_Variable = 10;
public const ADK_VarList = 11;
public const ADK_Typedef = 12;
public const ADK_Enum = 13;
public const ADK_EnumMember = 14;
public const ADK_Module = 15;

#! Statement kind constants
public const ASK_Block = 1;
public const ASK_Break = 2;
public const ASK_Call = 3;
public const ASK_Context = 4;
public const ASK_Continue = 5;
public const ASK_DoWhile = 6;
public const ASK_Expression = 7;
public const ASK_For = 8;
public const ASK_Foreach = 9;
public const ASK_If = 10;
public const ASK_OnBlockExit = 11;
public const ASK_Rethrow = 12;
public const ASK_Return = 13;
public const ASK_Summarize = 14;
public const ASK_Switch = 15;
public const ASK_ThreadExit = 16;
public const ASK_Throw = 17;
public const ASK_Try = 18;
public const ASK_While = 19;
public const ASK_Assert = 20;
public const ASK_Debug = 21;

#! Expression kind constants
public const AEK_Access = 1;
public const AEK_Assignment = 2;
public const AEK_Backquote = 3;
public const AEK_Binary = 4;
public const AEK_Call = 5;
public const AEK_Case = 6;
public const AEK_Cast = 7;
public const AEK_Closure = 8;
public const AEK_ConstrInit = 9;
public const AEK_ContextMod = 10;
public const AEK_ContextRow = 11;
public const AEK_Decl = 12;
public const AEK_Find = 13;
public const AEK_Hash = 14;
public const AEK_HashElement = 15;
public const AEK_ImplicitArg = 16;
public const AEK_ImplicitElem = 17;
public const AEK_Index = 18;
public const AEK_List = 19;
public const AEK_Literal = 20;
public const AEK_Name = 21;
public const AEK_Range = 22;
public const AEK_Regex = 23;
public const AEK_RegexSubst = 24;
public const AEK_RegexTrans = 25;
public const AEK_Returns = 26;
public const AEK_SwitchBody = 27;
public const AEK_Ternary = 28;
public const AEK_Unary = 29;
public const AEK_HashdeclHash = 30;
public const AEK_StringConcat = 31;
public const AEK_NamedArgument = 32;

#! The syntax tree node types of literals whose line breaks are part of their values
const LiteralNodeTypes = {
    "single_quoted_string": True,
    "double_quoted_string": True,
    "backquote_expression": True,
    "regex": True,
    "regex_literal": True,
    "regex_subst": True,
    "regex_trans": True,
    "regex_extract": True,
};

#! Operator string mapping
public const OperatorStrings = {
    "AOK_Plus": "+",
    "AOK_Minus": "-",
    "AOK_Multiply": "*",
    "AOK_Divide": "/",
    "AOK_Modulo": "%",
    "AOK_UnaryPlus": "+",
    "AOK_UnaryMinus": "-",
    "AOK_BinaryAnd": "&",
    "AOK_BinaryOr": "|",
    "AOK_BinaryXor": "^",
    "AOK_BinaryNot": "~",
    "AOK_ShiftLeft": "<<",
    "AOK_ShiftRight": ">>",
    "AOK_Assignment": "=",
    "AOK_PlusEquals": "+=",
    "AOK_MinusEquals": "-=",
    "AOK_MultiplyEquals": "*=",
    "AOK_DivideEquals": "/=",
    "AOK_ModuloEquals": "%=",
    "AOK_AndEquals": "&=",
    "AOK_OrEquals": "|=",
    "AOK_XorEquals": "^=",
    "AOK_ShiftLeftEquals": "<<=",
    "AOK_ShiftRightEquals": ">>=",
    "AOK_Equals": "==",
    "AOK_NotEquals": "!=",
    "AOK_Comparison": "<=>",
    "AOK_GreaterThan": ">",
    "AOK_GreaterThanOrEquals": ">=",
    "AOK_LessThan": "<",
    "AOK_LessThanOrEquals": "<=",
    "AOK_AbsoluteEquals": "===",
    "AOK_AbsoluteNotEquals": "!==",
    "AOK_LogicalAnd": "&&",
    "AOK_LogicalOr": "||",
    "AOK_LogicalNot": "!",
    "AOK_NullCoalesce": "??",
    "AOK_ValueCoalesce": "?*",
    "AOK_RegexMatch": "=~",
    "AOK_RegexNotMatch": "!~",
    "AOK_Background": "background",
    "AOK_Chomp": "chomp",
    "AOK_Delete": "delete",
    "AOK_Elements": "elements",
    "AOK_Exists": "exists",
    "AOK_Extract": "extract",
    "AOK_Iterate": "iterate",
    "AOK_First": "first",
    "AOK_Any": "any",
    "AOK_All": "all",
    "AOK_Count": "count",
    "AOK_Take": "take",
    "AOK_Drop": "drop",
    "AOK_TakeWhile": "takewhile",
    "AOK_TakeUntil": "takeuntil",
    "AOK_Foldl": "foldl",
    "AOK_Foldr": "foldr",
    "AOK_Instanceof": "instanceof",
    "AOK_Keys": "keys",
    "AOK_Map": "map",
    "AOK_New": "new",
    "AOK_Pop": "pop",
    "AOK_Push": "push",
    "AOK_Remove": "remove",
    "AOK_Select": "select",
    "AOK_Shift": "shift",
    "AOK_Splice": "splice",
    "AOK_Trim": "trim",
    "AOK_Unshift": "unshift",
    "AOK_Reference": "\\",
    "AOK_PreIncrement": "++",
    "AOK_PostIncrement": "++",
    "AOK_PreDecrement": "--",
    "AOK_PostDecrement": "--",
    "AOK_BrokenLogicalOr": "||",
    "AOK_BrokenBinaryOr": "|",
    "AOK_BrokenBinaryXor": "^",
    "AOK_WS_LOGICAL_LE": "<=",
    "AOK_WS_LOGICAL_GE": ">=",
    "AOK_WS_LOGICAL_NE": "!=",
    "AOK_WS_LOGICAL_EQ": "==",
    "AOK_WS_ABSOLUTE_EQ": "===",
    "AOK_WS_ABSOLUTE_NE": "!==",
    "AOK_WS_LOGICAL_CMP": "<=>",
    "AOK_WS_LOGICAL_AND": "&&",
    "AOK_WS_LOGICAL_OR": "||",
    "AOK_WS_BROKEN_LOGICAL_OR": "||",
    "AOK_WS_SHIFT_RIGHT": ">>",
    "AOK_WS_SHIFT_LEFT": "<<",
    "AOK_WS_PLUS_EQUALS": "+=",
    "AOK_WS_MINUS_EQUALS": "-=",
    "AOK_WS_AND_EQUALS": "&=",
    "AOK_WS_OR_EQUALS": "|=",
    "AOK_WS_MODULO_EQUALS": "%=",
    "AOK_WS_MULTIPLY_EQUALS": "*=",
    "AOK_WS_DIVIDE_EQUALS": "/=",
    "AOK_WS_XOR_EQUALS": "^=",
    "AOK_WS_SHIFT_RIGHT_EQUALS": ">>=",
    "AOK_WS_SHIFT_LEFT_EQUALS": "<<=",
};

#! Operator precedence table (higher number = tighter binding)
/** The levels of the binary operators in lib/parser.ypp (its %left, %right and %nonassoc declarations): an operand
    is put in parentheses only where Qore would group it otherwise; \c .. keeps its source text as its name
*/
public const OperatorPrecedence = {
    "AOK_..": 1,
    "AOK_NullCoalesce": 2, "AOK_ValueCoalesce": 2,
    "AOK_LogicalOr": 3, "AOK_WS_LOGICAL_OR": 3,
    "AOK_LogicalAnd": 4, "AOK_WS_LOGICAL_AND": 4,
    "AOK_BrokenLogicalOr": 4, "AOK_WS_BROKEN_LOGICAL_OR": 4,
    "AOK_BinaryOr": 5,
    "AOK_BinaryXor": 6,
    "AOK_BinaryAnd": 7, "AOK_BrokenBinaryOr": 7, "AOK_BrokenBinaryXor": 7,
    "AOK_Equals": 8, "AOK_NotEquals": 8,
    "AOK_AbsoluteEquals": 8, "AOK_AbsoluteNotEquals": 8,
    "AOK_WS_LOGICAL_EQ": 8, "AOK_WS_LOGICAL_NE": 8,
    "AOK_WS_ABSOLUTE_EQ": 8, "AOK_WS_ABSOLUTE_NE": 8,
    "AOK_Comparison": 8, "AOK_WS_LOGICAL_CMP": 8,
    "AOK_GreaterThan": 8, "AOK_GreaterThanOrEquals": 8,
    "AOK_LessThan": 8, "AOK_LessThanOrEquals": 8,
    "AOK_WS_LOGICAL_GE": 8, "AOK_WS_LOGICAL_LE": 8,
    "AOK_RegexMatch": 8, "AOK_RegexNotMatch": 8,
    "AOK_Instanceof": 9,
    "AOK_ShiftLeft": 10, "AOK_ShiftRight": 10,
    "AOK_WS_SHIFT_LEFT": 10, "AOK_WS_SHIFT_RIGHT": 10,
    "AOK_Plus": 11, "AOK_Minus": 11,
    "AOK_Modulo": 12,
    "AOK_Multiply": 13, "AOK_Divide": 13,
};

#! The right-associative binary operators (lib/parser.ypp: %right NULL_COALESCING VALUE_COALESCING)
public const RightAssociativeOperators = {
    "AOK_NullCoalesce": True,
    "AOK_ValueCoalesce": True,
};

#! Parse option kind to directive string mapping
public const ParseOptionStrings = {
    "APOK_NEW_STYLE": "%new-style",
    "APOK_MODERN": "%modern",
    "APOK_REQUIRE_TYPES": "%require-types",
    "APOK_STRICT_ARGS": "%strict-args",
    "APOK_ENABLE_ALL_WARNINGS": "%enable-all-warnings",
    "APOK_DISABLE_ALL_WARNINGS": "%disable-all-warnings",
    "APOK_ASSUME_LOCAL": "%assume-local",
    "APOK_ASSUME_GLOBAL": "%assume-global",
    "APOK_REQUIRE_OUR": "%require-our",
    "APOK_REQUIRE_DOLLAR": "%require-dollar",
    "APOK_ALLOW_BARE_REFS": "%allow-bare-refs",
    "APOK_OLD_STYLE": "%old-style",
    "APOK_LOCKDOWN": "%lockdown",
    "APOK_ENABLE_DEBUG": "%enable-debug",
    "APOK_DISABLE_DEBUG": "%disable-debug",
    "APOK_STRICT_BOOLEAN_EVAL": "%strict-boolean-eval",
    "APOK_PERL_BOOLEAN_EVAL": "%perl-boolean-eval",
    "APOK_STRONG_ENCAPSULATION": "%strong-encapsulation",
    "APOK_ALLOW_INJECTION": "%allow-injection",
    "APOK_ALLOW_DEBUGGER": "%allow-debugger",
    "APOK_ALLOW_WEAK_REFERENCES": "%allow-weak-references",
    "APOK_ALLOW_RETURNS": "%allow-returns",
    "APOK_STRICT_TYPES": "%strict-types",
    "APOK_LOOSE_TYPES": "%loose-types",
    "APOK_LOOSE_ARGS": "%loose-args",
    "APOK_NO_GLOBAL_VARS": "%no-global-vars",
    "APOK_NO_CHILD_PO_RESTRICTIONS": "%no-child-po-restrictions",
    "APOK_NO_CLASS_DEFS": "%no-class-defs",
    "APOK_NO_CONSTANT_DEFS": "%no-constant-defs",
    "APOK_NO_DATABASE": "%no-database",
    "APOK_NO_DEBUGGING": "%no-debugging",
    "APOK_NO_EXTERNAL_PROCESS": "%no-external-process",
    "APOK_NO_EXTERNAL_INFO": "%no-external-info",
    "APOK_NO_EXTERNAL_ACCESS": "%no-external-access",
    "APOK_NO_FILESYSTEM": "%no-filesystem",
    "APOK_NO_GUI": "%no-gui",
    "APOK_NO_IO": "%no-io",
    "APOK_NO_LOCALE_CONTROL": "%no-locale-control",
    "APOK_NO_MODULES": "%no-modules",
    "APOK_NO_NAMESPACE_DEFS": "%no-namespace-defs",
    "APOK_NO_NETWORK": "%no-network",
    "APOK_NO_NEW": "%no-new",
    "APOK_NO_PROCESS_CONTROL": "%no-process-control",
    "APOK_NO_REFLECTION": "%no-reflection",
    "APOK_NO_SUBROUTINE_DEFS": "%no-subroutine-defs",
    "APOK_NO_TERMINAL_IO": "%no-terminal-io",
    "APOK_NO_THREADS": "%no-threads",
    "APOK_NO_THREAD_CLASSES": "%no-thread-classes",
    "APOK_NO_THREAD_CONTROL": "%no-thread-control",
    "APOK_NO_THREAD_INFO": "%no-thread-info",
    "APOK_NO_TOP_LEVEL_STATEMENTS": "%no-top-level-statements",
    "APOK_NO_TRANSIENT": "%no-transient",
    "APOK_NO_TYPEDEF": "%no-typedef",
    "APOK_NO_ENUM": "%no-enum",
    "APOK_NO_ITERATE": "%no-iterate",
    "APOK_NO_FIRST": "%no-first",
    "APOK_NO_ANY_OPERATOR": "%no-any-operator",
    "APOK_NO_ALL_OPERATOR": "%no-all-operator",
    "APOK_NO_COUNT": "%no-count",
    "APOK_NO_TAKE": "%no-take",
    "APOK_NO_DROP": "%no-drop",
    "APOK_NO_TAKEWHILE": "%no-takewhile",
    "APOK_NO_TAKEUNTIL": "%no-takeuntil",
    "APOK_NO_FIND_MODIFIERS": "%no-find-modifiers",
    "APOK_NO_STREAM_FUSION": "%no-stream-fusion",
    "APOK_STREAMING_ANY": "%streaming-any",
    "APOK_NO_STREAMING_OPERATORS": "%no-streaming-operators",
    "APOK_NO_CHAR_TYPE": "%no-char-type",
    "APOK_NO_STRING_INDEX_CHAR": "%no-string-index-char",
    "APOK_NEGATIVE_OFFSETS": "%negative-offsets",
    "APOK_NO_NEGATIVE_OFFSETS": "%no-negative-offsets",
    "APOK_NO_UNCONTROLLED_APIS": "%no-uncontrolled-apis",
    "APOK_LOCK_WARNINGS": "%lock-warnings",
    "APOK_LOCK_OPTIONS": "%lock-options",
    "APOK_ALLOW_STATEMENT_NO_EFFECT": "%allow-statement-no-effect",
    "APOK_BROKEN_INT_ASSIGNMENTS": "%broken-int-assignments",
    "APOK_BROKEN_LIST_PARSING": "%broken-list-parsing",
    "APOK_BROKEN_LOGIC_PRECEDENCE": "%broken-logic-precedence",
    "APOK_BROKEN_LOOP_STATEMENT": "%broken-loop-statement",
    "APOK_BROKEN_OPERATORS": "%broken-operators",
    "APOK_BROKEN_NAMESPACE_RESOLUTION": "%broken-namespace-resolution",
    "APOK_BROKEN_REFERENCES": "%broken-references",
    "APOK_BROKEN_RANGE": "%broken-range",
    "APOK_BROKEN_SPRINTF": "%broken-sprintf",
    "APOK_BROKEN_CAST": "%broken-cast",
    "APOK_BROKEN_VARARGS": "%broken-varargs",
    "APOK_CORRECT_INT_ASSIGNMENTS": "%correct-int-assignments",
    "APOK_CORRECT_LIST_PARSING": "%correct-list-parsing",
    "APOK_CORRECT_LOGIC_PRECEDENCE": "%correct-logic-precedence",
    "APOK_CORRECT_LOOP_STATEMENT": "%correct-loop-statement",
    "APOK_CORRECT_OPERATORS": "%correct-operators",
    "APOK_CORRECT_NAMESPACE_RESOLUTION": "%correct-namespace-resolution",
    "APOK_CORRECT_REFERENCES": "%correct-references",
    "APOK_CORRECT_RANGE": "%correct-range",
    "APOK_CORRECT_SPRINTF": "%correct-sprintf",
    "APOK_CORRECT_CAST": "%correct-cast",
    "APOK_CORRECT_VARARGS": "%correct-varargs",
};

#! Main code formatter class
/** Formats Qore source code in canonical style.

    @par Example:
    @code{.py}
    QoreCodeFormat::CodeFormatter fmt();
    string formatted = fmt.format(source_code);
    @endcode
*/
public class CodeFormatter {
    public {
        #! Maximum line length before wrapping
        const MAX_LINE_LENGTH = 120;

        #! Double-indent string for continuation lines (8 spaces)
        const CONTINUATION_INDENT = "        ";
    }

    private {
        #! Source emitter
        SourceEmitter emitter();

        #! Original source lines (for literal extraction)
        list<string> sourceLines;

        #! Original source text
        string sourceText;

        #! Comment attacher
        *CommentAttacher commentAttacher;

        #! All comments sorted by location
        list<hash<CommentInfo>> allComments;

        #! The last text whose comments @ref getEmittedComments() read
        *string emittedCommentsText;

        #! The comments of @ref emittedCommentsText "emittedCommentsText": the number of each, by normalized text
        hash<string, int> emittedComments;

        #! Index tracking which comments have been emitted
        int nextCommentIdx = 0;

        #! The comments emitted in the text of an expression (between the elements of a literal), by position
        /** The emitters that emit comments in source order skip them
        */
        hash<string, bool> exprComments;

        #! The expressions kept as written, by location (see @ref locKey()), which are not wrapped
        hash<string, bool> asWritten;

        #! Whether we're currently inside a class declaration
        bool inClassContext = False;
    }

    #! Format Qore source code in canonical style
    /** @param source the Qore source code to format
        @return formatted source code

        @throw FORMAT-ERROR if the source code has parse errors
    */
    string format(string source) {
        emitter.reset();
        nextCommentIdx = 0;
        exprComments = {};
        asWritten = {};
        inClassContext = False;

        # Parse the source
        AstParser parser();
        # the code of every branch of a conditional directive is formatted, which does not lose the code of the
        # branches that are not active here
        parser.setConditionalParsing(False);
        *AstTree tree = parser.parseString(source);
        checkParse(parser, tree);

        # the line breaks in literals are part of their values, so the lines that follow them are not reindented
        string sentinel = getLineBreakSentinel(source);
        string protectedSource = protectLiteralLineBreaks(source, tree, sentinel);
        if (protectedSource != source) {
            source = protectedSource;
            tree = parser.parseString(source);
            checkParse(parser, tree);
        }
        sourceText = source;
        sourceLines = source.split("\n");

        # Get CST nodes and translate to old AST format
        *list<hash<auto>> rawNodes = tree.getNodesInfo();
        *list<hash<auto>> nodes = exists rawNodes ? CSTTranslator::translate(rawNodes, source) : NOTHING;
        *list<hash<auto>> comments = tree.getComments();

        # Extract parse directives from source (they don't appear in AST)
        list<hash<auto>> parseDirectives = extractParseDirectives(comments, nodes);

        # Set up comment attacher
        if (exists comments && comments.size() > 0) {
            commentAttacher = new CommentAttacher(comments, nodes ?? (), source);
            allComments = commentAttacher.getAllComments();
        } else {
            allComments = ();
        }
        # the parse directives inside declarations and blocks are emitted with the comments
        list<hash<CommentInfo>> nested = getNestedDirectives(comments, parseDirectives);
        if (nested) {
            allComments = sort(allComments + nested, int sub (hash<CommentInfo> a, hash<CommentInfo> b) {
                return a.loc.firstLine <=> b.loc.firstLine ?: a.loc.firstCol <=> b.loc.firstCol;
            });
        }

        if (!exists nodes || nodes.size() == 0) {
            # No AST nodes - just emit parse directives and comments
            for (int i = 0; i < parseDirectives.size(); ++i) {
                emitCommentsBeforeLine1(parseDirectives[i].line);
                emitter.emitLineAtColumn0(parseDirectives[i].text);
            }
            emitRemainingComments();
            return replace(emitter.getOutput(), sentinel, "\n");
        }

        # Determine which source lines contain AST nodes (real code)
        # Build a set of source lines covered by AST nodes
        # Parse directives that are NOT on lines covered by AST nodes should be emitted
        # at their source position relative to AST nodes.

        # Since AST locations can be unreliable for parse directives,
        # use a simpler strategy: emit all items (parse directives, comments, AST nodes)
        # in source line order.

        # Create a merged list of things to emit in order
        list<hash<auto>> emitItems = ();

        # Add parse directives
        for (int i = 0; i < parseDirectives.size(); ++i) {
            emitItems += {
                "type": "parse_directive",
                "line1": parseDirectives[i].line,
                "data": parseDirectives[i],
            };
        }

        # Add AST nodes - use their actual source line position
        for (int i = 0; i < nodes.size(); ++i) {
            # Find the actual source line where the code starts
            # Since AST locations may include preceding parse directives, find the real start
            int nodeLine1 = findRealStartLine1(nodes[i]);
            emitItems += {
                "type": "node",
                "line1": nodeLine1,
                "data": nodes[i],
            };
        }

        # Sort by source line
        emitItems = sort(emitItems, int sub (hash<auto> a, hash<auto> b) {
            return a.line1 <=> b.line1;
        });

        # Emit all items in order
        bool firstNode = True;
        for (int i = 0; i < emitItems.size(); ++i) {
            hash<auto> item = emitItems[i];

            # Blank line between top-level declarations, before the comments that lead the declaration
            if (item.type != "parse_directive" && !firstNode && item.data.nodetype == ANT_Declaration) {
                emitter.blankLine();
            }

            # Emit comments before this item
            emitCommentsBeforeLine1(item.line1);

            if (item.type == "parse_directive") {
                emitter.emitLineAtColumn0(item.data.text);
            } else {
                emitNode(item.data);
                firstNode = False;
            }
        }

        # Emit any remaining comments
        emitRemainingComments();

        return replace(emitter.getOutput(), sentinel, "\n");
    }

    #! Throws a \c FORMAT-ERROR exception if the source has parse errors
    private static checkParse(AstParser parser, *AstTree tree) {
        if (!exists tree || parser.getErrorCount() > 0) {
            string msg = "parse errors in source code";
            *list<hash<auto>> diags = parser.getDiagnostics();
            if (exists diags && diags.size() > 0) {
                msg += ": " + diags[0].message;
            }
            throw "FORMAT-ERROR", msg;
        }
    }

    #! Returns a private use character that does not occur in the source
    private static string getLineBreakSentinel(string source) {
        for (int cp = 0xe000; cp <= 0xf8ff; ++cp) {
            string c = binary_to_string(parse_hex_string(sprintf("%02x%02x%02x", 0xe0 | (cp >> 12),
                0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f))), "UTF-8");
            if (source.find(c) == -1) {
                return c;
            }
        }
        throw "FORMAT-ERROR", "the source contains every private use character";
    }

    #! Returns the source with the line breaks in multi-line literals replaced by the given character
    /** The formatter changes the indentation of lines, which would change the values of such literals.
    */
    private static string protectLiteralLineBreaks(string source, AstTree tree, string sentinel) {
        # the source lines (0-based) whose line breaks are in literals
        hash<string, bool> breaks = {};
        list<hash<auto>> pending = tree.getNodesInfo() ?? ();
        while (pending) {
            hash<auto> node = pop pending;
            if (LiteralNodeTypes{node.type}) {
                for (int i = node.loc.start_line; i < node.loc.end_line; ++i) {
                    breaks{i} = True;
                }
                continue;
            }
            if (node.children) {
                pending += node.children;
            }
        }
        if (!breaks) {
            return source;
        }
        list<string> lines = source.split("\n");
        string rv;
        foreach string line in (lines) {
            if ($# > 0) {
                rv += breaks{$# - 1} ? sentinel : "\n";
            }
            rv += line;
        }
        return rv;
    }

    #! Find the real source line (1-indexed) where an AST node's code starts
    /** AST node locations may include preceding parse directives in their range.
        This method finds where the actual code keyword starts by using the node's
        name location if available, or by scanning forward past non-code lines.
    */
    private int findRealStartLine1(hash<auto> node) {
        # If the node has a name with a location, use the name's line as the anchor
        # since name locations point to the actual keyword/identifier, not preceding
        # parse directives. Back up from the name line to find the first code line
        # of the declaration (e.g., modifiers before the class keyword).
        if (exists node.name && exists node.name.loc) {
            int nameLine0 = node.name.loc.start_line;
            # Scan backward from the name to find the declaration's start
            # looking for modifier keywords on preceding lines
            int lineIdx = nameLine0;
            while (lineIdx > node.loc.start_line) {
                string prevLine = trim(sourceLines[lineIdx - 1]);
                # Check if prev line is a parse directive, comment, or blank
                # Matches: empty, # line comments, % directives, /* block comment starts,
                # */ block comment ends, * block comment continuation lines
                if (prevLine == "" || prevLine =~ /^[#%]/ || prevLine =~ /^\/?\*/ || prevLine =~ /^\*\//) {
                    break;
                }
                # Could be a modifier line - check if it looks like code
                --lineIdx;
            }
            return lineIdx + 1;  # convert to 1-indexed
        }

        # Fallback: scan forward from the node's start past parse directives
        int lineIdx = node.loc.start_line;
        if (lineIdx < 0) {
            lineIdx = 0;
        }

        while (lineIdx < sourceLines.size()) {
            string line = trim(sourceLines[lineIdx]);
            if (line =~ /^%/) {
                ++lineIdx;
            } else {
                break;
            }
        }

        return lineIdx + 1;  # convert to 1-indexed
    }

    #! Extract parse directives from source text
    /** Parse directives start at column 0 with % and are not part of the AST.
        Lines inside block comments (e.g., @@code examples) are excluded.
        @param comments comment list from getComments() with 1-indexed loc
        @param nodes node list from getNodesInfo() for detecting directives inside node ranges
        @return list of hashes with keys "line" (1-indexed), "text" (directive text)
    */
    private list<hash<auto>> extractParseDirectives(*list<hash<auto>> comments, *list<hash<auto>> nodes) {
        # Build set of lines inside block comments (1-indexed)
        hash<string, bool> excludedLines();
        if (exists comments) {
            foreach hash<auto> c in (comments) {
                int kind = c.kind;
                if (kind == ACK_Block || kind == ACK_DocBlock) {
                    int fl = c.loc.firstLine;
                    int ll = c.loc.lastLine;
                    for (int ln = fl; ln <= ll; ++ln) {
                        excludedLines{string(ln)} = True;
                    }
                }
            }
        }

        # Build set of lines strictly INSIDE AST node source ranges (1-indexed)
        # Parse directives inside nodes are included in source-extracted text
        # and should not be emitted separately
        if (exists nodes) {
            collectNodeInteriorLines(nodes, \excludedLines);
        }

        list<hash<auto>> result = ();
        for (int i = 0; i < sourceLines.size(); ++i) {
            string line = sourceLines[i];
            if (line =~ /^%/) {
                int line1 = i + 1;
                # Skip lines inside block comments or AST node interiors
                if (exists excludedLines{string(line1)}) {
                    continue;
                }
                result += {"line": line1, "text": trim(line)};
            }
        }
        return result;
    }

    #! Emits the blank line between two declarations of a body, and the parse directives that close or continue a
    #! conditional block of the declaration before it
    /** An @c %else or an @c %endif that follows the declaration before without a blank line is emitted before the
        blank line, an @c %else with no blank line after it; a directive that opens a conditional block is emitted
        after the blank line with the comments of the declaration
    */
    private separateDeclarations(hash<auto> decl) {
        if (exists decl.loc) {
            int line1 = findRealStartLine1(decl);
            while (nextCommentIdx < allComments.size()) {
                hash<CommentInfo> c = allComments[nextCommentIdx];
                if (c.kind != ACK_Directive || c.loc.firstLine >= line1 || blankBeforeLine1(c.loc.firstLine)
                        || c.text !~ /^%(else|endif)\b/) {
                    break;
                }
                emitComment(c);
                ++nextCommentIdx;
                if (c.text =~ /^%else\b/) {
                    return;
                }
            }
        }
        emitter.newline();
    }

    #! Returns the parse directives that are not emitted at the top level, as comments of kind @ref ACK_Directive
    /** A line that starts with \c % and is not in a block comment or a literal (the line breaks of literals are
        replaced before formatting) is a parse directive
    */
    private list<hash<CommentInfo>> getNestedDirectives(*list<hash<auto>> comments,
            list<hash<auto>> topLevel) {
        hash<string, bool> excluded = map {string($1.line): True}, topLevel;
        foreach hash<auto> c in (comments) {
            if (c.kind == ACK_Block || c.kind == ACK_DocBlock) {
                for (int ln = c.loc.firstLine; ln <= c.loc.lastLine; ++ln) {
                    excluded{string(ln)} = True;
                }
            }
        }
        list<hash<CommentInfo>> rv = ();
        for (int i = 0; i < sourceLines.size(); ++i) {
            if (sourceLines[i] =~ /^%/ && !excluded{string(i + 1)}) {
                string text = trim(sourceLines[i]);
                rv += <CommentInfo>{
                    "kind": ACK_Directive,
                    "text": text,
                    "loc": {
                        "firstLine": i + 1,
                        "firstCol": 1,
                        "lastLine": i + 1,
                        "lastCol": text.size() + 1,
                    },
                    "association": "directive",
                };
            }
        }
        return rv;
    }

    #! Collect 1-indexed line numbers that are strictly inside top-level AST node ranges
    /** Only marks interior lines for top-level nodes (which contain expressions
        emitted via source extraction). Does not recurse into nodes with child
        declarations (class/namespace bodies) since those have separate AST children.
    */
    private collectNodeInteriorLines(list<hash<auto>> nodes, reference<hash<string, bool>> lines) {
        foreach hash<auto> node in (nodes) {
            if (!exists node || !exists node.loc) {
                continue;
            }
            # Convert 0-indexed to 1-indexed
            int startLine1 = node.loc.start_line + 1;
            int endLine1 = node.loc.end_line + 1;
            # Mark interior lines (between start+1 and end)
            # Only for nodes that don't have separately-emitted child declarations
            for (int ln = startLine1 + 1; ln <= endLine1; ++ln) {
                lines{string(ln)} = True;
            }
        }
    }

    #! Emit comments that occur before the given 1-indexed line
    private emitCommentsBeforeLine1(int line1) {
        while (nextCommentIdx < allComments.size()) {
            hash<CommentInfo> c = allComments[nextCommentIdx];
            # Comments use 1-indexed lines from getComments()
            if (c.loc.firstLine < line1) {
                emitComment(c);
                ++nextCommentIdx;
            } else {
                break;
            }
        }
    }

    #! Emit any remaining comments after all nodes
    private emitRemainingComments() {
        while (nextCommentIdx < allComments.size()) {
            emitComment(allComments[nextCommentIdx]);
            ++nextCommentIdx;
        }
    }

    #! Advances past the comments in a node's source range after the node has been emitted
    /** Comments within the range may be part of source-extracted text; a comment that follows the node on its last
        line is appended to the last emitted line.

        @param loc the node's location with 0-based lines and columns
    */
    private skipNodeComments(hash<auto> loc) {
        int startLine1 = loc.start_line + 1;
        int endLine1 = loc.end_line + 1;
        while (nextCommentIdx < allComments.size()) {
            hash<CommentInfo> c = allComments[nextCommentIdx];
            if (c.loc.firstLine < startLine1 || c.loc.lastLine > endLine1) {
                break;
            }
            # comment columns are 1-based
            if (c.loc.firstLine == endLine1 && c.loc.firstCol - 1 >= loc.end_column && !exprComments{commentKey(c)}) {
                emitter.appendToLastLine(getCommentText(c));
            }
            ++nextCommentIdx;
        }
    }

    #! Returns true if a comment is within a node's source range
    /** @param loc the node's location with 0-based lines and columns
    */
    private bool hasCommentInRange(hash<auto> loc) {
        foreach hash<CommentInfo> c in (allComments) {
            # comment lines and columns are 1-based
            int line = c.loc.firstLine - 1;
            int col = c.loc.firstCol - 1;
            if (line > loc.end_line || (line == loc.end_line && col >= loc.end_column)) {
                break;
            }
            if (line > loc.start_line || (line == loc.start_line && col >= loc.start_column)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the text of a comment, with a space after the \c # or \c #! of a line comment
    private static string getCommentText(hash<CommentInfo> c) {
        return (c.kind == ACK_Line || c.kind == ACK_DocLine) ? normalizeCommentText(c.text) : c.text;
    }

    #! Returns the text of a comment with a space after the \c # or \c #! of a line comment
    /** The text of a block comment, which starts with \c /\*, is returned as it is
    */
    private static string normalizeCommentText(string text) {
        if (text =~ /^#[^!\s]/) {
            return "# " + text.substr(1);
        }
        if (text =~ /^#![^\s]/) {
            return "#! " + text.substr(2);
        }
        return text;
    }

    #! Returns True if the source line before the given 1-based line is blank
    /** One blank line is kept where the source has one or more blank lines between two items (statements,
        declarations, comments)
    */
    private bool blankBeforeLine1(int line1) {
        return line1 >= 2 && line1 - 2 < sourceLines.size() && trim(sourceLines[line1 - 2]) == "";
    }

    #! Emit a single comment
    private emitComment(hash<CommentInfo> c) {
        if (exprComments{commentKey(c)}) {
            return;
        }
        if (blankBeforeLine1(c.loc.firstLine)) {
            emitter.separate();
        }
        if (c.kind == ACK_Directive) {
            emitter.emitDirectiveLine(c.text);
            return;
        }
        # a multi-line block comment is emitted with emitMultiLine(), which normalizes its indentation (strips the
        # base indent and indents it at the current level)
        emitter.emitCommentLine(getCommentText(c));
    }

    #! Emit an AST node
    private emitNode(hash<auto> node) {
        if (exists node.loc && blankBeforeLine1(findRealStartLine1(node))) {
            emitter.separate();
        }
        switch (node.nodetype) {
            case ANT_Declaration:
                emitDeclaration(node);
                break;
            case ANT_Expression:
                emitExpression(node);
                emitter.emitLine(";");
                break;
            case ANT_ParseOption:
                emitParseOption(node);
                break;
            case ANT_Statement:
                emitStatement(node);
                break;
            case ANT_Name:
                emitter.emitLine(node.name ?? "");
                break;
        }
        # Skip comments that fall within this node's source range, since they
        # may have been included in source-extracted text (avoiding double-emission)
        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Emit a parse option directive at column 0
    private emitParseOption(hash<auto> node) {
        # Extract the directive text from source
        string text = extractSourceText(node.loc);
        # Ensure it's at column 0
        text = trim(text);
        emitter.emitLineAtColumn0(text);
    }

    #! Emit a declaration
    private emitDeclaration(hash<auto> node) {
        switch (node.kind) {
            case ADK_Class:
                emitClassDecl(node);
                break;
            case ADK_Function:
                emitFunctionDecl(node);
                break;
            case ADK_Namespace:
                emitNamespaceDecl(node);
                break;
            case ADK_Constant:
                emitConstantDecl(node);
                break;
            case ADK_Variable:
                emitVariableDecl(node);
                break;
            case ADK_VarList:
                emitVerbatimDecl(node);
                break;
            case ADK_Hash:
                emitHashDecl(node);
                break;
            case ADK_Typedef:
                emitTypedefDecl(node);
                break;
            case ADK_MemberGroup:
                emitMemberGroupDecl(node);
                break;
            case ADK_Enum:
                emitEnumDecl(node);
                break;
            case ADK_Module:
                emitModuleDecl(node);
                break;
            case ADK_Closure:
                emitClosureDecl(node);
                break;
            default:
                # Fallback: extract from source
                emitter.emitLine(extractSourceText(node.loc));
                break;
        }
    }

    #! Get the effective line length including current indentation
    private int currentIndentWidth() {
        return emitter.getIndentLevel() * 4;
    }

    #! Check if an operator name represents a compound assignment (+=, -=, etc.)
    private bool isCompoundAssignOp(string op) {
        switch (op) {
            case "AOK_PlusEquals":
            case "AOK_MinusEquals":
            case "AOK_MultiplyEquals":
            case "AOK_DivideEquals":
            case "AOK_ModuloEquals":
            case "AOK_AndEquals":
            case "AOK_OrEquals":
            case "AOK_XorEquals":
            case "AOK_ShiftLeftEquals":
            case "AOK_ShiftRightEquals":
            case "AOK_WS_PLUS_EQUALS":
            case "AOK_WS_MINUS_EQUALS":
            case "AOK_WS_AND_EQUALS":
            case "AOK_WS_OR_EQUALS":
            case "AOK_WS_MODULO_EQUALS":
            case "AOK_WS_MULTIPLY_EQUALS":
            case "AOK_WS_DIVIDE_EQUALS":
            case "AOK_WS_XOR_EQUALS":
            case "AOK_WS_SHIFT_RIGHT_EQUALS":
            case "AOK_WS_SHIFT_LEFT_EQUALS":
                return True;
        }
        return False;
    }

    #! Flatten a left-associative binary chain of the same operator
    /** Returns list of hashes: first element has "operand" only;
        subsequent elements have "op" (string) and "operand" (expression string).
        Mixed operators stop at the boundary.
    */
    private list<hash<auto>> flattenBinaryChain(hash<auto> node) {
        string myOp = node.op ?? "AOK_Plus";
        list<hash<auto>> result = ();

        # Recurse into left child if it's the same binary operator
        if (exists node.left && exists node.left.kind && node.left.kind == AEK_Binary
                && exists node.left.op && node.left.op == myOp && !node.left.parens) {
            result = flattenBinaryChain(node.left);
        } else {
            string leftStr = emitExpressionStr(node.left);
            result += {"operand": needsParens(node.left, getOperatorPrecedence(myOp), False) ? "(" + leftStr + ")"
                : leftStr};
        }

        # Add right operand with operator
        string opStr = resolveOperator(myOp);
        string rightStr = emitExpressionStr(node.right);
        # Parenthesize right child if lower or equal precedence (right-assoc protection)
        int myPrec = getOperatorPrecedence(myOp);
        if (needsParens(node.right, myPrec, True)) {
            rightStr = "(" + rightStr + ")";
        }
        result += {"op": opStr, "operand": rightStr};

        return result;
    }

    #! Emit expression with line-length-aware wrapping
    /** Unified helper for statement/declaration emitters.
        1. Builds single-line: prefix + emitExpressionStr(exprNode) + suffix
        2. Checks if it fits within MAX_LINE_LENGTH
        3. If fits and no newlines → emitLine
        4. If too long and wrappable (binary/ternary/string concat) → wrap
        5. Fallback → emitMultiLineLine
    */
    private emitExprLine(string prefix, *hash<auto> exprNode, string suffix) {
        string exprStr = emitExpressionStr(exprNode);
        markEmittedComments(exprNode, exprStr);
        string fullLine = prefix + exprStr + suffix;
        int lineLen = currentIndentWidth() + fullLine.size();

        if (lineLen <= MAX_LINE_LENGTH && fullLine !~ /\n/) {
            emitter.emitLine(fullLine);
            return;
        }
        # an expression kept as written keeps its lines
        # (also the right side of an assignment, which the wrapping below would rebuild from its parts)
        if ((exists exprNode.loc && asWritten{locKey(exprNode.loc)})
            || ((exprNode.kind == AEK_Assignment || exprNode.kind == AEK_Binary) && exists exprNode.right.loc
                && asWritten{locKey(exprNode.right.loc)})) {
            emitAsWritten(fullLine);
            return;
        }

        # Try wrapping based on expression kind
        if (exists exprNode) {
            exprNode = moveParens(exprNode, \prefix, \suffix);
        }
        if (exists exprNode && exists exprNode.kind) {
            if (exprNode.kind == AEK_Binary && !isCompoundAssignOp(exprNode.op ?? "")) {
                emitWrappedBinaryLine(prefix, exprNode, suffix);
                return;
            }
            # Compound assignment (AEK_Binary with +=, -=, etc.) — wrap the RHS
            if (exprNode.kind == AEK_Binary && isCompoundAssignOp(exprNode.op ?? "")
                    && exists exprNode.right) {
                string opStr = resolveOperator(exprNode.op ?? "");
                string assignPrefix = prefix + emitExpressionStr(exprNode.left) + " " + opStr + " ";
                if (exists exprNode.right.kind && exprNode.right.kind == AEK_Binary
                        && !isCompoundAssignOp(exprNode.right.op ?? "")) {
                    emitWrappedBinaryLine(assignPrefix, exprNode.right, suffix);
                    return;
                }
                if (exists exprNode.right.kind && exprNode.right.kind == AEK_Ternary) {
                    emitWrappedTernaryLine(assignPrefix, exprNode.right, suffix);
                    return;
                }
                if (exists exprNode.right.kind && exprNode.right.kind == AEK_StringConcat) {
                    emitWrappedStringConcatLine(assignPrefix, exprNode.right, suffix);
                    return;
                }
            }
            if (exprNode.kind == AEK_Ternary) {
                emitWrappedTernaryLine(prefix, exprNode, suffix);
                return;
            }
            if (exprNode.kind == AEK_StringConcat) {
                emitWrappedStringConcatLine(prefix, exprNode, suffix);
                return;
            }
            if (isWrappableSlice(exprNode)) {
                emitWrappedSliceLine(prefix, exprNode, suffix);
                return;
            }
            if (exprNode.kind == AEK_Assignment && isWrappableSlice(exprNode.right)) {
                emitWrappedSliceLine(prefix + emitExpressionStr(exprNode.left) + getAssignmentOp(exprNode),
                    exprNode.right, suffix);
                return;
            }
            if (exprNode.kind == AEK_Assignment && exists exprNode.right
                    && exists exprNode.right.kind && exprNode.right.kind == AEK_Binary) {
                # Assignment with binary RHS: wrap the RHS
                string assignPrefix = prefix + emitExpressionStr(exprNode.left) + getAssignmentOp(exprNode);
                emitWrappedBinaryLine(assignPrefix, exprNode.right, suffix);
                return;
            }
            if (exprNode.kind == AEK_Assignment && exists exprNode.right
                    && exists exprNode.right.kind && exprNode.right.kind == AEK_Ternary) {
                string assignPrefix = prefix + emitExpressionStr(exprNode.left) + getAssignmentOp(exprNode);
                emitWrappedTernaryLine(assignPrefix, exprNode.right, suffix);
                return;
            }
            if (exprNode.kind == AEK_Assignment && exists exprNode.right
                    && exists exprNode.right.kind && exprNode.right.kind == AEK_StringConcat) {
                string assignPrefix = prefix + emitExpressionStr(exprNode.left) + getAssignmentOp(exprNode);
                emitWrappedStringConcatLine(assignPrefix, exprNode.right, suffix);
                return;
            }
        }

        # Fallback: emit as multi-line (for hash/closure/etc that contain newlines)
        if (fullLine =~ /\n/) {
            emitter.emitMultiLineLine(fullLine);
        } else {
            emitter.emitLine(fullLine);
        }
    }

    #! Emits text kept as written, whose lines after the first are indented relative to the line it starts on
    private emitAsWritten(string text) {
        list<string> lines = text.split("\n");
        emitter.emitLine(lines[0]);
        string baseIndent = strmul(SourceEmitter::INDENT_STR, emitter.getIndentLevel());
        for (int i = 1; i < lines.size(); ++i) {
            # a parse directive stays at column 0
            emitter.emitLineAtColumn0(lines[i] =~ /^%/ ? lines[i] : (lines[i] =~ /\S/ ? baseIndent + lines[i] : ""));
        }
    }

    #! Moves the parentheses around an expression to the prefix and suffix of a wrapped line
    /** @param node the expression to wrap
        @param prefix receives the opening parentheses after its existing text
        @param suffix receives the closing parentheses before its existing text

        @return the expression without its parentheses
    */
    private hash<auto> moveParens(hash<auto> node, reference<string> prefix, reference<string> suffix) {
        if (node.parens) {
            prefix += strmul("(", node.parens);
            suffix = strmul(")", node.parens) + suffix;
            node -= "parens";
        }
        return node;
    }

    #! Emit a wrapped binary expression line with operator-leading continuation
    private emitWrappedBinaryLine(string prefix, hash<auto> node, string suffix) {
        node = moveParens(node, \prefix, \suffix);
        list<hash<auto>> chain = flattenBinaryChain(node);
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string contIndent = baseIndent + "    ";  # single-indent (+4) continuation

        # Emit first operand with prefix
        emitter.emitLine(prefix + reindentContinuation(chain[0].operand, baseIndent));

        # Emit continuation operands
        for (int i = 1; i < chain.size(); ++i) {
            string line = chain[i].op + " " + reindentContinuation(chain[i].operand, contIndent);
            if (i == chain.size() - 1) {
                line += suffix;
            }
            emitter.emitLineAtColumn0(contIndent + line);
        }

        # Skip comments within the expression's source range
        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Returns true for a hash or member slice, which has more than one key or a trailing comma
    private static bool isWrappableSlice(*hash<auto> node) {
        return exists node && node.kind == AEK_Index && exists node.keys
            && (node.keys.size() > 1 || node.trailingComma);
    }

    #! Emits a hash or member slice with one key per line
    /** Each key is followed by a comma, which keeps a single key a slice
    */
    private emitWrappedSliceLine(string prefix, hash<auto> node, string suffix) {
        node = moveParens(node, \prefix, \suffix);
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string keyIndent = baseIndent + "    ";
        bool member = node.indexKind == 2;
        emitter.emitLine(prefix + reindentContinuation(emitExpressionStr(node.variable), baseIndent)
            + (member ? ".(" : "{"));
        foreach hash<auto> key in (node.keys) {
            emitter.emitLineAtColumn0(keyIndent + reindentContinuation(emitExpressionStr(key), keyIndent) + ",");
        }
        emitter.emitLineAtColumn0(baseIndent + (member ? ")" : "}") + suffix);
        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Indents the lines after the first line of an operand that spans lines
    /** The lines keep their indentation relative to each other; line breaks in literals are not line breaks here,
        as they are replaced before formatting.

        @param text the operand
        @param indent the indentation of the line that the operand starts on, which the least indented line after the
        first line is given, as a list's closing parenthesis is
    */
    private static string reindentContinuation(string text, string indent) {
        if (text !~ /\n/) {
            return text;
        }
        list<string> lines = text.split("\n");
        int minIndent = -1;
        for (int i = 1; i < lines.size(); ++i) {
            string line = lines[i];
            if (line !~ /\S/ || line =~ /^%/) {
                continue;
            }
            int lead = line.length() - regex_subst(line, "^[ \t]+", "").length();
            if (minIndent < 0 || lead < minIndent) {
                minIndent = lead;
            }
        }
        string rv = lines[0];
        for (int i = 1; i < lines.size(); ++i) {
            string line = lines[i];
            rv += "\n";
            if (line =~ /^%/) {
                # a parse directive stays at column 0
                rv += line;
            } else if (line =~ /\S/) {
                rv += indent + line.substr(minIndent);
            }
        }
        return rv;
    }

    #! Emit a wrapped ternary expression line
    private emitWrappedTernaryLine(string prefix, hash<auto> node, string suffix) {
        node = moveParens(node, \prefix, \suffix);
        string condStr = emitExpressionStr(node.condition);
        string trueStr = emitExpressionStr(node.exprTrue);
        string falseStr = emitExpressionStr(node.exprFalse);
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string contIndent = baseIndent + "    ";  # single-indent (+4) continuation

        emitter.emitLine(prefix + reindentContinuation(condStr, baseIndent));
        emitter.emitLineAtColumn0(contIndent + "? " + reindentContinuation(trueStr, contIndent));
        emitter.emitLineAtColumn0(contIndent + ": " + reindentContinuation(falseStr, contIndent) + suffix);

        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Emit a wrapped string concatenation line (implicit adjacent strings)
    private emitWrappedStringConcatLine(string prefix, hash<auto> node, string suffix) {
        node = moveParens(node, \prefix, \suffix);
        if (!exists node.parts || node.parts.size() == 0) {
            emitter.emitLine(prefix + suffix);
            return;
        }
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string contIndent = baseIndent + "    ";  # single-indent (+4) continuation

        # Emit first part with prefix
        emitter.emitLine(prefix + reindentContinuation(emitExpressionStr(node.parts[0]), baseIndent));

        # Emit remaining parts at continuation indent
        for (int i = 1; i < node.parts.size(); ++i) {
            string line = reindentContinuation(emitExpressionStr(node.parts[i]), contIndent);
            if (i == node.parts.size() - 1) {
                line += suffix;
            }
            emitter.emitLineAtColumn0(contIndent + line);
        }

        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Emit a declaration header that may span multiple lines
    /** If the full line (indent + header + suffix) exceeds MAX_LINE_LENGTH, the
        parameter list (or inherits list) is broken across lines with each subsequent
        line double-indented (8 spaces) relative to the declaration start to avoid
        confusion with the body.

        @param prefix text before the opening paren (e.g., "int sub foo")
        @param items the items to potentially wrap (e.g., "int a" and "string b"); an item can contain commas, as in
        "hash<string, int> h"
        @param openDelim opening delimiter ("(" or " inherits ")
        @param closeDelim closing delimiter (")")
        @param suffix text after the close delimiter (e.g., " {")
    */
    private emitWrappedHeader(string prefix, list<string> items, string openDelim, string closeDelim,
            string suffix) {
        string oneLine = prefix + openDelim + items.join(", ") + closeDelim + suffix;
        int lineLen = currentIndentWidth() + oneLine.size();

        if (lineLen <= MAX_LINE_LENGTH || !items) {
            # Fits on one line
            emitter.emitLine(oneLine);
            return;
        }

        # Break across multiple lines with double-indent continuation
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string contIndent = baseIndent + CONTINUATION_INDENT;

        # Emit the prefix + opening delimiter on the first line
        emitter.emitLine(prefix + openDelim);

        # Emit each item on its own continuation line
        for (int i = 0; i < items.size(); ++i) {
            string item = items[i];
            if (i < items.size() - 1) {
                item += ",";
            }
            # Handle items that span multiple lines (e.g., complex type names)
            if (item =~ /\n/) {
                list<string> sublines = item.split("\n");
                for (int j = 0; j < sublines.size(); ++j) {
                    string subline = trim(sublines[j]);
                    if (subline != "") {
                        emitter.emitLineAtColumn0(contIndent + subline);
                    }
                }
            } else {
                emitter.emitLineAtColumn0(contIndent + item);
            }
        }

        # Emit the close delimiter + suffix
        emitter.emitLineAtColumn0(baseIndent + closeDelim + suffix);
    }

    #! Returns the text of each parameter in a parameter list
    private list<string> emitParamItems(*hash<auto> params) {
        if (!exists params) {
            return ();
        }
        if (params.kind == AEK_List && !params.parens) {
            return map emitExpressionStr($1), params.elements ?? ();
        }
        return (emitExpressionStr(params),);
    }

    #! Emit modifier string
    private string getModifierStr(*string modStr) {
        if (!exists modStr || modStr == "") {
            return "";
        }
        return modStr;
    }

    #! Emit class declaration
    /** Multi-line class declarations use double-indent (8 spaces) for
        continuation lines (e.g., long inherits lists).
    */
    private emitClassDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        # Build class prefix (everything before inherits)
        string prefix = "";
        if (mods != "") {
            prefix += mods + " ";
        }
        prefix += "class " + name;
        if (exists node.typeParameters) {
            prefix += node.typeParameters;
        }
        if (exists node.compatAttributes) {
            prefix += " " + node.compatAttributes;
        }

        # Build inherits items list
        list<string> inhItems = ();
        if (exists node.inherits && node.inherits.size() > 0) {
            for (int i = 0; i < node.inherits.size(); ++i) {
                string inhMods = getModifierStr(node.inherits[i].modifiers);
                string item = "";
                if (inhMods != "") {
                    item += inhMods + " ";
                }
                item += node.inherits[i].name.name;
                inhItems += item;
            }
        }

        # Check if forward declaration (no body)
        if (!exists node.declarations || node.declarations.size() == 0) {
            # Check source to see if it's really a forward decl (ends with ;)
            string srcText = extractSourceText(node.loc);
            if (srcText =~ /;\s*$/) {
                if (inhItems.size() > 0) {
                    emitter.emitLine(prefix + " inherits " + inhItems.join(", ") + ";");
                } else {
                    emitter.emitLine(prefix + ";");
                }
                return;
            }
        }

        # Emit class header with potential wrapping
        if (inhItems.size() > 0) {
            emitWrappedClassHeader(prefix, inhItems, " {");
        } else {
            emitter.emitLine(prefix + " {");
        }
        emitter.indent();

        # Emit class body
        bool savedClassContext = inClassContext;
        inClassContext = True;
        if (exists node.declarations) {
            for (int i = 0; i < node.declarations.size(); ++i) {
                hash<auto> decl = node.declarations[i];

                # Blank line between class body declarations, with the directives that follow the one before
                if (i > 0) {
                    separateDeclarations(decl);
                }

                # Emit comments before this declaration
                # Use findRealStartLine1() to get the actual code line past doc comments,
                # since AST loc.start_line may extend back to include doc comments or
                # preceding whitespace, causing comments to be placed inside the body.
                if (exists decl.loc) {
                    emitCommentsBeforeLine1(findRealStartLine1(decl));
                }

                if (decl.nodetype == ANT_Expression) {
                    emitExpression(decl);
                    emitter.emitLine(";");
                } else {
                    emitDeclaration(decl);
                }
                if (exists decl.loc) {
                    skipNodeComments(decl.loc);
                }
            }
        }
        inClassContext = savedClassContext;
        # the comments and directives after the last declaration, on the lines before the closing brace
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }

        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit a class header with inherits that may need line wrapping
    /** @param prefix class prefix (e.g., "public class Name")
        @param inhItems list of superclass names/items
        @param suffix text after the inherits list (e.g., " {")
    */
    private emitWrappedClassHeader(string prefix, list<string> inhItems, string suffix) {
        string inheritsStr = inhItems.join(", ");
        string fullHeader = prefix + " inherits " + inheritsStr + suffix;
        int lineLen = currentIndentWidth() + fullHeader.size();

        if (lineLen <= MAX_LINE_LENGTH) {
            emitter.emitLine(fullHeader);
            return;
        }

        # Wrap: put inherits on continuation lines
        string baseIndent = strmul("    ", emitter.getIndentLevel());
        string contIndent = baseIndent + CONTINUATION_INDENT;

        # Try putting entire "inherits ..." on one continuation line
        string contLine = "inherits " + inheritsStr + suffix;
        if ((contIndent + contLine).size() <= MAX_LINE_LENGTH) {
            emitter.emitLine(prefix);
            emitter.emitLineAtColumn0(contIndent + contLine);
            return;
        }

        # Break inherits items across multiple continuation lines
        emitter.emitLine(prefix);
        for (int i = 0; i < inhItems.size(); ++i) {
            string line;
            if (i == 0) {
                line = "inherits " + inhItems[i];
            } else {
                line = inhItems[i];
            }
            if (i < inhItems.size() - 1) {
                line += ",";
            } else {
                line += suffix;
            }
            emitter.emitLineAtColumn0(contIndent + line);
        }
    }

    #! Emit function/method declaration
    /** Multi-line function declarations use double-indent (8 spaces) for
        continuation lines to distinguish them from the function body.
    */
    private emitFunctionDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string prefix = "";
        if (mods != "") {
            prefix += mods + " ";
        }

        # Return type
        if (exists node.returnType) {
            prefix += emitExpressionStr(node.returnType) + " ";
        }

        # For standalone functions (not class methods), emit `sub` keyword
        bool scopedMethod = exists node.scopedMethod && node.scopedMethod;
        if (!inClassContext && !scopedMethod) {
            prefix += "sub ";
        }
        prefix += name;
        if (exists node.typeParameters) {
            prefix += node.typeParameters;
        }

        # Parameters
        list<string> params = emitParamItems(node.params);

        # Constructor initializers
        string initStr = "";
        if (exists node.inits) {
            initStr = " : " + emitExpressionStr(node.inits);
        }

        string methodQualifier = exists node.isConstMethod && node.isConstMethod ? " const" : "";
        # the attribute list after the parameters and the const qualifier (ex: [dom=PROCESS_CONTROL])
        string attrStr = exists node.callableAttributes ? " " + node.callableAttributes : "";
        string returnsStr = "";
        if (exists node.returnsType) {
            returnsStr = " returns " + emitExpressionStr(node.returnsType);
        }
        string declSuffix = methodQualifier + attrStr + initStr + returnsStr;

        # Check for abstract (no body)
        if (!exists node.body) {
            emitWrappedHeader(prefix, params, "(", ")", declSuffix + ";");
            return;
        }

        # Body
        if (initStr && currentIndentWidth()
                + (prefix + "(" + params.join(", ") + ")" + declSuffix + " {").split("\n")[0].size()
                > MAX_LINE_LENGTH) {
            # a header whose first line is too long puts each base class constructor call on a continuation line of
            # its own:
            #     constructor(...)
            #             : Base1(args),
            #               Base2(args) {
            emitWrappedHeader(prefix, params, "(", ")", methodQualifier + attrStr);
            emitConstructorInits(node.inits, returnsStr + " {");
        } else {
            emitWrappedHeader(prefix, params, "(", ")", declSuffix + " {");
        }
        # the comments that the header holds (in source text such as base class constructor arguments) are not
        # emitted again in the body
        if (exists node.loc && exists node.body.loc) {
            markEmittedComments({"loc": {
                "start_line": node.loc.start_line,
                "start_column": node.loc.start_column,
                "end_line": node.body.loc.start_line,
                "end_column": node.body.loc.start_column,
            }}, prefix + params.join(", ") + declSuffix);
        }
        emitter.indent();
        emitStatementBody(node.body);
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emits the base class constructor calls of a constructor, each on a continuation line of its own
    /** @param inits the base class constructor calls (an @ref AEK_ConstrInit expression)
        @param suffix the text after the last call
    */
    private emitConstructorInits(hash<auto> inits, string suffix) {
        string contIndent = strmul("    ", emitter.getIndentLevel()) + CONTINUATION_INDENT;
        list<hash<auto>> calls = inits.inits ?? ();
        for (int i = 0; i < calls.size(); ++i) {
            string item = (i ? "  " : ": ") + emitExpressionStr(calls[i]) + (i < calls.size() - 1 ? "," : suffix);
            # the further lines of a call that spans lines are indented one level more than the call, keeping
            # their indentation relative to each other
            list<string> lines = item.split("\n");
            emitter.emitLineAtColumn0(contIndent + lines[0]);
            *int minIndent;
            for (int j = 1; j < lines.size(); ++j) {
                if (lines[j] =~ /\S/) {
                    int ind = (lines[j] =~ x/^( *)/)[0].size();
                    if (!exists minIndent || ind < minIndent) {
                        minIndent = ind;
                    }
                }
            }
            for (int j = 1; j < lines.size(); ++j) {
                string line = lines[j] =~ /\S/ ? lines[j].substr(minIndent) : "";
                emitter.emitLineAtColumn0(line ? contIndent + "  " + "    " + line : "");
            }
        }
    }

    #! Emit namespace declaration
    /** Namespace body is left-justified (no indentation) to save horizontal space.
    */
    private emitNamespaceDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string header = "";
        if (mods != "") {
            header += mods + " ";
        }
        header += "namespace " + name;

        if (!exists node.declarations || node.declarations.size() == 0) {
            if (exists node.loc && hasCommentInRange(node.loc)) {
                # a namespace with only comments keeps them in its body
                emitter.emitLine(header + " {");
                emitCommentsBeforeLine1(node.loc.end_line + 1);
                emitter.emitLine("}");
            } else {
                emitter.emitLine(header + " {}");
            }
            return;
        }

        emitter.emitLine(header + " {");
        # No indent — namespace body is left-justified
        emitter.newline();

        for (int i = 0; i < node.declarations.size(); ++i) {
            hash<auto> decl = node.declarations[i];
            if (i > 0) {
                separateDeclarations(decl);
            }
            if (exists decl.loc) {
                emitCommentsBeforeLine1(findRealStartLine1(decl));
            }
            emitDeclaration(decl);
            if (exists decl.loc) {
                skipNodeComments(decl.loc);
            }
        }
        # the comments and directives after the last declaration, on the lines before the closing brace
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }

        emitter.newline();
        emitter.emitLine("}");
    }

    #! Emit constant declaration
    private emitConstantDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string prefix = "";
        if (mods != "") {
            prefix += mods + " ";
        }
        prefix += "const ";
        if (exists node.typeName && exists node.typeName.name && node.typeName.name != "") {
            prefix += node.typeName.name + " ";
        }
        prefix += name + " = ";

        if (exists node.value) {
            # the comments between the name and a value on a later line are emitted before the declaration
            if (exists node.value.loc) {
                emitCommentsBeforeLine1(node.value.loc.start_line + 1);
            }
            emitExprLine(prefix, node.value, ";");
        } else {
            emitter.emitLine(prefix + ";");
        }
        # Skip comments within the constant's source range (they may be included
        # in source-extracted expression text, e.g., hash literals with inline comments)
        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Emit a declaration as written, for forms that the formatter does not model
    private emitVerbatimDecl(hash<auto> node) {
        emitter.emitLine(extractSourceText(node.loc));
        # The emitted source text includes any comments within the declaration
        skipNodeComments(node.loc);
    }

    #! Emit variable declaration
    private emitVariableDecl(hash<auto> node) {
        if (node.verbatim) {
            emitVerbatimDecl(node);
            return;
        }
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string line = "";
        if (mods != "") {
            line += mods + " ";
        }
        if (exists node.scope) {
            line += node.scope + " ";
        }
        if (exists node.typeName && exists node.typeName.name && node.typeName.name != "") {
            line += node.typeName.name + " ";
        }
        if (exists node.ctorArgs) {
            # an object declared with constructor arguments: its name and arguments are formatted as a call
            hash<auto> call = {
                "nodetype": ANT_Expression,
                "kind": AEK_Call,
                "target": {
                    "nodetype": ANT_Expression,
                    "kind": AEK_Name,
                    "name": {"name": name},
                },
                "args": node.ctorArgs,
                "loc": node.ctorLoc,
            };
            emitExprLine(line, call, ";");
            if (exists node.loc) {
                skipNodeComments(node.loc);
            }
            return;
        }
        line += name;
        if (!exists node.value) {
            emitter.emitLine(line + ";");
            return;
        }
        # the comments between the name and a value on a later line are emitted before the declaration
        if (exists node.value.loc) {
            emitCommentsBeforeLine1(node.value.loc.start_line + 1);
        }
        emitExprLine(line + " " + node.assignOp + " ", node.value, ";");
        # Skip comments within the declaration's source range, which source-extracted value text may include
        if (exists node.loc) {
            skipNodeComments(node.loc);
        }
    }

    #! Emit hashdecl declaration
    private emitHashDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string header = "";
        if (mods != "") {
            header += mods + " ";
        }
        header += "hashdecl " + name;
        if (exists node.typeParameters) {
            header += node.typeParameters;
        }

        # the translator takes the inherited hashdecls from the syntax tree
        if (exists node.inherits) {
            header += " inherits " + node.inherits;
        }

        emitter.emitLine(header + " {");
        emitter.indent();

        if (exists node.declarations) {
            for (int i = 0; i < node.declarations.size(); ++i) {
                hash<auto> decl = node.declarations[i];
                if (exists decl.loc) {
                    emitCommentsBeforeLine1(findRealStartLine1(decl));
                }
                emitHashMemberDecl(decl);
                if (exists decl.loc) {
                    skipNodeComments(decl.loc);
                }
            }
        }

        # the comments and directives after the last declaration, on the lines before the closing brace
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }

        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit hash member declaration
    private emitHashMemberDecl(hash<auto> node) {
        string typeName = "";
        if (exists node.typeName && exists node.typeName.name) {
            typeName = node.typeName.name;
        }
        string name = node.name.name;

        string prefix = "";
        if (typeName != "") {
            prefix += typeName + " ";
        }
        if (exists node.ctorArgs) {
            # a member with constructor arguments: its name and arguments are formatted as a call
            emitExprLine(prefix, {
                "nodetype": ANT_Expression,
                "kind": AEK_Call,
                "target": {"nodetype": ANT_Expression, "kind": AEK_Name, "name": {"name": name}},
                "args": node.ctorArgs,
                "loc": node.ctorLoc,
            }, ";");
            if (exists node.loc) {
                skipNodeComments(node.loc);
            }
            return;
        }
        prefix += name;
        if (exists node.init) {
            emitExprLine(prefix + " = ", node.init, ";");
            if (exists node.loc) {
                skipNodeComments(node.loc);
            }
        } else {
            emitter.emitLine(prefix + ";");
        }
    }

    #! Emit typedef declaration
    private emitTypedefDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;
        string typeName = "";
        if (exists node.typeName && exists node.typeName.name) {
            typeName = node.typeName.name;
        }

        string line = "";
        if (mods != "") {
            line += mods + " ";
        }
        line += "typedef " + name + " = " + typeName;
        emitter.emitLine(line + ";");
    }

    #! Emit member group declaration
    private emitMemberGroupDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);

        emitter.emitLine(mods + " {");
        emitter.indent();

        if (exists node.members) {
            for (int i = 0; i < node.members.size(); ++i) {
                hash<auto> member = node.members[i];
                if (exists member.loc) {
                    emitCommentsBeforeLine1(findRealStartLine1(member));
                }
                if (member.nodetype == ANT_Declaration) {
                    emitDeclaration(member);
                } else {
                    # Member group members are expressions (usually DeclExpr)
                    emitExprLine("", member, ";");
                }
                # Skip comments within this member's source range (they are included
                # in the source-extracted expression text)
                if (exists member.loc) {
                    skipNodeComments(member.loc);
                }
            }
        }

        # the comments and directives after the last declaration, on the lines before the closing brace
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }

        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit enum declaration
    private emitEnumDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string name = node.name.name;

        string header = "";
        if (mods != "") {
            header += mods + " ";
        }
        header += "enum " + name;
        if (exists node.typeName && exists node.typeName.name && node.typeName.name != "") {
            header += " : " + node.typeName.name;
        }

        emitter.emitLine(header + " {");
        emitter.indent();

        if (exists node.declarations) {
            for (int i = 0; i < node.declarations.size(); ++i) {
                hash<auto> decl = node.declarations[i];
                if (exists decl.loc) {
                    emitCommentsBeforeLine1(findRealStartLine1(decl));
                }
                string memberName = decl.name.name;
                if (exists decl.value) {
                    emitExprLine(memberName + " = ", decl.value, ",");
                } else {
                    emitter.emitLine(memberName + ",");
                }
                if (exists decl.loc) {
                    skipNodeComments(decl.loc);
                }
            }
        }

        # the comments and directives after the last declaration, on the lines before the closing brace
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }

        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit module declaration
    private emitModuleDecl(hash<auto> node) {
        string name = node.name.name;

        emitter.emitLine("module " + name + " {");
        emitter.indent();

        if (exists node.attributes) {
            for (int i = 0; i < node.attributes.size(); ++i) {
                hash<auto> attr = node.attributes[i];
                # the comments before the attribute
                if (exists attr.loc) {
                    if (blankBeforeLine1(attr.loc.start_line + 1)) {
                        emitter.separate();
                    }
                    emitCommentsBeforeLine1(attr.loc.start_line + 1);
                }
                emitExprLine(attr.key + " = ", attr.value, ";");
                # Skip comments inside source-extracted attribute values (e.g., init closures)
                if (exists attr.value && exists attr.value.loc) {
                    skipNodeComments(attr.value.loc);
                }
            }
        }

        # the comments after the last attribute
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit closure declaration
    private emitClosureDecl(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);

        string prefix = "";
        if (mods != "") {
            prefix += mods + " ";
        }

        if (exists node.returnType) {
            prefix += emitExpressionStr(node.returnType) + " ";
        }

        prefix += "sub";

        list<string> params = emitParamItems(node.params);

        if (!exists node.body) {
            emitter.emit(prefix + "(" + params.join(", ") + ")");
            return;
        }

        emitWrappedHeader(prefix, params, "(", ")", " {");
        emitter.indent();
        emitStatementBody(node.body);
        emitter.dedent();
        emitter.emit("}");
    }

    #! Emit a statement
    private emitStatement(hash<auto> node) {
        switch (node.kind) {
            case ASK_Block:
                emitBlockStmt(node);
                break;
            case ASK_If:
                emitIfStmt(node);
                break;
            case ASK_While:
                emitWhileStmt(node);
                break;
            case ASK_DoWhile:
                emitDoWhileStmt(node);
                break;
            case ASK_For:
                emitForStmt(node);
                break;
            case ASK_Foreach:
                emitForeachStmt(node);
                break;
            case ASK_Switch:
                emitSwitchStmt(node);
                break;
            case ASK_Try:
                emitTryStmt(node);
                break;
            case ASK_Return:
                emitReturnStmt(node);
                break;
            case ASK_Throw:
                emitThrowStmt(node);
                break;
            case ASK_Break:
                emitter.emitLine("break;");
                break;
            case ASK_Continue:
                emitter.emitLine("continue;");
                break;
            case ASK_Rethrow:
                emitThrowStmt(node, "rethrow");
                break;
            case ASK_ThreadExit:
                emitter.emitLine("thread_exit;");
                break;
            case ASK_Expression:
                emitExpressionStmt(node);
                break;
            case ASK_Call:
                emitCallStmt(node);
                break;
            case ASK_OnBlockExit:
                emitOnBlockExitStmt(node);
                break;
            case ASK_Assert:
                emitAssertStmt(node);
                break;
            case ASK_Debug:
                emitDebugStmt(node);
                break;
            default:
                # Fallback: extract from source
                string srcText = extractSourceText(node.loc);
                # Don't add ; if source already ends with ; or } (block statements)
                if (srcText =~ /[;}]\s*$/) {
                    if (srcText =~ /\n/) {
                        emitter.emitMultiLineLine(srcText);
                    } else {
                        emitter.emitLine(srcText);
                    }
                } else {
                    string text = srcText + ";";
                    if (text =~ /\n/) {
                        emitter.emitMultiLineLine(text);
                    } else {
                        emitter.emitLine(text);
                    }
                }
                break;
        }
    }

    #! Emit block statement contents (inside braces)
    private emitStatementBody(*hash<auto> body) {
        if (!exists body) {
            return;
        }
        if (body.kind == ASK_Block) {
            # Block statement - emit individual statements
            if (exists body.statements) {
                for (int i = 0; i < body.statements.size(); ++i) {
                    hash<auto> stmt = body.statements[i];
                    emitCommentsBeforeStatement(stmt);
                    # Use emitNode to dispatch on nodetype — blocks can contain declarations
                    # (e.g. global_variable_declaration) that have kind values colliding
                    # with statement kinds (ADK_Variable=10 == ASK_If=10)
                    emitNode(stmt);
                }
            }
            # comments after the last statement stay in the block
            if (exists body.loc) {
                emitCommentsBeforeLine1(body.loc.end_line + 1);
            }
        } else {
            # Single statement: the comments between the statement's keyword and the statement go in the block, as
            # the statement does
            emitCommentsBeforeStatement(body);
            emitNode(body);
        }
    }

    #! Emits the comments before a statement of a body, also those before it on its first line
    # (ex: a block comment between "while (c)" and "x();", or between "on_success {" and its first statement on the
    # same line), which the statement would otherwise skip as comments in its range
    private emitCommentsBeforeStatement(hash<auto> stmt) {
        if (!exists stmt.loc) {
            return;
        }
        int startLine1 = findRealStartLine1(stmt);
        emitCommentsBeforeLine1(startLine1);
        if (startLine1 != stmt.loc.start_line + 1) {
            return;
        }
        while (nextCommentIdx < allComments.size()) {
            hash<CommentInfo> c = allComments[nextCommentIdx];
            # comment columns are 1-based
            if (c.loc.firstLine != startLine1 || c.loc.firstCol - 1 >= stmt.loc.start_column) {
                break;
            }
            emitComment(c);
            ++nextCommentIdx;
        }
    }

    #! Emit a block statement, which is nested in another block and keeps its braces, as it is a scope
    private emitBlockStmt(hash<auto> node) {
        emitter.emitLine("{");
        emitter.indent();
        if (exists node.statements) {
            for (int i = 0; i < node.statements.size(); ++i) {
                hash<auto> stmt = node.statements[i];
                emitCommentsBeforeStatement(stmt);
                emitNode(stmt);
            }
        }
        # comments after the last statement stay in the block
        if (exists node.loc) {
            emitCommentsBeforeLine1(node.loc.end_line + 1);
        }
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit if statement
    private emitIfStmt(hash<auto> node) {
        emitExprLine("if (", node.condition, ") {");
        emitter.indent();
        emitStatementBody(node.stmtThen);
        emitter.dedent();

        if (exists node.stmtElse) {
            # Check if else-if: the else branch may be the If directly
            # or a Block wrapping a single If statement
            *hash<auto> elseIf;
            if (node.stmtElse.nodetype == ANT_Statement && node.stmtElse.kind == ASK_If) {
                elseIf = node.stmtElse;
            } else if (node.stmtElse.nodetype == ANT_Statement && node.stmtElse.kind == ASK_Block
                    && exists node.stmtElse.statements && node.stmtElse.statements.size() == 1
                    && node.stmtElse.statements[0].kind == ASK_If) {
                elseIf = node.stmtElse.statements[0];
            }
            if (exists elseIf) {
                emitter.emit("} else ");
                emitIfStmt(elseIf);
                return;
            }
            emitter.emitLine("} else {");
            emitter.indent();
            emitStatementBody(node.stmtElse);
            emitter.dedent();
        }
        emitter.emitLine("}");
    }

    #! Emit while statement
    private emitWhileStmt(hash<auto> node) {
        emitExprLine("while (", node.condition, ") {");
        emitter.indent();
        emitStatementBody(node.statement);
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit do-while statement
    private emitDoWhileStmt(hash<auto> node) {
        emitter.emitLine("do {");
        emitter.indent();
        emitStatementBody(node.statement);
        emitter.dedent();
        emitExprLine("} while (", node.condition, ");");
    }

    #! Emit for statement
    private emitForStmt(hash<auto> node) {
        string init = emitForPart(node.init);
        string cond = emitForPart(node.condition);
        string iter = emitForPart(node.iteration);
        string forText = "for (" + init + "; " + cond + "; " + iter + ") {";
        if (forText =~ /\n/) {
            emitter.emitMultiLineLine(forText);
        } else {
            emitter.emitLine(forText);
        }
        emitter.indent();
        emitStatementBody(node.statement);
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emits a part of a for statement, whose expressions are separated by commas
    private string emitForPart(*hash<auto> part) {
        if (!exists part) {
            return "";
        }
        if (part.forList) {
            return (map emitExpressionStr($1), part.elements).join(", ");
        }
        return emitExpressionStr(part);
    }

    #! Emit foreach statement
    private emitForeachStmt(hash<auto> node) {
        string val = emitExpressionStr(node.value);
        if (node.source.foreachList) {
            # the elements of a list in the parentheses of the statement are laid out as a list literal
            string line = "foreach " + val + " in " + emitLiteralElements(node.source, "(", ")", False) + " {";
            markEmittedComments(node.source, line);
            if (line =~ /\n/) {
                emitter.emitMultiLineLine(line);
            } else {
                emitter.emitLine(line);
            }
        } else {
            emitExprLine("foreach " + val + " in (", node.source, ") {");
        }
        emitter.indent();
        emitStatementBody(node.statement);
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit switch statement
    private emitSwitchStmt(hash<auto> node) {
        emitExprLine("switch (", node.variable, ") {");
        emitter.indent();

        if (exists node.body) {
            emitExpression(node.body);
        }
        # the comments after the statements of the last case, at the indent of its statements
        if (exists node.loc) {
            emitter.indent();
            emitCommentsBeforeLine1(node.loc.end_line + 1);
            emitter.dedent();
        }

        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit try statement
    private emitTryStmt(hash<auto> node) {
        emitter.emitLine("try {");
        emitter.indent();
        emitStatementBody(node.tryStmt);
        emitter.dedent();

        string catchVar = "";
        if (exists node.catchVar) {
            catchVar = emitExpressionStr(node.catchVar);
        }
        emitter.emitLine("} catch (" + catchVar + ") {");
        emitter.indent();
        if (exists node.catchStmt) {
            emitStatementBody(node.catchStmt);
        }
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit return statement
    private emitReturnStmt(hash<auto> node) {
        if (exists node.retval) {
            emitExprLine("return ", node.retval, ";");
        } else {
            emitter.emitLine("return;");
        }
    }

    #! Emits a throw or a rethrow statement with its arguments
    private emitThrowStmt(hash<auto> node, string keyword = "throw") {
        if (exists node.expression) {
            # throw args should not be wrapped in parens - use emitExpressionStrInner
            string exprStr = emitExpressionStrInner(node.expression);
            string fullLine = keyword + " " + exprStr + ";";
            # a statement whose arguments would lose a comment between them is kept as written
            if (exists node.loc && losesComment(node.loc, fullLine)) {
                emitAsWritten(extractRelativeSourceText(node.loc) + ";");
                skipNodeComments(node.loc);
                return;
            }
            if (fullLine =~ /\n/) {
                emitter.emitMultiLineLine(fullLine);
            } else {
                emitter.emitLine(fullLine);
            }
        } else {
            emitter.emitLine(keyword + ";");
        }
    }

    #! Emit expression statement
    private emitExpressionStmt(hash<auto> node) {
        if (exists node.expression) {
            emitExprLine("", node.expression, ";");
        }
    }

    #! Emit call statement (bare function/method call as statement)
    private emitCallStmt(hash<auto> node) {
        if (exists node.call) {
            emitExprLine("", node.call, ";");
        }
    }

    #! Emit on_block_exit statement
    private emitOnBlockExitStmt(hash<auto> node) {
        string kind;
        switch (node.condition) {
            case 0: kind = "on_exit"; break;
            case 1: kind = "on_success"; break;
            case 2: kind = "on_error"; break;
            default: kind = "on_exit"; break;
        }
        emitter.emitLine(kind + " {");
        emitter.indent();
        if (exists node.statement) {
            emitStatementBody(node.statement);
        }
        emitter.dedent();
        emitter.emitLine("}");
    }

    #! Emit assert statement
    private emitAssertStmt(hash<auto> node) {
        # Use source extraction for assert since it has complex expressions
        string text = stripTrailingSemicolon(extractSourceText(node.loc)) + ";";
        if (text =~ /\n/) {
            emitter.emitMultiLineLine(text);
            if (exists node.loc) {
                skipNodeComments(node.loc);
            }
        } else {
            emitter.emitLine(text);
        }
    }

    #! Emit debug statement
    private emitDebugStmt(hash<auto> node) {
        string text = extractSourceText(node.loc);
        # @debug(...); needs semicolon, @debug { ... } does not
        if (text =~ /;\s*$/) {
            text = stripTrailingSemicolon(text) + ";";
        }
        if (text =~ /\n/) {
            emitter.emitMultiLineLine(text);
            if (exists node.loc) {
                skipNodeComments(node.loc);
            }
        } else {
            emitter.emitLine(text);
        }
    }

    #! Emit expression (to the emitter)
    private emitExpression(hash<auto> node) {
        emitter.emit(emitExpressionStr(node));
    }

    #! Emit expression as string, stripping outer parentheses for list expressions
    /** Used when the caller already provides surrounding delimiters (e.g., function call
        parens, parameter list parens, closure parens).
    */
    private string emitExpressionStrInner(*hash<auto> node) {
        if (!exists node) {
            return "";
        }
        if (exists node.kind && node.kind == AEK_List && !node.parens) {
            # Emit list items as comma-separated without surrounding parens
            if (!exists node.elements || node.elements.size() == 0) {
                return "";
            }
            list<string> items = ();
            for (int i = 0; i < node.elements.size(); ++i) {
                items += emitExpressionStr(node.elements[i]);
            }
            return items.join(", ");
        }
        return emitExpressionStr(node);
    }

    #! Strip trailing semicolons from source-extracted text
    /** AST location ranges may extend past the expression to include statement
        terminators. This method strips those trailing semicolons.
    */
    private string stripTrailingSemicolon(string text) {
        return regex_subst(text, ";\\s*$", "");
    }

    #! Emit expression as string, with the parentheses that the source has around it
    private string emitExpressionStr(*hash<auto> node) {
        if (!exists node) {
            return "";
        }
        string str = emitBareExpressionStr(node);
        # an expression that would lose a comment in it is kept as written; as the operands are emitted first, it is
        # the smallest expression around the comment
        # a chain of one operator whose left operand (of the same operator) is kept as written is kept as written whole,
        # as wrapping the chain would rebuild the operand and lose its comment
        if (exists node.loc && !EmitterExpressionKinds{node.kind} && (losesComment(node.loc, str)
                # an expression with a parse directive in it is kept as written, with the directive at column 0
                || hasDirectiveInRange(node.loc)
                || (node.kind == AEK_Binary && node.left.kind == AEK_Binary && node.left.op == node.op
                    && !node.left.parens && exists node.left.loc && asWritten{locKey(node.left.loc)}))) {
            str = extractRelativeSourceText(node.loc);
            asWritten{locKey(node.loc)} = True;
            # the location of a parenthesized expression is the one of the expression in the parentheses, so its
            # source text does not have them, and they are written back as for any other expression: without them,
            # the operands of an operator outside them would group differently (qore#9531)
        }
        if (!node.parens || str == "") {
            return str;
        }
        return strmul("(", node.parens) + str + strmul(")", node.parens);
    }

    #! Emit expression as string, without the parentheses that the source has around it
    private string emitBareExpressionStr(hash<auto> node) {
        if (!exists node.kind) {
            # Might be a name node
            if (exists node.name) {
                return node.name;
            }
            return stripTrailingSemicolon(extractSourceText(node.loc));
        }

        switch (node.kind) {
            case AEK_Access:
                return emitAccessExpr(node);
            case AEK_Assignment:
                return emitAssignmentExpr(node);
            case AEK_Binary:
                return emitBinaryExpr(node);
            case AEK_Call:
                return emitCallExpr(node);
            case AEK_Unary:
                return emitUnaryExpr(node);
            case AEK_Ternary:
                return emitTernaryExpr(node);
            case AEK_Index:
                return emitIndexExpr(node);
            case AEK_Cast:
                return emitCastExpr(node);
            case AEK_List:
                return emitListExpr(node);
            case AEK_Hash:
                return emitHashExpr(node);
            case AEK_HashElement:
                return emitHashElementExpr(node);
            case AEK_HashdeclHash:
                return emitHashdeclHashExpr(node);
            case AEK_Closure:
                return emitClosureExpr(node);
            case AEK_Decl:
                return emitDeclExpr(node);
            case AEK_Name:
                return node.name.name ?? stripTrailingSemicolon(extractSourceText(node.loc));
            case AEK_Literal:
                return emitLiteralExpr(node);
            case AEK_Regex:
                return emitRegexExpr(node);
            case AEK_RegexSubst:
                return emitRegexSubstExpr(node);
            case AEK_RegexTrans:
                return emitRegexTransExpr(node);
            case AEK_Range:
                return emitRangeExpr(node);
            case AEK_Returns:
                return emitReturnsExpr(node);
            case AEK_Find:
                return emitFindExpr(node);
            case AEK_SwitchBody:
                return emitSwitchBodyExpr(node);
            case AEK_Case:
                return emitCaseExpr(node);
            case AEK_Backquote:
                return "`" + (node.command ?? "") + "`";
            case AEK_ImplicitArg:
                return stripTrailingSemicolon(extractSourceText(node.loc));
            case AEK_ImplicitElem:
                return stripTrailingSemicolon(extractSourceText(node.loc));
            case AEK_ContextMod:
                return stripTrailingSemicolon(extractSourceText(node.loc));
            case AEK_ContextRow:
                return stripTrailingSemicolon(extractSourceText(node.loc));
            case AEK_ConstrInit:
                return emitConstrInitExpr(node);
            case AEK_StringConcat:
                return emitStringConcatExpr(node);
            case AEK_NamedArgument:
                return emitNamedArgumentExpr(node);
            default:
                return stripTrailingSemicolon(extractSourceText(node.loc));
        }
    }

    #! Emit literal expression, preserving source text when possible
    /** Falls back to value representation when source extraction returns invalid text
        (e.g., for case expressions where the AST location may include the colon).
    */
    private string emitLiteralExpr(hash<auto> node) {
        if (exists node.literalKind) {
            switch (node.literalKind) {
                case "string": {
                    if (exists node.value) {
                        # Try source extraction to preserve original quote style (single vs double)
                        # Use normalized extraction for multi-line strings to ensure idempotent
                        # indentation when strings are inside nested structures (hashes, lists)
                        string src = stripTrailingSemicolon(extractSourceText(node.loc));
                        if (src.size() >= 2 && (src[0] == "\"" || src[0] == "'")) {
                            if (src =~ /\n/) {
                                src = stripTrailingSemicolon(
                                    extractNormalizedSourceText(node.loc));
                            }
                            return src;
                        }
                        return "\"" + node.value + "\"";
                    }
                    break;
                }
                case "int":
                case "float":
                case "number": {
                    if (exists node.value) {
                        # Try source extraction to preserve hex/octal/number format
                        string src = stripTrailingSemicolon(extractSourceText(node.loc));
                        # Validate: must look like a valid numeric literal
                        # (digits, hex prefix, decimal points, exponents, number suffix)
                        if (src != "" && src =~ /^[-+]?(?:0[xX][0-9a-fA-F]+|[0-9][0-9_.]*(?:\.[0-9]*)?(?:[eE][-+]?[0-9]+)?n?)$/) {
                            return src;
                        }
                        return string(node.value);
                    }
                    break;
                }
                case "bool":
                    return node.value ? "True" : "False";
                case "nothing":
                    return "NOTHING";
                case "null":
                    return "NULL";
                case "ellipses":
                    return "...";
                case "date": {
                    if (exists node.value) {
                        string src = stripTrailingSemicolon(extractSourceText(node.loc));
                        if (src != "" && src !~ /^[;:,)\]}]/) {
                            return src;
                        }
                        return string(node.value);
                    }
                    break;
                }
                case "binary": {
                    if (exists node.value) {
                        return node.value;
                    }
                    break;
                }
            }
        }
        # Fallback: source extraction
        string src = stripTrailingSemicolon(extractSourceText(node.loc));
        if (src != "" && src !~ /^[;:,)\]}]/) {
            return src;
        }
        return "";
    }

    #! Emit access expression (a.b) with parenthesization of complex left sides
    private string emitAccessExpr(hash<auto> node) {
        string var = emitExpressionStr(node.variable);
        string member = emitExpressionStr(node.member);
        if (exists node.variable.kind && !node.variable.parens
                && (node.variable.kind == AEK_Binary
                    || node.variable.kind == AEK_Ternary
                    || node.variable.kind == AEK_Assignment)) {
            var = "(" + var + ")";
        }
        return var + "." + member;
    }

    #! Emit assignment expression
    private string emitAssignmentExpr(hash<auto> node) {
        string left = emitExpressionStr(node.left);
        string right = emitExpressionStr(node.right);
        return left + getAssignmentOp(node) + right;
    }

    #! Returns the operator of an assignment with the spaces around it: <tt>:=</tt> for a weak assignment
    private static string getAssignmentOp(hash<auto> node) {
        return node.weak ? " := " : " = ";
    }

    #! Resolve operator name to symbol string
    /** Handles both formats: "Plus" and "AOK_Plus"
    */
    private string resolveOperator(string op) {
        # Try direct lookup
        *string result = OperatorStrings{op};
        if (exists result) {
            return result;
        }
        # Try with AOK_ prefix
        result = OperatorStrings{"AOK_" + op};
        if (exists result) {
            return result;
        }
        # Return as-is
        return op;
    }

    #! Get the precedence of an operator
    private int getOperatorPrecedence(string op) {
        return OperatorPrecedence{getOperatorKey(op)} ?? 0;
    }

    #! Returns the key of an operator in @ref OperatorPrecedence
    private static string getOperatorKey(string op) {
        return op =~ /^AOK_/ ? op : "AOK_" + op;
    }

    #! Emit binary expression with precedence-aware parenthesization
    private string emitBinaryExpr(hash<auto> node) {
        string left = emitExpressionStr(node.left);
        string right = emitExpressionStr(node.right);
        string op = node.op ?? "Plus";
        string opStr = resolveOperator(op);

        int myPrec = getOperatorPrecedence(op);
        if (needsParens(node.left, myPrec, False)) {
            left = "(" + left + ")";
        }
        if (needsParens(node.right, myPrec, True)) {
            right = "(" + right + ")";
        }

        return left + " " + opStr + " " + right;
    }

    #! Returns True if an operand of a binary operator needs parentheses that the source does not have
    /** A binary operand with a lower precedence needs them, as does a right operand with the same precedence, as
        binary operators are left-associative. A ternary operand always needs them.

        @param operand the operand
        @param prec the precedence of the binary operator
        @param right True for the right operand
    */
    private bool needsParens(*hash<auto> operand, int prec, bool right) {
        if (!exists operand.kind || operand.parens) {
            return False;
        }
        if (operand.kind == AEK_Ternary) {
            return True;
        }
        if (operand.kind != AEK_Binary || !exists operand.op) {
            return False;
        }
        int operandPrec = getOperatorPrecedence(operand.op);
        if (operandPrec != prec) {
            return operandPrec < prec;
        }
        # an operand of the same level needs them on the side that its associativity does not group
        bool rightAssoc = RightAssociativeOperators{getOperatorKey(operand.op)} ?? False;
        return right ? !rightAssoc : rightAssoc;
    }

    #! Emit call expression
    private string emitCallExpr(hash<auto> node) {
        string target = emitExpressionStr(node.target);
        if (exists node.typeArguments) {
            target += node.typeArguments;
        }
        string args = exists node.args ? emitExpressionStrInner(node.args) : "";
        return target + "(" + args + ")";
    }

    #! Emit unary expression
    private string emitUnaryExpr(hash<auto> node) {
        if (exists node.operands) {
            # a multi-line map, select, foldl or foldr expression; one with a comment is kept as written
            if (hasCommentInRange(node.loc)) {
                return stripTrailingSemicolon(extractNormalizedSourceText(node.loc));
            }
            return resolveOperator(node.op) + " " + (map emitExpressionStr($1), node.operands).join(", ");
        }
        string operand = emitExpressionStr(node.expression);
        string op = node.op ?? "";

        string opStr = resolveOperator(op);

        # Post-increment/decrement
        if (op == "PostIncrement" || op == "PostDecrement"
                || op == "AOK_PostIncrement" || op == "AOK_PostDecrement") {
            return operand + opStr;
        }

        # Word operators (delete, exists, etc)
        if (opStr =~ /^[a-z]/) {
            return opStr + " " + operand;
        }

        return opStr + operand;
    }

    #! Emit ternary expression
    private string emitTernaryExpr(hash<auto> node) {
        string cond = emitExpressionStr(node.condition);
        string exprTrue = emitExpressionStr(node.exprTrue);
        string exprFalse = emitExpressionStr(node.exprFalse);
        return cond + " ? " + exprTrue + " : " + exprFalse;
    }

    #! Emit index expression
    private string emitIndexExpr(hash<auto> node) {
        string var = emitExpressionStr(node.variable);
        if (exists node.keys) {
            # a trailing comma makes a single key a hash slice rather than a lookup
            string keyList = (map emitExpressionStr($1), node.keys).join(", ") + (node.trailingComma ? "," : "");
            # indexKind 2: member slice or dynamic member, as in obj.(key)
            return node.indexKind == 2 ? var + ".(" + keyList + ")" : var + "{" + keyList + "}";
        }
        string idx = emitExpressionStr(node.index);
        # Strip surrounding brackets if source extraction included them
        if (idx =~ /^\[.*\]$/) {
            idx = idx.substr(1, idx.length() - 2);
        }
        if (idx =~ /^\{.*\}$/) {
            idx = idx.substr(1, idx.length() - 2);
        }
        # indexKind: 0 = square brackets (list/array), 1 = curly brackets (hash), 2 = member slice (with keys)
        if (node.indexKind == 1) {
            return var + "{" + idx + "}";
        }
        return var + "[" + idx + "]";
    }

    #! Emit cast expression
    private string emitCastExpr(hash<auto> node) {
        string type = node.castType.name ?? "";
        string obj = emitExpressionStr(node.obj);
        return "cast<" + type + ">(" + obj + ")";
    }

    #! Emit list expression
    private string emitListExpr(hash<auto> node) {
        if (!exists node.elements || node.elements.size() == 0) {
            return "()";
        }

        # a single-element list keeps its trailing comma on one line, as it makes the parentheses a list
        return emitLiteralElements(node, "(", ")", node.trailingComma);
    }

    #! Returns True if the expression is a hash or list literal with at least one element
    /** A hashdecl hash and a hash element are such a literal when their hash or value is
    */
    private static bool isNonEmptyLiteral(*hash<auto> node) {
        if (!exists node) {
            return False;
        }
        switch (node.kind) {
            case AEK_List:
            case AEK_Hash:
                return exists node.elements && node.elements.size() > 0;
            case AEK_HashdeclHash:
                return isNonEmptyLiteral(node{"hash"});
            case AEK_HashElement:
                return isNonEmptyLiteral(node.value);
        }
        return False;
    }

    #! Returns True if the 0-based position (line, col) is at or after the start and before the end position
    private static bool posInRange(int line, int col, int startLine, int startCol, int endLine, int endCol) {
        return (line > startLine || (line == startLine && col >= startCol))
            && (line < endLine || (line == endLine && col < endCol));
    }

    #! Returns the comments between the elements of a hash or list literal
    /** @param node the hash or list literal to inspect

        @return a hash with \c leading (a list of comment texts for each element: the comments before it),
        \c trailing (the comment that follows each element on the line that it ends on, or \c NOTHING) and \c tail
        (the comments after the last element); \c NOTHING if the literal has no such comments, or if an element has
        no location
    */
    private *hash<auto> getLiteralComments(hash<auto> node) {
        if (!exists node.loc || !allComments) {
            return;
        }
        list<hash<auto>> elems = node.elements;
        foreach hash<auto> e in (elems) {
            if (!exists e.loc) {
                return;
            }
        }
        list<list<string>> leading = map (), elems;
        list<*string> trailing = map NOTHING, elems;
        list<string> tail = ();
        list<string> commentKeys = ();
        foreach hash<CommentInfo> c in (allComments) {
            # comment lines and columns are 1-based
            int line = c.loc.firstLine - 1;
            int col = c.loc.firstCol - 1;
            if (!posInRange(line, col, node.loc.start_line, node.loc.start_column, node.loc.end_line,
                    node.loc.end_column)) {
                continue;
            }
            # the gap that the comment is in: before the element i, or after the last one (i == elems.size())
            int i = 0;
            while (i < elems.size() && !posInRange(line, col, node.loc.start_line, node.loc.start_column,
                    elems[i].loc.start_line, elems[i].loc.start_column)) {
                if (posInRange(line, col, elems[i].loc.start_line, elems[i].loc.start_column,
                        elems[i].loc.end_line, elems[i].loc.end_column)) {
                    # in an element: it is emitted with the element, or not at all
                    i = -1;
                    break;
                }
                ++i;
            }
            if (i < 0) {
                continue;
            }
            commentKeys += commentKey(c);
            string text = getCommentText(c);
            # a comment on the line that the element before it ends on follows that element
            if (i > 0 && line == elems[i - 1].loc.end_line && !exists trailing[i - 1]
                    && c.loc.lastLine == c.loc.firstLine) {
                trailing[i - 1] = text;
            } else if (i < elems.size()) {
                leading[i] += text;
            } else {
                tail += text;
            }
        }
        if (!commentKeys) {
            return;
        }
        return {
            "leading": leading,
            "trailing": trailing,
            "tail": tail,
            "keys": commentKeys,
        };
    }

    #! Marks the comments in an expression's range that its emitted text holds (in text kept as written, such as a
    #! closure) as emitted
    /** Otherwise the comments in the condition of a statement with a block would be emitted again before the first
        statement of the block
    */
    private markEmittedComments(*hash<auto> node, string text) {
        if (!exists node.loc || !allComments || text !~ /#|\/\*/) {
            return;
        }
        foreach hash<CommentInfo> c in (allComments) {
            # comment lines and columns are 1-based
            int line = c.loc.firstLine - 1;
            int col = c.loc.firstCol - 1;
            if (line > node.loc.end_line) {
                break;
            }
            if (posInRange(line, col, node.loc.start_line, node.loc.start_column, node.loc.end_line,
                    node.loc.end_column)
                    && keepsComment(c, node.loc, text, False)) {
                exprComments{commentKey(c)} = True;
            }
        }
    }

    #! The kinds of expression nodes that are emitted with the emitter (their statements and comments), not as text
    const EmitterExpressionKinds = {
        AEK_SwitchBody: True,
        AEK_Case: True,
    };

    #! Returns the index of the first comment at or after the given 0-based position in @ref allComments
    private int firstCommentAt(int line, int col) {
        int lo = 0;
        int hi = allComments.size();
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            # comment lines and columns are 1-based
            int cl = allComments[mid].loc.firstLine - 1;
            int cc = allComments[mid].loc.firstCol - 1;
            if (cl < line || (cl == line && cc < col)) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo;
    }

    #! Returns True if a comment in the range is not in the text that was emitted for it exactly once
    private bool losesComment(hash<auto> loc, string text) {
        if (!allComments) {
            return False;
        }
        for (int i = firstCommentAt(loc.start_line, loc.start_column); i < allComments.size(); ++i) {
            hash<CommentInfo> c = allComments[i];
            int line = c.loc.firstLine - 1;
            int col = c.loc.firstCol - 1;
            if (line > loc.end_line || (line == loc.end_line && col >= loc.end_column)) {
                break;
            }
            if (!keepsComment(c, loc, text, True)) {
                return True;
            }
        }
        return False;
    }

    #! Returns True if the text emitted for a range of the source has a comment of the range
    /** The comments of the emitted text are read with the parser, so the text of a comment in a string, in a regular
        expression or in another comment (<tt>"# foo" + # foo</tt>, <tt># arg</tt> beside <tt># argument</tt>) is not
        taken for it.  A line comment may be emitted with a space after its \c #, as @ref getCommentText() gives it,
        so comments are compared in that form, and by number.

        @param c the comment
        @param loc the range of the source
        @param text the text emitted for the range
        @param exact True if the emitted text must have as many comments of that form as the range of the source
        (each comment emitted exactly once), False if it must have at least as many (the comment was emitted, maybe
        also more than once)
    */
    private bool keepsComment(hash<CommentInfo> c, hash<auto> loc, string text, bool exact) {
        string key = normalizeCommentText(c.text);
        # the comments of the range with the same text, each of which must be emitted
        int comments = 0;
        for (int i = firstCommentAt(loc.start_line, loc.start_column); i < allComments.size(); ++i) {
            hash<CommentInfo> other = allComments[i];
            int line = other.loc.firstLine - 1;
            if (line > loc.end_line || (line == loc.end_line && other.loc.firstCol - 1 >= loc.end_column)) {
                break;
            }
            if (normalizeCommentText(other.text) == key) {
                ++comments;
            }
        }
        int emitted = getEmittedComments(text){key} ?? 0;
        return exact ? emitted == comments : emitted >= comments;
    }

    #! Returns the comments of an emitted text: the number of each, by normalized text
    /** The text is parsed only for this; the comments of the last text are kept, as the comments of one range are
        checked one after the other
    */
    private hash<string, int> getEmittedComments(string text) {
        if (text !== emittedCommentsText) {
            hash<string, int> counts = {};
            if (text =~ /#|\/\*/) {
                AstParser parser();
                parser.setConditionalParsing(False);
                *AstTree tree = parser.parseString(text);
                if (tree) {
                    foreach hash<auto> comment in (tree.getComments()) {
                        string key = normalizeCommentText(comment.text);
                        counts{key} = (counts{key} ?? 0) + 1;
                    }
                }
            }
            emittedCommentsText = text;
            emittedComments = counts;
        }
        return emittedComments;
    }

    #! Returns True if a parse directive is in a range of the source
    private bool hasDirectiveInRange(hash<auto> loc) {
        for (int i = firstCommentAt(loc.start_line, loc.start_column); i < allComments.size(); ++i) {
            hash<CommentInfo> c = allComments[i];
            if (c.loc.firstLine - 1 > loc.end_line) {
                break;
            }
            if (c.kind == ACK_Directive) {
                return True;
            }
        }
        return False;
    }

    #! Returns a key for a source location
    private static string locKey(hash<auto> loc) {
        return sprintf("%d:%d:%d:%d", loc.start_line, loc.start_column, loc.end_line, loc.end_column);
    }

    #! Returns the source text of a range with the lines after the first indented relative to the line it starts on
    private string extractRelativeSourceText(hash<auto> loc) {
        string text = stripTrailingSemicolon(extractSourceText(loc));
        list<string> lines = text.split("\n");
        if (lines.size() <= 1) {
            return text;
        }
        # the indentation of the line that the range starts on
        int base = (sourceLines[loc.start_line] =~ x/^([ \t]*)/)[0].size();
        string rv = lines[0];
        for (int i = 1; i < lines.size(); ++i) {
            string line = lines[i];
            int strip = 0;
            while (strip < base && strip < line.size() && (line[strip] == " " || line[strip] == "\t")) {
                ++strip;
            }
            rv += "\n" + line.substr(strip);
        }
        return rv;
    }

    #! Returns the key of a comment in @ref exprComments
    private static string commentKey(hash<CommentInfo> c) {
        return sprintf("%d:%d", c.loc.firstLine, c.loc.firstCol);
    }

    #! Returns the lines of a comment in a literal laid out with one element per line, indented once
    private static string indentLiteralComment(string text) {
        list<string> lines = text.split("\n");
        string rv = SourceEmitter::INDENT_STR + lines[0];
        for (int i = 1; i < lines.size(); ++i) {
            rv += "\n" + SourceEmitter::INDENT_STR + " " + trim(lines[i]);
        }
        return rv;
    }

    #! Emits a hash or list literal with its elements
    /** The literal is laid out with one element per line, with its opening delimiter at the end of the line that it
        starts on, a comma after every element and its closing delimiter on a line of its own, when:
        - it does not fit on a line,
        - it has more than one element and one of them is a non-empty hash or list literal, or
        - there are comments between its elements; they are kept on lines of their own before the element that
          follows them, or after the element that ends on their line

        Otherwise it is emitted on one line.

        @param node the literal, with at least one element
        @param open the opening delimiter
        @param close the closing delimiter
        @param trailingComma True if a literal on one line ends with a comma
    */
    private string emitLiteralElements(hash<auto> node, string open, string close, bool trailingComma) {
        list<string> items = map emitExpressionStr($1), node.elements;
        *hash<auto> comments = getLiteralComments(node);
        bool nested;
        if (items.size() > 1) {
            foreach hash<auto> e in (node.elements) {
                if (isNonEmptyLiteral(e)) {
                    nested = True;
                    break;
                }
            }
        }
        string result = items.join(", ") + (trailingComma ? "," : "");
        if (!comments && !nested && result.size() < 80 && result !~ /\n/) {
            return open + result + close;
        }

        # one element per line; all lines of each element are indented, which keeps nested structure
        if (comments) {
            # they are emitted here, and not again before the statement that follows
            map exprComments{$1} = True, comments.keys;
        }
        string rv = open + "\n";
        foreach string item in (items) {
            if (comments) {
                foreach string text in (comments.leading[$#]) {
                    rv += indentLiteralComment(text) + "\n";
                }
            }
            list<string> lines = item.split("\n");
            rv += SourceEmitter::INDENT_STR + lines[0];
            for (int j = 1; j < lines.size(); ++j) {
                rv += "\n" + SourceEmitter::INDENT_STR + lines[j];
            }
            rv += ",";
            if (comments && exists comments.trailing[$#]) {
                rv += " " + comments.trailing[$#];
            }
            rv += "\n";
        }
        if (comments) {
            foreach string text in (comments.tail) {
                rv += indentLiteralComment(text) + "\n";
            }
        }
        return rv + close;
    }

    #! Emit hash expression
    private string emitHashExpr(hash<auto> node) {
        # hashKind: 0 = curly braces (default), 1 = parentheses
        bool useParens = (node.hashKind == 1);
        string open = useParens ? "(" : "{";
        string close = useParens ? ")" : "}";

        if (!exists node.elements || node.elements.size() == 0) {
            return open + close;
        }

        return emitLiteralElements(node, open, close, False);
    }

    #! Emit hash element expression
    private string emitHashElementExpr(hash<auto> node) {
        string key = emitExpressionStr(node.key);
        string val = emitExpressionStr(node.value);
        return key + ": " + val;
    }

    #! Emit named argument expression
    private string emitNamedArgumentExpr(hash<auto> node) {
        string name = node.name.name ?? stripTrailingSemicolon(extractSourceText(node.loc));
        string val = emitExpressionStr(node.value);
        return name + ": " + val;
    }

    #! Emit hashdecl hash expression
    private string emitHashdeclHashExpr(hash<auto> node) {
        string type = node{"hashdecl"}.name ?? "";
        string hash_val = emitExpressionStr(node{"hash"});
        # hash<Type>{...} keeps its form: no whitespace before the '{', as Qore reads hash<Type>{ as one token
        return (node.hashPrefix ? "hash<" : "<") + type + ">" + hash_val;
    }

    #! Emit closure expression
    private string emitClosureExpr(hash<auto> node) {
        if (exists node.closure) {
            return emitClosureDeclStr(node.closure);
        }
        return extractSourceText(node.loc);
    }

    #! Emit closure declaration as inline string
    private string emitClosureDeclStr(hash<auto> node) {
        string mods = getModifierStr(node.modifiers);
        string header = "";
        if (mods != "") {
            header += mods + " ";
        }
        if (exists node.returnType) {
            header += emitExpressionStr(node.returnType) + " ";
        }
        header += "sub(";
        if (exists node.params) {
            header += emitExpressionStrInner(node.params);
        }
        header += ")";

        if (!exists node.body) {
            return header;
        }

        # Body is an ASK_Block whose loc already includes { and }
        return header + " " + extractNormalizedSourceText(node.body.loc);
    }

    #! Emit decl expression (variable declaration in expression context)
    private string emitDeclExpr(hash<auto> node) {
        # a declaration on several lines keeps the indent of its lines relative to the first
        string decl = extractRelativeSourceText(node.loc);
        if (decl =~ /\n/) {
            asWritten{locKey(node.loc)} = True;
        }
        return exists node.scope ? node.scope + " " + decl : decl;
    }

    #! Emit range expression
    private string emitRangeExpr(hash<auto> node) {
        string left = exists node.left ? emitExpressionStr(node.left) : "";
        string right = exists node.right ? emitExpressionStr(node.right) : "";
        return left + ".." + right;
    }

    #! Emit returns expression
    private string emitReturnsExpr(hash<auto> node) {
        return "returns " + emitExpressionStr(node.typeName);
    }

    #! Emit find expression
    private string emitFindExpr(hash<auto> node) {
        return stripTrailingSemicolon(extractSourceText(node.loc));
    }

    #! Escape forward slashes in regex patterns for use with / delimiters
    private string escapeRegexSlashes(string pattern) {
        return regex_subst(pattern, "/", "\\/", RE_Global);
    }

    #! Build regex flags string from AST fields
    private string buildRegexFlags(hash<auto> node) {
        string flags = "";
        if (!node.caseSensitive) { flags += "i"; }
        if (node.extended) { flags += "x"; }
        if (node.dotAll) { flags += "s"; }
        if (node.multiline) { flags += "m"; }
        if (node.global) { flags += "g"; }
        if (node.unicode) { flags += "u"; }
        if (node.ungreedy) { flags += "U"; }
        return flags;
    }

    #! Emit regex match expression, reconstructing from AST fields
    private string emitRegexExpr(hash<auto> node) {
        # a regex in a brace form is emitted as written
        if (node.verbatim) {
            return extractSourceText(node.loc);
        }
        # Always reconstruct from AST fields since source extraction may not
        # include trailing flags (loc end_column may exclude them)
        string prefix = node.extractRegex ? "x/" : "/";
        string pattern = escapeRegexSlashes(node.str ?? "");
        return prefix + pattern + "/" + buildRegexFlags(node);
    }

    #! Emit regex substitution expression, reconstructing from AST fields
    private string emitRegexSubstExpr(hash<auto> node) {
        if (node.verbatim) {
            return extractSourceText(node.loc);
        }
        # Escape / in source and target since AST stores unescaped patterns
        string source = escapeRegexSlashes(node.source ?? "");
        string target = escapeRegexSlashes(node.target ?? "");
        return "s/" + source + "/" + target + "/" + buildRegexFlags(node);
    }

    #! Emit regex transliteration expression, reconstructing from AST fields
    private string emitRegexTransExpr(hash<auto> node) {
        if (node.verbatim) {
            return extractSourceText(node.loc);
        }
        string source = escapeRegexSlashes(node.source ?? "");
        string target = escapeRegexSlashes(node.target ?? "");
        return "tr/" + source + "/" + target + "/";
    }

    #! Emit switch body expression
    private string emitSwitchBodyExpr(hash<auto> node) {
        if (!exists node.cases || node.cases.size() == 0) {
            return "";
        }

        string result = "";
        for (int i = 0; i < node.cases.size(); ++i) {
            result += emitCaseExpr(node.cases[i]);
        }
        return result;
    }

    #! Emit case expression
    private string emitCaseExpr(hash<auto> node) {
        if (node.defaultCase) {
            emitter.emitLine("default:");
        } else {
            string caseExpr = emitExpressionStr(node.caseExpr);
            emitter.emitLine("case " + (node.regexOp ? node.regexOp + " " : "") + caseExpr + ":");
        }
        emitter.indent();
        if (exists node.statements) {
            emitStatementBody(node.statements);
        }
        emitter.dedent();
        return "";
    }

    #! Emit constructor initializer expression
    private string emitConstrInitExpr(hash<auto> node) {
        if (!exists node.inits || node.inits.size() == 0) {
            return "";
        }

        list<string> items = ();
        for (int i = 0; i < node.inits.size(); ++i) {
            items += emitExpressionStr(node.inits[i]);
        }
        return items.join(", ");
    }

    #! Emit string concatenation expression (implicit adjacent strings)
    private string emitStringConcatExpr(hash<auto> node) {
        if (!exists node.parts || node.parts.size() == 0) {
            return "";
        }
        list<string> items = ();
        for (int i = 0; i < node.parts.size(); ++i) {
            items += emitExpressionStr(node.parts[i]);
        }
        return items.join(" ");
    }

    #! Extract source text from original source using location coordinates
    /** Location coordinates from getNodesInfo() are 0-indexed (start_line, start_column, end_line, end_column).
    */
    private string extractSourceText(hash<auto> loc) {
        if (!exists loc) {
            return "";
        }

        # Support both location formats
        int fl;
        int fc;
        int ll;
        int lc;
        if (exists loc.start_line) {
            # 0-indexed format from getNodesInfo()
            fl = loc.start_line;
            fc = loc.start_column;
            ll = loc.end_line;
            lc = loc.end_column;
        } else if (exists loc.firstLine) {
            # 1-indexed format from getComments()
            fl = loc.firstLine - 1;
            fc = loc.firstCol - 1;
            ll = loc.lastLine - 1;
            lc = loc.lastCol - 1;
        } else {
            return "";
        }

        if (fl < 0 || fl >= sourceLines.size()) {
            return "";
        }
        if (ll >= sourceLines.size()) {
            ll = sourceLines.size() - 1;
        }

        if (fl == ll) {
            # Single line extraction
            string line = sourceLines[fl];
            if (fc < 0) {
                fc = 0;
            }
            if (lc > line.size()) {
                lc = line.size();
            }
            if (fc >= line.size()) {
                return "";
            }
            return source_substr(line, fc, lc);
        }

        # Multi-line extraction
        string result = "";
        for (int i = fl; i <= ll; ++i) {
            if (i >= sourceLines.size()) {
                break;
            }
            string line = sourceLines[i];
            if (i == fl) {
                if (fc < 0) {
                    fc = 0;
                }
                if (fc < line.size()) {
                    result += source_substr(line, fc);
                }
            } else if (i == ll) {
                if (lc > line.size()) {
                    lc = line.size();
                }
                result += "\n" + source_substr(line, 0, lc);
            } else {
                result += "\n" + line;
            }
        }

        return result;
    }

    #! Extract source text with normalized indentation for expression embedding
    /** For multi-line text, strips common base indentation from lines 2+ so
        subsequent lines have only relative indentation. This prevents double-indentation
        when the text is embedded in expression strings and later re-indented.
    */
    private string extractNormalizedSourceText(hash<auto> loc) {
        string text = extractSourceText(loc);
        if (text !~ /\n/) {
            return text;
        }
        list<string> lines = text.split("\n");
        if (lines.size() <= 1) {
            return text;
        }

        # Find minimum indentation of non-empty subsequent lines
        int minIndent = 999;
        for (int i = 1; i < lines.size(); ++i) {
            string line = lines[i];
            if (regex_subst(line, "^\\s+$", "").empty()) {
                continue;
            }
            int indent = 0;
            while (indent < line.size() && (line[indent] == " " || line[indent] == "\t")) {
                ++indent;
            }
            if (indent < minIndent) {
                minIndent = indent;
            }
        }
        if (minIndent == 999 || minIndent == 0) {
            return text;
        }

        # Strip minIndent from subsequent lines
        string result = lines[0];
        for (int i = 1; i < lines.size(); ++i) {
            string line = lines[i];
            int stripped = 0;
            while (stripped < minIndent && stripped < line.length()
                    && (line[stripped] == " " || line[stripped] == "\t")) {
                ++stripped;
            }
            result += "\n" + (stripped > 0 ? line.substr(stripped) : line);
        }
        return result;
    }

    #! Node types that create an indent level when unclosed
    /** These are block-level constructs whose body is indented by one level.
        \c namespace_declaration is intentionally excluded because Qore convention
        is to keep namespace contents at the top level (left-justified).
    */
    public const IndentNodeTypes = {
        "block": True,
        "class_declaration": True,
        "enum_declaration": True,
        "switch_statement": True,
        "hash_literal": True,
    };

    #! Node types that create an extra indent level inside switch blocks
    public const SwitchCaseNodeTypes = {
        "switch_case": True,
        "default_case": True,
    };

    #! Calculates the indent level for the next line of input
    /** Uses namespace-aware brace counting (string/comment aware) as the primary method,
        enhanced with tree-sitter CST analysis to detect switch case/default statements
        (which get an extra indent level).

        @param code The accumulated code so far (incomplete)
        @return The indent level (number of indent steps) for the next line

        @par Example
        @code{.py}
int level = CodeFormatter::calculateIndentLevel("if (True) {");
# level == 1
string indent = strmul(SourceEmitter::INDENT_STR, level);
# indent == "    "
        @endcode
    */
    public static int calculateIndentLevel(string code) {
        # Use namespace-aware brace counting (handles nested/incomplete code reliably)
        int depth = calculateIndentLevelNsAware(code);

        # Use CST to detect switch cases for refinement
        try {
            AstParser parser();
            *AstTree tree = parser.parseString(code);
            if (exists tree) {
                *list<hash<auto>> nodes = tree.getNodesInfo();
                if (nodes) {
                    int lastLine = code.split("\n").size() - 1;
                    int case_depth = 0;
                    foreach hash<auto> node in (nodes) {
                        walkForCaseDepth(node, lastLine, \case_depth);
                    }
                    depth += case_depth;
                }
            }
        } catch () {
            # CST unavailable; brace counting result stands
        }

        return depth > 0 ? depth : 0;
    }

    #! Walks a CST node tree to detect switch case/default nodes
    /** @param node The CST node to examine
        @param lastLine The 0-based line number of the last line of input
        @param case_depth Reference to switch case depth counter
    */
    public static walkForCaseDepth(hash<auto> node, int lastLine, reference<int> case_depth) {
        string type = node.type ?? "";

        # Get end_line from the loc hash
        int end_line = -1;
        if (node.loc) {
            end_line = node.loc.end_line ?? -1;
        }

        # Detect switch case/default extending to end — adds extra indent
        if (SwitchCaseNodeTypes{type} && end_line >= lastLine) {
            case_depth += 1;
        }

        # Recurse into children
        if (node.children) {
            foreach hash<auto> child in (node.children) {
                walkForCaseDepth(child, lastLine, \case_depth);
            }
        }
    }

    #! Namespace-aware indent level calculation using brace counting
    /** Counts <tt>{</tt>/<tt>}</tt> while skipping strings and comments, and excludes braces
        that belong to namespace declarations (Qore convention: namespace contents
        are left-justified).

        @param code The accumulated code
        @return The indent level based on net open braces (excluding namespace braces)
    */
    public static int calculateIndentLevelNsAware(string code) {
        return countBraceDepth(code, True);
    }

    #! Fallback indent level calculation using simple brace counting
    /** Used when tree-sitter parsing fails. Counts <tt>{</tt>/<tt>}</tt> while skipping
        strings and comments.

        @param code The accumulated code
        @return The indent level based on net open braces
    */
    public static int calculateIndentLevelFallback(string code) {
        return countBraceDepth(code, False);
    }

    #! Core brace-counting implementation shared by namespace-aware and fallback modes
    /** Counts <tt>{</tt>/<tt>}</tt> while skipping strings and comments.  When @a ns_aware
        is True, braces belonging to namespace declarations are excluded from
        the depth count (Qore convention: namespace contents are left-justified).

        @param code The accumulated code
        @param ns_aware When True, exclude namespace braces from the count
        @return The indent level based on net open braces (clamped to >= 0)
    */
    private static int countBraceDepth(string code, bool ns_aware) {
        int depth = 0;
        bool in_string = False;
        string string_char;
        bool escape_next = False;
        bool in_block_comment = False;

        # Namespace tracking (only used when ns_aware is True)
        list<bool> ns_brace_stack = ();
        bool namespace_pending = False;

        for (int i = 0; i < code.length(); i++) {
            string c = code[i];

            # Block comment handling
            if (in_block_comment) {
                if (c == "*" && i + 1 < code.length() && code[i + 1] == "/") {
                    in_block_comment = False;
                    i++;
                }
                continue;
            }

            if (in_string) {
                if (escape_next) {
                    escape_next = False;
                    continue;
                }
                if (c == "\\") {
                    escape_next = True;
                    continue;
                }
                if (c == string_char) {
                    in_string = False;
                }
                continue;
            }

            # Check for block comment start
            if (c == "/" && i + 1 < code.length() && code[i + 1] == "*") {
                in_block_comment = True;
                i++;
                continue;
            }

            # Line comment - skip to end of line
            if (c == "#") {
                int eol = code.find("\n", i);
                if (eol < 0) {
                    break;
                }
                i = eol;
                continue;
            }

            # String start
            if (c == "\"" || c == "'") {
                in_string = True;
                string_char = c;
                continue;
            }

            # Check for "namespace" keyword at word boundary
            if (ns_aware && c == "n" && !namespace_pending) {
                string remainder = code.substr(i);
                if (remainder =~ /^namespace\b/) {
                    namespace_pending = True;
                    i += 8;  # skip "namespace" (9 chars - 1 since loop increments)
                    continue;
                }
            }

            # Reset namespace_pending on semicolon (forward declaration: "namespace Foo;")
            if (c == ";" && namespace_pending) {
                namespace_pending = False;
            }

            if (c == "{") {
                if (ns_aware && namespace_pending) {
                    # This brace belongs to a namespace — don't count it
                    ns_brace_stack += True;
                    namespace_pending = False;
                } else {
                    if (ns_aware) {
                        ns_brace_stack += False;
                    }
                    depth++;
                }
            } else if (c == "}") {
                if (ns_aware && ns_brace_stack.size() > 0) {
                    bool was_ns = ns_brace_stack.last();
                    splice ns_brace_stack, ns_brace_stack.size() - 1, 1;
                    if (!was_ns) {
                        depth--;
                    }
                } else {
                    depth--;
                }
            }
        }

        return depth > 0 ? depth : 0;
    }
}

} # namespace QoreCodeFormat
