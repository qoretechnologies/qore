/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  ParserSupport.h

  parsing support functions and objects

  Qore Programming language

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

#ifndef _QORE_PARSER_SUPPORT_H

#define _QORE_PARSER_SUPPORT_H

#define HE_TAG_CONST        1
#define HE_TAG_SCOPED_CONST 2

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <qore/Qore.h>
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreNativeParseInfo.h"
#include "qore/intern/LexicalSemanticPolicy.h"

//! a method qualifier and the functional domains declared in a callable's attribute list (\c [dom=...])
struct CallableQualifier {
    //! the method modifier bits from the qualifier (OFM_CONST)
    int mod;
    //! the declared functional domain bits (QDOM_*), or keys seen while parsing an attribute list
    int64 dom;
};

class QoreStringNode;

//! the modifiers of a declaration and the message of its \c deprecated("...") modifier (qore#96)
/** a parser value: bison's %destructor releases the message of a value discarded in error recovery, and each rule
    that takes the value takes ownership of the message
*/
struct ParseDeclModifiers {
    //! the modifier bits (OFM_*)
    int mod;
    //! the message of the \c deprecated("...") modifier, or nullptr if none was given
    QoreStringNode* deprecation_message;
};

class QoreParserLocation {
public:
   int first_line = 1;
   int last_line = 1;
   int first_col = 0;
   int last_col = 0;

   int saved_first_line = 0;
   int saved_first_col = 0;

   //! the nesting depth of the rule in the parse tree; 0 for a token
   unsigned depth = 0;

   QoreNativeParseInfo native_parse_info;
   LexicalSemanticPolicy semantic_policy;
   bool has_semantic_policy = false;
   //! true if the symbol declares a local variable in the scope that it is in (not in a closure in it), which the
   //! expression of @debug(...) and @assert(...) cannot (qore#9184)
   /** It is set by the rules that declare a local variable, passed on to the rules that contain them, and cleared by
       the rules of closures, whose declarations are in scopes of their own, and of global variable declarations
   */
   bool local_decl = false;
   //! true if the symbol contains a global, thread_local or implicit global variable declaration in a @debug or
   //! @assert statement, which is an error (qore#9359)
   /** It is set by the rules that raise the error, and passed on to the rules that contain them, also through
       closures, as a global variable is a variable of the Program wherever it is declared; an enabled statement with
       the error is not made, as a disabled one, so that both modes report the same errors
   */
   bool global_decl = false;
   //! the half-open range of the indices of the implicit global variable declarations in a @debug or @assert
   //! statement that were reduced in the symbol (QoreParseState::debug_implicit_globals), or -1 if none (qore#9359)
   /** A declaration with a type and without "my" is an implicit global variable declaration without %assume-local
       only if no enclosing rule makes it a local variable (a "my (...)" list, the parameters of a closure, the
       parameter of a catch block) or a global variable of a list ("our (...)"), so the error is raised by the
       statement for the declarations of its range that are still pending; the declarations are made in the order of
       the input, so the declarations of a symbol have consecutive indices
   */
   int implicit_lo = -1;
   int implicit_hi = -1;

   DLLLOCAL void saveFirst() {
      //printd(0, "QoreParserLocation::setFirst: current: %d:%d - %d:%d\n", first_line, first_col, last_line, last_col);
      saved_first_line = first_line;
      saved_first_col = first_col;
   }

   DLLLOCAL void restoreFirst() {
      first_line = saved_first_line;
      first_col = saved_first_col;
   }

   DLLLOCAL void update(int lineno, int leng, const char* text) {
      assert(leng >= 0);
      first_line = last_line;
      first_col = last_col;
      if (first_line == lineno)
         last_col += leng;
      else {
         // columns are 0-based: the column after the token is the number of characters after its last newline
         unsigned int col = 1;
         for (; ((int)col <= leng) && (text[leng - col] != '\n'); ++col) {}
         last_col = col - 1;
         last_line = lineno;
      }
   }

   //! Reverts the last update(), for a token that the scanner gives back with yyless(0) to scan it again
   /** update() made the end of the last token the start of the given-back one, so its end is restored from there
   */
   DLLLOCAL void revertUpdate() {
      last_line = first_line;
      last_col = first_col;
   }
};

struct TryModuleError {
   char* var;
   QoreException* ex;

   DLLLOCAL TryModuleError(char* v, QoreException* e) : var(v), ex(e) {
   }

   //! releases the exception, if it was not taken; the parse is held meanwhile
   DLLLOCAL ~TryModuleError();

   // move down string to remove '$' sign from beginning
   DLLLOCAL void fixName() {
      size_t len = strlen(var);
      assert(len);
      // move string + trailing null
      memmove(var, var + 1, len);
   }

   DLLLOCAL QoreHashNode* takeExceptionHash() {
      assert(ex);
      QoreHashNode* h = ex->makeExceptionObjectAndDelete(0);
      ex = 0;
      return h;
   }

   DLLLOCAL char* takeName() {
      char* str = var;
      var = 0;
      return str;
   }
};

#define YYLTYPE class QoreParserLocation

class ExceptionSink;

//! The state of a parse that the parser shares with its scanner
struct QoreParseState {
   explicit QoreParseState(ExceptionSink& xsink) : xsink(xsink) {}
   ExceptionSink& xsink;

   //! The token or grammar rule currently constructing executable source nodes.
   LexicalSemanticPolicy semantic_policy;
   //! true if the parse stops at an error, and the scanner ends the input
   bool stop = false;
   //! true if the scanner has ended the input
   bool ended = false;
   //! the name after the % of the last line that started with % and a name that no parse directive's rule matched,
   //! which the scanner gives as a context reference: a syntax error in the statement that it begins (up to the next
   //! ;, { or } in the code) reports it as an unknown or invalid parse directive (issue #56)
   std::string line_start_directive;
   //! the location of line_start_directive (its line and source), or nullptr if there is none
   const QoreProgramLocation* line_start_directive_loc = nullptr;
   //! true from line_start_directive until the scanner matches the end of a statement or block (;, { or }): a
   //! syntax error before it is that of the directive, whose name the scanner gave as a context reference (issue #56)
   bool line_start_directive_active = false;
   //! the location of the last deprecated modifier with a message (TOK_DEPRECATED_MSG), or nullptr if there is none
   const QoreProgramLocation* deprecated_message_loc = nullptr;
   //! 0 after deprecated_message_loc, 1 when the last match of the scanner is the first end of a statement or block
   //! (;, { or }) after it, and -1 from the match after that one: a syntax error up to and including that end, which
   //! can be the token of the error, explains that "deprecated" with a message there is a modifier and not a call, and
   //! an error in the body of the declaration does not (qore#96)
   /** a '{' or '}' before the body, as in a default argument (<tt>sub f(hash h = {})</tt>), ends the window early,
       which can only leave the explanation out
   */
   int deprecated_message_ends = -1;
   //! true if the scanner can see that an expression must follow (after \c return, \c = or an assignment operator),
   //! where \c any is the streaming operator and not the type
   /** Each parse has its own: a source that ends there does not change the next source of the thread, nor does a module
       that a directive loads there change the source that loads it
   */
   bool streaming_any_expression_context = false;
   //! the count of the angle brackets that are open in the type that the scanner reads (angle_state)
   int open_angles = 0;
   //! A failed multiline type probe has already ruled out a closing angle before this line.
   int no_type_close_before = 0;
   //! Provenance of the current legacy options; tokens copy it before later directives can restore %modern.
   QoreNativeParseInfo native_parse_info;
   //! the line of the last text that no scanner rule matched, which is reported once per line (issue #6512)
   int unexpected_text_line = 0;
   //! the extent of the last expression in parentheses that the parser reduced ('(' exp ')'): an operand of the
   //! chomp, trim or splice operator with this extent is in parentheses of its own (issue #1867)
   int paren_first_line = 0, paren_first_col = 0, paren_last_line = 0, paren_last_col = 0;
   //! true if the parentheses of the last expression in parentheses are those of a list: (a, b), not ((a, b)), so
   //! that its elements are the arguments of a call (issue #1867)
   bool paren_list = false;
   //! the count of the disabled @debug/@assert statements in parsing, which are parsed and discarded (qore#9184)
   /** Counted from the token, which the scanner returns, until the parser reduces the statement or error recovery
       discards the token
   */
   int debug_discard_depth = 0;
   //! the count of the @debug/@assert statements in parsing, enabled or disabled (qore#9359)
   /** Counted from the token, which the scanner returns, until the parser reduces the statement or error recovery
       discards the token, as \c debug_discard_depth; a global, thread_local or implicit global variable declaration
       while it is not zero is an error in both modes
   */
   int debug_depth = 0;
   //! a declaration with a type and without "my" in a @debug or @assert statement without %assume-local (qore#9359)
   struct DebugImplicitGlobal {
      //! the location of the declaration
      const QoreProgramLocation* loc;
      //! the name of the variable
      std::string name;
      //! true if the name is given with the '$' sign
      bool dollar;
      //! true while no enclosing rule has made it a local variable or an element of a global variable list
      bool pending;
   };
   //! the declarations with a type and without "my" in the @debug and @assert statements of the parse (qore#9359)
   /** Indexed by QoreParserLocation::implicit_lo and implicit_hi
   */
   std::vector<DebugImplicitGlobal> debug_implicit_globals;
   struct FileInput {
      int line = 1;
      int line_first = -1;   //!< first byte on the current line, for a directive at EOF
      char partial[4];       //!< prefix of a UTF-8 character split across scanner reads
      unsigned partial_size = 0;
   };
   std::map<FILE*, FileInput> files;
   //! for each file included with %include whose scan has not ended, the end of the last token of the including file
   //! (its last line and column), where the scan of the including file resumes: the location of a token starts at the
   //! end of the last one, so the scan of an included file starts at its first line and column (issue #6561)
   struct IncludeResume {
       int line;
       int column;
       int no_type_close_before;
   };
   std::vector<IncludeResume> include_resume_loc;
};

//! Returns zero for valid source, the first malformed line, or -1 if cancellation raised an exception.
DLLLOCAL int qore_invalid_source_utf8_line(const char* text, size_t size, ExceptionSink& xsink,
        bool* final_directive = nullptr);

//! returns the description of a syntax error on a line that starts with % and \a name, which no parse directive's
//! rule matched: an unknown parse directive, with the closest one, or one with invalid syntax (issue #56)
DLLLOCAL std::string qore_parse_directive_error(const std::string& name);

//! returns true if \a name is the name of a parse directive (issue #56)
DLLLOCAL bool qore_parse_directive_known(const std::string& name);

// private interface to bison/flex parser/scanner
typedef void* yyscan_t;
DLLLOCAL extern int yylex_init_extra(QoreParseState* state, yyscan_t* scanner);
DLLLOCAL extern QoreParseState* yyget_extra(yyscan_t scanner);
//! Ends the input of a parse that has not reached the end of its input, as when the parser's stack is exhausted
DLLLOCAL void qore_scanner_end_input(yyscan_t scanner);
DLLLOCAL extern int yyparse(yyscan_t yyscanner);
//! Makes the given bytes the input of the scanner; the scanner's own buffer is the current one afterwards (qore#7774)
/** The parser does not name flex's buffer type or declare flex's yy_scan_bytes() itself: its return type is not the
    same in every release of flex (flex 2.7.8 declares it as \c yybuffer, a different type than the \c
    yy_buffer_state* of the releases before it), and two declarations of one function with different return types
    do not compile
*/
DLLLOCAL void qore_scanner_scan_bytes(const char* bytes, int len, yyscan_t scanner);
DLLLOCAL void yyset_in(FILE* in_str, yyscan_t yyscanner);
DLLLOCAL int yylex_destroy(yyscan_t yyscanner);
DLLLOCAL void yyset_lineno(int line_number, yyscan_t yyscanner);

//! Owns the scanner of a parse and the parse location of its source (qore#9202)
/** The scanner ends the parse location at the end of its input.  If a C++ exception (std::bad_alloc) leaves the parser
    before, the input is ended here, with that of the files included, before the scanner is deleted.
*/
class QoreScannerScope {
public:
    //! Creates the scanner; throws std::bad_alloc if it cannot be allocated
    /** @param state the state of the parse, which must outlive this object
    */
    DLLLOCAL explicit QoreScannerScope(QoreParseState& state);
    //! Ends the input if the parse did not, and deletes the scanner
    DLLLOCAL ~QoreScannerScope();

    //! Sets the location of the source, which the scanner ends (see beginParsing())
    DLLLOCAL void begin(const char* file, const char* src = nullptr, int offset = 0);

    //! Returns the scanner
    DLLLOCAL yyscan_t get() const {
        return scanner;
    }

    QoreScannerScope(const QoreScannerScope&) = delete;
    QoreScannerScope& operator=(const QoreScannerScope&) = delete;

private:
    yyscan_t scanner = nullptr;
    //! true once the location has been set, which has to be ended then
    bool begun = false;
};

#endif // _QORE_PARSER_SUPPORT_H
