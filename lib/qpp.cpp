/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qpp.cpp

    Qore Pre-Processor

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

// cannot include Qore.h with the Oracle Sun Studio compiler
// when not linking with libqore as link errors result
//#include <qore/intern/config.h>
#include "../include/qore/common.h"
#include "../include/qore/intern/config.h"

#include <algorithm>
#include <cassert>
#include <cctype>

// Safe ctype wrappers taking unsigned char (qore#8767; qpp is a standalone build tool)
static inline bool qore_isalnum(unsigned char c) { return std::isalnum(c) != 0; }
static inline bool qore_isalpha(unsigned char c) { return std::isalpha(c) != 0; }
static inline bool qore_iscntrl(unsigned char c) { return std::iscntrl(c) != 0; }
static inline bool qore_isdigit(unsigned char c) { return std::isdigit(c) != 0; }
static inline bool qore_isgraph(unsigned char c) { return std::isgraph(c) != 0; }
static inline bool qore_islower(unsigned char c) { return std::islower(c) != 0; }
static inline bool qore_isprint(unsigned char c) { return std::isprint(c) != 0; }
static inline bool qore_ispunct(unsigned char c) { return std::ispunct(c) != 0; }
static inline bool qore_isspace(unsigned char c) { return std::isspace(c) != 0; }
static inline bool qore_isupper(unsigned char c) { return std::isupper(c) != 0; }
static inline bool qore_isxdigit(unsigned char c) { return std::isxdigit(c) != 0; }
static inline char qore_tolower(unsigned char c) { return static_cast<char>(std::tolower(c)); }
static inline char qore_toupper(unsigned char c) { return static_cast<char>(std::toupper(c)); }
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <libgen.h>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <utility>
#include <vector>
#include <unistd.h>

#ifdef HAVE_GETOPT_H
#include <getopt.h>
#else
#include "qore/intern/getopt_long.h"
#endif

const char usage_str[] = "usage: %s [options] <input file(s)...>\n"
    " -d, --dox-output=arg   doxygen output file name\n"
    " -D, --define=arg       define a preprocessor macro (can be used multiple times)\n"
    " -h, --help             this help text\n"
    " -j, --javadoc=arg      javadoc output directory name\n"
    " -m, --metadata=arg     JSON metadata output file name\n"
    "     --api-metadata=arg JSON metadata output file name without documentation and source path: the\n"
    "                        builtin API metadata hashed into the builtin API identity (qore#7183)\n"
    "     --file-prefix-map=OLD=NEW  remap emitted source paths (repeatable)\n"
    " -o, --output=arg       cpp output file name\n"
    " -s, --stub-output=arg  Qore-syntax compile-time stub (.stub.qc) output file name\n"
    " -t, --table=arg        process the given file for doxygen tables (|!...)\n"
    " -u, --unit=arg         qtest (QUnit) output file name\n"
    " -v, --verbose[=arg]    increases the verbosity level (repeatable: -vv), or sets it to\n"
    "                        arg, from 0 to 4 (-v3, --verbose=3); the default is 2\n"
    " -T, --table-strict     treat documentation table issues as errors\n";

static const option pgm_opts[] = {
    {"define", required_argument, nullptr, 'D'},
    {"dox-output", required_argument, nullptr, 'd'},
    {"help", no_argument, nullptr, 'h'},
    {"javadoc", required_argument, nullptr, 'j'},
    {"metadata", required_argument, nullptr, 'm'},
    {"file-prefix-map", required_argument, nullptr, 256},
    {"api-metadata", required_argument, nullptr, 257},
    {"output", required_argument, nullptr, 'o'},
    {"stub-output", required_argument, nullptr, 's'},
    {"table", required_argument, nullptr, 't'},
    {"table-strict", no_argument, nullptr, 'T'},
    {"unit", required_argument, nullptr, 'u'},
    {"verbose", optional_argument, nullptr, 'v'},
    {nullptr, 0, nullptr, 0}
};

enum LogLevel {
    LL_CRITICAL = 0,
    LL_IMPORTANT = 1,
    LL_INFO = 2,
    LL_DETAIL = 3,
    LL_DEBUG = 4
};

static struct qpp_opts {
    std::string output_fn;
    std::string dox_fn;
    std::string javadoc_fn;
    std::string metadata_fn;
    std::string api_metadata_fn;
    std::string unit_test_fn;
    std::string stub_fn;
    std::string table_fn;
    std::vector<std::pair<std::string, std::string>> file_prefix_maps;
    int verbose;
    // treat documentation table issues as errors
    bool table_strict = false;

    qpp_opts() : verbose(LL_INFO) {
    }
} opts;

//! Map persisted source labels like the compiler's -ffile-prefix-map; the last matching map wins.
/** Input filenames and C++ line directives retain their original paths so diagnostics, file reads,
    and the C++ compiler's separate -fdebug-prefix-map handling still use the real source file.
*/
static std::string mapped_source_path(const std::string& path) {
    for (auto i = opts.file_prefix_maps.rbegin(); i != opts.file_prefix_maps.rend(); ++i) {
        if (!path.compare(0, i->first.size(), i->first)) {
            return i->second + path.substr(i->first.size());
        }
    }
    return path;
}

// program name
std::string pn;

// extra c++ initialization string
std::string initcode;

// code attribute type
typedef unsigned int attr_t;

typedef std::vector<std::string> strlist_t;
typedef std::map<std::string, std::string> strmap_t;
typedef std::map<std::string, attr_t> amap_t;
typedef std::set<std::string> strset_t;

// for qppval values
strmap_t qppval;

// code attribute map
static amap_t amap;

// qore type to qore c++ typeinfo map
static strmap_t tmap;

// qore type to mangled qore type code
static strmap_t mtmap;

// qore value to c++ value map
static strmap_t valmap;
// qore value to c++ QoreSinpleValue map
static strmap_t simple_valmap;

// set of types indicating objects
static strset_t oset;

// map of functional domains to parse restriction codes
static strmap_t dmap;

// map of negative functional domains to parse restriction codes
static strmap_t dnmap;

// enum name to base type map
static strmap_t enum_base_type_map;

// Current generic context while emitting code for methods, members, parents, and hashdecls.
static const strlist_t* current_type_params = nullptr;
static std::string current_class_uc;
static std::string current_hashdecl_owner_expr;

enum class TypeParamOwnerKind {
    None,
    Class,
    HashDecl,
};

static TypeParamOwnerKind current_type_param_owner_kind = TypeParamOwnerKind::None;

// set of possible code flags
static strset_t fset;

// predefined preprocessor macros from command line (-D)
static strset_t cmdline_defines;

// parameter structure
struct Param {
    std::string type,           // param type
        name,                   // param name
        val,                    // param default value
        qore;                   // param Qore class name (for objects)

    bool is_static;

    Param(const std::string& t, const std::string& n, const std::string& v, const std::string& q, bool is_static = false)
            : type(t), name(n), val(v), qore(q), is_static(is_static) {
    }
};

// parameter list
typedef std::vector<Param> paramlist_t;

// code attribute bitfield defines
#define QCA_NONE             0
#define QCA_PUBLIC           (1 << 0)
#define QCA_PRIVATE          (1 << 1)
#define QCA_PRIVATE_INTERNAL (1 << 2)
#define QCA_STATIC           (1 << 3)
#define QCA_SYNCHRONIZED     (1 << 4)
#define QCA_USES_EXTRA_ARGS  (1 << 5)
#define QCA_ABSTRACT         (1 << 6)

#define BUFSIZE 1024

static const char* get_access(int mods) {
    if (mods & QCA_PRIVATE) return "Private";
    if (mods & QCA_PRIVATE_INTERNAL) return "Internal";
    return "Public";
}

/*
static char* strchrs(const char* str, const char* chars) {
    while (*str) {
        if (strchr(chars, *str))
            return (char* )str;
        str++;
    }
    return nullptr;
}
*/

static void replace(std::string& str, const char* orig, const char* newstr) {
    size_t index = 0;
    int len = -1;
    int newlen = -1;
    while (true) {
        // Locate the substring to replace
        index = str.find(orig, index);
        if (index == std::string::npos) {
            break;
        }

        // Make the replacement
        if (len == -1) {
            len = strlen(orig);
            newlen = strlen(newstr);
        }
        str.replace(index, len, newstr);

        // Advance index forward so the next iteration doesn't pick it up as well
        index += newlen;
    }
}

// Emit a synthetic method-body expression whose return value satisfies
// the declared return type of a qpp-generated stub.  Stub bodies are
// never executed at runtime (the C++ impl is bound via
// `QC_*->addMethod(...)` before the parser sees any caller), so the
// body only needs to type-check at compile time.
//
// Rules:
//  - Nullable types (`*int`, `*hash<auto>`, ...) or untyped / `auto` /
//    `any` / `data` / `nothing`: empty body — implicit NOTHING.
//  - `int` / `softint` / `timeout` / `float` / `softfloat` / `number` /
//    `softnumber`: `return 0`.
//  - `bool` / `softbool`: `return False`.
//  - `string` / `softstring`: `return ""`.
//  - `hash` (any `<...>` variant): `return {}`.
//  - `list` / `softlist` (any `<...>` variant): `return ()`.
//  - `binary` / `softbinary`: `return <>` (empty binary literal).
//  - `date` / `softdate`: `return 1970-01-01T00:00:00Z`.
//  - Anything else (class names, `object`, `code`, `reference`, ...):
//    `throw "STUB"` — unreachable at runtime, satisfies the parser.
static void emit_stub_default_body(FILE* fp, const std::string& return_type) {
    if (return_type.empty() || return_type[0] == '*') {
        fputs("{}", fp);
        return;
    }

    // strip type parameters: `hash<auto>` -> `hash`
    std::string base = return_type;
    size_t lt = base.find('<');
    if (lt != std::string::npos) {
        base = base.substr(0, lt);
    }
    // strip `soft` prefix: `softint` -> `int`, `softlist` -> `list`, ...
    if (base.size() > 4 && base.compare(0, 4, "soft") == 0) {
        base = base.substr(4);
    }

    if (base == "int" || base == "timeout" || base == "float" || base == "number") {
        fputs("{ return 0; }", fp);
    } else if (base == "bool") {
        fputs("{ return False; }", fp);
    } else if (base == "string") {
        fputs("{ return \"\"; }", fp);
    } else if (base == "hash") {
        fputs("{ return {}; }", fp);
    } else if (base == "list") {
        fputs("{ return (); }", fp);
    } else if (base == "binary") {
        fputs("{ return <>; }", fp);
    } else if (base == "date") {
        fputs("{ return 1970-01-01T00:00:00Z; }", fp);
    } else if (base == "auto" || base == "any" || base == "data" || base == "nothing") {
        fputs("{}", fp);
    } else {
        fputs("{ throw \"STUB\"; }", fp);
    }
}

static bool idchar(const char c) {
    return qore_isalnum(c) || c == '_';
}

// Heuristic for detecting a file-scope signature line that is
// syntactically an abstract method declaration but lacks the
// `ClassName::` prefix qpp's method parser requires.  True when the
// line:
//   - starts with one of the method-attribute keywords that precede a
//     return type (abstract/public/private/static/synchronized); AND
//   - contains the word "abstract" as a standalone token (not part of
//     an identifier); AND
//   - contains a `(`, indicating a parameter list.
// Used by Code::parse()'s orphan-abstract fallback — see the comment
// at the call site for semantics.
static bool is_orphan_abstract_line(const std::string& line) {
    if (line.find('(') == std::string::npos) {
        return false;
    }
    // Accept leading whitespace; then require one of the attribute
    // keywords to anchor the line.  Without anchoring we'd match any
    // stray `abstract` token in a comment or string.
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    static const char* const anchors[] = {
        "abstract ", "public ", "private ", "static ", "synchronized ", nullptr
    };
    bool anchored = false;
    for (const char* const* a = anchors; *a; ++a) {
        size_t alen = strlen(*a);
        if (line.compare(i, alen, *a) == 0) {
            anchored = true;
            break;
        }
    }
    if (!anchored) {
        return false;
    }
    // Require `abstract` somewhere before the `(` as a full token.
    size_t paren = line.find('(');
    size_t pos = 0;
    while (pos < paren) {
        size_t at = line.find("abstract", pos);
        if (at == std::string::npos || at >= paren) {
            return false;
        }
        bool lbound = (at == 0) || !idchar(line[at - 1]);
        bool rbound = (at + 8 >= line.size()) || !idchar(line[at + 8]);
        if (lbound && rbound) {
            return true;
        }
        pos = at + 1;
    }
    return false;
}

static bool idnschar(const char c) {
    return qore_isalnum(c) || c == '_' || c == ':';
}

static std::string json_escape_string(const std::string& s) {
    std::string result;
    result.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '"': result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    result += buf;
                } else {
                    result += c;
                }
                break;
        }
    }
    return result;
}

//! true while the API metadata is written (--api-metadata): the metadata without documentation and source path
/** The builtin API identity of libqore is a digest of the API metadata of its qpp files
    (cmake/QoreWriteBuiltinApiIdentity.cmake): only what compiled modules depend on (names, parents, domains, flags,
    signatures, ...), so that a change to documentation or to the code of a method does not change it (qore#7183)
*/
static bool metadata_api_only = false;

//! Writes the description field of a metadata object, except in the API metadata
static void serialize_metadata_description(FILE* fp, const std::string& doc) {
    if (!metadata_api_only) {
        fprintf(fp, ",\"description\":\"%s\"", json_escape_string(doc).c_str());
    }
}

//! Escape a mapped source label for an emitted C++ string literal.
static std::string cpp_source_path(const std::string& path) {
    std::string result;
    for (unsigned char c : mapped_source_path(path)) {
        if (c == '"' || c == '\\') {
            result += '\\';
            result += static_cast<char>(c);
        } else if (c < 0x20 || c == 0x7f) {
            // Three-digit octal escapes cannot absorb a following digit, unlike hex escapes.
            char escaped[5];
            snprintf(escaped, sizeof(escaped), "\\%03o", static_cast<unsigned>(c));
            result += escaped;
        } else {
            result += static_cast<char>(c);
        }
    }
    return result;
}

static int my_vsprintf(std::string& buf, const char* fmt, va_list args) {
    if (buf.size() < BUFSIZE)
        buf.resize(BUFSIZE);

    // copy formatted string to priv->buffer
    int i =::vsnprintf((char*) buf.c_str(), buf.size(), fmt, args);

#ifdef HPUX
    // vsnprintf failed but didn't tell us how big the priv->buffer should be
    if (i < 0) {
        buf.resize(buf.size() << 1);
        return -1;
    }
#endif
    bool err = i >= (int)buf.size();
    buf.resize(i + 1);
    return err ? -1 : 0;
}

// number of errors reported with error() in this run
/** An error means that an output would be wrong or incomplete.  Every error is counted, and qpp exits with a
    non-zero status after it has processed all of its input when any error was reported, so that every problem is
    reported in one run; see "Diagnostics and Exit Status" in design/qpp-development.md
*/
static unsigned error_count = 0;

static void error(const char* fmt, ...) {
    std::string buf;
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = my_vsprintf(buf, fmt, args);
        va_end(args);
        if (!rc)
            break;
    }

    ++error_count;

    fprintf(stderr, "%s: ERROR: ", pn.c_str());
    fputs(buf.c_str(), stderr);
    //fflush(stderr);
}

// the output files that this run has written
/** When the run fails, they are removed: a build tool that compares file times would otherwise take the output of
    a failed run, which is newer than its input, for an up-to-date result
*/
static strset_t output_files;

//! Records an output file written by this run so that it can be removed if the run fails
static void record_output_file(const std::string& fn) {
    output_files.insert(fn);
}

//! Removes every output file written by this run; called when the run fails
static void remove_output_files() {
    for (const std::string& path : output_files) {
        if (unlink(path.c_str()) && errno != ENOENT) {
            fprintf(stderr, "%s: WARNING: cannot remove output file '%s' of the failed run: %s\n", pn.c_str(),
                path.c_str(), strerror(errno));
        }
    }
    output_files.clear();
}

//! An output file written by qpp
/** The file is recorded so that it is removed if the run fails, and close() reports write errors, so that a
    truncated file is never taken for a complete one
*/
class OutputFile {
public:
    //! Opens the file; reports an error if it cannot be opened
    OutputFile(const std::string& fn, const char* mode) : fn(fn), fp(fopen(fn.c_str(), mode)) {
        if (!fp) {
            error("%s: %s\n", fn.c_str(), strerror(errno));
            return;
        }
        // only regular files are removed after a failed run, never a device like /dev/stdout
        struct stat sb;
        if (!fstat(fileno(fp), &sb) && S_ISREG(sb.st_mode)) {
            record_output_file(fn);
        }
    }

    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;

    ~OutputFile() {
        // close() was not called, so the output is incomplete, e.g. because an exception is propagating
        if (fp) {
            fclose(fp);
        }
    }

    //! Closes the file; returns -1 and reports an error if any write to it failed
    int close() {
        assert(fp);
        bool write_error = ferror(fp) != 0;
        int rc = fclose(fp);
        fp = nullptr;
        if (rc) {
            error("%s: error writing output file: %s\n", fn.c_str(), strerror(errno));
            return -1;
        }
        if (write_error) {
            error("%s: error writing output file\n", fn.c_str());
            return -1;
        }
        return 0;
    }

    FILE* get() const {
        return fp;
    }

    explicit operator bool() const {
        return fp != nullptr;
    }

private:
    std::string fn;
    FILE* fp;
};

static void warning(const char* fmt, ...) {
    std::string buf;
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = my_vsprintf(buf, fmt, args);
        va_end(args);
        if (!rc)
            break;
    }

    fprintf(stderr, "%s: WARNING: ", pn.c_str());
    fputs(buf.c_str(), stderr);
    //fflush(stderr);
}

static void log(LogLevel ll, const char* fmt, ...) {
    if (ll > opts.verbose)
        return;

    std::string buf;
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = my_vsprintf(buf, fmt, args);
        va_end(args);
        if (!rc)
            break;
    }

    // the prefix goes to the stream of the message, or a reader of either stream gets a broken line
    fprintf(stdout, "%s: ", pn.c_str());
    if (ll == LL_DEBUG)
        fputs("DEBUG: ", stdout);
    fputs(buf.c_str(), stdout);
    fflush(stdout);
}

void qore_toupper(std::string& str) {
    for (unsigned i = 0; i < str.size(); ++i)
        str[i] = qore_toupper(str[i]);
}

static bool whitespace(int c) {
    return c == ' ' || c == '\n' || c == '\t';
}

static void trim_end(std::string& str) {
    while (true) {
        size_t len = str.size();
        if (!len || !whitespace(str[len - 1]))
            break;
        str.erase(len - 1);
    }
}

static void trim(std::string& str) {
    while (!str.empty() && whitespace(str[0]))
        str.erase(0, 1);
    trim_end(str);
}

// Preprocessor conditional state for #ifdef/#ifndef/#if/#elif/#else/#endif support
struct PreprocessorCondition {
    std::string directive;      // "ifdef", "ifndef", "if", "elif", "else"
    std::string expression;     // The condition expression
    bool was_true;              // Was any branch in this group true?
    bool currently_active;      // Is this branch currently active?
    bool pass_through;          // Unknown macro - pass through to C++ without skipping
    unsigned line;              // Line number for error reporting

    PreprocessorCondition(const std::string& dir, const std::string& expr, bool active, bool passthru, unsigned ln)
        : directive(dir), expression(expr), was_true(active), currently_active(active),
          pass_through(passthru), line(ln) {
    }
};

class PreprocessorState {
    std::set<std::string> defines;              // Currently defined macros
    std::vector<PreprocessorCondition> stack;   // Condition nesting stack
    const char* fileName;

    // Parse "defined(MACRO)" or "defined MACRO" and return the macro name
    static bool parseDefinedExpr(const std::string& expr, size_t& pos, std::string& macro) {
        size_t start = pos;
        // Skip whitespace
        while (pos < expr.size() && whitespace(expr[pos])) ++pos;

        // Check for "defined"
        if (expr.compare(pos, 7, "defined") != 0) {
            pos = start;
            return false;
        }
        pos += 7;

        // Skip whitespace
        while (pos < expr.size() && whitespace(expr[pos])) ++pos;

        bool has_paren = false;
        if (pos < expr.size() && expr[pos] == '(') {
            has_paren = true;
            ++pos;
            while (pos < expr.size() && whitespace(expr[pos])) ++pos;
        }

        // Get macro name
        size_t name_start = pos;
        while (pos < expr.size() && idchar(expr[pos])) ++pos;
        if (pos == name_start) {
            pos = start;
            return false;
        }
        macro = expr.substr(name_start, pos - name_start);

        if (has_paren) {
            while (pos < expr.size() && whitespace(expr[pos])) ++pos;
            if (pos >= expr.size() || expr[pos] != ')') {
                pos = start;
                return false;
            }
            ++pos;
        }
        return true;
    }

    // Evaluate a primary expression (defined(), macro name, integer, or parenthesized expr)
    bool evalPrimary(const std::string& expr, size_t& pos) const {
        // Skip whitespace
        while (pos < expr.size() && whitespace(expr[pos])) ++pos;

        if (pos >= expr.size()) return false;

        // Handle negation
        if (expr[pos] == '!') {
            ++pos;
            return !evalPrimary(expr, pos);
        }

        // Handle parentheses
        if (expr[pos] == '(') {
            ++pos;
            bool result = evalOr(expr, pos);
            while (pos < expr.size() && whitespace(expr[pos])) ++pos;
            if (pos < expr.size() && expr[pos] == ')') ++pos;
            return result;
        }

        // Handle "defined(MACRO)" or "defined MACRO"
        std::string macro;
        if (parseDefinedExpr(expr, pos, macro)) {
            return isDefined(macro);
        }

        // Handle integer literal
        if (qore_isdigit(expr[pos])) {
            size_t num_start = pos;
            while (pos < expr.size() && qore_isdigit(expr[pos])) ++pos;
            std::string num_str = expr.substr(num_start, pos - num_start);
            return std::stoi(num_str) != 0;
        }

        // Handle bare macro name (treated as defined check)
        if (idchar(expr[pos])) {
            size_t name_start = pos;
            while (pos < expr.size() && idchar(expr[pos])) ++pos;
            macro = expr.substr(name_start, pos - name_start);
            return isDefined(macro);
        }

        return false;
    }

    // Evaluate AND expressions (left-to-right with short-circuit)
    bool evalAnd(const std::string& expr, size_t& pos) const {
        bool result = evalPrimary(expr, pos);
        while (true) {
            while (pos < expr.size() && whitespace(expr[pos])) ++pos;
            if (pos + 1 < expr.size() && expr[pos] == '&' && expr[pos + 1] == '&') {
                pos += 2;
                result = result && evalPrimary(expr, pos);
            } else {
                break;
            }
        }
        return result;
    }

    // Evaluate OR expressions (left-to-right with short-circuit)
    bool evalOr(const std::string& expr, size_t& pos) const {
        bool result = evalAnd(expr, pos);
        while (true) {
            while (pos < expr.size() && whitespace(expr[pos])) ++pos;
            if (pos + 1 < expr.size() && expr[pos] == '|' && expr[pos + 1] == '|') {
                pos += 2;
                result = result || evalAnd(expr, pos);
            } else {
                break;
            }
        }
        return result;
    }

public:
    PreprocessorState() : fileName(nullptr) {
    }

    void setFileName(const char* fn) {
        fileName = fn;
    }

    void initFromCommandLine() {
        defines = cmdline_defines;
    }

    // Check if we should skip current content
    // Returns false for pass-through blocks (unknown macros)
    bool isSkipping() const {
        for (const auto& cond : stack) {
            if (cond.pass_through) continue;  // Unknown macro - don't skip, process normally
            if (!cond.currently_active) return true;
        }
        return false;
    }

    // Define a macro
    void define(const std::string& name) {
        defines.insert(name);
    }

    // Undefine a macro
    void undef(const std::string& name) {
        defines.erase(name);
    }

    // Check if a macro is defined
    bool isDefined(const std::string& name) const {
        return defines.find(name) != defines.end();
    }

    // Evaluate a condition expression
    bool evaluateCondition(const std::string& expr) const {
        size_t pos = 0;
        return evalOr(expr, pos);
    }

    // Handle #ifdef
    // If the macro is unknown (not passed via -D), push a pass_through entry so #endif matching works
    // Returns true if we should track this condition, false if unknown (pass-through)
    bool pushIfdef(const std::string& name, unsigned line) {
        bool known = isDefined(name);  // Only consider macros from -D as "known"
        if (!known) {
            // Unknown macro - push pass_through entry so #endif can match, but don't skip content
            stack.emplace_back("ifdef", name, true, true, line);
            return false;
        }
        bool active = !isSkipping() && isDefined(name);
        stack.emplace_back("ifdef", name, active, false, line);
        return true;
    }

    // Handle #ifndef
    // If the macro is unknown (not passed via -D), push a pass_through entry so #endif matching works
    // Returns true if we should track this condition, false if unknown (pass-through)
    bool pushIfndef(const std::string& name, unsigned line) {
        bool known = isDefined(name);  // Only consider macros from -D as "known"
        if (!known) {
            // Unknown macro - push pass_through entry so #endif can match, but don't skip content
            stack.emplace_back("ifndef", name, true, true, line);
            return false;
        }
        bool active = !isSkipping() && !isDefined(name);
        stack.emplace_back("ifndef", name, active, false, line);
        return true;
    }

    // Handle #if
    // For complex expressions, we can only evaluate if all macros are known
    // Push a pass_through entry so #endif matching works
    // Returns true if we should track this condition, false if unknown (pass-through)
    bool pushIf(const std::string& expr, unsigned line) {
        // For #if, push pass_through entry - let C++ compiler handle the condition
        stack.emplace_back("if", expr, true, true, line);
        return false;
    }

    // Handle #elif - returns true if tracked, false if pass-through (unknown macro context)
    bool handleElif(const std::string& expr, unsigned line) {
        if (stack.empty()) {
            error("%s:%d: #elif without #if\n", fileName, line);
            return false;
        }
        auto& top = stack.back();
        if (top.pass_through) {
            // Pass-through context - don't track
            return false;
        }
        if (top.directive == "else") {
            error("%s:%d: #elif after #else\n", fileName, line);
            return false;
        }
        // Only evaluate if no previous branch was true and parent is active
        bool parent_active = true;
        for (size_t i = 0; i + 1 < stack.size(); ++i) {
            if (!stack[i].currently_active && !stack[i].pass_through) {
                parent_active = false;
                break;
            }
        }
        if (!top.was_true && parent_active && evaluateCondition(expr)) {
            top.currently_active = true;
            top.was_true = true;
        } else {
            top.currently_active = false;
        }
        top.directive = "elif";
        top.expression = expr;
        return true;
    }

    // Handle #else - returns true if tracked, false if pass-through (unknown macro context)
    bool handleElse(unsigned line) {
        if (stack.empty()) {
            error("%s:%d: #else without #if\n", fileName, line);
            return false;
        }
        auto& top = stack.back();
        if (top.pass_through) {
            // Pass-through context - don't track
            return false;
        }
        if (top.directive == "else") {
            error("%s:%d: duplicate #else\n", fileName, line);
            return false;
        }
        // Only active if no previous branch was true and parent is active
        bool parent_active = true;
        for (size_t i = 0; i + 1 < stack.size(); ++i) {
            if (!stack[i].currently_active && !stack[i].pass_through) {
                parent_active = false;
                break;
            }
        }
        top.currently_active = !top.was_true && parent_active;
        top.directive = "else";
        return true;
    }

    // Handle #endif - returns true if tracked, false if pass-through (unknown macro context)
    bool handleEndif(unsigned line) {
        if (stack.empty()) {
            error("%s:%d: #endif without #if\n", fileName, line);
            return false;
        }
        bool was_pass_through = stack.back().pass_through;
        stack.pop_back();
        return !was_pass_through;
    }

    // Handle #define
    void handleDefine(const std::string& name) {
        if (!isSkipping()) {
            define(name);
        }
    }

    // Handle #undef
    void handleUndef(const std::string& name) {
        if (!isSkipping()) {
            undef(name);
        }
    }

    // Check for unclosed conditionals (only tracked ones, not pass-through)
    bool hasUnclosedConditions() const {
        for (const auto& cond : stack) {
            if (!cond.pass_through) return true;
        }
        return false;
    }

    // Get info about unclosed conditionals for error reporting (only tracked ones)
    std::string getUnclosedConditionInfo() const {
        std::string result;
        for (const auto& cond : stack) {
            if (cond.pass_through) continue;
            if (!result.empty()) result += ", ";
            result += "#" + cond.directive + " at line " + std::to_string(cond.line);
        }
        return result;
    }

    // Handle a preprocessor directive line - returns true if it was a directive we handle
    // For unknown macros (not defined via -D), returns false so the line passes through normally
    // Only tracks and handles directives for known macros
    bool handleDirective(const std::string& line, unsigned lineNumber, std::string& output) {
        if (line.empty() || line[0] != '#') return false;

        std::string trimmed = line.substr(1);
        // Skip whitespace after #
        size_t pos = 0;
        while (pos < trimmed.size() && whitespace(trimmed[pos])) ++pos;
        trimmed = trimmed.substr(pos);

        std::string directive;
        pos = 0;
        while (pos < trimmed.size() && qore_isalpha(trimmed[pos])) {
            directive += trimmed[pos++];
        }

        // Skip whitespace after directive
        while (pos < trimmed.size() && whitespace(trimmed[pos])) ++pos;

        // Get the rest as the argument
        std::string arg = trimmed.substr(pos);
        trim_end(arg);

        if (directive == "ifdef") {
            if (!pushIfdef(arg, lineNumber)) {
                // Unknown macro - don't track, let it pass through as regular text
                return false;
            }
            output += line;  // Pass through to C++ output
            return true;
        } else if (directive == "ifndef") {
            if (!pushIfndef(arg, lineNumber)) {
                // Unknown macro - don't track, let it pass through as regular text
                return false;
            }
            output += line;
            return true;
        } else if (directive == "if") {
            if (!pushIf(arg, lineNumber)) {
                // Complex expression - don't track, let it pass through
                return false;
            }
            output += line;
            return true;
        } else if (directive == "elif") {
            if (!handleElif(arg, lineNumber)) {
                // Not tracking (pass-through context) - let it pass through
                return false;
            }
            output += line;
            return true;
        } else if (directive == "else") {
            if (!handleElse(lineNumber)) {
                // Not tracking (pass-through context) - let it pass through
                return false;
            }
            output += line;
            return true;
        } else if (directive == "endif") {
            if (!handleEndif(lineNumber)) {
                // Not tracking (pass-through context) - let it pass through
                return false;
            }
            output += line;
            return true;
        } else if (directive == "define") {
            // Only handle simple defines without values
            std::string name;
            size_t i = 0;
            while (i < arg.size() && idchar(arg[i])) {
                name += arg[i++];
            }
            if (!name.empty()) {
                handleDefine(name);
            }
            output += line;  // Pass through
            return true;
        } else if (directive == "undef") {
            std::string name;
            size_t i = 0;
            while (i < arg.size() && idchar(arg[i])) {
                name += arg[i++];
            }
            if (!name.empty()) {
                handleUndef(name);
            }
            output += line;
            return true;
        }

        // Not a directive we handle - let it pass through unchanged
        return false;
    }
};

static std::string qpp_strip_comments_and_literals(const std::string& line);

//! returns true if the line starts with an identifier, or with an or-nothing type ('*' and an identifier)
static bool qpp_line_starts_with_identifier(const std::string& line) {
    size_t i = (!line.empty() && line[0] == '*') ? 1 : 0;
    return i < line.size() && (qore_isalpha(line[i]) || line[i] == '_');
}

//! returns true if the line has a ';' outside square brackets: a statement, as a declaration has a ';' only in its
//! attributes ("[const;flags=...]")
static bool qpp_line_has_statement_end(const std::string& line) {
    int depth = 0;
    for (char c : line) {
        if (c == '[') {
            ++depth;
        } else if (c == ']') {
            if (depth) {
                --depth;
            }
        } else if (c == ';' && !depth) {
            return true;
        }
    }
    return false;
}

//! returns true if the line starts with a C++ statement keyword, which a declaration never does
static bool qpp_line_starts_with_statement_keyword(const std::string& line) {
    static const char* keywords[] = {"return", "if", "else", "while", "for", "switch", "case", "do", "delete",
        "new", "throw", "sizeof", "goto", "using", "typedef", "template", "namespace", "class", "struct", "enum",
        "union", "extern", "friend", "operator"};
    size_t e = 0;
    while (e < line.size() && (qore_isalnum(line[e]) || line[e] == '_')) {
        ++e;
    }
    for (const char* k : keywords) {
        if (e == strlen(k) && !line.compare(0, e, k)) {
            // "enum<...>" and "union<...>" are %Qore types, as in a return type
            if ((!strcmp(k, "enum") || !strcmp(k, "union")) && e < line.size() && line[e] == '<') {
                return false;
            }
            return true;
        }
    }
    return false;
}

//! returns the start of the identifier that ends at \a end in \a line (\a end if there is none)
static size_t qpp_identifier_start(const std::string& line, size_t end) {
    size_t start = end;
    while (start > 0 && (qore_isalnum(line[start - 1]) || line[start - 1] == '_')) {
        --start;
    }
    return start;
}

//! returns true if the (trimmed) line is a Qore declaration that qpp processes only in a group or a class
/** A constant ("const ..."), or the first line of a function signature: an optional return type and a name followed
    by '(' at the start of the line, with no ';' (a statement) and no '=' before the '(' (issues #219, #1686)
*/
static bool qpp_line_is_qore_declaration(const std::string& orig_line) {
    std::string line = qpp_strip_comments_and_literals(orig_line);
    trim(line);
    if (!line.compare(0, 6, "const ")) {
        return true;
    }
    if (!qpp_line_starts_with_identifier(line) || qpp_line_starts_with_statement_keyword(line)
            || qpp_line_has_statement_end(line)) {
        return false;
    }
    size_t paren = line.find('(');
    if (paren == std::string::npos || line.find_first_of("={}", 0) < paren) {
        return false;
    }
    // a ':' before the '(' is a label or an initializer list, unless it is a scope ("Qore::Xml::XmlDoc name(")
    for (size_t i = line.find(':'); i != std::string::npos && i < paren; i = line.find(':', i + 1)) {
        if (i + 1 < line.size() && line[i + 1] == ':') {
            ++i;
            continue;
        }
        return false;
    }
    // the name before '('
    size_t end = paren;
    while (end > 0 && qore_isspace(line[end - 1])) {
        --end;
    }
    size_t start = qpp_identifier_start(line, end);
    if (start == end) {
        return false;
    }
    // a name with no return type (as a group accepts) must be the whole text before the '('
    if (!start) {
        return true;
    }
    // or the return type is before it
    return qore_isspace(line[start - 1]) || line[start - 1] == '*'
        || line[start - 1] == '>';
}

//! returns the class name of a method definition at the start of a line ("[type ]Class::name(..."), or an empty
//! string
/** The class can be a pseudo-class (\c "<list>"), and the return type can contain "::"; a line with a ';' is a
    statement (issue #1686)
*/
static std::string qpp_line_method_class(const std::string& orig_line) {
    if (!qpp_line_starts_with_identifier(orig_line)) {
        return std::string();
    }
    std::string line = qpp_strip_comments_and_literals(orig_line);
    trim_end(line);
    if (!qpp_line_starts_with_identifier(line) || qpp_line_starts_with_statement_keyword(line)
            || qpp_line_has_statement_end(line)) {
        return std::string();
    }
    size_t paren = line.find('(');
    if (paren == std::string::npos || line.find_first_of("={}\"", 0) < paren) {
        return std::string();
    }
    // the method name before '('
    size_t end = paren;
    while (end > 0 && qore_isspace(line[end - 1])) {
        --end;
    }
    size_t name_start = qpp_identifier_start(line, end);
    if (name_start == end || name_start < 2 || line.compare(name_start - 2, 2, "::")) {
        return std::string();
    }
    // the class name before "::": an identifier or a pseudo-class name in angle brackets
    size_t colons = name_start - 2;
    size_t start;
    if (colons && line[colons - 1] == '>') {
        size_t lt = line.rfind('<', colons - 1);
        if (lt == std::string::npos) {
            return std::string();
        }
        start = lt;
    } else {
        start = qpp_identifier_start(line, colons);
        if (start == colons) {
            return std::string();
        }
    }
    // the class name starts the line or follows the return type
    if (start > 0 && !qore_isspace(line[start - 1]) && line[start - 1] != '*'
            && line[start - 1] != '&' && line[start - 1] != '>') {
        return std::string();
    }
    return std::string(line, start, colons - start);
}

//! returns true if the "'" at \a i is a digit separator ("1'000"): the word before it is a number
static bool qpp_is_digit_separator(const std::string& line, size_t i) {
    size_t start = i;
    while (start > 0 && (qore_isalnum(line[start - 1]) || line[start - 1] == '_'
            || line[start - 1] == '\'')) {
        --start;
    }
    return start < i && qore_isdigit(line[start]);
}

//! returns true if the '"' at \a i starts a raw string literal (R"delim(...)delim", also with the prefixes u8, u, U
//! and L); then \a close is the sequence that ends it and \a body the offset after its '('
static bool qpp_raw_string_start(const std::string& line, size_t i, std::string& close, size_t& body) {
    if (!i || line[i - 1] != 'R') {
        return false;
    }
    size_t k = i - 1;
    if (k >= 2 && line[k - 2] == 'u' && line[k - 1] == '8') {
        k -= 2;
    } else if (k >= 1 && (line[k - 1] == 'u' || line[k - 1] == 'U' || line[k - 1] == 'L')) {
        --k;
    }
    // the prefix is not the end of an identifier ("FOOR"")
    if (k && (qore_isalnum(line[k - 1]) || line[k - 1] == '_')) {
        return false;
    }
    // the delimiter: at most 16 characters, none of them a space, a parenthesis, a backslash or a quote
    size_t j = i + 1;
    for (; j < line.size() && j - i - 1 <= 16; ++j) {
        char c = line[j];
        if (c == '(') {
            close = ")" + line.substr(i + 1, j - i - 1) + "\"";
            body = j + 1;
            return true;
        }
        if (qore_isspace(c) || c == ')' || c == '\\' || c == '"') {
            break;
        }
    }
    return false;
}

//! returns the line with its comments, string literals and character literals replaced by spaces
/** a comment or a raw string literal that starts in the line and does not end in it ends at its end; a digit
    separator ("1'000") is not a character literal
*/
static std::string qpp_strip_comments_and_literals(const std::string& line) {
    std::string rv = line;
    for (size_t i = 0; i < rv.size(); ++i) {
        char c = rv[i];
        std::string raw_close;
        size_t raw_body;
        if (c == '"' && qpp_raw_string_start(rv, i, raw_close, raw_body)) {
            size_t e = rv.find(raw_close, raw_body);
            e = e == std::string::npos ? rv.size() : e + raw_close.size();
            for (size_t j = i; j < e; ++j) {
                if (rv[j] != '\n') {
                    rv[j] = ' ';
                }
            }
            i = e - 1;
            continue;
        }
        if (c == '/' && i + 1 < rv.size() && (rv[i + 1] == '/' || rv[i + 1] == '*')) {
            size_t e;
            if (rv[i + 1] == '/') {
                e = rv.size();
            } else {
                e = rv.find("*/", i + 2);
                e = e == std::string::npos ? rv.size() : e + 2;
            }
            for (size_t j = i; j < e; ++j) {
                if (rv[j] != '\n') {
                    rv[j] = ' ';
                }
            }
            i = e - 1;
            continue;
        }
        if (c == '"' || (c == '\'' && !qpp_is_digit_separator(rv, i))) {
            size_t j = i + 1;
            for (; j < rv.size() && rv[j] != c; ++j) {
                if (rv[j] == '\\') {
                    ++j;
                }
            }
            for (size_t k = i; k <= j && k < rv.size(); ++k) {
                if (rv[k] != '\n') {
                    rv[k] = ' ';
                }
            }
            i = j;
        }
    }
    return rv;
}

//! returns true if the character can be part of an identifier
static bool qpp_idchar(char c) {
    return qore_isalnum(c) || c == '_';
}

//! returns true if the text in brackets is a qpp attribute list: items separated by ';' that are "name=value" or the
//! flags "const" and "doconly", as qpp attributes are, and not an array bound or subscript ("N", "MAX", "0", "i")
static bool qpp_is_attribute_list(const std::string& text) {
    bool any = false;
    size_t start = 0;
    while (start <= text.size()) {
        size_t semi = text.find(';', start);
        std::string item(text, start, semi == std::string::npos ? std::string::npos : semi - start);
        trim(item);
        if (!item.empty()) {
            if (item.find('=') != std::string::npos) {
                size_t eq = item.find('=');
                std::string name(item, 0, eq);
                trim(name);
                // "name=value": a name that is an identifier (not "a == b" or "i <= n")
                if (name.empty() || !(qore_isalpha(name[0]) || name[0] == '_')
                        || (eq + 1 < item.size() && item[eq + 1] == '=')) {
                    return false;
                }
                for (char c : name) {
                    if (!qpp_idchar(c)) {
                        return false;
                    }
                }
            } else if (item != "const" && item != "doconly") {
                return false;
            }
            any = true;
        }
        if (semi == std::string::npos) {
            break;
        }
        start = semi + 1;
    }
    // "const" alone is a qpp flag only; "[const]" is not an array bound
    return any;
}

//! returns true if a signature line has syntax that only qpp accepts, so that it cannot be C++ code
/** A line of C++ code that qpp copies can be a definition of a C++ function or of a method of a C++ class that has the
    name of a class of the file (the class of its private data, for example), so a declaration that qpp did not
    process is recognized by what C++ does not accept (issue #1686): a pseudo-class before the method name
    (\c "<list>::size("), attributes after the parameters (\c "[flags=...]"), an or-nothing return type
    (\c "*string name("), no value (\c "nothing name("), or a type that only %Qore has in a type position
    (\c "softint a"); comments and literals are not checked
*/
static bool qpp_line_has_qpp_only_syntax(const std::string& orig_line) {
    std::string line = qpp_strip_comments_and_literals(orig_line);
    trim(line);
    size_t paren = line.find('(');
    if (paren == std::string::npos) {
        return false;
    }
    // the name before '('
    size_t name_end = paren;
    while (name_end > 0 && qore_isspace(line[name_end - 1])) {
        --name_end;
    }
    size_t name_start = name_end;
    while (name_start > 0 && qpp_idchar(line[name_start - 1])) {
        --name_start;
    }
    if (name_start == name_end) {
        return false;
    }
    // an or-nothing return type or no value: "*type name(" or "nothing name(", where the type is the first word
    if (line[0] == '*' || !line.compare(0, 8, "nothing ") || !line.compare(0, 8, "nothing\t")) {
        size_t i = line[0] == '*' ? 1 : 7;
        if (line[0] == '*') {
            if (i >= line.size() || !(qore_isalpha(line[i]) || line[i] == '_')) {
                return false;
            }
            while (i < line.size() && (qpp_idchar(line[i]) || line[i] == ':')) {
                ++i;
            }
            // type arguments
            if (i < line.size() && line[i] == '<') {
                int depth = 0;
                for (; i < line.size(); ++i) {
                    if (line[i] == '<') {
                        ++depth;
                    } else if (line[i] == '>' && !--depth) {
                        ++i;
                        break;
                    }
                }
            }
        }
        // whitespace, then the name (possibly with its class) and '('
        if (i < name_start && i < line.size() && qore_isspace(line[i])) {
            size_t j = line.find_first_not_of(" \t", i);
            if (j != std::string::npos && j <= name_start
                    && line.find_first_of("(),;=", j) == paren) {
                return true;
            }
        }
    }
    // a pseudo-class before the method name: "<name>::method(", where the '<' starts a word
    if (name_start >= 2 && !line.compare(name_start - 2, 2, "::") && name_start >= 3
            && line[name_start - 3] == '>') {
        size_t lt = line.rfind('<', name_start - 3);
        if (lt != std::string::npos && (!lt || qore_isspace(line[lt - 1])
                || line[lt - 1] == '*' || line[lt - 1] == '&')) {
            bool word = lt + 1 < name_start - 3;
            for (size_t k = lt + 1; k < name_start - 3; ++k) {
                if (!qpp_idchar(line[k])) {
                    word = false;
                    break;
                }
            }
            if (word) {
                return true;
            }
        }
    }
    // attributes after the parameters: ") [" or ")[" followed by a qpp attribute list, whose items, separated by ';',
    // are "name=value" or the flags "const" and "doconly" ("[flags=CONSTANT]", "[const;flags=RET_VALUE_ONLY]"); an
    // array bound after a declarator ("-> int(&)[N]", "int (*name(int))[N]", "f(x)[0]") or a C++ attribute ("[[")
    // has none
    // only after the ')' that closes the first '(', where qpp attributes are: an inner cast or call followed by a
    // lambda with an init-capture ("run((Fn)[self = i]() {") is C++
    {
        int depth = 0;
        size_t close = std::string::npos;
        for (size_t i = paren; i < line.size(); ++i) {
            if (line[i] == '(') {
                ++depth;
            } else if (line[i] == ')' && !--depth) {
                close = i;
                break;
            }
        }
        if (close != std::string::npos) {
            size_t i = line.find_first_not_of(" \t", close + 1);
            if (i != std::string::npos && line[i] == '[' && (i + 1 >= line.size() || line[i + 1] != '[')) {
                size_t end = line.find(']', i + 1);
                if (end != std::string::npos && qpp_is_attribute_list(std::string(line, i + 1, end - i - 1))) {
                    return true;
                }
            }
        }
    }
    // a type that only Qore has, in a type position: the word followed by a name
    static const char* qore_types[] = {"softint", "softstring", "softbool", "softfloat", "softnumber", "softdate",
        "softlist", "softbinary"};
    for (const char* t : qore_types) {
        size_t len = strlen(t);
        for (size_t i = line.find(t); i != std::string::npos; i = line.find(t, i + 1)) {
            if ((i && qpp_idchar(line[i - 1])) || (i + len < line.size() && qpp_idchar(line[i + len]))) {
                continue;
            }
            // type arguments
            size_t j = i + len;
            if (j < line.size() && line[j] == '<') {
                int depth = 0;
                for (; j < line.size(); ++j) {
                    if (line[j] == '<') {
                        ++depth;
                    } else if (line[j] == '>' && !--depth) {
                        ++j;
                        break;
                    }
                }
            }
            size_t k = line.find_first_not_of(" \t", j);
            if (k != j && k != std::string::npos && (qore_isalpha(line[k]) || line[k] == '_')) {
                return true;
            }
        }
    }
    return false;
}

//! returns true if the line starts a class constant definition: \c "const Class::NAME = ..." (qore#1789)
static bool qpp_line_is_class_constant(const std::string& orig_line) {
    std::string line = orig_line;
    trim(line);
    if (line.compare(0, 6, "const ")) {
        return false;
    }
    // the name is "Class::NAME", with no type before it (not a C++ definition such as "const int X::y = 1;")
    size_t eq = line.find('=');
    std::string lhs(line, 6, eq == std::string::npos ? std::string::npos : eq - 6);
    trim(lhs);
    size_t sep = lhs.find("::");
    if (sep == std::string::npos || !sep || lhs.find_first_of(" \t") != std::string::npos) {
        return false;
    }
    if (!qore_isalpha(lhs[0]) && lhs[0] != '_') {
        return false;
    }
    for (size_t i = 1; i < sep; ++i) {
        if (!qore_isalnum(lhs[i]) && lhs[i] != '_') {
            return false;
        }
    }
    return true;
}

//! returns the class name of a class constant definition line (see qpp_line_is_class_constant())
static std::string qpp_class_constant_class(const std::string& orig_line) {
    std::string line = orig_line;
    trim(line);
    std::string lhs(line, 6);
    trim(lhs);
    return lhs.substr(0, lhs.find("::"));
}

//! returns true if the (trimmed) line is a %Qore constant definition, which has no type: \c "const Name = ..."
static bool qpp_line_is_qore_constant(const std::string& line) {
    if (line.compare(0, 6, "const ")) {
        return false;
    }
    size_t i = line.find_first_not_of(" \t", 6);
    if (i == std::string::npos || !(qore_isalpha(line[i]) || line[i] == '_')) {
        return false;
    }
    while (i < line.size() && (qore_isalnum(line[i]) || line[i] == '_')) {
        ++i;
    }
    i = line.find_first_not_of(" \t", i);
    return i != std::string::npos && line[i] == '=';
}

//! tracks the lines of the C++ code that qpp copies that are not compiled: in a block comment, or in an '#if 0' block
/** issue #1686: a method or a declaration in them is not reported
*/
class QppCopiedCodeState {
public:
    //! returns true if the next line is not compiled code: in a block comment, a raw string literal or disabled code
    /** a line that a backslash joins to a line comment or a literal is not: qpp reads its own lines ("//!") there
    */
    bool inactive() const {
        return inText() || if0_depth;
    }

    //! returns true if the next line is in a block comment or a raw string literal: a '#' there is not a directive
    bool inText() const {
        return in_block_comment || !raw_close.empty();
    }

    //! a line that qpp reads itself in place of the C++ text (a doc comment or a group's namespace) ends a line
    //! comment or a literal continued from the line before
    void endSplice() {
        spliced_comment = false;
        spliced_literal = 0;
        escape_pending = false;
    }

    //! updates the state with a line of C++ code
    void text(const std::string& line) {
        size_t i = 0;
        // a line comment continued from the line before (a backslash at its end)
        if (spliced_comment) {
            spliced_comment = spliced(line);
            return;
        }
        // a string or character literal continued from the line before; its first character can be escaped by a
        // backslash before the one that joined the lines
        if (spliced_literal) {
            char c = spliced_literal;
            spliced_literal = 0;
            size_t start = 0;
            if (escape_pending) {
                escape_pending = false;
                start = 1;
            }
            i = skipLiteral(line, start, c) + 1;
        }
        for (; i < line.size(); ++i) {
            char c = line[i];
            if (!raw_close.empty()) {
                // in a raw string literal, which ends with its close sequence
                size_t e = line.find(raw_close, i);
                if (e == std::string::npos) {
                    return;
                }
                i = e + raw_close.size() - 1;
                raw_close.clear();
                continue;
            }
            if (in_block_comment) {
                if (c == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                    in_block_comment = false;
                    ++i;
                }
                continue;
            }
            if (c == '/' && i + 1 < line.size()) {
                if (line[i + 1] == '/') {
                    // a line comment, which a backslash at the end of the line continues
                    spliced_comment = spliced(line);
                    return;
                }
                if (line[i + 1] == '*') {
                    in_block_comment = true;
                    ++i;
                }
                continue;
            }
            // a raw string literal, which can span lines
            size_t raw_body;
            if (c == '"' && qpp_raw_string_start(line, i, raw_close, raw_body)) {
                i = raw_body - 1;
                continue;
            }
            // a literal; not a digit separator ("1'000")
            if (c == '"' || (c == '\'' && !qpp_is_digit_separator(line, i))) {
                i = skipLiteral(line, i + 1, c);
            }
        }
    }

    //! updates the state with a preprocessor directive that qpp copies into the C++ code
    void directive(const std::string& line) {
        if (in_block_comment || !raw_close.empty()) {
            // a comment or a raw string literal can end in the line, which is not a directive
            text(line);
            return;
        }
        // without its comments; a comment that starts in it is tracked
        std::string d = qpp_strip_comments_and_literals(line).substr(1);
        text(line);
        trim(d);
        if (if0_depth) {
            if (!d.compare(0, 2, "if")) {
                ++if0_depth;
            } else if (!d.compare(0, 5, "endif") || (if0_depth == 1 && (!d.compare(0, 4, "else")
                    || !d.compare(0, 4, "elif")))) {
                --if0_depth;
            }
            return;
        }
        if (!d.compare(0, 2, "if") && d.size() > 2 && (qore_isspace(d[2]) || d[2] == '(')) {
            // "#if 0" and "#if false", also in parentheses ("#if(0)")
            std::string cond;
            for (char c : d.substr(2)) {
                if (!qore_isspace(c) && c != '(' && c != ')') {
                    cond += c;
                }
            }
            if (cond == "0" || cond == "false") {
                if0_depth = 1;
            }
        }
    }

private:
    bool in_block_comment = false;
    //! the sequence that ends the raw string literal that the code is in, if any
    std::string raw_close;
    //! true if a line comment continues on the next line
    bool spliced_comment = false;
    //! the quote of a string or character literal that continues on the next line, if any
    char spliced_literal = 0;
    //! true if the first character of the continued literal is escaped
    bool escape_pending = false;
    unsigned if0_depth = 0;

    //! returns the offset of the backslash that joins the next line to the line, or std::string::npos if none
    /** a backslash followed only by spaces or tabs before the end of the line joins it too, as with GCC and Clang
    */
    static size_t splicePos(const std::string& line) {
        size_t e = line.size();
        while (e && (line[e - 1] == '\n' || line[e - 1] == '\r' || line[e - 1] == ' ' || line[e - 1] == '\t')) {
            --e;
        }
        return e && line[e - 1] == '\\' ? e - 1 : std::string::npos;
    }

    //! returns true if a backslash at the end of the line joins the next line to it
    static bool spliced(const std::string& line) {
        return splicePos(line) != std::string::npos;
    }

    //! returns the offset of the quote that ends the literal from \a start, or the size of the line if it does not
    //! end in it; a literal that a backslash at the end of the line continues is continued on the next line
    /** the lines are joined before the literal is read, so the backslash that joins them is not an escape: one before
        it escapes the first character of the next line
    */
    size_t skipLiteral(const std::string& line, size_t start, char quote) {
        size_t splice = splicePos(line);
        size_t end = splice == std::string::npos ? line.size() : splice;
        size_t i = start;
        bool escaped = false;
        for (; i < end && line[i] != quote; ++i) {
            if (line[i] == '\\') {
                if (i + 1 >= end) {
                    escaped = true;
                    i = end;
                    break;
                }
                ++i;
            }
        }
        if (i >= end) {
            if (splice != std::string::npos) {
                spliced_literal = quote;
                escape_pending = escaped;
            }
            return line.size();
        }
        return i;
    }
};

static int read_line(unsigned &lineNumber, std::string& str, FILE* fp) {
    while (true) {
        int c = fgetc(fp);
        if (c == EOF)
            return -1;

        str += c;
        if (c == '\n') {
            ++lineNumber;
            break;
        }
    }
    return 0;
}

//! returns the number of a line that read_line() has just read
/** read_line() counts the newline that ends the line, so \a lineNumber is then the number of the next line, except for
    a last line without a newline
*/
static unsigned read_line_number(const std::string& line, unsigned lineNumber) {
    return !line.empty() && line.back() == '\n' ? lineNumber - 1 : lineNumber;
}

static int get_dox_comment(const char* fileName, unsigned &lineNumber, std::string& str, FILE* fp,
        bool already_started = false) {
    if (!already_started) {
        std::string buf;
        if (read_line(lineNumber, buf, fp)) {
            error("%s:%d: premature EOF reading doxygen comment\n", fileName, lineNumber);
            return -1;
        }

        if (buf.compare(0, 3, "/**")) {
            error
                ("%s:%d: missing block comment marker '/**' in line following //! comment (str='%s' buf='%s')\n",
                 fileName, lineNumber, str.c_str(), buf.c_str());
            return -1;
        }

        str += buf;

        // Handle the single-line case: `/** ... */` all on one line.  Without
        // this check the byte loop below scans forward past the (already
        // consumed) `*/`, ends up consuming the next method's signature and
        // body looking for a `*/` — silently dropping that method.  The second
        // '*' of the start can be that of the end, as in the empty comment `/**/`.
        if (buf.find("*/", 2) != std::string::npos) {
            return 0;
        }
    }

    int lc = 0;

    while (true) {
        int c = fgetc(fp);
        if (c == EOF) {
            error("%s:%d: premature EOF reading doxygen comment\n", fileName, lineNumber);
            return -1;
        }

        str += c;

        if (lc && c == '/')
            break;

        lc = (c == '*');

        if (c == '\n')
            ++lineNumber;
    }

    // now read to EOL
    read_line(lineNumber, str, fp);

    return 0;
}

static void strip_leading_spaces(std::string& str) {
    size_t i = str.find_first_not_of(' ');
    if (i > 0) {
        str.erase(0, i);
    }
}

static int get_string_list(strlist_t& l, const std::string& str, char separator = ',',
        bool respect_angle_brackets = false) {
    size_t start = 0;
    while (true) {
        size_t sep = str.find(separator, start);
        if (sep == std::string::npos) {
            break;
        }
        std::string element(str, start, sep - start);
        // remove leading whitespace from strings
        strip_leading_spaces(element);

        if (respect_angle_brackets) {
            // angle bracket count
            unsigned ac = 0;

            std::string::difference_type open = std::count(element.begin(), element.end(), '<');
            std::string::difference_type close = std::count(element.begin(), element.end(), '>');

            if (close > open) {
                error("unbalanced angle brackets in '%s'\n", element.c_str());
                return -1;
            }
            ac += open - close;
            if (ac) {
                element += ',';
                while (true) {
                    if (++sep == str.size()) {
                        // Reached end of string - check if brackets are balanced
                        if (ac) {
                            error("unbalanced angle brackets in '%s'\n", element.c_str());
                            return -1;
                        }
                        // Brackets are balanced, this is the last element
                        // The element includes the comma and everything after it as part of the type
                        l.push_back(element);
                        return 0;
                    }
                    char c = str[sep];
                    element += c;
                    if (c == '<') {
                        ++ac;
                    } else if (c == '>') {
                        if (!ac) {
                            error("unbalanced angle brackets in '%s'\n", element.c_str());
                            return -1;
                        }
                        --ac;
                    } else if (c == ',' && ac == 0) {
                        element.pop_back();
                        break;
                    }
                }
            }
        }

        l.push_back(element);
        start = sep + 1;
    }

    std::string element(str, start);
    // remove leading whitespace from strings
    strip_leading_spaces(element);
    l.push_back(element);
    //for (unsigned i = 0; i < l.size(); ++i)
    //   printf("DBG: list %u/%lu: %s\n", i, l.size(), l[i].c_str());
    return 0;
}

static void get_string_list(strlist_t& l, const std::string& str, const char* separator) {
    size_t start = 0;
    size_t len = strlen(separator);
    while (true) {
        size_t sep = str.find(separator, start);
        if (sep == std::string::npos) {
            break;
        }
        std::string element(str, start, sep - start);
        // remove leading whitespace from strings
        strip_leading_spaces(element);
        l.push_back(element);
        start = sep + len;
    }

    std::string element(str, start);
    // remove leading whitespace from strings
    strip_leading_spaces(element);
    l.push_back(element);
    //for (unsigned i = 0; i < l.size(); ++i)
    //   printf("DBG: list %u/%lu: %s\n", i, l.size(), l[i].c_str());
}

std::string get_java_doc(const std::string& docs, int offset = 0) {
    //printf("BEFORE: '%s'\n", docs.c_str());
    std::string rv = docs;
    if (rv[0] == '/' && rv[1] == '/' && rv[2] == '!') {
        size_t t = rv.find("/**", 3);
        if (t == std::string::npos) {
            rv += "*/";
        } else {
            rv.erase(t, 3);
            if (!offset) {
                rv.insert(t, "   ");
            }
        }
        rv[1] = '*';
        rv[2] = '*';
        rv.insert(3, " @brief");
        if (offset) {
            rv.insert(0, "    ");
            replace(rv, "\n", "\n    ");
        }
    }
    //printf("AFTER: '%s'\n", rv.c_str());
    trim_end(rv);
    rv += "\n";
    return rv;
}

static void output_file(FILE* fp, const std::string& text) {
    unsigned e = text.size();
    while (e && whitespace(text[e - 1]))
        --e;

    unsigned i = 0;
    while (i < e && text[i] == '\n')
        ++i;

    unsigned nc = 0;
    for (; i != e; ++i) {
        char c = text[i];
        if (c == '\n') {
            ++nc;
            if (nc > 2)
                continue;
        } else
            nc = 0;
        fputc(c, fp);
    }

    if (e && e != text.size())
        fputc('\n', fp);
}

int parse_attributes(const char* fileName, unsigned &lineNumber, attr_t& attr, std::string& return_type, std::string& sc, size_t i) {
    strlist_t pre;
    // get return type and flags
    std::string pstr(sc, 0, i - 1);
    //log(LL_DEBUG, "PSTR='%s'\n", pstr.c_str());
    get_string_list(pre, pstr, ' ');

    for (unsigned xi = 0; xi < pre.size(); ++xi) {
        //printf("DBG: METHOD list %u/%lu: %s\n", xi, pre.size(), pre[xi].c_str());
        amap_t::iterator ai = amap.find(pre[xi]);
        if (ai == amap.end()) {
            if (!return_type.empty()) {
                size_t nopen = std::count(return_type.begin(), return_type.end(), '<');
                size_t nclose = std::count(return_type.begin(), return_type.end(), '>');
                log(LL_DEBUG, "'%s' ('%s') nopen: %d nclose: %d\n", return_type.c_str(), pre[xi].c_str(), (int)nopen, (int)nclose);
                if (nopen > nclose) {
                    return_type += pre[xi];
                    continue;
                }

                error("%s:%d: multiple return types or unknown code attribute '%s' given\n", fileName, lineNumber, pre[xi].c_str());
                return -1;
            }
            return_type = pre[xi];
        }
        else
            attr |= ai->second;
    }

    int pcnt = 0;
    if (attr & QCA_PUBLIC) ++pcnt;
    if (attr & QCA_PRIVATE) ++pcnt;
    if (attr & QCA_PRIVATE_INTERNAL) ++pcnt;

    if (pcnt > 1) {
        error("%s:%d: declared with contradictory access specifiers\n", fileName, lineNumber);
        return -1;
    }

    return 0;
}

static int missing_value_error(const char* fileName, unsigned lineNumber, const std::string& propstr) {
    error("%s:%d: missing '=' or value in property string '%s'\n", fileName, lineNumber, propstr.c_str());
    return -1;
}

static int add_element(const char* fileName, unsigned lineNumber, const std::string& propstr, strmap_t& props,
        size_t start, size_t end) {
    size_t eq = propstr.find('=', start);
    if (eq == std::string::npos || eq >= end) {
        std::string key(propstr, start, end - start);
        trim(key);
        if (key.empty()) {
            return 0;
        }
        if (props.find(key) != props.end()) {
            error("%s:%d property '%s' set twice in property string '%s'\n",
                  fileName, lineNumber, key.c_str(), propstr.c_str());
            return -1;
        }
        props[key] = std::string();
        return 0;
    }
    while (start < eq && (propstr[start] == ' ' || propstr[start] == '\n')) {
        if (propstr[start] == '\n') {
            ++lineNumber;
        }
        ++start;
    }
    if (start == eq) {
        error("%s:%d: missing property name in property string '%s'\n", fileName, lineNumber, propstr.c_str());
        return -1;
    }
    size_t tend = eq;
    while (tend > start && (propstr[tend - 1] == ' ' || propstr[tend - 1] == '\n')) {
        if (propstr[tend - 1] == '\n') {
            ++lineNumber;
        }
        --tend;
    }

    if (tend == start)
        return missing_value_error(fileName, lineNumber, propstr);

    size_t vstart = eq + 1;
    while (vstart < end && (propstr[vstart] == ' ' || propstr[vstart] == '\n')) {
        if (propstr[vstart] == '\n') {
            ++lineNumber;
        }
        ++vstart;
    }

    size_t vend = end;
    while (vend > vstart && (propstr[vend - 1] == ' ' || propstr[vend - 1] == '\n')) {
        if (propstr[vend - 1] == '\n') {
            ++lineNumber;
        }
        --vend;
    }

    std::string key(propstr, start, tend - start);
    if (props.find(key) != props.end()) {
        error("%s:%d property '%s' set twice in property string '%s'\n",
              fileName, lineNumber, key.c_str(), propstr.c_str());
        return -1;
    }
    std::string value(propstr, vstart, vend - vstart);

    //value.erase(std::remove(value.begin(), value.end(), '\n'), value.cend());
    std::string::size_type i = 0;
    while (i < value.length()) {
        i = value.find("  ", i);
        if (i == std::string::npos) {
            break;
        }
        value.erase(i, 1);
    }
    i = 0;
    while (i < value.length()) {
        i = value.find('\n', i);
        if (i == std::string::npos) {
            break;
        }
        ++lineNumber;
        value.erase(i, 1);
    }

    props[key] = value;
    return 0;
}

int parse_properties(const char* fileName, unsigned lineNumber, std::string& propstr, strmap_t& props) {
    size_t start = 0;
    while (true) {
        size_t end = propstr.find(';', start);
        if (end == std::string::npos)
            break;
        if (add_element(fileName, lineNumber, propstr, props, start, end))
            return -1;
        start = end + 1;
    }

    return add_element(fileName, lineNumber, propstr, props, start, propstr.size());
}

int parse_params_and_flags(const char* fileName, unsigned &lineNumber, strmap_t& flags, paramlist_t& params,
        attr_t& attr, std::string& sc, size_t p, const std::string& dn, bool abstract = false) {
    // Find the closing ')' that matches the opening '(' at position p-1
    // Must handle nested parens and angle brackets in complex types like code<int(string, int)>
    size_t i = std::string::npos;
    int paren_depth = 1;  // We're already inside the opening paren
    int angle_depth = 0;
    for (size_t j = p; j < sc.size(); ++j) {
        char c = sc[j];
        if (c == '<') {
            ++angle_depth;
        } else if (c == '>') {
            --angle_depth;
            if (angle_depth < 0) {
                error("%s:%d: unmatched '>' in parameter list for %s()\n", fileName, lineNumber, dn.c_str());
                return -1;
            }
        } else if (c == '(' && angle_depth == 0) {
            ++paren_depth;
        } else if (c == ')' && angle_depth == 0) {
            --paren_depth;
            if (paren_depth == 0) {
                i = j;
                break;
            }
        }
    }
    if (i == std::string::npos) {
        error("%s:%d: premature EOL reading parameters for %s()\n", fileName, lineNumber, dn.c_str());
        return -1;
    }

    size_t cs;
    if (abstract)
        cs = sc.size() - 1;
    else {
        cs = sc.find('{', i + 1);
        if (cs == std::string::npos) {
            error("%s:%d: premature EOL looking for open brace for %s()\n", fileName, lineNumber, dn.c_str());
            return -1;
        }
    }

    // get flags if any
    if (cs > i + 1) {
        std::string fstr(sc, i + 1, cs - i - 1);
        trim(fstr);
        size_t f = fstr.find('[');
        if (f != std::string::npos) {
            fstr.erase(0, f + 1);
            size_t fe = fstr.find(']');
            if (fe == std::string::npos) {
                error("%s:%d: premature EOL looking for ']' in flags for %s()\n", fileName, lineNumber, dn.c_str());
                return -1;
            }
            fstr.erase(fe);

            log(LL_DEBUG, "fstr='%s'\n", fstr.c_str());

            // parse properties
            if (parse_properties(fileName, lineNumber, fstr, flags))
                return -1;
        }
    }
    // get params
    if (i != p + 1) {
        std::string pstr(sc, p, i - p);
        trim(pstr);
        if (!pstr.empty()) {
            strlist_t pl;
            if (get_string_list(pl, pstr, ',', true)) {
                error("%s:%d: %s(): error parsing parameter list '%s'\n", fileName, lineNumber, dn.c_str(),
                    pstr.c_str());
                return -1;
            }

            for (unsigned xi = 0; xi < pl.size(); ++xi) {
                trim(pl[xi]);

                // handle special case arg "..." - which is just for documentation
                if (pl[xi] == "...") {
                    params.push_back(Param(pl[xi], pl[xi], "", ""));
                    attr |= QCA_USES_EXTRA_ARGS;
                    continue;
                }

                bool is_static = false;
                if (pl[xi].rfind("static ", 0) == 0) {
                    is_static = true;
                    pl[xi].erase(0, 7);
                }

                // Find space between type and parameter name, respecting nested brackets/parens
                // Types like code<int(hash<string, int>)> have spaces inside them
                i = std::string::npos;
                int angle_depth = 0;
                int paren_depth = 0;
                for (size_t j = 0; j < pl[xi].size(); ++j) {
                    char c = pl[xi][j];
                    if (c == '<') {
                        ++angle_depth;
                    } else if (c == '>') {
                        --angle_depth;
                        if (angle_depth < 0) {
                            angle_depth = 0;
                        }
                    } else if (c == '(') {
                        ++paren_depth;
                    } else if (c == ')') {
                        --paren_depth;
                        if (paren_depth < 0) {
                            paren_depth = 0;
                        }
                    } else if (c == ' ' && angle_depth == 0 && paren_depth == 0) {
                        i = j;
                        break;
                    }
                }
                if (i == std::string::npos) {
                    error("%s:%d: %s(): cannot find type for parameter '%s'\n", fileName, lineNumber, dn.c_str(),
                        pl[xi].c_str());
                    return -1;
                }
                std::string type(pl[xi], 0, i);
                std::string param(pl[xi], i + 1);
                trim(type);
                trim(param);

                std::string val;
                // see if there is a default value
                i = param.find('=');
                if (i != std::string::npos) {
                    val.assign(param, i + 1, std::string::npos);
                    param.erase(i);
                    trim(val);
                    trim(param);
                }

                std::string qore;

                // see if there's a Qore class name
                if (type[type.size() - 1] == ']') {
                    i = type.find('[');
                    if (i == std::string::npos) {
                        error("%s:%d: %s(): cannot find open square bracket '[' in type name '%s' in parameter "
                            "'%s'\n", fileName, lineNumber, dn.c_str(), type.c_str(), param.c_str());
                        return -1;
                    }
                    type.erase(type.size() - 1);
                    qore = type.c_str() + i + 1;
                    type.erase(i);
                }

                log(LL_DEBUG, "+ %s() param %d type '%s' name '%s' default value '%s'\n", dn.c_str(), xi,
                    type.c_str(), param.c_str(), val.c_str());
                params.push_back(Param(type, param, val, qore, is_static));
            }
        }
    }
    // erase function/method header
    sc.erase(0, cs + 1);
    bool eol = false;
    while (sc[0] == ' ' || sc[0] == '\n') {
        if (!eol && sc[0] == '\n')
            eol = true;
        else if (eol && sc[0] == ' ')
            break;
        sc.erase(0, 1);
    }

    if (!abstract) {
        // remove trailing '}' and newlines
        size_t len = sc.size();
        assert(sc[len - 1] == '}');
        do {
            sc.erase(--len);
        } while (len && (sc[len - 1] == ' ' || sc[len - 1] == '\n'));
    }

    return 0;
}

static void get_type_name(std::string& t, const std::string& type) {
    size_t cp = type.rfind("::");
    if (cp == std::string::npos)
        t = type;
    else
        t.assign(type, cp + 2, -1);
    if (!t.empty() && (t[0] == '*' || t[0] == '!'))
        t.erase(0, 1);
    size_t lt = t.find('<');
    if (lt != std::string::npos) {
        t.erase(lt);
    }
    trim(t);
}

static int get_qore_type(const std::string& qt, std::string& cppt);

static bool qpp_current_type_param_index(const std::string& type, size_t& index) {
    if (!current_type_params) {
        return false;
    }

    std::string t = type;
    trim(t);
    if (!t.empty() && (t[0] == '*' || t[0] == '!')) {
        t.erase(0, 1);
    }
    trim(t);

    for (size_t i = 0; i < current_type_params->size(); ++i) {
        if ((*current_type_params)[i] == t) {
            index = i;
            return true;
        }
    }

    return false;
}

static bool qpp_type_contains_current_type_param(const std::string& type) {
    if (!current_type_params) {
        return false;
    }

    for (const std::string& p : *current_type_params) {
        size_t pos = 0;
        while ((pos = type.find(p, pos)) != std::string::npos) {
            bool left = !pos || !idchar(type[pos - 1]);
            size_t end = pos + p.size();
            bool right = end == type.size() || !idchar(type[end]);
            if (left && right) {
                return true;
            }
            ++pos;
        }
    }

    return false;
}

class TypeParamContext {
public:
    TypeParamContext(const strlist_t& params, const std::string& class_uc) : old_params(current_type_params),
            old_class_uc(current_class_uc), old_hashdecl_owner_expr(current_hashdecl_owner_expr),
            old_owner_kind(current_type_param_owner_kind) {
        current_type_params = params.empty() ? nullptr : &params;
        current_class_uc = class_uc;
        current_hashdecl_owner_expr.clear();
        current_type_param_owner_kind = current_type_params ? TypeParamOwnerKind::Class : TypeParamOwnerKind::None;
    }

    TypeParamContext(const strlist_t& params, const std::string& hashdecl_owner_expr, bool hashdecl)
            : old_params(current_type_params), old_class_uc(current_class_uc),
            old_hashdecl_owner_expr(current_hashdecl_owner_expr), old_owner_kind(current_type_param_owner_kind) {
        assert(hashdecl);
        (void)hashdecl;
        current_type_params = params.empty() ? nullptr : &params;
        current_class_uc.clear();
        current_hashdecl_owner_expr = hashdecl_owner_expr;
        current_type_param_owner_kind = current_type_params ? TypeParamOwnerKind::HashDecl : TypeParamOwnerKind::None;
    }

    ~TypeParamContext() {
        current_type_params = old_params;
        current_class_uc = old_class_uc;
        current_hashdecl_owner_expr = old_hashdecl_owner_expr;
        current_type_param_owner_kind = old_owner_kind;
    }

private:
    const strlist_t* old_params;
    std::string old_class_uc;
    std::string old_hashdecl_owner_expr;
    TypeParamOwnerKind old_owner_kind;
};

static int parse_parameterized_type(const std::string& src, std::string& base, strlist_t& args) {
    std::string type = src;
    trim(type);
    if (type.empty() || type[0] == '<') {
        return 0;
    }

    size_t lt = std::string::npos;
    unsigned depth = 0;
    for (size_t i = 0; i < type.size(); ++i) {
        if (type[i] == '<') {
            if (!depth) {
                lt = i;
            }
            ++depth;
        } else if (type[i] == '>') {
            if (!depth) {
                error("unbalanced angle brackets in type '%s'\n", src.c_str());
                return -1;
            }
            --depth;
            if (!depth) {
                std::string tail(type, i + 1);
                trim(tail);
                if (!tail.empty()) {
                    error("invalid trailing characters after parameterized type '%s'\n", src.c_str());
                    return -1;
                }
                base.assign(type, 0, lt);
                trim(base);
                std::string inner(type, lt + 1, i - lt - 1);
                if (base.empty()) {
                    error("invalid parameterized type '%s'\n", src.c_str());
                    return -1;
                }
                if (!inner.empty()) {
                    if (get_string_list(args, inner, ',', true)) {
                        return -1;
                    }
                    for (std::string& arg : args) {
                        trim(arg);
                        if (arg.empty()) {
                            error("empty type argument in parameterized type '%s'\n", src.c_str());
                            return -1;
                        }
                    }
                } else {
                    std::string tail(type, lt + 1, i - lt - 1);
                    for (char c : tail) {
                        if (!whitespace(c)) {
                            error("empty type argument in parameterized type '%s'\n", src.c_str());
                            return -1;
                        }
                    }
                    if (type[lt + 1] != '>') {
                        error("empty type argument in parameterized type '%s'\n", src.c_str());
                        return -1;
                    }
                }
                return 1;
            }
        }
    }

    if (depth) {
        error("unbalanced angle brackets in type '%s'\n", src.c_str());
        return -1;
    }

    return 0;
}

static size_t find_top_level_char(const std::string& str, char target) {
    int angle_depth = 0;
    int paren_depth = 0;
    for (size_t i = 0; i < str.size(); ++i) {
        char c = str[i];
        if (c == '<' && paren_depth == 0) {
            ++angle_depth;
        } else if (c == '>' && paren_depth == 0 && angle_depth > 0) {
            --angle_depth;
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')' && paren_depth > 0) {
            --paren_depth;
        } else if (c == target && !angle_depth && !paren_depth) {
            return i;
        }
    }
    return std::string::npos;
}

static size_t find_top_level_bound_colon(const std::string& str) {
    unsigned angle_depth = 0;
    unsigned paren_depth = 0;
    for (size_t i = 0; i < str.size(); ++i) {
        char c = str[i];
        if (c == '<' && paren_depth == 0) {
            ++angle_depth;
        } else if (c == '>' && paren_depth == 0 && angle_depth > 0) {
            --angle_depth;
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')' && paren_depth > 0) {
            --paren_depth;
        } else if (c == ':' && !angle_depth && !paren_depth) {
            bool scope_left = i && str[i - 1] == ':';
            bool scope_right = i + 1 < str.size() && str[i + 1] == ':';
            if (!scope_left && !scope_right) {
                return i;
            }
        }
    }
    return std::string::npos;
}

static bool string_contains_identifier(const std::string& str, const std::string& ident) {
    size_t pos = 0;
    while ((pos = str.find(ident, pos)) != std::string::npos) {
        bool left = !pos || !idchar(str[pos - 1]);
        size_t end = pos + ident.size();
        bool right = end == str.size() || !idchar(str[end]);
        if (left && right) {
            return true;
        }
        ++pos;
    }
    return false;
}

static int parse_parameterized_declaration(const std::string& src, std::string& base, strlist_t& params,
        strmap_t& defaults, strmap_t& bounds) {
    strlist_t args;
    int prc = parse_parameterized_type(src, base, args);
    if (prc <= 0) {
        return prc;
    }
    if (args.empty()) {
        error("parameterized declaration '%s' must declare at least one type parameter\n", src.c_str());
        return -1;
    }

    bool default_seen = false;
    for (std::string& arg : args) {
        std::string param = arg;
        std::string default_type;
        std::string bound_type;
        size_t eq = find_top_level_char(arg, '=');
        if (eq != std::string::npos) {
            param = arg.substr(0, eq);
            default_type = arg.substr(eq + 1);
            trim(default_type);
            if (default_type.empty()) {
                error("empty default type in parameterized declaration '%s'\n", src.c_str());
                return -1;
            }
        }

        size_t colon = find_top_level_bound_colon(param);
        if (colon != std::string::npos) {
            bound_type = param.substr(colon + 1);
            param = param.substr(0, colon);
            trim(bound_type);
            if (bound_type.empty()) {
                error("empty bound type in parameterized declaration '%s'\n", src.c_str());
                return -1;
            }
        }
        trim(param);
        if (param.empty()) {
            error("empty type parameter in parameterized declaration '%s'\n", src.c_str());
            return -1;
        }
        if (default_type.empty() && default_seen) {
            error("type parameter '%s' in declaration '%s' is missing a default type after an earlier type "
                "parameter declared one\n", param.c_str(), src.c_str());
            return -1;
        }
        if (!default_type.empty()) {
            default_seen = true;
            defaults[param] = default_type;
        }
        if (!bound_type.empty()) {
            bounds[param] = bound_type;
        }
        params.push_back(param);
    }
    for (const std::string& param : params) {
        strmap_t::const_iterator def = defaults.find(param);
        if (def != defaults.end()) {
            for (const std::string& other : params) {
                if (string_contains_identifier(def->second, other)) {
                    error("default type '%s' for type parameter '%s' in declaration '%s' references type parameter "
                        "'%s', which is not supported yet\n", def->second.c_str(), param.c_str(), src.c_str(),
                        other.c_str());
                    return -1;
                }
            }
        }
        strmap_t::const_iterator bound = bounds.find(param);
        if (bound != bounds.end()) {
            for (const std::string& other : params) {
                if (string_contains_identifier(bound->second, other)) {
                    error("bound type '%s' for type parameter '%s' in declaration '%s' references type parameter "
                        "'%s', which is not supported yet\n", bound->second.c_str(), param.c_str(), src.c_str(),
                        other.c_str());
                    return -1;
                }
            }
        }
    }
    return 1;
}

static int make_type_vec_expr(const strlist_t& args, std::string& expr) {
    expr = "[&]() { type_vec_t qpp_type_args; ";
    for (const std::string& arg : args) {
        std::string arg_expr;
        if (get_qore_type(arg, arg_expr)) {
            return -1;
        }
        expr += "qpp_type_args.push_back(";
        expr += arg_expr;
        expr += "); ";
    }
    expr += "return qpp_type_args; }()";
    return 0;
}

static std::string get_java_type_name(const std::string& type, const std::string& ns) {
    std::string t = type;
    if (t[0] == '*' || t[0] == '!') {
        t.erase(0, 1);
    }
    if (t.find("::") == std::string::npos) {
        t.insert(0, "::");
        t.insert(0, ns);
    }
    replace(t, "::", ".");
    t.insert(0, "qore.");
    return t;
}

static std::string get_java_type_name(const std::string& type) {
    return get_java_type_name(type, std::string("Qore"));
}

// takes into account quotes and @code @endcode
static void get_string_list2(strlist_t& l, const std::string& str, char separator = ',') {
    size_t start = 0, p = 0;
    int quote = 0;
    bool code = false;

    while (p < str.size()) {
        int c = str[p++];

        if (c == '@') {
            if (code) {
                if (!str.compare(p, 7, "endcode")) {
                    code = false;
                    p += 7;
                }
                continue;
            }
            if (!str.compare(p, 4, "code")) {
                code = true;
                p += 4;
            }
            continue;
        }
        if (code)
            continue;

        if (c == '\\') {
            ++p;
            continue;
        }

        if (c == '\'' || c == '\"') {
            if (quote == c)
                quote = 0;
            else if (!quote)
                quote = c;
            continue;
        }
        if (quote)
            continue;

        if (c == separator) {
            l.push_back(std::string(str, start, p - start - 1));
            start = p;
        }
    }
    l.push_back(std::string(str, start));

    //for (unsigned i = 0; i < l.size(); ++i)
    //   printf("DBG: list %u/%lu: %s\n", i, l.size(), l[i].c_str());
}

// Parse comma-separated subtypes while respecting nested angle brackets and parentheses
static void parseSubtypes(const std::string& str, std::vector<std::string>& subtypes) {
    int bracket_depth = 0;
    int paren_depth = 0;
    std::string current;

    for (size_t i = 0; i < str.size(); ++i) {
        char c = str[i];
        if (c == '<') {
            ++bracket_depth;
            current += c;
        } else if (c == '>') {
            --bracket_depth;
            current += c;
        } else if (c == '(') {
            ++paren_depth;
            current += c;
        } else if (c == ')') {
            --paren_depth;
            current += c;
        } else if (c == ',' && bracket_depth == 0 && paren_depth == 0) {
            trim(current);
            if (!current.empty()) {
                subtypes.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }
    trim(current);
    if (!current.empty()) {
        subtypes.push_back(current);
    }
}

static bool has_top_level_comma(const std::string& str) {
    int bracket_depth = 0;
    int paren_depth = 0;

    for (char c : str) {
        if (c == '<') {
            ++bracket_depth;
        } else if (c == '>') {
            --bracket_depth;
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')') {
            --paren_depth;
        } else if (c == ',' && bracket_depth == 0 && paren_depth == 0) {
            return true;
        }
    }

    return false;
}

static bool starts_with_keyword_bound(const std::string& str, const char* keyword) {
    size_t len = strlen(keyword);
    return str.size() > len && !str.compare(0, len, keyword) && whitespace(str[len]);
}

static int get_wildcard_type_expr(const std::string& qt, std::string& cppt) {
    std::string type = qt;
    trim(type);
    if (type.empty() || type[0] != '?') {
        return 0;
    }

    if (type == "?") {
        cppt = "qore_get_wildcard_type()";
        return 1;
    }

    std::string bound;
    const char* factory = nullptr;
    std::string rest(type, 1);
    trim(rest);
    if (starts_with_keyword_bound(rest, "extends")) {
        bound = rest.substr(7);
        factory = "qore_get_wildcard_extends_type";
    } else if (starts_with_keyword_bound(rest, "super")) {
        bound = rest.substr(5);
        factory = "qore_get_wildcard_super_type";
    } else {
        error("invalid wildcard type argument '%s'\n", qt.c_str());
        return -1;
    }
    trim(bound);
    if (bound.empty()) {
        error("wildcard type argument '%s' is missing a bound type\n", qt.c_str());
        return -1;
    }
    if (bound.find('?') != std::string::npos) {
        error("wildcard type argument '%s' cannot use another wildcard in its bound type\n", qt.c_str());
        return -1;
    }

    std::string bound_expr;
    if (get_qore_type(bound, bound_expr)) {
        return -1;
    }
    cppt = std::string(factory) + "(" + bound_expr + ")";
    return 1;
}

static int get_qore_type(const std::string& qt, std::string& cppt) {
    if (qt.empty()) {
        cppt = "nothingTypeInfo";
        return 0;
    }

    int wrc = get_wildcard_type_expr(qt, cppt);
    if (wrc) {
        return wrc < 0 ? -1 : 0;
    }

    bool context_dependent = qpp_type_contains_current_type_param(qt);
    strmap_t::iterator i = context_dependent ? tmap.end() : tmap.find(qt);
    if (i == tmap.end()) {
        std::string qc;
        bool on = qt[0] == '*';
        std::string value_type = on ? qt.substr(1) : qt;
        trim(value_type);
        size_t type_param_index;

        // see if it's a complex type
        if (qpp_current_type_param_index(qt, type_param_index)) {
            if (current_type_param_owner_kind == TypeParamOwnerKind::Class) {
                assert(!current_class_uc.empty());
                qc = "qore_get_type_parameter_type(QC_" + current_class_uc + ", "
                    + std::to_string(type_param_index) + ", \"" + value_type + "\", "
                    + (on ? "true" : "false") + ")";
            } else if (current_type_param_owner_kind == TypeParamOwnerKind::HashDecl) {
                assert(!current_hashdecl_owner_expr.empty());
                qc = current_hashdecl_owner_expr + "->getTypeParameterType("
                    + std::to_string(type_param_index) + ", \"" + value_type + "\", "
                    + (on ? "true" : "false") + ")";
            } else {
                assert(false);
            }
            log(LL_DEBUG, "registering type parameter return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 5, "hash<")) {
            // extract subtype name
            std::string subtype = qt.substr((on ? 6 : 5), qt.size() - (on ? 7 : 6));

            // cannot support complex hash types other than hashdecls yet
            if (has_top_level_comma(subtype)) {
                if (!subtype.compare(0, 7, "string,")) {
                    subtype.erase(0, 7);
                    trim(subtype);

                    // hash<string, auto> is equivalent to hash<auto>
                    if (subtype == "auto") {
                        qc = on ? "autoHashOrNothingTypeInfo" : "autoHashTypeInfo";
                    } else {
                        std::string subtype_qt;
                        get_qore_type(subtype, subtype_qt);

                        // generate type name
                        if (on)
                            qc = "qore_get_complex_hash_or_nothing_type(" + subtype_qt + ")";
                        else
                            qc = "qore_get_complex_hash_type(" + subtype_qt + ")";
                    }
                    log(LL_DEBUG, "registering complex hash return type '%s': '%s'\n", qt.c_str(), qc.c_str());
                } else {
                    error("unsupported complex hash type '%s'; only hash<string, T> is supported\n", qt.c_str());
                    return -1;
                }
            } else {
                if (subtype == "auto")
                    qc = on ? "autoHashOrNothingTypeInfo" : "autoHashTypeInfo";
                else {
                    std::string hbase;
                    strlist_t hargs;
                    int prc = parse_parameterized_type(subtype, hbase, hargs);
                    if (prc < 0) {
                        return -1;
                    }

                    std::string hname;
                    if (prc > 0) {
                        get_type_name(hname, hbase);
                        std::string type_vec;
                        if (make_type_vec_expr(hargs, type_vec)) {
                            return -1;
                        }
                        qc = "hashdecl" + hname + "->getTypeInfo(" + type_vec + ", "
                            + (on ? "true" : "false") + ")";
                    } else {
                        get_type_name(hname, subtype);
                        qc = "hashdecl" + hname + "->getTypeInfo(" + (on ? "true" : "false") + ")";
                    }
                    log(LL_DEBUG, "registering hashdecl return type '%s': '%s'\n", qt.c_str(), qc.c_str());
                }
            }
        } else if (!qt.compare(on ? 1 : 0, 5, "list<")) {
            // extract subtype name - supports nested complex types like list<hash<string, int>>
            std::string subtype = qt.substr((on ? 6 : 5), qt.size() - (on ? 7 : 6));

            std::string subtype_qt;
            get_qore_type(subtype, subtype_qt);

            // generate type name
            if (subtype == "auto")
                qc = on ? "autoListOrNothingTypeInfo" : "autoListTypeInfo";
            else {
                if (on)
                    qc = "qore_get_complex_list_or_nothing_type(" + subtype_qt + ")";
                else
                    qc = "qore_get_complex_list_type(" + subtype_qt + ")";
            }
            log(LL_DEBUG, "registering complex list return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 9, "softlist<")) {
            // extract subtype name - supports nested complex types like softlist<hash<string, int>>
            std::string subtype = qt.substr((on ? 10 : 9), qt.size() - (on ? 11 : 10));

            std::string subtype_qt;
            get_qore_type(subtype, subtype_qt);

            // generate type name
            // generate type name
            if (subtype == "auto")
                qc = on ? "softAutoListOrNothingTypeInfo" : "softAutoListTypeInfo";
            else {
                if (on)
                    qc = "qore_get_complex_softlist_or_nothing_type(" + subtype_qt + ")";
                else
                    qc = "qore_get_complex_softlist_type(" + subtype_qt + ")";
            }
            log(LL_DEBUG, "registering complex softlist return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 10, "reference<")) {
            // extract subtype name - supports nested complex types like reference<hash<string, int>>
            std::string subtype = qt.substr((on ? 11 : 10), qt.size() - (on ? 12 : 11));

            std::string subtype_qt;
            get_qore_type(subtype, subtype_qt);

            // generate type name
            if (on)
                qc = "qore_get_complex_reference_or_nothing_type(" + subtype_qt + ")";
            else
                qc = "qore_get_complex_reference_type(" + subtype_qt + ")";
            log(LL_DEBUG, "registering complex reference return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 5, "date<")) {
            // extract subtype name
            std::string subtype = qt.substr((on ? 6 : 5), qt.size() - (on ? 7 : 6));
            if (subtype == "absolute") {
                qc = on ? "dateAbsoluteOrNothingTypeInfo" : "dateAbsoluteTypeInfo";
            } else if (subtype == "relative") {
                qc = on ? "dateRelativeOrNothingTypeInfo" : "dateRelativeTypeInfo";
            } else {
                error("unsupported date subtype '%s' in '%s'\n", subtype.c_str(), qt.c_str());
                return -1;
            }
            log(LL_DEBUG, "registering date subtype return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 6, "union<")) {
            // extract subtypes: union<type1, type2, ...>
            std::string subtypes_str = qt.substr((on ? 7 : 6), qt.size() - (on ? 8 : 7));

            std::vector<std::string> subtypes;
            parseSubtypes(subtypes_str, subtypes);

            if (subtypes.size() < 2) {
                error("union type requires at least 2 member types: '%s'\n", qt.c_str());
                return -1;
            }

            // Generate type_vec_t initialization - build element by element for GCC 15
            std::string type_vec = "[&]() { type_vec_t v; ";
            for (size_t j = 0; j < subtypes.size(); ++j) {
                std::string subtype_qt;
                get_qore_type(subtypes[j], subtype_qt);
                type_vec += "v.push_back(" + subtype_qt + "); ";
            }
            type_vec += "return v; }()";

            if (on) {
                qc = "qore_get_union_or_nothing_type(" + type_vec + ")";
            } else {
                qc = "qore_get_union_type(" + type_vec + ")";
            }
            log(LL_DEBUG, "registering union return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 5, "code<")) {
            // extract signature: code<ReturnType(ParamTypes...)>
            std::string sig = qt.substr((on ? 6 : 5), qt.size() - (on ? 7 : 6));

            // Find opening paren for params (handle nested types in return type)
            int bracket_depth = 0;
            size_t paren_pos = std::string::npos;
            for (size_t j = 0; j < sig.size(); ++j) {
                if (sig[j] == '<') {
                    ++bracket_depth;
                } else if (sig[j] == '>') {
                    --bracket_depth;
                } else if (sig[j] == '(' && bracket_depth == 0) {
                    paren_pos = j;
                    break;
                }
            }

            if (paren_pos == std::string::npos) {
                error("invalid code type '%s': missing '('\n", qt.c_str());
                return -1;
            }

            // Extract return type and param types
            std::string ret_type = sig.substr(0, paren_pos);
            trim(ret_type);
            std::string params_str = sig.substr(paren_pos + 1, sig.size() - paren_pos - 2);
            trim(params_str);

            // Check for varargs
            bool has_varargs = false;
            if (params_str.size() >= 3 && params_str.substr(params_str.size() - 3) == "...") {
                has_varargs = true;
                params_str = params_str.substr(0, params_str.size() - 3);
                trim(params_str);
                if (!params_str.empty() && params_str.back() == ',') {
                    params_str.pop_back();
                    trim(params_str);
                }
            }

            // Get return type
            std::string ret_type_qt;
            if (ret_type.empty() || ret_type == "nothing") {
                ret_type_qt = "nothingTypeInfo";
            } else {
                get_qore_type(ret_type, ret_type_qt);
            }

            // Parse param types - build element by element for GCC 15
            std::string params_vec = "[&]() { type_vec_t v; ";
            if (!params_str.empty()) {
                std::vector<std::string> param_types;
                parseSubtypes(params_str, param_types);
                for (size_t j = 0; j < param_types.size(); ++j) {
                    std::string param_qt;
                    get_qore_type(param_types[j], param_qt);
                    params_vec += "v.push_back(" + param_qt + "); ";
                }
            }
            params_vec += "return v; }()";

            if (on) {
                qc = "qore_get_complex_code_or_nothing_type(" + ret_type_qt + ", " + params_vec +
                     ", " + (has_varargs ? "true" : "false") + ")";
            } else {
                qc = "qore_get_complex_code_type(" + ret_type_qt + ", " + params_vec +
                     ", " + (has_varargs ? "true" : "false") + ")";
            }
            log(LL_DEBUG, "registering code return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else if (!qt.compare(on ? 1 : 0, 5, "enum<")) {
            // extract enum name: enum<EnumName> or enum<Ns::EnumName>
            std::string enum_name = qt.substr((on ? 6 : 5), qt.size() - (on ? 7 : 6));

            // Handle namespaced enums (Ns::EnumName -> EnumName for variable name)
            std::string var_name = enum_name;
            size_t j = var_name.rfind(':');
            if (j != std::string::npos) {
                var_name.erase(0, j + 1);
            }

            qc = "enum" + var_name + "->getTypeInfo(" + (on ? "true" : "false") + ")";
            log(LL_DEBUG, "registering enum return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        } else {
            std::string pbase;
            strlist_t pargs;
            int prc = parse_parameterized_type(value_type, pbase, pargs);
            if (prc < 0) {
                return -1;
            }
            if (prc > 0) {
                std::string class_name;
                get_type_name(class_name, pbase);
                qore_toupper(class_name);

                std::string type_vec;
                if (make_type_vec_expr(pargs, type_vec)) {
                    return -1;
                }

                qc = "QC_" + class_name + "->getTypeInfo(" + type_vec + ", " + (on ? "true" : "false") + ")";
                log(LL_DEBUG, "registering parameterized class return type '%s': '%s'\n", qt.c_str(), qc.c_str());
            } else {
                // assume a Qore object of the given class
                get_type_name(qc, qt);
                // anything else is not a type: it must not be written as a class reference (qore#7956)
                if (qc.empty() || std::find_if(qc.begin(), qc.end(), [](char c) { return !idchar(c); }) != qc.end()) {
                    error("invalid type '%s'\n", qt.c_str());
                    return -1;
                }
                qore_toupper(qc);
                qc = "QC_" + qc;
                qc += on ? "->getOrNothingTypeInfo()" : "->getTypeInfo()";
            }
        }
        log(LL_DEBUG, "registering reference return type '%s': '%s'\n", qt.c_str(), qc.c_str());
        if (context_dependent) {
            cppt = qc;
        } else {
            oset.insert(qt);
            tmap[qt] = qc;
            cppt = tmap[qt];
        }
    } else
        cppt = i->second;
    return 0;
}

static bool is_object(const std::string& qt) {
    return !qt.empty() && (oset.find(qt) != oset.end()
                           || tmap.find(qt) == tmap.end());
}

// reads until one of the given characters is encountered and returns the character read, returns -1 for EOF
int read_until_chars(const char* fileName, unsigned& lineNumber, std::string& str, FILE* fp, const char* chrs) {
    int c;
    while (true) {
        c = fgetc(fp);
        if (c == EOF) {
            error("%s: premature EOF on line %d\n", fileName, lineNumber);
            return -1;
        }
        if (c == '\n')
            ++lineNumber;
        if (strchr(chrs, c))
            break;
    }
    return c;
}

int read_until_close(const char* fileName, unsigned& lineNumber, std::string& str, FILE* fp, int cchar = '}') {
    int quote = 0;

    // curly bracket count
    unsigned bc = 1;

    bool backquote = false;
    bool line_comment = false;
    // current character
    int c = 0;
    // last character read
    int last;

    while (true) {
        last = c;
        c = fgetc(fp);
        if (c == EOF) {
            error("%s: premature EOF on line %d\n", fileName, lineNumber);
            return -1;
        }

        str += c;

        if (backquote == true) {
            backquote = false;
            continue;
        }

        if (c == '\n') {
            ++lineNumber;
            line_comment = false;
            continue;
        }

        if (line_comment)
            continue;

        if (c == '"' || c == '\'') {
            log(LL_DEBUG, "found %c on line %d (quote: %c %d)\n", c, lineNumber, quote ? quote : 'x', quote);
            if (quote == c)
                quote = 0;
            else if (!quote)
                quote = c;
            continue;
        }

        if (quote) {
            if (c == '\\')
                backquote = true;
            continue;
        }

        if (c == '/' && last == '/') {
            line_comment = true;
            continue;
        }

        if (cchar == '}' && c == '{') {
            log(LL_DEBUG, "found '{' on line %d (bc: %d)\n", lineNumber, bc);
            ++bc;
            continue;
        }

        if (c == cchar) {
            log(LL_DEBUG, "found '%c' on line %d (bc: %d)\n", cchar, lineNumber, bc);
            if (!--bc)
                break;
        }
    }

    return 0;
}

static void add_init_code(FILE* fp) {
    if (initcode.empty())
        return;

    fprintf(fp, "\n    // initialization code added by qppinit\n    %s", initcode.c_str());
    initcode.clear();
}

//! creates a directory unless it exists
/** @return 0 for OK, -1 for error; an error has been reported in that case
*/
static int make_dir(const std::string& path) {
    struct stat sb;
    if (!stat(path.c_str(), &sb)) {
        return 0;
    }
#if defined _MSC_VER || ((defined _WIN32 || defined __WIN32__) && ! defined __CYGWIN__)
    if (mkdir(path.c_str())) {
#else
    if (mkdir(path.c_str(), 0755)) {
#endif
        // ignore EEXIST: with a parallel build this can happen normally
        if (errno != EEXIST) {
            error("mkdir '%s': %s\n", path.c_str(), strerror(errno));
            return -1;
        }
    }
    return 0;
}

//! opens the Java output file for a class
/** The file is created in a directory for its package below the Java output directory; the working directory is not
    changed, since the other output file names can be relative to it

    @return the open file, or nullptr if it cannot be created; an error has been reported in that case
*/
static std::unique_ptr<OutputFile> get_java_file(const std::string& ns, const std::string& name, std::string& pkg) {
    // open class file
    strlist_t dirvec = { "qore" };
    // convert namespace to package
    pkg = ns;
    if (ns.empty()) {
        pkg = "Qore";
        dirvec.push_back("Qore");
    } else {
        get_string_list(dirvec, pkg, "::");
        replace(pkg, "::", ".");
    }

    // start in root java output dir
    std::string dir = opts.javadoc_fn;
    if (make_dir(dir)) {
        return nullptr;
    }

    //printf("dir: '%s' pkg: '%s'\n", opts.javadoc_fn.c_str(), pkg.c_str());
    for (auto& i : dirvec) {
        dir += "/";
        dir += i;
        if (make_dir(dir)) {
            return nullptr;
        }
    }

    std::string fn = dir + "/" + name + ".java";
    std::unique_ptr<OutputFile> fp(new OutputFile(fn, "w"));
    if (!*fp) {
        return nullptr;
    }
    return fp;
}

#define T_INT        0
#define T_FLOAT      1
#define T_STRING     2
#define T_BOOL       3
#define T_HASH       4
#define T_BIN        5
#define T_FUNC       6
#define T_RELDATE    7
#define T_QORE       8
#define T_OTHER      9
#define T_CSTRING   10
// Builtins resolved in the running library: qore_runtime(value, compiled_define) or qore_domain(value, domain).
#define T_QORE_RUNTIME 11
#define T_QORE_DOMAIN  12

static int get_val_type(const std::string& str) {
    if (!str.empty()) {
        size_t lc = str.size() - 1;
        if ((str[0] == '"' && str[lc] == '"')
            || (str[0] == '\'' && str[lc] == '\''))
            return T_STRING;
        if (str[0] == '(' && str[lc] == ')')
            return T_HASH;
        if (str[0] == '<' && str[lc] == '>')
            return T_BIN;
        if (str[0] == '{') {
            size_t i = str.find('}');
            if (i == std::string::npos)
                return T_OTHER;
            std::string ns(str, i + 1);
            return get_val_type(ns);
        }
        if (!str.compare(0, 4, "str(") && str[lc] == ')')
            return T_CSTRING;
        if (!str.compare(0, 5, "bool(") && str[lc] == ')')
            return T_BOOL;
        if (!str.compare(0, 5, "qore(") && str[lc] == ')')
            return T_QORE;
        if (!str.compare(0, 13, "qore_runtime(") && str[lc] == ')')
            return T_QORE_RUNTIME;
        if (!str.compare(0, 12, "qore_domain(") && str[lc] == ')')
            return T_QORE_DOMAIN;
        if (!str.compare(0, 2, "0x"))
            return T_INT;
    }

    bool pint = false,          // has integers
        pucus = false,          // has uppercase and/or underscore chars
        pdec = false,           // has a decimal point
        poth = false,           // has other chars
        ptrrd = false;          // is an integer with trailing relative date chars

    size_t start = 0;
    if (str[0] == '-') {
        start = 1;
        pint = true;
    }
    for (size_t i = start, e = str.size(); i != e; ++i) {
        char c = str[i];
        if (!pucus && pint && !pdec && !poth && (c == 'm' || c == 's'))
            ptrrd = true;
        else {
            if (ptrrd)
                ptrrd = false;

            if (qore_isdigit(c))
                pint = true;
            else if (qore_isupper(c) || c == '_' || (i != start && qore_islower(c)))
                pucus = true;
            else if (c == '.')
                pdec = true;
            else
                poth = true;
        }
    }

    if (ptrrd)
        return T_RELDATE;
    if (poth)
        return T_OTHER;
    if (pdec)
        return pint && !pucus ? T_FLOAT : T_OTHER;
    if (pucus || pint)
        return T_INT;
    return T_OTHER;
}

static int get_dox_value(const std::string& qv, std::string& v) {
    if (qv[0] == '{') {
        size_t i = qv.find('}', 1);
        if (i == std::string::npos) {
            error("cannot find end of doc text\n");
            return -1;
        }

        v.assign(qv, 1, i - 1);
        return 0;
    }

    v = qv;
    return 0;
}

static int get_qore_value(const std::string& qv, std::string& v, const char* cname = nullptr, const char** prefix = nullptr, bool force_node = false) {
    if (qv[0] == '{') {
        size_t i = qv.find('}', 1);
        if (i == std::string::npos) {
            error("cannot find end of doc text\n");
            return -1;
        }

        std::string tmp(qv, i + 1);
        return get_qore_value(tmp, v, cname, prefix, force_node);
    }

    {
        strmap_t& vmap = force_node ? simple_valmap : valmap;
        strmap_t::iterator i = vmap.find(qv);
        if (i != vmap.end()) {
            v = i->second;
            return 0;
        }
    }

    int t = get_val_type(qv);
    switch (t) {
        case T_RELDATE: {
            int val = atoi(qv.c_str());
            size_t len = qv.size();
            char lc = qv[len - 1];
            if (force_node) {
                v = "QoreSimpleValue(";
            }
            v += "DateTimeNode::makeRelative(0, 0, 0, 0, ";
            if (qv[len - 2] == 'm' && lc == 's') {
                v += "0, 0, ";
                char buf[20];
                snprintf(buf, sizeof(buf), "%d", val * 1000);
                v += buf;
            } else {
                char buf[20];
                snprintf(buf, sizeof(buf), "%d", val);
                if (lc == 's') {
                    v += "0, ";
                    v += buf;
                    v += ", 0";
                }
                else if (lc == 'm') {
                    v += buf;
                    v += ", 0, 0";
                }
                else {
                    error("cannot interpret relative date/time value '%s'\n", qv.c_str());
                    return -1;
                }
            }
            v += ")";
            if (force_node) {
                v += ")";
            }

            return 0;
        }

        case T_INT: {
            if (force_node) {
                v = "QoreSimpleValue";
            }
            v += "((int64)";
            v += qv;
            v += ")";
            return 0;
        }

        case T_FLOAT: {
            if (force_node) {
                v = "QoreSimpleValue";
            }
            v += "((double)";
            v += qv;
            v += ")";
            return 0;
        }

        case T_STRING: {
            if (force_node) {
                v = "QoreSimpleValue(";
            }
            v += "new QoreStringNode(";
            v += qv;
            v += ")";
            if (force_node) {
                v += ")";
            }
            return 0;
        }

        case T_CSTRING: {
            if (force_node) {
                v = "QoreSimpleValue(";
            }
            v += "new QoreStringNode(";
            v.append(qv, 4, qv.size() - 5);
            v += ")";
            if (force_node) {
                v += ")";
            }
            return 0;
        }

        case T_BOOL: {
            if (force_node) {
                v = "QoreSimpleValue";
            }
            v += "((bool)";
            v.append(qv, 5, qv.size() - 6);
            v += ")";
            return 0;
        }

        case T_QORE: {
            if (force_node) {
                v = "QoreSimpleValue(";
                v.append(qv, 4, qv.size() - 4);
                v += ")";
            }
            else {
                v.assign(qv, 4, qv.size() - 4);
            }
            return 0;
        }

        case T_QORE_DOMAIN:
        case T_QORE_RUNTIME: {
            if (force_node || !cname) {
                error("a runtime or domain-qualified constant can only be declared as a constant\n");
                return -1;
            }
            v.assign(qv, qv.find('('), std::string::npos);
            return 0;
        }

        case T_BIN: {
            if (!cname) {
                error("cannot create a binary object for a non-constant value\n");
                return -1;
            }
            assert(!force_node);
            assert(prefix);
            (*prefix) = "bin";

            v = "BinaryNode* bin_";
            v += cname;
            v += " = new BinaryNode;\n    bin_";
            v += cname;
            v += "->append(\"";

            for (unsigned i = 1; i < qv.size() - 1; ++i) {
                v += "\\x";
                v += qv[i];
                v += qv[++i];
            }
            v += "\", ";
            char buf[20];
            snprintf(buf, sizeof(buf), "%ld", (long)(qv.size() / 2 - 1));
            v += buf;
            v += ");\n";
            return 0;
        }

        case T_HASH: {
            if (!cname) {
                error("cannot create a hash for a non-constant value\n");
                return -1;
            }
            assert(!force_node);
            assert(prefix);
            (*prefix) = "hash";

            v = "QoreHashNode* hash_";
            v += cname;
            v += " = new QoreHashNode(autoTypeInfo);\n";

            std::string hv(qv, 1, qv.size() - 2);

            strlist_t l;
            get_string_list2(l, hv, ',');

            for (unsigned i = 0; i < l.size(); ++i) {
                std::string& str = l[i];
                trim(str);
                if (str.empty())
                    continue;
                size_t sep = str.find(':');
                if (sep == std::string::npos) {
                    error("cannot find ':' in hash line: '%s' (line %d)\n", str.c_str(), i);
                    return -1;
                }
                std::string key(str, 0, sep);
                trim(key);
                if (key.empty()) {
                    error("hash key is empty\n");
                    return -1;
                }

                if (key[0] == '"') {
                    if (key[key.size() - 1] != '"') {
                        error("missing end quote in hash key '%s'\n", key.c_str());
                        return -1;
                    }
                } else {
                    key.insert(0, "MAKE_STRING_FROM_SYMBOL(");
                    key += ")";
                }

                std::string value(str, sep + 1);
                trim(value);
                std::string qoreval;
                if (get_qore_value(value, qoreval))
                    return -1;

                v += "    hash_";
                v += cname;
                v += "->setKeyValue(" + key + ", " + qoreval + ", 0);\n";
            }
            return 0;
        }
    }

    {
        strmap_t::iterator i = qppval.find(qv);
        if (i != qppval.end()) {
            if (force_node) {
                v = "QoreSimpleValue(";
            }
            v += i->second;
            if (force_node) {
                v += ")";
            }
            return 0;
        }
    }

    error("could not match qore value '%s' to a c++ value\n", qv.c_str());
    return -1;
}

int dom_get(strlist_t& dom, const std::string& str) {
    get_string_list(dom, str);
    for (strlist_t::iterator di = dom.begin(), e = dom.end(); di != e; ++di) {
        qore_toupper(*di);
        if (dmap.find(*di) == dmap.end() && dnmap.find(*di) == dnmap.end()) {
            error("unknown domain code: '%s'; domains must be listed separated by commas and without the QDOM_ prefix\n", (*di).c_str());
            return -1;
        }
    }
    return 0;
}

static void dom_output_cpp(FILE* fp, const strlist_t& dom) {
    if (dom.empty()) {
        fputs("QDOM_DEFAULT", fp);
        return;
    }

    for (strlist_t::const_iterator i = dom.begin(), e = dom.end(); i != e; ++i) {
        if (i != dom.begin())
            fputc('|', fp);
        fprintf(fp, "QDOM_%s", (*i).c_str());
    }
}

int flags_get(strlist_t& flags, const std::string& str) {
    get_string_list(flags, str);
    for (strlist_t::iterator fi = flags.begin(), e = flags.end(); fi != e; ++fi) {
        qore_toupper(*fi);
        if (fset.find(*fi) == fset.end()) {
            error("unknown code flag: '%s'; code flags must be listed separated by commas and without the QCF_ prefix\n", (*fi).c_str());
            return -1;
        }
    }
    return 0;
}

//! Returns true if \a flags contains the given flag name
static bool flags_contains(const strlist_t& flags, const char* name) {
    for (strlist_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
        if (*i == name) {
            return true;
        }
    }
    return false;
}

//! Returns true if \a flags asserts determinism (directly or through a composite)
static bool flags_assert_determinism(const strlist_t& flags) {
    for (strlist_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
        if (*i == "DETERMINISTIC" || *i == "PURE" || *i == "TOTAL") {
            return true;
        }
    }
    return false;
}

//! Verifies that a variant claiming QCF_DETERMINISTIC can actually satisfy it
/** QCF_CONSTANT decayed into a contract that nothing checked and that a large fraction of
    declarations violated; QCF_DETERMINISTIC is the flag optimizers are permitted to fold on, so it
    is checked here at build time.  Only the determinism clause is machine-checkable: an absolute
    nothrow guarantee is unsatisfiable in %Qore (the shared call-setup path can raise
    STACK-LIMIT-EXCEEDED before the callee runs), and side-effect freedom is review-gated.

    The check is conservative and keyed on evidence in the declaration itself: a functional domain
    that by definition reads mutable state outside the arguments, or a call to a known
    non-deterministic primitive in the body.
*/
static int check_determinism_flags(const strlist_t& flags, const strlist_t& dom, const std::string& code,
        const char* what, const std::string& name) {
    // QCF_HOST_PORTABLE is the strictly stronger claim - bit-identical on every conforming host,
    // not merely repeatable on this one - so claiming it without QCF_DETERMINISTIC is incoherent
    if (flags_contains(flags, "HOST_PORTABLE") && !flags_assert_determinism(flags)) {
        error("%s %s() declares QCF_HOST_PORTABLE without QCF_DETERMINISTIC (directly or through a "
            "composite); a result cannot be identical across hosts unless it is first a function "
            "of the arguments alone\n", what, name.c_str());
        return -1;
    }

    if (!flags_assert_determinism(flags)) {
        return 0;
    }

    // domains that by definition read mutable state outside the arguments
    static const char* nondet_dom[] = {
        "PROCESS", "NETWORK", "EXTERNAL_PROCESS", "FILESYSTEM", "DATABASE", "TERMINAL_IO",
        "EXTERNAL_INFO", "THREAD_INFO", "LOCALE_CONTROL", "GUI", "DEBUGGER", "REFLECTION", nullptr
    };
    for (strlist_t::const_iterator i = dom.begin(), e = dom.end(); i != e; ++i) {
        for (unsigned j = 0; nondet_dom[j]; ++j) {
            if (*i == nondet_dom[j]) {
                error("%s %s() declares QCF_DETERMINISTIC (or a composite including it) but also "
                    "dom=%s; a variant reading mutable state outside its arguments is not "
                    "deterministic and must not be folded\n", what, name.c_str(), i->c_str());
                return -1;
            }
        }
    }

    // calls to primitives whose result is not a function of the arguments
    static const char* nondet_call[] = {
        "gettimeofday", "clock_gettime", "clock_get_time", "arc4random", "drand48", "srand",
        "getpid(", "getppid(", "gettid(", "getenv(", "localtime", "gmtime", "q_gettime",
        "random()", "rand()", "time(", nullptr
    };
    for (unsigned j = 0; nondet_call[j]; ++j) {
        if (code.find(nondet_call[j]) != std::string::npos) {
            error("%s %s() declares QCF_DETERMINISTIC (or a composite including it) but calls "
                "'%s'; its result is not a function of its arguments and it must not be folded\n",
                what, name.c_str(), nondet_call[j]);
            return -1;
        }
    }

    return 0;
}

static void flags_output_cpp(FILE* fp, const strlist_t& flags, bool uses_extra_args) {
    if (flags.empty()) {
        fputs(uses_extra_args ? "QCF_USES_EXTRA_ARGS" : "QCF_NO_FLAGS", fp);
        return;
    }

    for (strlist_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
        if (i != flags.begin())
            fputc('|', fp);
        fprintf(fp, "QCF_%s", (*i).c_str());
    }
    if (uses_extra_args)
        fputs("|QCF_USES_EXTRA_ARGS", fp);
}

// source file currently being processed; used for documentation table diagnostics
static const char* table_diag_file = nullptr;
// line number in table_diag_file of the first line of the buffer being processed; 0 if unknown
static unsigned table_diag_base_line = 0;
// number of documentation table issues found
static unsigned table_issues = 0;

// reports a documentation table issue; see design/doc-tables.md
/** @param line the 1-based line offset of the offending line in the buffer being processed, or 0 if
    unknown
    @param row the text of the offending row (reported when no line number is available)
*/
static void table_issue(size_t line, const std::string& row, const char* fmt, ...) {
    std::string buf;
    va_list args;

    while (true) {
        va_start(args, fmt);
        int rc = my_vsprintf(buf, fmt, args);
        va_end(args);
        if (!rc) {
            break;
        }
    }

    ++table_issues;

    std::string loc = table_diag_file ? table_diag_file : "<doc comment>";
    if (table_diag_base_line && line) {
        loc += ":" + std::to_string(table_diag_base_line + line - 1);
    }

    if (opts.table_strict) {
        error("%s: doc table: %s\n", loc.c_str(), buf.c_str());
    } else {
        warning("%s: doc table: %s\n", loc.c_str(), buf.c_str());
    }
    if (!table_diag_base_line || !line) {
        fprintf(stderr, "    row: |%s\n", row.c_str());
    }
}

// splits a documentation table row into cells
/** the rules implemented here must stay in sync with Qdx::DocumentTableHelper::getCells() in
    qlib/Qdx.qm; see design/doc-tables.md:
    - a backslash escapes the following character, so \c "\\|" is a literal pipe in cell text
    - text between \c "@code" and \c "@endcode" is not scanned for delimiters
    - text in double quotes is not scanned for delimiters
    - any other \c "|" separates two cells
*/
static void get_table_cells(strlist_t& l, const std::string& str) {
    size_t start = 0, p = 0;
    bool quote = false;
    bool code = false;

    while (p < str.size()) {
        int c = str[p++];

        if (c == '@') {
            if (code) {
                if (!str.compare(p, 7, "endcode")) {
                    code = false;
                    p += 7;
                }
                continue;
            }
            if (!str.compare(p, 4, "code")) {
                code = true;
                p += 4;
            }
            continue;
        }
        if (code) {
            continue;
        }

        if (c == '\\') {
            ++p;
            continue;
        }

        if (c == '"') {
            quote = !quote;
            continue;
        }
        if (quote) {
            continue;
        }

        if (c == '|') {
            l.push_back(std::string(str, start, p - start - 1));
            start = p;
        }
    }
    l.push_back(std::string(str, start));
}

// returns true if the row is a Markdown column-alignment row (ex: "---|---")
static bool is_markdown_separator_row(const std::string& row) {
    bool has_dash = false;
    for (size_t i = 0, e = row.size(); i < e; ++i) {
        char c = row[i];
        if (c == '-') {
            has_dash = true;
            continue;
        }
        if (c != '|' && c != ':' && c != '+' && c != ' ' && c != '\t' && c != '\r') {
            return false;
        }
    }
    return has_dash;
}

// validates all documentation tables in the given buffer
/** run before any table is converted, so that reported line numbers refer to the source text; the
    table recognition implemented here mirrors process_comment() exactly: a table starts at a line
    whose first non-whitespace text is \c "|!" and continues for as long as lines start with
    \c "|"

    @param buf the unmodified comment or file text
*/
static void check_tables(const std::string& buf) {
    bool code = false;
    bool in_table = false;
    size_t header_cells = 0;
    size_t line = 1;

    for (size_t i = 0; i < buf.size();) {
        // read one logical line, joining '\' line continuations as the converter does
        std::string l;
        size_t first_line = line;
        while (true) {
            size_t eol = buf.find('\n', i);
            std::string phys(buf, i, eol == std::string::npos ? std::string::npos : eol - i);
            i = eol == std::string::npos ? buf.size() : eol + 1;
            ++line;
            if (!phys.empty() && phys[phys.size() - 1] == '\\') {
                phys.erase(phys.size() - 1);
                l += phys;
                if (eol == std::string::npos) {
                    break;
                }
                continue;
            }
            l += phys;
            break;
        }

        if (l.find("@code") != std::string::npos || l.find("@verbatim") != std::string::npos) {
            code = true;
        }
        if (l.find("@endcode") != std::string::npos || l.find("@endverbatim") != std::string::npos) {
            code = false;
            continue;
        }
        if (code) {
            continue;
        }

        // strip the leading whitespace and any C-comment continuation marker
        size_t p = l.find_first_not_of(" \t*");
        if (p == std::string::npos || l[p] != '|') {
            in_table = false;
            continue;
        }

        bool header = l[p + 1] == '!';
        std::string row(l, p + 1);

        if (header) {
            in_table = true;
        } else if (!in_table) {
            table_issue(first_line, row, "line starts with '|' but is not part of a table; a "
                "Qore table is only recognized when its header row starts with '|!'");
            continue;
        }

        if (is_markdown_separator_row(row)) {
            table_issue(first_line, row, "Markdown column-alignment row in a Qore table; delete "
                "it and mark header cells with '|!' instead");
            continue;
        }

        // a trailing delimiter emits a spurious empty final cell
        size_t end = row.find_last_not_of(" \t\r");
        if (end != std::string::npos && row[end] == '|' && (!end || row[end - 1] != '\\')) {
            table_issue(first_line, row, "row ends with '|'; the Qore table format has no "
                "trailing delimiter, so an empty final cell is emitted");
        }

        strlist_t sl;
        get_table_cells(sl, row);
        if (header) {
            header_cells = sl.size();
        } else if (sl.size() != header_cells) {
            table_issue(first_line, row, "row has %lu cells but the header row has %lu; escape "
                "literal delimiters in cell text as \"\\|\"", (unsigned long)sl.size(),
                (unsigned long)header_cells);
        }
    }
}

static void doRow(strlist_t& sl, std::string& tstr) {
    tstr += "    <tr>\n";
    for (unsigned k = 0; k < sl.size(); ++k) {
        tstr += "        ";
        if (sl[k][0] == '!') {
            sl[k].erase(0, 1);
            tstr += "<td class=\"qore\"><b>" + sl[k] + "</b></td>\n";
        }
        else
            tstr += "<td>" + sl[k] + "</td>\n";
    }
    tstr += "    </tr>\n";
}

static size_t justify_start(std::string& str) {
    // find start of long comment
    size_t start = str.find("/**");
    if (start == std::string::npos)
        return start;

    start += 3;

    // erase all whitespace between the open comment marker and the content of the comment
    if (str[start] == ' ')
        ++start;
    size_t be = start;
    while (true) {
        char c = str[be];
        if (c == ' ' || c == '\n' || c == '\t') {
            ++be;
            continue;
        }
        break;
    }
    if (be != start)
        str.erase(start, be - start);

    return start;
}

//! returns the position in the long comment where qpp inserts its generated paragraphs
/** @param where the source location and name of the declaration, for diagnostics

    @return the insertion position, or std::string::npos if there is no long comment
*/
static size_t find_start(std::string& str, const std::string& where) {
    // find start of long comment and justify text in comment
    size_t start = justify_start(str);
    if (start == std::string::npos)
        return start;

    size_t lc_start = start;

    size_t i = str.find("@par Platform Availability", start);
    if (i != std::string::npos) {
        // the generated paragraphs are still added, at the start of the long comment, so this is only a warning
        start = str.find('\n', i);
        if (start == std::string::npos) {
            warning("%s: cannot find the end of the Platform Availability paragraph; the generated documentation "
                "is inserted at the start of the long comment instead\n", where.c_str());
            return lc_start;
        }
        start = str.find('\n', start + 1);
        if (start == std::string::npos) {
            warning("%s: cannot find the end of the Platform Availability paragraph; the generated documentation "
                "is inserted at the start of the long comment instead\n", where.c_str());
            return lc_start;
        }
        str.insert(start + 1, "\n    ");
        return start + 5;
    }
    i = str.find("@par", start);
    if (i == std::string::npos)
        return start;
    // find the beginning of the line if possible
    i = str.find_last_of('\n', i);
    if (i == std::string::npos || i < lc_start) {
        str.insert(lc_start, "    ");
        return lc_start;
    }
    str.insert(i + 1, "\n    ");
    return i + 5;
}

static void process_comment(std::string& buf) {
    // validate tables before any conversion, so diagnostics can refer to the source text
    check_tables(buf);

    size_t start = 0;

    // edit references to pseudo-methods
    while (true) {
        size_t i = buf.find(">::", start);
        if (i == std::string::npos || !i)
            break;

        start = i + 1;
        size_t j = buf.find_last_of('<', i - 1);
        if (j == std::string::npos)
            continue;

        size_t l = (i - j);
        if (l > 20 || l < 4)
            continue;

        buf.replace(i, 1, "zzz9");
        buf.replace(j, 1, "Qore::zzz8");
    }

    start = 0;
    while (true) {
        size_t i = buf.find("|!", start);
        log(LL_DEBUG, "serialize_dox_comment() looking for |! i: %lu\n", i);
        if (i == std::string::npos)
            break;

        size_t start = i;

        size_t end = 0;

        i += 1;
        std::string str;
        // closure to get one line, allowing for line continuations with '\' in the last position
        auto get_line = [&]() {
            str.clear();
            // find end of line
            size_t j = buf.find('\n', i);
            if (j == std::string::npos) {
                return false;
            }
            while (true) {
                end = j;
                if (buf[j - 1] != '\\') {
                    str.append(buf, i, j - i);
                    i = j + 1;
                    break;
                }
                str.append(buf, i, j - i - 1);
                i = j + 1;
                end = j;
                j = buf.find('\n', i);
                if (j == std::string::npos) {
                    break;
                }
            }
            return true;
        };

        if (!get_line()) {
            break;
        }

        std::string tstr = "@htmlonly <style><!-- td.qore { background-color: #a11b58; color: white; } --></style> @endhtmlonly\n    <table>\n";

        while (true) {
            strlist_t sl;
            get_table_cells(sl, str);

            doRow(sl, tstr);
            if (!get_line()) {
                break;
            }

            // find start of next row, if any; rows must start with '|' after optional whitespace
            size_t k = str.find_first_not_of(" \t");
            if (k == std::string::npos || str[k] != '|') {
                break;
            }

            str.erase(0, k + 1);
        }

        tstr += "    </table>\n";

        if (!str.empty()) {
            tstr.append(str);
        }
        buf.replace(start, end - start, tstr);
    }
}

//! writes a documentation comment, adding the code flag and functional domain paragraphs for the declaration
/** @param where the source location and name of the declaration, for diagnostics; required if \a dom or \a flags
    is not empty

    @return 0 for OK, -1 if the documentation is incomplete; an error has been reported in that case

    The code flag and restriction paragraphs are inserted into the long comment, the block comment that follows the
    //! line; a declaration with code flags or functional domains but no long comment is an error, since its
    documentation would not show them
*/
static int serialize_dox_comment(FILE* fp, std::string& buf, const strlist_t& dom = strlist_t(),
        const strlist_t& flags = strlist_t(), const std::string& where = std::string()) {
    assert((dom.empty() && flags.empty()) || !where.empty());
    process_comment(buf);

    int rc = 0;
    if (flags.empty() && dom.empty()) {
        justify_start(buf);
    } else {
        size_t start = find_start(buf, where);
        if (start == std::string::npos) {
            error("%s: cannot insert %s: missing long comment; add a /** ... */ comment after the //! line\n",
                where.c_str(), dom.empty() ? "code flags" : (flags.empty() ? "domain flags"
                    : "code flags and domain flags"));
            rc = -1;
        } else {
            if (!flags.empty()) {
                std::string fbuf = "@par Code Flags:\n    ";
                for (strlist_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
                    if (i != flags.begin())
                        fbuf += ", ";
                    fbuf += "@ref ";
                    fbuf += *i;
                }
                fbuf += "\n\n";
                buf.insert(start, fbuf);
            }

            // inserted at the same position, so the restrictions precede the code flags
            if (!dom.empty()) {
                std::string fbuf = "@par Restrictions:\n    ";
                for (strlist_t::const_iterator i = dom.begin(), e = dom.end(); i != e; ++i) {
                    if (i != dom.begin())
                        fbuf += ", ";
                    strmap_t::const_iterator di = dmap.find(*i);
                    if (di != dmap.end()) {
                        fbuf += "@ref Qore::";
                        fbuf += di->second;
                    }
                    else {
                        di = dnmap.find(*i);
                        assert(di != dnmap.end());
                        fbuf += "MUST HAVE: @ref Qore::";
                        fbuf += di->second;
                    }
                }
                fbuf += "\n\n";
                buf.insert(start, fbuf);
            }
        }
    }

    output_file(fp, buf);
    return rc;
}

class ConstantGroupElement {
protected:
    std::string name, doc, value;
    //! the source file and the line of the constant's definition (issue #2290)
    std::string fileName;
    unsigned line;

public:
    ConstantGroupElement(const std::string& n, const std::string& d, const std::string& v, const std::string& fn,
            unsigned l) : name(n), doc(d), value(v), fileName(fn), line(l) {
    }

    int serializeCpp(FILE* fp) {
        // should never be called
        assert(false);
        return 0;
    }

    //! returns true if the binding of the constant calls qore_ns_add_runtime_constant()
    bool isRuntimeConstant() const {
        int value_type = get_val_type(value);
        return value_type == T_QORE_RUNTIME || value_type == T_QORE_DOMAIN;
    }

    int serializeCppBinding(FILE* fp, const std::string& ns) const {
        std::string qv;
        const char* prefix = 0;
        if (get_qore_value(value, qv, name.c_str(), &prefix))
            return -1;
        // the binding has the location of the constant's definition, so the compiler's errors for its value name it
        // (issue #2290)
        fprintf(fp, "# %u \"%s\"\n", line, fileName.c_str());
        int value_type = get_val_type(value);
        if (value_type == T_QORE_RUNTIME || value_type == T_QORE_DOMAIN) {
            // Split the two arguments outside of nested C++ expressions.
            std::string args(qv, 1, qv.size() - 2);
            size_t comma = std::string::npos;
            int depth = 0;
            for (size_t i = 0; i < args.size(); ++i) {
                char c = args[i];
                if (c == '(' || c == '[' || c == '{') {
                    ++depth;
                } else if (c == ')' || c == ']' || c == '}') {
                    --depth;
                } else if (c == ',' && !depth) {
                    if (comma != std::string::npos) {
                        comma = std::string::npos;
                        break;
                    }
                    comma = i;
                }
            }
            if (comma == std::string::npos) {
                error("constant '%s': %s takes a value and %s\n", name.c_str(),
                    value_type == T_QORE_DOMAIN ? "qore_domain()" : "qore_runtime()",
                    value_type == T_QORE_DOMAIN ? "a functional domain" : "the parse define in compiled code");
                return -1;
            }
            std::string rt_val(args, 0, comma);
            std::string option(args, comma + 1);
            trim(rt_val);
            trim(option);
            // Domain-qualified constants resolve in the running Program and have no AOT parse define.
            fprintf(fp, "    qore_ns_add_runtime_constant(ns, \"%s\", \"%s\", %s, %s%s);\n",
                ns.empty() ? "Qore" : ns.c_str(), name.c_str(), rt_val.c_str(),
                value_type == T_QORE_DOMAIN ? "QoreValue(), " : "", option.c_str());
            return 0;
        }
        if (prefix)
            fprintf(fp, "    %s\n    ns.addConstant(\"%s\", %s_%s);\n", qv.c_str(), name.c_str(), prefix, name.c_str());
        else
            fprintf(fp, "    ns.addConstant(\"%s\", %s);\n", name.c_str(), qv.c_str());
        return 0;
    }

    int serializeDox(FILE* fp) {
        process_comment(doc);
        output_file(fp, doc);

        std::string qv;
        if (get_dox_value(value, qv))
            return -1;
        fprintf(fp, "    const %s = %s;\n", name.c_str(), qv.c_str());
        return 0;
    }

    // Emit a `public const Name = value;` line.  Values are processed
    // to produce parseable Qore:
    //   - `{dox} ...` — strip the `{dox}` wrapper (get_dox_value).
    //   - Plain identifier that classifies as T_INT but has no digits
    //     (i.e. an all-uppercase C macro like `RLIMIT_NOFILE`): emit
    //     `0` as a parseable placeholder.  The runtime const still
    //     carries the macro's real value via the .cpp emitter's
    //     separate `((int64)RLIMIT_NOFILE)` path, so the stub only
    //     needs to parse — its value doesn't drive runtime behaviour.
    //   - Otherwise: emit verbatim (get_dox_value pass-through).
    int serializeStub(FILE* fp) const {
        fputs("public const ", fp);
        fputs(name.c_str(), fp);
        fputs(" = ", fp);
        std::string qv;
        if (get_dox_value(value, qv)) {
            return -1;
        }
        // Detect C-macro identifiers after {dox}-stripping.
        bool looks_like_c_macro = false;
        if (!qv.empty() && get_val_type(qv) == T_INT) {
            bool any_digit = false;
            for (char c : qv) {
                if (qore_isdigit(c)) {
                    any_digit = true;
                    break;
                }
            }
            if (!any_digit) {
                looks_like_c_macro = true;
            }
        }
        if (looks_like_c_macro) {
            fputs("0", fp);
        } else {
            fputs(qv.c_str(), fp);
        }
        fputs(";\n", fp);
        return 0;
    }

    void serializeMetadataConstantJson(FILE* fp, const std::string& ns_path, bool& first) const {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        if (!ns_path.empty()) {
            fprintf(fp, ",\"namespace_path\":\"%s\"", json_escape_string(ns_path).c_str());
        }
        serialize_metadata_description(fp, doc);
        if (!value.empty()) {
            std::string qv;
            if (!get_dox_value(value, qv)) {
                fprintf(fp, ",\"value\":\"%s\"", json_escape_string(qv).c_str());
            }
        }
        fputc('}', fp);
    }
};

class TextGroupElement {
protected:
    std::string text;
    unsigned startLine;
    std::string fileName;

public:
    TextGroupElement(const std::string& t, unsigned sl, const std::string& fn):text(t), startLine(sl), fileName(fn) {
    }

    int serializeUnitTest(FILE* fp) const {
        //fprintf(fp, "# TextGroupElement::serializeUnitTest\n");
        //fprintf(fp, "/*\n%s\n*/\n", text.c_str());
        return 0;
    }

    int serializeCpp(FILE* fp) const {
        // issue #2290: the text is written with its lines as in the source after the location of its first line
        // written, so that each line has its own location (output_file() drops the leading empty lines and joins
        // runs of empty lines)
        size_t start = text.find_first_not_of('\n');
        if (start == std::string::npos) {
            return 0;
        }
        size_t end = text.size();
        while (end > start && whitespace(text[end - 1])) {
            --end;
        }
        fprintf(fp, "# %u \"%s\"\n", startLine + static_cast<unsigned>(start), fileName.c_str());
        fwrite(text.data() + start, 1, end - start, fp);
        fputc('\n', fp);
        return 0;
    }

    int serializeCppBinding(FILE* fp) const {
        output_file(fp, text);
        return 0;
    }

    int serializeDox(FILE* fp) const {
        output_file(fp, text);
        return 0;
    }
};

class CodeBase {
protected:
    enum ReturnType {
        RT_ANY = 0, RT_INT = 1, RT_BOOL = 2, RT_OBJ = 3, RT_FLOAT = 4
    };

    std::string fileName,       // source file name
        name,                   // name
        vname,                  // variant name
        docs,                   // docs
        return_type,            // return type
        code;                   // c++ code

    strlist_t flags,            // flags
        dom;                    // functional domains

    attr_t attr;
    paramlist_t params;
    ReturnType rt;
    unsigned line;
    bool has_return, doconly,   // only for documentation
        valid,
        // When true, this element is emitted ONLY into the `.stub.qc`
        // output; it is skipped in `.cpp` codegen (method body +
        // binding), javadoc, and unit-test outputs.  Used for file-
        // scope orphan abstract declarations that qpp's parser would
        // otherwise drop: those methods need to be visible to the
        // compile-time stub parser (so callers against the base class
        // resolve) but their `addAbstractMethod` slot must stay unset
        // at runtime so derived classes with incompatible signatures
        // can override freely.  See parse() for the detection rule.
        stub_only;

    void serializeArgs(FILE* fp, const char* cname = 0, bool rv = true) const {
        for (unsigned i = 0; i < params.size(); ++i) {
            const Param& p = params[i];

            if (!p.qore.empty()) {
                // skip args that are only there for documentation (otherwise we get unused variable warnings)
                if (p.qore == "doc")
                    continue;

                //log(LL_DEBUG, "found object class '%s' param name '%s'\n", p.type.c_str(), p.name.c_str());
                //HARD_QORE_OBJ_DATA(cert, QoreSSLCertificate, args, 0, CID_SSLCERTIFICATE, "Socket::setCertificate()", "SSLCertificate", xsink);
                std::string cid;
                get_type_name(cid, p.type);
                qore_toupper(cid);

                if (p.type[0] == '!') {
                    fprintf(fp,
                            "    TAKE_HARD_QORE_VALUE_OBJ_DATA(%s, %s, args, %d, CID_%s, \"%s%s%s()\", \"%s\", xsink);\n    if (*xsink)\n        return%s;\n",
                            p.name.c_str(), p.qore.c_str(), i,
                            cid.c_str(), cname ? cname : "",
                            cname ? "::" : "", name.c_str(), p.type.c_str() + 1, rv ? " 0" : "");
                } else if (p.type[0] != '*') {
                    fprintf(fp,
                            "    HARD_QORE_VALUE_OBJ_DATA(%s, %s, args, %d, CID_%s, \"%s%s%s()\", \"%s\", xsink);\n    if (*xsink)\n        return%s;\n",
                            p.name.c_str(), p.qore.c_str(), i,
                            cid.c_str(), cname ? cname : "",
                            cname ? "::" : "", name.c_str(), p.type.c_str(), rv ? " 0" : "");
                } else {
                    fprintf(fp,
                            "    HARD_QORE_VALUE_OBJ_OR_NOTHING_DATA(%s, %s, args, %d, CID_%s, xsink);\n    if (*xsink)\n        return%s;\n",
                            p.name.c_str(), p.qore.c_str(), i, cid.c_str(), rv ? " 0" : "");
                }
                // a Socket (or any pollable I/O object) that another class's method or a function takes is guarded as
                // the Socket's own methods are: the connection socket of a server is refused to sandboxed code
                // (qore_pollable_server_guard() in qore/intern/QC_Socket.h; qore#7338)
                if (p.qore == "QoreSocketObject" || p.qore == "AbstractPollableIoObjectBase") {
                    fprintf(fp, "    if (qore_pollable_server_guard(obj_%s, %s%s, xsink))\n        return%s;\n",
                        p.name.c_str(), p.type[0] == '!' ? "" : "*", p.name.c_str(), rv ? " 0" : "");
                }

                continue;
            }

            // do not process complex types in arg handling
            std::string ptype;
            {
                size_t i = p.type.find('<');
                if (i == std::string::npos)
                    ptype = p.type;
                else
                    ptype = p.type.substr(0, i);
            }

            if (ptype == "int" || ptype == "softint" || ptype == "timeout") {
                fprintf(fp, "    int64 %s = HARD_QORE_VALUE_INT(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*int" || ptype == "*softint" || ptype == "*timeout") {
                fprintf(fp, "    int64 %s = HARD_QORE_VALUE_INT(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "float" || ptype == "softfloat") {
                fprintf(fp, "    double %s = HARD_QORE_VALUE_FLOAT(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*float" || ptype == "*softfloat") {
                fprintf(fp, "    double %s = HARD_QORE_VALUE_FLOAT(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "number" || ptype == "softnumber") {
                fprintf(fp, "    const QoreNumberNode* %s = HARD_QORE_VALUE_NUMBER(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "bool" || ptype == "softbool") {
                fprintf(fp, "    bool %s = HARD_QORE_VALUE_BOOL(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*bool" || ptype == "*softbool") {
                fprintf(fp, "    bool %s = HARD_QORE_VALUE_BOOL(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "string" || ptype == "softstring") {
                fprintf(fp,
                        "    QoreStringNodeValueHelper qpp_string_helper_%d(get_hard_value_param(args, %d));\n"
                        "    const QoreStringNode* %s = *qpp_string_helper_%d;\n",
                        i, i, p.name.c_str(), i);
                continue;
            }
            if (ptype == "*string" || ptype == "*softstring") {
                fprintf(fp,
                        "    QoreValue qpp_string_value_%d = get_param_value(args, %d);\n"
                        "    QoreStringNodeValueHelper qpp_string_helper_%d(qpp_string_value_%d);\n"
                        "    const QoreStringNode* %s = qpp_string_value_%d.getType() == NT_STRING ? "
                        "*qpp_string_helper_%d : nullptr;\n",
                        i, i, i, i, p.name.c_str(), i, i);
                continue;
            }
            if (ptype == "date" || ptype == "softdate") {
                fprintf(fp, "    const DateTimeNode* %s = HARD_QORE_VALUE_DATE(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*date" || ptype == "*softdate") {
                fprintf(fp,
                        "    const DateTimeNode* %s = get_param_value(args, %d).get<const DateTimeNode>();\n",
                        p.name.c_str(), i);
                continue;
            }
            if (ptype == "binary" || ptype == "softbinary") {
                fprintf(fp, "    const BinaryNode* %s = HARD_QORE_VALUE_BINARY(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*binary" || ptype == "*softbinary") {
                fprintf(fp,
                        "    const BinaryNode* %s = get_param_value(args, %d).get<const BinaryNode>();\n",
                        p.name.c_str(), i);
                continue;
            }
            if (ptype == "list" || ptype == "softlist") {
                fprintf(fp, "    const QoreListNode* %s = HARD_QORE_VALUE_LIST(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*list" || ptype == "*softlist") {
                fprintf(fp,
                        "    const QoreListNode* %s = get_param_value(args, %d).get<const QoreListNode>();\n",
                        p.name.c_str(), i);
                continue;
            }
            if (ptype == "hash") {
                fprintf(fp, "    const QoreHashNode* %s = HARD_QORE_VALUE_HASH(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*hash") {
                fprintf(fp,
                        "    const QoreHashNode* %s = get_param_value(args, %d).get<const QoreHashNode>();\n",
                        p.name.c_str(), i);
                continue;
            }
            if (ptype == "reference") {
                fprintf(fp, "    const ReferenceNode* %s = HARD_QORE_VALUE_REF(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*reference") {
                fprintf(fp,
                        "    const ReferenceNode* %s = get_param_value(args, %d).get<const ReferenceNode>();\n",
                        p.name.c_str(), i);
                continue;
            }
            if (ptype == "object") {
                fprintf(fp, "    QoreObject* %s = HARD_QORE_VALUE_OBJECT(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*object") {
                fprintf(fp,
                        "    QoreObject* %s = get_param_value(args, %d).get<QoreObject>();\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "code" || ptype == "*code") {
                fprintf(fp,
                        "    const ResolvedCallReferenceNode* %s = get_param_value(args, %d).get<const ResolvedCallReferenceNode>();\n",
                        p.name.c_str(), i);
                continue;
            }

            if (ptype == "enum" || ptype == "*enum") {
                size_t lt = p.type.find('<');
                size_t gt = p.type.rfind('>');
                std::string ename;
                if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
                    ename = p.type.substr(lt + 1, gt - lt - 1);
                    trim(ename);
                    if (!ename.compare(0, 2, "::")) {
                        ename.erase(0, 2);
                    }
                }
                strmap_t::iterator ei = enum_base_type_map.find(ename);
                if (ei == enum_base_type_map.end()) {
                    size_t nspos = ename.rfind(':');
                    if (nspos != std::string::npos) {
                        std::string short_name = ename.substr(nspos + 1);
                        ei = enum_base_type_map.find(short_name);
                    }
                }

                if (ei != enum_base_type_map.end()) {
                    const std::string& base = ei->second;
                    if (base == "int") {
                        fprintf(fp, "    int64 %s = HARD_QORE_VALUE_INT(args, %d);\n", p.name.c_str(), i);
                        continue;
                    }
                    if (base == "string") {
                        fprintf(fp,
                            "    QoreStringNodeValueHelper qpp_string_helper_%d(get_hard_value_param(args, %d));\n"
                            "    const QoreStringNode* %s = *qpp_string_helper_%d;\n",
                            i, i, p.name.c_str(), i);
                        continue;
                    }
                    if (base == "float") {
                        fprintf(fp, "    double %s = HARD_QORE_VALUE_FLOAT(args, %d);\n", p.name.c_str(), i);
                        continue;
                    }
                    if (base == "number") {
                        fprintf(fp, "    const QoreNumberNode* %s = HARD_QORE_VALUE_NUMBER(args, %d);\n",
                            p.name.c_str(), i);
                        continue;
                    }
                }

                fprintf(fp, "    QoreValue %s = get_param_value(args, %d);\n", p.name.c_str(), i);
                continue;
            }

            if (ptype == "any" || ptype == "data" || ptype == "auto") {
                fprintf(fp, "    QoreValue %s = get_param_value(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            size_t type_param_index;
            if (qpp_current_type_param_index(ptype, type_param_index)) {
                fprintf(fp, "    QoreValue %s = get_param_value(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            // union<...> and *union<...>: ptype has the leading "union" (the angle-bracket
            // payload was stripped above). Runtime value can be any of the member types, so
            // expose it to the function body as an untyped QoreValue and let the body
            // inspect getType() / coerce as needed.
            if (ptype == "union" || ptype == "*union") {
                fprintf(fp, "    QoreValue %s = get_param_value(args, %d);\n", p.name.c_str(), i);
                continue;
            }
            if (ptype == "*data") {
                fprintf(fp,
                    "    QoreValue qpp_data_value_%d = get_param_value(args, %d);\n"
                    "    ValueHolder qpp_data_holder_%d(xsink);\n"
                    "    const AbstractQoreNode* %s = nullptr;\n"
                    "    if (qpp_data_value_%d.isShortString()) {\n"
                    "        char qpp_data_short_string_%d[7];\n"
                    "        qpp_data_value_%d.getShortString(qpp_data_short_string_%d);\n"
                    "        qpp_data_holder_%d = QoreValue(new QoreStringNode(qpp_data_short_string_%d,\n"
                    "            qpp_data_value_%d.shortStringLen(), QCS_UTF8));\n"
                    "        %s = qpp_data_holder_%d->get<const AbstractQoreNode>();\n"
                    "    } else {\n"
                    "        %s = qpp_data_value_%d.get<const AbstractQoreNode>();\n"
                    "    }\n",
                    i, i, i, p.name.c_str(), i, i, i, i, i, i, i, p.name.c_str(), i, p.name.c_str(), i);
                continue;
            }
            // skip "..." arg which is just for documentation
            if (ptype == "...") {
                continue;
            }
            // assume class name with no private data
            fprintf(fp, "    const QoreObject* %s = get_param_value(args, %d).get<const QoreObject>();\n",
                p.name.c_str(), i);
        }
    }

    int serializeQoreParams(FILE* fp) const {
        for (unsigned i = 0; i < params.size(); ++i) {
            if (i)
                fputs(", ", fp);
            const Param& p = params[i];
            if (p.type == "...")
                fputs("...", fp);
            else {
                if (p.type[0] == '!')
                    fputs(p.type.c_str() + 1, fp);
                else
                    fputs(p.type.c_str(), fp);

                fprintf(fp, " %s", p.name.c_str());
                if (!p.val.empty()) {
                    std::string qv;
                    if (get_dox_value(p.val, qv))
                        return -1;

                    fprintf(fp, " = %s", qv.c_str());
                }
            }
        }
        return 0;
    }

    int serializeBindingArgs(FILE* fp) const {
        size_t size = params.size();
        if (size && params[size - 1].type == "...")
            --size;

        if (size) {
            fprintf(fp, ", %lu", (unsigned long)size);
            for (unsigned i = 0; i < size; ++i) {
                std::string str;
                if (get_qore_type(params[i].type, str))
                    return -1;
                fprintf(fp, ", %s, ", str.c_str());
                if (params[i].val.empty())
                    fputs("QORE_PARAM_NO_ARG", fp);
                else {
                    std::string vs;
                    if (get_qore_value(params[i].val, vs, nullptr, nullptr, true))
                        return -1;
                    fputs(vs.c_str(), fp);
                }
                fprintf(fp, ", \"%s\"", params[i].name.c_str());
            }
        }
        return 0;
    }

    // Generate vector-based arguments for abstract methods to avoid varargs ABI issues
    // Build vectors element by element to avoid GCC 15 initializer_list issues
    int serializeBindingArgsVectors(FILE* fp) const {
        size_t size = params.size();
        if (size && params[size - 1].type == "...")
            --size;

        // Generate type_vec_t - build element by element
        fputs(", [&]() { type_vec_t v; ", fp);
        for (unsigned i = 0; i < size; ++i) {
            std::string str;
            if (get_qore_type(params[i].type, str))
                return -1;
            fprintf(fp, "v.push_back(%s); ", str.c_str());
        }
        fputs("return v; }()", fp);

        // Generate arg_vec_t - build element by element
        fputs(", [&]() { arg_vec_t v; ", fp);
        for (unsigned i = 0; i < size; ++i) {
            if (params[i].val.empty())
                fputs("v.push_back(QoreValue()); ", fp);
            else {
                std::string vs;
                if (get_qore_value(params[i].val, vs, nullptr, nullptr, true))
                    return -1;
                fprintf(fp, "v.push_back(%s); ", vs.c_str());
            }
        }
        fputs("return v; }()", fp);

        // Generate name_vec_t - build element by element
        fputs(", [&]() { name_vec_t v; ", fp);
        for (unsigned i = 0; i < size; ++i) {
            fprintf(fp, "v.push_back(\"%s\"); ", params[i].name.c_str());
        }
        fputs("return v; }()", fp);

        return 0;
    }

    void serializeQoreAttrComment(FILE* fp, unsigned indent = 0, const char* comment_str = "//") const {
        while (indent--)
            fputc(' ', fp);
        fputs(comment_str, fp);
        fputs(" ", fp);
        if (attr & QCA_SYNCHRONIZED)
            fputs("synchronized ", fp);
        if (attr & QCA_STATIC)
            fputs("static ", fp);
        if (attr & QCA_PRIVATE)
            fputs("private ", fp);
        if (attr & QCA_PRIVATE_INTERNAL)
            fputs("private:internal ", fp);
    }

    void serializeMetadataParamsJson(FILE* fp) const {
        fputc('[', fp);
        for (unsigned i = 0; i < params.size(); ++i) {
            if (i) {
                fputc(',', fp);
            }
            const Param& p = params[i];
            std::string ptype = p.type;
            if (!ptype.empty() && ptype[0] == '!') {
                ptype = ptype.substr(1);
            }
            fprintf(fp, "{\"name\":\"%s\",\"type_name\":\"%s\"",
                json_escape_string(p.name).c_str(),
                json_escape_string(ptype).c_str());
            if (!p.val.empty()) {
                std::string qv;
                if (!get_dox_value(p.val, qv)) {
                    fprintf(fp, ",\"default_value\":\"%s\"", json_escape_string(qv).c_str());
                }
            }
            fputc('}', fp);
        }
        fputc(']', fp);
    }

    void serializeMetadataFlagsJson(FILE* fp) const {
        fputc('[', fp);
        for (unsigned i = 0; i < flags.size(); ++i) {
            if (i) {
                fputc(',', fp);
            }
            fprintf(fp, "\"%s\"", json_escape_string(flags[i]).c_str());
        }
        fputc(']', fp);
    }

    void serializeMetadataDomainsJson(FILE* fp) const {
        fputc('[', fp);
        for (unsigned i = 0; i < dom.size(); ++i) {
            if (i) {
                fputc(',', fp);
            }
            fprintf(fp, "\"%s\"", json_escape_string(dom[i]).c_str());
        }
        fputc(']', fp);
    }

    bool hasNamedArgsFlag() const {
        for (strlist_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
            if (*i == "NAMED_ARGS") {
                return true;
            }
        }
        return false;
    }

    bool hasMetadataNamedParameters() const {
        for (paramlist_t::const_iterator i = params.begin(), e = params.end(); i != e; ++i) {
            if (i->type == "...") {
                break;
            }
            if (!i->name.empty()) {
                return true;
            }
        }
        return false;
    }

    void serializeMetadataNamedParametersJson(FILE* fp) const {
        fputc('[', fp);
        bool first = true;
        for (paramlist_t::const_iterator i = params.begin(), e = params.end(); i != e; ++i) {
            if (i->type == "...") {
                break;
            }
            if (i->name.empty()) {
                continue;
            }
            if (!first) {
                fputc(',', fp);
            }
            first = false;
            fprintf(fp, "\"%s\"", json_escape_string(i->name).c_str());
        }
        fputc(']', fp);
    }

    void serializeMetadataNamedArgsJson(FILE* fp) const {
        fprintf(fp, ",\"named_callable\":%s", (hasNamedArgsFlag() && hasMetadataNamedParameters()) ? "true" : "false");
        fputs(",\"named_parameters\":", fp);
        if (hasNamedArgsFlag()) {
            serializeMetadataNamedParametersJson(fp);
        } else {
            fputs("[]", fp);
        }
    }

    std::string buildMetadataSignature(const char* prefix = nullptr) const {
        std::string sig = (return_type.empty() ? "nothing" : return_type) + " ";
        if (prefix) {
            sig += prefix;
            sig += "::";
        }
        sig += name;
        sig += "(";
        for (unsigned i = 0; i < params.size(); ++i) {
            if (i) {
                sig += ", ";
            }
            std::string ptype = params[i].type;
            if (!ptype.empty() && ptype[0] == '!') {
                ptype = ptype.substr(1);
            }
            sig += ptype;
            if (params[i].type != "...") {
                sig += " ";
                sig += params[i].name;
                if (!params[i].val.empty()) {
                    std::string qv;
                    if (!get_dox_value(params[i].val, qv)) {
                        sig += " = ";
                        sig += qv;
                    }
                }
            }
        }
        sig += ")";
        return sig;
    }

    const char* getReturnType() const {
        return "QoreValue";
    }

    //! Returns true when the Qore return type is nothing (empty or explicit "nothing"), so a missing
    //! trailing return statement in the C++ body may fall through to return QoreValue() (qore#9319)
    bool returnsNothing() const {
        return return_type.empty() || return_type == "nothing";
    }

    std::string getJavaReturnType() const {
        return getJavaType(return_type);
    }

    static void serializeQoreCppType(FILE* fp, const std::string& tstr) {
        if (tstr == "...")
            return;

        if (tstr[0] == '!') {
            fputs(tstr.c_str() + 1, fp);
            return;
        }

        size_t i = tstr.find('*');
        if (i == std::string::npos) {
            fputs(tstr.c_str(), fp);
            return;
        }

        std::string t = tstr;
        t.replace(i, 1, "__7_ ");
        fputs(t.c_str(), fp);
    }

    const char* getFunctionType() const {
        return "q_func_t";
    }

    int appendMangledParamCodes() {
        for (paramlist_t::const_iterator i = params.begin(), e = params.end(); i != e; ++i) {
            if (i == params.begin())
                vname += '_';

            strmap_t::iterator ti = mtmap.find((*i).type);
            if (ti == mtmap.end()) {
                size_t p = (*i).type.rfind("::");
                std::string cn;
                if (p != std::string::npos)
                    cn.append((*i).type, p + 2, -1);
                else {
                    size_t j = (*i).type.find_first_of("<>*(),: ?");
                    if (j != std::string::npos) {
                        std::string ptype = (*i).type;
                        while (j != std::string::npos) {
                            ptype.replace(j, 1, "_");
                            j = ptype.find_first_of("<>*(),: ?");
                        }
                        cn = ptype;
                    }
                    else
                        cn = (*i).type;
                }

                char buf[20];
                snprintf(buf, sizeof(buf), "%ld", (long)cn.size());
                vname += "C";
                vname += buf;
                vname += cn;
            }
            else
                vname += ti->second;
        }
        return 0;
    }

public:
    CodeBase(const std::string& fn, const std::string& n_name, attr_t n_attr, const paramlist_t& n_params,
            const std::string& n_docs, const std::string& n_return_type, const strlist_t& n_flags,
            const strlist_t& n_dom, const std::string& n_code, unsigned n_line, bool n_doconly,
            bool n_stub_only = false)
            : fileName(fn), name(n_name), vname(name), docs(n_docs),
        return_type(n_return_type), code(n_code), flags(n_flags),
        dom(n_dom), attr(n_attr), params(n_params), rt(RT_ANY),
        line(n_line), has_return(false), doconly(n_doconly), valid(true),
        stub_only(n_stub_only) {
        if (return_type == "int" || return_type == "softint")
            rt = RT_INT;
        else if (return_type == "bool" || return_type == "softbool")
            rt = RT_BOOL;
        else if (return_type == "float" || return_type == "softfloat")
            rt = RT_FLOAT;
        else if (is_object(return_type))
            rt = RT_OBJ;

        // check if there is a return statement on the last line
        size_t i = code.rfind('\n');
        if (i == std::string::npos)
            i = 0;

        has_return = code.find("return", i) != std::string::npos;

        // assign variant name based on args
        appendMangledParamCodes();

        log(LL_DEBUG, "CodeBase::CodeBase() name %s\n", name.c_str());
    }

    const char* getName() const {
        return name.c_str();
    }

    //! returns the source location and name of the declaration for diagnostics
    std::string getDiagLocation() const {
        // "line" is the line following the (last line of the) signature
        return fileName + ":" + std::to_string(line > 1 ? line - 1 : line) + ": " + name + "()";
    }

    operator bool() const {
        return valid;
    }

    static std::string getJavaType(const std::string& qore_type, bool obj = false) {
        if (qore_type == "nothing" || qore_type == "null") {
            return "void";
        }
        if (qore_type == "int" || qore_type == "timeout") {
            return obj ? "Long" : "long";
        }
        if (qore_type == "bool") {
            return obj ? "Boolean" : "boolean";
        }
        if (qore_type == "float") {
            return obj ? "Double" : "double";
        }
        if (qore_type == "string") {
            return "String";
        }
        if (qore_type.rfind("hash", 0) == 0) {
            return "org.qore.jni.Hash";
        }
        if (qore_type.rfind("list", 0) == 0) {
            return "Object[]";
        }
        if (qore_type == "number") {
            return "java.math.BigDecimal";
        }
        if (qore_type == "binary") {
            return "byte[]";
        }
        if (qore_type == "code" || qore_type == "closure" || qore_type == "callref") {
            return "org.qore.jni.QoreClosure";
        }
        if (qore_type.rfind("reference", 0) == 0) {
            return "Object";
        }
        if (qore_type == "object" || qore_type == "any" || qore_type == "auto") {
            return "Object";
        }
        if (qore_type.rfind("soft", 0) == 0) {
            std::string tmp = qore_type.substr(4);
            return getJavaType(tmp);
        }
        if (qore_type[0] == '*') {
            std::string tmp = qore_type.substr(1);
            return getJavaType(tmp, true);
        }
        return get_java_type_name(qore_type);
    }
};

class FunctionGroupElement : public CodeBase {
protected:
    void serializeQorePrototypeComment(FILE* fp, unsigned indent = 0, const char* comment_str = "//") const {
        serializeQoreAttrComment(fp, indent, comment_str);
        fprintf(fp, "%s %s(", return_type.empty()? "nothing" : return_type.c_str(), name.c_str());
        serializeQoreParams(fp);
        fputs(") {}\n", fp);
    }

public:
    FunctionGroupElement(const char* fn, const std::string& n_name, attr_t n_attr, const paramlist_t& n_params,
            const std::string& n_docs, const std::string& n_return_type, const strlist_t& n_flags,
            const strlist_t& n_dom, const std::string& n_code, unsigned n_line, bool n_doconly)
            : CodeBase(fn, n_name, n_attr, n_params, n_docs, n_return_type, n_flags, n_dom, n_code, n_line,
                n_doconly) {
    }

    int serializeUnitTest(FILE* fp) const {
        //fprintf(fp, "# FunctionGroupElement::serializeUnitTest\n");

        if (doconly)
            return 0;

        serializeQorePrototypeComment(fp, 8, "#");

        return 0;
    }

    int serializeCpp(FILE* fp) const {
        if (doconly)
            return 0;

        serializeQorePrototypeComment(fp);

        fprintf(fp, "static %s f_%s(const QoreListNode* args, RuntimeConfig& runtime_cfg, ExceptionSink* xsink) {\n",
            getReturnType(), vname.c_str());
        serializeArgs(fp);
        fprintf(fp, "# %d \"%s\"\n", line, fileName.c_str());
        output_file(fp, code);

        if (!has_return && returnsNothing())
            fprintf(fp, "\n    return QoreValue();");

        fputs("\n}\n\n", fp);
        return 0;
    }

    int serializeCppBinding(FILE* fp) const {
        if (doconly)
            return 0;

        serializeQorePrototypeComment(fp, 4);

        // get return type
        std::string cppt;
        if (get_qore_type(return_type, cppt))
            return -1;

        // Emit a scope with an RAII helper so the variant's ctor can
        // pick up the declaring .qpp coordinates via the thread-local
        // location stashed by QoreBuiltinSrcLocHelper.  The interning
        // pool inside the helper guarantees the pointer stored on the
        // variant outlives the RAII scope.
        fprintf(fp, "    {\n");
        fprintf(fp, "        QoreBuiltinSrcLocHelper _qpp_src_loc_h(\"%s\", %u);\n",
            cpp_source_path(fileName).c_str(), line);
        fprintf(fp, "        ns.addBuiltinVariant(\"%s\", (%s)f_%s, ",
            name.c_str(), getFunctionType(), vname.c_str());

        flags_output_cpp(fp, flags, attr & QCA_USES_EXTRA_ARGS);
        fputs(", ", fp);
        dom_output_cpp(fp, dom);
        fprintf(fp, ", %s", cppt.c_str());

        if (serializeBindingArgs(fp))
            return -1;

        fputs(");\n", fp);
        fputs("    }\n", fp);

        return 0;
    }

    // Emit a `public <ret> sub <name>(params) <body>` line — namespace-
    // level function stub.  Return type defaults to `nothing` when
    // omitted in the qpp source.  The body is synthetic (see
    // emit_stub_default_body).
    int serializeStub(FILE* fp) const {
        if (doconly) {
            return 0;
        }
        fputs("public ", fp);
        fputs(return_type.empty() ? "nothing" : return_type.c_str(), fp);
        fputs(" sub ", fp);
        fputs(name.c_str(), fp);
        fputc('(', fp);
        if (serializeQoreParams(fp)) {
            return -1;
        }
        fputs(") ", fp);
        emit_stub_default_body(fp, return_type);
        fputc('\n', fp);
        return 0;
    }

    int serializeDox(FILE* fp) {
        int rc = serialize_dox_comment(fp, docs, dom, flags, getDiagLocation());

        serializeQoreCppType(fp, return_type);
        fprintf(fp, " %s(", name.c_str());

        for (unsigned i = 0; i < params.size(); ++i) {
            if (i)
                fputs(", ", fp);
            const Param& p = params[i];
            serializeQoreCppType(fp, p.type);
            fputc(' ', fp);
            fputs(p.name.c_str(), fp);
            if (!p.val.empty()) {
                fputs(" = ", fp);
                std::string qv;
                if (get_dox_value(p.val, qv))
                    return -1;
                fputs(qv.c_str(), fp);
            }
        }
        fputs(");\n\n", fp);

        return rc;
    }

    void serializeMetadataFunctionJson(FILE* fp, const std::string& ns_path, bool& first) const {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        if (!ns_path.empty()) {
            fprintf(fp, ",\"namespace_path\":\"%s\"", json_escape_string(ns_path).c_str());
        }
        std::string sig = buildMetadataSignature();
        fprintf(fp, ",\"signature\":\"%s\"", json_escape_string(sig).c_str());
        fprintf(fp, ",\"return_type\":\"%s\"",
            json_escape_string(return_type.empty() ? "nothing" : return_type).c_str());
        serialize_metadata_description(fp, docs);
        fputs(",\"params\":", fp);
        serializeMetadataParamsJson(fp);
        serializeMetadataNamedArgsJson(fp);
        fputs(",\"flags\":", fp);
        serializeMetadataFlagsJson(fp);
        fputs(",\"domains\":", fp);
        serializeMetadataDomainsJson(fp);
        fputc('}', fp);
    }
};

typedef std::vector<TextGroupElement*> tlist_raw_t;
class tlist_t : public tlist_raw_t {
public:
    ~tlist_t() {
        clear();
    }

    void clear() {
        for (unsigned i = 0; i < size(); ++i)
            delete at(i);
        tlist_raw_t::clear();
    }
};

typedef std::map<std::string, ConstantGroupElement*> cmap_raw_t;
typedef std::multimap<std::string, FunctionGroupElement*> fmap_raw_t;

template<class T> class MyMap : public T {
public:
    ~MyMap() {
        clear();
    }

    void clear() {
        for (typename T::iterator i = T::begin(), e = T::end(); i != e; ++i)
            delete i->second;
        T::clear();
    }
};

typedef MyMap<cmap_raw_t> cmap_t;
typedef MyMap<fmap_raw_t> fmap_t;

class NamespaceElement {
public:
    void outputNamespaceStart(FILE* fp) {
        ns_size = 0;
        std::vector<std::string> ns_list = getNamespacePath(ns);
        for (auto& i : ns_list) {
            fprintf(fp, "//! %s namespace\nnamespace %s {\n", i.c_str(), i.c_str());
            ++ns_size;
        }
    }

    void outputNamespaceEnd(FILE* fp) {
        if (!ns_size) {
            ns_size = 1;
        }
        for (unsigned i = 0; i < ns_size; ++i) {
            fprintf(fp, "}\n");
        }
    }

    // Emit Qore-syntax `public namespace X { [public namespace Y { ...` for
    // every segment of a `::`-separated ns path.  Returns the number of
    // brace pairs opened so the caller can close them in matching order.
    // ns="" (i.e. root `Qore`) opens nothing.
    int outputQoreNamespaceStart(FILE* fp) {
        if (ns.empty()) {
            return 0;
        }
        std::vector<std::string> ns_list = getNamespacePath(ns);
        int count = 0;
        for (auto& i : ns_list) {
            if (i.empty()) {
                continue;
            }
            fprintf(fp, "public namespace %s {\n", i.c_str());
            ++count;
        }
        return count;
    }

    void outputQoreNamespaceEnd(FILE* fp, int count) {
        for (int i = 0; i < count; ++i) {
            fputs("}\n", fp);
        }
    }

    static std::vector<std::string> getNamespacePath(const std::string str) {
        std::vector<std::string> rv;
        size_t start = 0;
        while (true) {
            size_t pos = str.find("::", start);
            rv.push_back(str.substr(start, pos - start));
            if (pos == std::string::npos) {
                break;
            }
            start = pos + 2;
        }
        return rv;
    }

    std::string ns;
    unsigned ns_size = 0;
};

class Group : protected NamespaceElement {
protected:
    cmap_t cmap;                // constant map
    fmap_t fmap;                // function multimap
    tlist_t tlist;              // list of text elements

    std::string doc;            // doc header for group

    bool valid;
    const char* fileName;
    //! the line of the first line of the text being read (issue #2290)
    unsigned startLineNumber;
    //! the line in the name of the group's unit test: the line after the last text of the group
    unsigned unitLineNumber;
    unsigned& lineNumber;
    PreprocessorState& ppState; // preprocessor state for #ifdef handling

    void checkBuf(std::string& buf) {
        if (!buf.empty()) {
            tlist.push_back(new TextGroupElement(buf, startLineNumber, fileName));
            unitLineNumber = lineNumber;
            buf.clear();
        }
    }

    //! adds a line read to the text of the group; the location of the text is that of its first line (issue #2290)
    void addText(std::string& buf, const std::string& line) {
        if (buf.empty()) {
            startLineNumber = read_line_number(line, lineNumber);
        }
        buf += line;
    }

    //! returns the name of the group from its @defgroup comment, for diagnostics
    static std::string getGroupName(const std::string& doc) {
        size_t i = doc.find("@defgroup");
        if (i == std::string::npos) {
            return std::string();
        }
        i = doc.find_first_not_of(" \t", i + 9);
        if (i == std::string::npos) {
            return std::string();
        }
        size_t e = doc.find_first_of(" \t\n", i);
        return doc.substr(i, e == std::string::npos ? std::string::npos : e - i);
    }

    //! reads the group comment and the start of the group
    /** The group starts with a "///@{" line after the comment, or with "@{" in the comment; anything else after the
        comment would be read as part of the group description, so it is an error

        @return 0 for OK, -1 for error; an error has been reported in that case
    */
    int readUntilOpenGroup(const char* fileName, unsigned &lineNumber, std::string& str, FILE* fp) {
        bool open_group = false;
        // true once the comment has ended without "@{", so that only a "///@{" line may follow
        bool comment_closed = str.find("*/") != std::string::npos;
        while (true) {
            std::string line;
            if (read_line(lineNumber, line, fp)) {
                error("%s:%d: premature EOF reading group description\n", fileName, lineNumber);
                valid = false;
                return -1;
            }

            if (comment_closed && line.compare(0, 5, "///@{")) {
                std::string text = line;
                trim(text);
                if (!text.empty()) {
                    error("%s:%u: expecting \"///@{\" after the comment of group '%s'; got: %s\n", fileName,
                        read_line_number(line, lineNumber), getGroupName(str).c_str(), text.c_str());
                    valid = false;
                    return -1;
                }
            }

            str += line;

            if (!line.compare(0, 5, "///@{")) {
                break;
            } else if (line.find("@{") != std::string::npos) {
                open_group = true;
            } else if (open_group && !line.compare(0, 2, "*/")) {
                break;
            } else if (line.find("*/") != std::string::npos) {
                comment_closed = true;
            }
        }

        return 0;
    }

    int parseFunction(std::string& code, FILE* fp, std::string& doc) {
        unsigned line = lineNumber;
        if (read_until_close(fileName, lineNumber, code, fp)) {
            error("%s:%d: premature EOF reading method definition starting on line %d\n", fileName, lineNumber, line);
            return -1;
        }
        // find start of parameter list
        size_t i = code.find('(');
        if (i == std::string::npos) {
            error("%s:%d: expecting function definition\n", fileName, lineNumber);
            return -1;
        }
        // save the position of the '('
        size_t p = i;

        // find beginning of function name
        while (i && code[i - 1] != ' ')
            --i;

        // get function name
        std::string fn(code, i, p - i);

        // function attributes
        attr_t attr = QCA_NONE;
        // return type
        std::string return_type;

        if (i && parse_attributes(fileName, lineNumber, attr, return_type, code, i))
            return -1;

        if (attr & QCA_ABSTRACT) {
            error("invalid 'abstract' defining function %s()\n", fn.c_str());
            return -1;
        }

        strmap_t flags;
        paramlist_t params;

        if (parse_params_and_flags(fileName, lineNumber, flags, params, attr, code, p + 1, fn))
            return -1;

        strlist_t cf;
        strlist_t dom;
        bool doconly = false;
        // parse flags
        for (strmap_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
            //log(LL_DEBUG, "+ method %s::%s() flag '%s': '%s'\n", name.c_str(), mname.c_str(), i->first.c_str(), i->second.c_str());
            if (i->first == "dom") {
                if (dom_get(dom, i->second))
                    return -1;
            } else if (i->first == "flags") {
                if (flags_get(cf, i->second))
                    return -1;
            } else if (i->first == "doconly")
                doconly = true;
            else {
                error("unknown flag '%s' = '%s' defining function %s()\n", i->first.c_str(), i->second.c_str(), fn.c_str());
                return -1;
            }
        }

        if (check_determinism_flags(cf, dom, code, "function", fn)) {
            return -1;
        }

        //log(LL_INFO, "+ method %s::%s() attr: 0x%x (static: %d)\n", name.c_str(), mname.c_str(), attr, attr & QCA_STATIC);

        FunctionGroupElement* fge = new FunctionGroupElement(fileName, fn, attr, params, doc, return_type, cf, dom, code, line, doconly);
        fmap.insert(fmap_t::value_type(fn, fge));

        return !*fge;
    }

public:
    Group(std::string& buf, FILE* fp, const char* fn, unsigned& ln, PreprocessorState& pps)
            : valid(true), fileName(fn), startLineNumber(ln), unitLineNumber(ln), lineNumber(ln), ppState(pps) {
        // the state of the C++ code copied (issue #1686)
        QppCopiedCodeState copied;
        doc = buf;
        // readUntilOpenGroup() has reported the error
        if (readUntilOpenGroup(fileName, lineNumber, doc, fp)) {
            valid = false;
            return;
        }
        buf.clear();

        while (true) {
            std::string line;
            if (read_line(lineNumber, line, fp)) {
                error("%s:%d: a premature EOF reading group\n", fileName, lineNumber);
                valid = false;
                return;
            }

            // Handle preprocessor directives; a line in a block comment or a raw string literal is not one
            if (!line.empty() && line[0] == '#' && !copied.inText()) {
                bool was_empty = buf.empty();
                if (ppState.handleDirective(line, read_line_number(line, lineNumber), buf)) {
                    if (was_empty && !buf.empty()) {
                        startLineNumber = read_line_number(line, lineNumber);
                    }
                    // a comment can start or end in the directive line (issue #1686)
                    copied.text(line);
                    continue;
                }
                // Not a recognized/tracked directive - add to buf and continue
                // This handles unknown #ifdef/#endif macros as pass-through to C++
                copied.directive(line);
                addText(buf, line);
                continue;
            }

            // Skip content in inactive conditional blocks
            if (ppState.isSkipping()) {
                addText(buf, line);  // Keep the raw text for pass-through to C++
                // a comment or a raw string literal can start or end in skipped code, as for the preprocessor
                copied.text(line);
                continue;
            }

            // issue #1686: text in a block comment or an '#if 0' block is copied as it is; the end of the group ends
            // it there too
            if (copied.inactive() && line.find("@}") == std::string::npos) {
                copied.text(line);
                addText(buf, line);
                continue;
            }

            if (!line.compare(0, 10, "namespace ")) {
                // the text before has its lines (issue #2290)
                checkBuf(buf);
                // qpp reads the line
                copied.endSplice();
                size_t p = line.find(';');
                if (p == std::string::npos) {
                    error("%s:%d: cannot find ';' in namespace declaration\n", fileName, lineNumber);
                    valid = false;
                    return;
                }

                if (!ns.empty()) {
                    error("%s:%d: duplicate namespace declaration\n", fileName, lineNumber);
                    valid = false;
                    return;
                }

                ns.assign(line, 10, p - 10);
                trim(ns);
                continue;
            }

            if (!line.compare(0, 3, "//!")) {
                checkBuf(buf);
                // qpp reads the doc comment
                copied.endSplice();

                // check for block comment
                std::string cdoc = line;
                line.clear();
                if (read_line(lineNumber, line, fp)) {
                    error("%s:%d: premature EOF reading group\n", fileName, lineNumber);
                    valid = false;
                    return;
                }
                if (!line.compare(0, 3, "/**")) {
                    // Check if the block comment is complete on this line
                    // Start search at position 3 (after /**) for efficiency
                    if (line.find("*/", 3) == std::string::npos) {
                        // Multi-line block comment - need to read more
                        if (get_dox_comment(fileName, lineNumber, line, fp, true)) {
                            valid = false;
                            return;
                        }
                    }
                    cdoc += line;
                    line.clear();

                    if (read_line(lineNumber, line, fp)) {
                        error("%s:%d: premature EOF reading group\n", fileName, lineNumber);
                        valid = false;
                        return;
                    }
                }

                if (!line.compare(0, 6, "const ")) {
                    checkBuf(buf);
                    // the line of the definition: read_line() has counted the line read (issue #2290)
                    unsigned const_line = lineNumber - 1;

                    // trim off trailing newline and spaces
                    line.erase(line.size() - 1);
                    trim(line);
                    if (line[line.size() - 1] != ';') {
                        // re-add newline
                        line += '\n';
                        if (read_until_close(fileName, lineNumber, line, fp, ';')) {
                            error("%s:%d: expecting constant definition; got: %s (%c)\n", fileName, lineNumber, line.c_str(), line[line.size() - 1]);
                            valid = false;
                        }
                    }

                    line.erase(0, 6);
                    // erase trailing ';'
                    line.erase(line.size() - 1);
                    trim(line);

                    size_t i = line.find('=');
                    if (i == std::string::npos) {
                        error("%s:%d: invalid constant definition: const %s\n", fileName, lineNumber, line.c_str());
                        valid = false;
                        return;
                    }

                    std::string name, val;
                    name.assign(line, 0, i);
                    val.assign(line, i + 1, -1);
                    trim(name);
                    trim(val);
                    if (cmap.find(name) != cmap.end()) {
                        error("%s:%d: constant '%s' defined twice\n", fileName, lineNumber, name.c_str());
                        valid = false;
                        return;
                    }

                    cmap[name] = new ConstantGroupElement(name, cdoc, val, fileName, const_line);
                    continue;
                }

                if (parseFunction(line, fp, cdoc)) {
                    valid = false;
                    return;
                }

                continue;
            }
            //log(LL_INFO, "Group line: %s", line.c_str());
            if (line.find("@}") != std::string::npos) {
                break;
            }

            // issue #1686: a constant or a function without a doc comment was copied into the C++ code as it was
            {
                std::string trimmed = line;
                trim(trimmed);
                if (!line.empty() && !qore_isspace(line[0])
                        && (qpp_line_is_qore_constant(trimmed) || (qpp_line_is_qore_declaration(trimmed)
                            && qpp_line_has_qpp_only_syntax(trimmed)))) {
                    error("%s:%d: '%s': a constant or a function in a group must have a leading doc comment "
                        "('//! ...')\n", fileName, read_line_number(line, lineNumber), trimmed.c_str());
                    // the other errors of the file are reported too
                    valid = false;
                }
            }

            copied.text(line);
            addText(buf, line);
        }
        checkBuf(buf);

        if (!fmap.empty() && !cmap.empty()) {
            error("group has both constants and functions defined in it; this is invalid\n");
            valid = false;
        }
    }

    operator bool() const {
        return valid;
    }

    strlist_t precalculateUnitTest() const {
        strlist_t ret;

        std::string mock_filename = fileName;
        std::replace(mock_filename.begin(), mock_filename.end(), '.', '_');

        std::string v = "test_" + mock_filename + "_" + std::to_string(unitLineNumber);
        ret.push_back(v);

        return ret;
    }

    int serializeUnitTest(FILE* fp) const {
        //fprintf(fp, "# Group::serializeUnitTest\n");
        fprintf(fp, "    # %s: %d\n", fileName, unitLineNumber);

        if (fmap.empty())
            return 0;

        strlist_t names = precalculateUnitTest();
        fprintf(fp, "    private %s() {\n", names[0].c_str());

        // first serialize text
        for (unsigned i = 0; i < tlist.size(); ++i) {
            //fprintf(fp, "        # text\n");
            tlist[i]->serializeUnitTest(fp);
        }
        // now serialize function group members//fputc('\n', fp);
            for (fmap_t::const_iterator i = fmap.begin(), e = fmap.end(); i != e; ++i) {
            //fprintf(fp, "        # func group: %s\n", i->first.c_str());
            if (i->second->serializeUnitTest(fp))
                return -1;
        }

        fprintf(fp, "        assertEq(True, False, \"assertion placeholder; the real test needs to be implemented\");\n");
        fprintf(fp, "    }");

        return 0;
    }

    int serializeFunctionCpp(FILE* fp) const {
        if (fmap.empty())
            return 0;

        // first serialize text
        for (unsigned i = 0; i < tlist.size(); ++i)
            tlist[i]->serializeCpp(fp);

        // now serialize function group members
        //fputc('\n', fp);
        for (fmap_t::const_iterator i = fmap.begin(), e = fmap.end(); i != e; ++i)
            if (i->second->serializeCpp(fp))
                return -1;

        return 0;
    }
    //! returns true if the binding of a constant of the group calls qore_ns_add_runtime_constant()
    bool hasRuntimeConstants() const {
        for (cmap_t::const_iterator i = cmap.begin(), e = cmap.end(); i != e; ++i) {
            if (i->second->isRuntimeConstant()) {
                return true;
            }
        }
        return false;
    }

    int serializeCppConstantBindings(FILE* fp) const {
        // first serialize text
        for (unsigned i = 0; i < tlist.size(); ++i)
            tlist[i]->serializeCpp(fp);

        if (!cmap.empty()) {
            //fputc('\n', fp);
            for (cmap_t::const_iterator i = cmap.begin(), e = cmap.end(); i != e; ++i)
                if (i->second->serializeCppBinding(fp, ns))
                    return -1;
        }
        return 0;
    }

    int serializeCppFunctionBindings(FILE* fp) const {
        if (!fmap.empty()) {
            //fputc('\n', fp);
            for (fmap_t::const_iterator i = fmap.begin(), e = fmap.end(); i != e; ++i)
                if (i->second->serializeCppBinding(fp))
                    return -1;
        }
        return 0;
    }

    int serializeFunctionDox(FILE* fp) {
        if (fmap.empty())
            return 0;

        if (ns.empty())
            fputs("\n//! main Qore-language namespace\nnamespace Qore {\n", fp);
        else {
            outputNamespaceStart(fp);
        }

        // serialize group header doc
        serialize_dox_comment(fp, doc);

        // every function is written even if one fails, so that all errors are reported
        int rc = 0;
        fputc('\n', fp);
        for (fmap_t::const_iterator i = fmap.begin(), e = fmap.end(); i != e; ++i) {
            if (i->second->serializeDox(fp)) {
                rc = -1;
            }
        }

        // serialize group trailer
        fputs("///@}\n", fp);

        outputNamespaceEnd(fp);

        return rc;
    }

    int serializeConstantDox(FILE* fp, bool needs_prefix) {
        if (cmap.empty())
            return 0;

        if (needs_prefix) {
            if (ns.empty())
                fputs("\n//! main Qore-language namespace\nnamespace Qore {\n", fp);
            else {
                outputNamespaceStart(fp);
            }
        }
        // serialize group header doc
        serialize_dox_comment(fp, doc);

        // every constant is written even if one fails, so that all errors are reported
        int rc = 0;
        fputc('\n', fp);
        for (cmap_t::const_iterator i = cmap.begin(), e = cmap.end(); i != e; ++i) {
            if (i->second->serializeDox(fp)) {
                rc = -1;
            }
        }

        // serialize group trailer
        fputs("///@}\n", fp);

        if (needs_prefix) {
            outputNamespaceEnd(fp);
        }

        return rc;
    }

    bool hasFunctions() const {
        return !fmap.empty();
    }

    bool hasConstants() const {
        return !cmap.empty();
    }

    void serializeMetadataFunctionsJson(FILE* fp, bool& first) const {
        for (auto& i : fmap) {
            i.second->serializeMetadataFunctionJson(fp, ns, first);
        }
    }

    void serializeMetadataConstantsJson(FILE* fp, bool& first) const {
        for (auto& i : cmap) {
            i.second->serializeMetadataConstantJson(fp, ns, first);
        }
    }

    // Emit all functions and constants in this @defgroup as Qore-syntax
    // stubs wrapped in the group's `ns=...` namespace.  Groups with no
    // functions or constants emit nothing (tlist-only groups are
    // C++-side documentation and don't need compile-time stubs).
    int serializeStub(FILE* fp) {
        if (fmap.empty() && cmap.empty()) {
            return 0;
        }
        int ns_depth = outputQoreNamespaceStart(fp);
        for (auto& i : fmap) {
            if (i.second->serializeStub(fp)) {
                return -1;
            }
        }
        for (auto& i : cmap) {
            if (i.second->serializeStub(fp)) {
                return -1;
            }
        }
        outputQoreNamespaceEnd(fp, ns_depth);
        return 0;
    }
};

typedef std::vector<Group*> grouplist_t;

class Groups {
protected:
    grouplist_t grouplist;
    bool has_funcs, has_constants, cccp_done, cdox_done;
    //! true once the include of serializeRuntimeConstantInclude() has been written
    bool rci_done;

public:
    Groups() : has_funcs(false), has_constants(false), cccp_done(false), cdox_done(false), rci_done(false) {
    }

    ~Groups() {
        clear();
    }

    int add(Group*  g) {
        grouplist.push_back(g);
        if (!has_funcs && g->hasFunctions())
            has_funcs = true;
        else if (!has_constants && g->hasConstants())
            has_constants = true;
        return !(*g);
    }

    bool empty() const {
        return grouplist.empty();
    }

    strlist_t precalculateUnitTest() const {
        strlist_t ret;

        if (!has_funcs)
            return ret;

        for (unsigned i = 0; i < grouplist.size(); ++i) {
            strlist_t v = grouplist[i]->precalculateUnitTest();
            ret.insert(ret.end(), v.begin(), v.end());
        } return ret;
    }

    int serializeUnitTest(FILE* fp) const {
        //fprintf(fp, "# Groups::serializeUnitTest\n");

        if (!has_funcs)
            return 0;

        for (unsigned i = 0; i < grouplist.size(); ++i) {
            if (grouplist[i]->serializeUnitTest(fp)) {
                return -1;
            }
        }
        return 0;
    }

    int serializeFunctionCpp(FILE* fp, const char* rootName) {
        if (!has_funcs)
            return 0;

        for (unsigned i = 0; i < grouplist.size(); ++i)
            if (grouplist[i]->serializeFunctionCpp(fp))
                return -1;

        // now serialize function bindings
        fprintf(fp, "\nDLLLOCAL void init_%s_functions(QoreNamespace& ns) {\n", rootName);

        add_init_code(fp);

        for (unsigned i = 0; i < grouplist.size(); ++i)
            if (grouplist[i]->serializeCppFunctionBindings(fp))
                return -1;

        // serialize any constants
        //if (serializeCppConstantBindings(fp))
        //   return -1;

        fputs("\n}\n", fp);

        return 0;
    }

    int serializeConstantCpp(FILE* fp, const char* rootName) {
        log(LL_DEBUG, "Groups::serializeConstantCpp() has_constants=%d\n", has_constants);
        if (!has_constants || cccp_done || !has_constants)
            return 0;

        serializeRuntimeConstantInclude(fp);

        // now serialize constant bindings
        fprintf(fp, "\nDLLLOCAL void init_%s_constants(QoreNamespace& ns) {\n", rootName);

        add_init_code(fp);

        // serialize constants
        if (serializeCppConstantBindings(fp))
            return -1;

        fputs("\n}\n", fp);

        return 0;
    }

    //! writes the include of the declaration that the bindings of runtime and domain-qualified constants call, once
    /** Such a binding calls qore_ns_add_runtime_constant(), which is declared in an internal header: the generated file
        includes it itself, so that it also compiles as a unit of its own (a build without -DSINGLE_COMPILATION_UNIT,
        where no other file of the library has included it).  Called at file scope before the function that the
        bindings are written in: init_<root>_constants() (serializeConstantCpp()), or the init function of a class,
        which the bindings are written in when the file has one (ClassElement::serializeCpp())
    */
    void serializeRuntimeConstantInclude(FILE* fp) {
        if (rci_done || cccp_done || !has_constants) {
            return;
        }
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            if (grouplist[i]->hasRuntimeConstants()) {
                fputs("\n#include \"qore/intern/QoreNamespaceIntern.h\"\n", fp);
                rci_done = true;
                return;
            }
        }
    }

    int serializeCppConstantBindings(FILE* fp) {
        if (cccp_done || !has_constants)
            return 0;
        cccp_done = true;

        for (unsigned i = 0; i < grouplist.size(); ++i)
            if (grouplist[i]->serializeCppConstantBindings(fp))
                return -1;
        return 0;
    }

    int serializeFunctionDox(FILE* fp) {
        if (!has_funcs)
            return 0;

        // every group is written even if one fails, so that all errors are reported
        int rc = 0;
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            if (grouplist[i]->serializeFunctionDox(fp)) {
                rc = -1;
            }
        }

        return rc;
    }

    int serializeConstantDox(FILE* fp, bool needs_prefix = false) {
        if (cdox_done || !has_constants)
            return 0;
        cdox_done = true;

        // every group is written even if one fails, so that all errors are reported
        int rc = 0;
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            if (grouplist[i]->serializeConstantDox(fp, needs_prefix)) {
                rc = -1;
            }
        }
        return rc;
    }

    void serializeMetadataFunctionsJson(FILE* fp, bool& first) const {
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            grouplist[i]->serializeMetadataFunctionsJson(fp, first);
        }
    }

    int serializeStub(FILE* fp) {
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            if (grouplist[i]->serializeStub(fp)) {
                return -1;
            }
        }
        return 0;
    }

    void serializeMetadataConstantsJson(FILE* fp, bool& first) const {
        for (unsigned i = 0; i < grouplist.size(); ++i) {
            grouplist[i]->serializeMetadataConstantsJson(fp, first);
        }
    }

    void clear() {
        for (unsigned i = 0; i < grouplist.size(); ++i)
            delete grouplist[i];
        grouplist.clear();
    }
};

static Groups groups;

class AbstractElement {
public:
    virtual~ AbstractElement() {
    }

    virtual int serializeCpp(FILE* fp) = 0;
    virtual int serializeDox(FILE* fp) = 0;
    virtual int serializeJavadoc() = 0;
    virtual int serializeUnitTest(FILE* fp) = 0;
    virtual strlist_t precalculateUnitTest() = 0;
    // Emits a Qore-syntax compile-time declaration into the .stub.qc
    // output.  Used by qcc to resolve references to classes / hashdecls /
    // enums that are implemented in C++ when parsing ahead-of-time.  The
    // body of each method is synthetic — just enough to type-check — so
    // a stub can be parsed standalone without any C++ backing.
    //
    // Default: no-op (TextElement has nothing to emit).
    virtual int serializeStub(FILE* /*fp*/) {
        return 0;
    }
};

struct HashDeclInfo {
    std::string comment;
    std::string type;
    std::string value;
    // True when the qpp source declared the member as `Type name();`
    // — a default-construction initializer.  Qore's hashdecl grammar
    // auto-invokes the default constructor for the member's type when
    // the containing hashdecl is instantiated, so the parenthesised
    // form is semantically distinct from `Type name;` (no default
    // init, member stays NOTHING until assigned).  Preserved so the
    // Qore-syntax stub round-trips the qpp source faithfully.
    bool default_construct = false;

    // where the member is declared, for diagnostics
    std::string file;
    unsigned line = 0;

    HashDeclInfo(std::string&& comment, std::string&& type, std::string&& value)
        : comment(comment), type(type), value(value) {
    }

    HashDeclInfo(std::string&& comment, std::string&& type, std::string&& value, bool dc, const char* file,
            unsigned line)
        : comment(comment), type(type), value(value), default_construct(dc), file(file), line(line) {
    }

    int serializeCpp(FILE* fp, const char* name, const std::string& hdname) {
        std::string qtype;
        if (get_qore_type(type, qtype)) {
            // the reason has been reported; this names the declaration (qore#7956)
            error("%s:%u: hashdecl member '%s': cannot generate the type '%s'\n", file.c_str(), line, name,
                type.c_str());
            return -1;
        }

        size_t i = qtype.find(hdname);
        if (i != std::string::npos)
            qtype.replace(i, hdname.size(), "hd");

        std::string valexp;
        if (!value.empty()) {
            if (get_qore_value(value, valexp))
                return -1;
        }
        fprintf(fp, "    hd->addMember(\"%s\", %s, QoreValue(%s));\n", name, qtype.c_str(),
            valexp.empty() ? "" : valexp.c_str());
        return 0;
    }

    int serializeDox(FILE* fp, const char* name) {
        process_comment(comment);

        fprintf(fp, "    %s\n", comment.c_str());
        fprintf(fp, "    %s %s", type.c_str(), name);
        if (!value.empty()) {
            fprintf(fp, " = %s", value.c_str());
        }
        fprintf(fp, ";\n");
        return 0;
    }
};

class HashDecl : public AbstractElement, protected NamespaceElement {
public:
    HashDecl(std::string&& comment, std::string& str, FILE* fp, const char* fileName, unsigned& lineNumber) : comment(comment) {
        const char* p = str.c_str();
        while (*p && *p == ' ')
            ++p;

        if (!*p) {
            error("%s:%d: premature EOF reading hashdecl\n", fileName, lineNumber);
            valid = false;
            return;
        }

        const char* p1 = p;

        while (*p1 && idnschar(*p1))
            ++p1;

        if (*p1 == '<') {
            unsigned ac = 0;
            do {
                if (*p1 == '<') {
                    ++ac;
                } else if (*p1 == '>') {
                    assert(ac);
                    --ac;
                }
                ++p1;
            } while (*p1 && ac);

            if (ac) {
                error("%s:%d: unbalanced angle brackets in hashdecl declaration\n", fileName, lineNumber);
                valid = false;
                return;
            }
        }

        if (!*p1) {
            error("%s:%d: premature EOF reading hashdecl\n", fileName, lineNumber);
            valid = false;
            return;
        }

        name.assign(p, p1 - p);

        {
            std::string base;
            strlist_t params;
            strmap_t defaults;
            strmap_t bounds;
            int prc = parse_parameterized_declaration(name, base, params, defaults, bounds);
            if (prc < 0) {
                valid = false;
                return;
            }
            if (prc > 0) {
                name = base;
                type_params = params;
                type_param_defaults = defaults;
                type_param_bounds = bounds;

                strset_t seen;
                for (const std::string& tp : type_params) {
                    if (!seen.insert(tp).second) {
                        error("%s:%d: hashdecl '%s' has duplicate type parameter '%s'\n", fileName, lineNumber,
                            name.c_str(), tp.c_str());
                        valid = false;
                    }
                    if (tp.empty() || (!qore_isalpha(tp[0]) && tp[0] != '_')) {
                        error("%s:%d: hashdecl '%s' has invalid type parameter name '%s'\n", fileName, lineNumber,
                            name.c_str(), tp.c_str());
                        valid = false;
                        continue;
                    }
                    for (char c : tp) {
                        if (!idchar(c)) {
                            error("%s:%d: hashdecl '%s' has invalid type parameter name '%s'\n", fileName,
                                lineNumber, name.c_str(), tp.c_str());
                            valid = false;
                            break;
                        }
                    }
                }
                if (!valid) {
                    return;
                }
            }
        }

        {
            size_t i = name.rfind(':');
            if (i != std::string::npos) {
                ns = name.substr(0, i - 1);
                name.erase(0, i + 1);
            }
        }

        //printf("hashdecl '%s'\n", name.c_str());

        // skip whitespace
        while (whitespace(*p1))
            ++p1;

        // Check for inheritance: hashdecl Child inherits Parent { ... }
        if (!strncmp(p1, "inherits", 8) && (whitespace(p1[8]) || !p1[8])) {
            p1 += 8;
            while (whitespace(*p1))
                ++p1;

            const char* parent_start = p1;
            int angle_depth = 0;
            while (*p1) {
                if (*p1 == '<') {
                    ++angle_depth;
                } else if (*p1 == '>') {
                    if (!angle_depth) {
                        error("%s:%d: unbalanced angle brackets in parent hashdecl declaration\n",
                            fileName, lineNumber);
                        valid = false;
                        return;
                    }
                    --angle_depth;
                } else if (!angle_depth && (*p1 == '{' || whitespace(*p1))) {
                    break;
                }
                ++p1;
            }
            if (angle_depth) {
                error("%s:%d: unbalanced angle brackets in parent hashdecl declaration\n", fileName, lineNumber);
                valid = false;
                return;
            }

            parent_name.assign(parent_start, p1 - parent_start);
            trim(parent_name);
            if (parent_name.empty()) {
                error("%s:%d: missing parent hashdecl name after 'inherits'\n", fileName, lineNumber);
                valid = false;
                return;
            }

            while (whitespace(*p1))
                ++p1;
        }

        if (*p1 != '{') {
            error("%s:%d: missing open bracket '{' after the hashdecl name\n", fileName, lineNumber);
            valid = false;
            return;
        }

        ++p1;
        // skip whitespace
        while (whitespace(*p1))
            ++p1;

        if (*p1) {
            error("%s:%d: invalid character '%c' in hashdecl declaration; only whitespace is acceptable after the '{' "
                "char\n", fileName, lineNumber, *p1);
            valid = false;
            return;
        }

        // true while reading a block comment that is not a member's documentation
        bool in_comment = false;
        while (true) {
            std::string line;

            if (read_line(lineNumber, line, fp)) {
                error("%s:%d: premature EOF reading hashdecl declaration\n", fileName, lineNumber);
                valid = false;
                return;
            }

            unsigned line_no = read_line_number(line, lineNumber);
            trim(line);

            if (in_comment) {
                size_t end = line.find("*/");
                if (end == std::string::npos) {
                    continue;
                }
                in_comment = false;
                // any text after the comment is checked below
                line.erase(0, end + 2);
                trim(line);
                if (line.empty()) {
                    continue;
                }
            }

            // block comments are allowed between member declarations
            if (!line.compare(0, 2, "/*")) {
                size_t end = line.find("*/", 2);
                if (end == std::string::npos) {
                    in_comment = true;
                    continue;
                }
                // any text after the comment is checked below
                line.erase(0, end + 2);
                trim(line);
                if (line.empty()) {
                    continue;
                }
            }

            // got a declaration
            if (!line.compare(0, 3, "//!")) {
                // check for block comment
                std::string cdoc = line;
                line.clear();
                if (read_line(lineNumber, line, fp)) {
                    error("%s:%d: premature EOF reading hashdecl declaration\n", fileName, lineNumber);
                    valid = false;
                    return;
                }
                // consecutive "//!" lines are one comment, as doxygen reads them (MULTILINE_CPP_IS_BRIEF); the
                // declaration follows them (qore#7956)
                while (true) {
                    std::string next = line;
                    trim(next);
                    if (next.compare(0, 3, "//!")) {
                        break;
                    }
                    cdoc += "\n    ";
                    cdoc += next;
                    line.clear();
                    if (read_line(lineNumber, line, fp)) {
                        error("%s:%d: premature EOF reading hashdecl declaration\n", fileName, lineNumber);
                        valid = false;
                        return;
                    }
                }
                size_t t = line.find("/**", 3);
                if (t != std::string::npos) {
                    // Check if the block comment is complete on this line
                    // Search for */ starting after the /** (position t + 3)
                    if (line.find("*/", t + 3) == std::string::npos) {
                        // Multi-line block comment - need to read more
                        if (get_dox_comment(fileName, lineNumber, line, fp, true)) {
                            valid = false;
                            return;
                        }
                    }
                    trim_end(line);
                    cdoc += "\n";
                    cdoc += line;
                    line.clear();

                    if (read_line(lineNumber, line, fp)) {
                        error("%s:%d: premature EOF reading hashdecl declaration\n", fileName, lineNumber);
                        valid = false;
                        return;
                    }
                }

                // parse declaration: type name [= exp];
                unsigned decl_line = read_line_number(line, lineNumber);
                std::string type;
                if (getType(line, type, fileName, lineNumber))
                    return;
                // a type starts with an identifier, optionally after '*' (or-nothing) or '::' (qore#7956)
                if (type.empty() || !(idchar(type[0]) || type[0] == '*' || type[0] == ':')) {
                    error("%s:%u: hashdecl '%s': invalid member type '%s' in declaration: %s%s\n", fileName, decl_line,
                        this->name.c_str(), type.c_str(), type.c_str(), line.c_str());
                    valid = false;
                    return;
                }
                std::string name;
                if (getName(line, name, fileName, lineNumber))
                    return;

                if (hdmap.find(name) != hdmap.end()) {
                    error("%s:%d: hashdecl key '%s' defined twice\n", fileName, lineNumber, name.c_str());
                    valid = false;
                    return;
                }

                //log(LL_DEBUG, "B line: '%s'\n", line.c_str());

                std::string exp;
                bool default_construct = false;
                if (getKeyExp(line, exp, default_construct, fileName, lineNumber, fp))
                    return;

                //log(LL_DEBUG, "A line: '%s', exp: '%s'\n", line.c_str(), exp.c_str());

                // save hashdecl
                hdmap.insert(hdmap_t::value_type(name, HashDeclInfo(std::move(cdoc), std::move(type),
                    std::move(exp), default_construct, fileName, decl_line)));
                //log(LL_DEBUG, "hashdecl '%s' %s = '%s'; %s\n", this->name.c_str(), name.c_str(), exp.c_str(), cdoc.c_str());
                continue;
            }

            if (line == "}") {
                break;
            }

            // blank lines and line comments are allowed between member declarations
            if (line.empty() || !line.compare(0, 2, "//")) {
                continue;
            }

            // anything else, such as a member declaration without a "//!" comment, would be left out of the
            // hashdecl
            error("%s:%u: hashdecl '%s': every member declaration needs a //! comment; this line would be left out "
                "of the hashdecl: %s\n", fileName, line_no, name.c_str(), line.c_str());
            valid = false;
        }
    }

    virtual int serializeCpp(FILE* fp) override {
        std::string ns_path;
        if (ns.empty()) {
            ns_path = "::Qore::";
            ns_path += name;
        } else {
            if (ns[0] == ':') {
                ns_path = ns;
            } else {
                ns_path = "::";
                ns_path += ns;
            }
            ns_path += "::";
            ns_path += name;
        }

        fprintf(fp, "TypedHashDecl* init_hashdecl_%s(QoreNamespace& ns) {\n", name.c_str());
        fprintf(fp, "    std::string hd_path = ns.getPath(true);\n");
        fprintf(fp, "    if (hd_path == \"::\") {\n        hd_path.clear();\n    } else if (!hd_path.empty()) {\n        hd_path += \"::\";\n    }\n");
        fprintf(fp, "    hd_path += \"%s\";\n", name.c_str());
        fprintf(fp, "    if (hd_path.rfind(\"::\", 0) != 0) {\n        hd_path.insert(0, \"::\");\n    }\n");
        fprintf(fp, "    TypedHashDecl* hd = new TypedHashDecl(\"%s\", hd_path.c_str());\n", name.c_str());
        for (const std::string& p : type_params) {
            strmap_t::const_iterator def = type_param_defaults.find(p);
            strmap_t::const_iterator bound = type_param_bounds.find(p);
            if (def == type_param_defaults.end() && bound == type_param_bounds.end()) {
                fprintf(fp, "    hd->addTypeParameter(\"%s\");\n", p.c_str());
            } else if (bound == type_param_bounds.end()) {
                fprintf(fp, "    hd->addTypeParameter(\"%s\", \"%s\");\n", p.c_str(),
                    json_escape_string(def->second).c_str());
            } else {
                std::string def_arg = def == type_param_defaults.end()
                    ? "nullptr"
                    : "\"" + json_escape_string(def->second) + "\"";
                fprintf(fp, "    hd->addTypeParameter(\"%s\", %s, \"%s\");\n", p.c_str(),
                    def_arg.c_str(),
                    json_escape_string(bound->second).c_str());
            }
        }

        // get type name to substitute references to self if necessary
        std::string tname = "hashdecl" + name;
        TypeParamContext type_param_context(type_params, "hd", true);

        // Set parent hashdecl if there is inheritance
        if (!parent_name.empty()) {
            std::string parent_base;
            strlist_t parent_args;
            int prc = parse_parameterized_type(parent_name, parent_base, parent_args);
            if (prc < 0) {
                return -1;
            }
            if (prc > 0) {
                std::string parent_var;
                get_type_name(parent_var, parent_base);
                std::string type_vec;
                if (make_type_vec_expr(parent_args, type_vec)) {
                    return -1;
                }
                fprintf(fp, "    {\n");
                fprintf(fp, "        const TypedHashDecl* qpp_parent = hashdecl%s->getParameterizedHashDecl(%s);\n",
                    parent_var.c_str(), type_vec.c_str());
                fprintf(fp, "        if (!qpp_parent) {\n");
                fprintf(fp, "            return nullptr;\n");
                fprintf(fp, "        }\n");
                fprintf(fp, "        hd->setParent(qpp_parent);\n");
                fprintf(fp, "    }\n");
            } else {
                std::string parent_var = parent_name;
                size_t i = parent_var.rfind(':');
                if (i != std::string::npos) {
                    parent_var.erase(0, i + 1);
                }
                fprintf(fp, "    hd->setParent(hashdecl%s);\n", parent_var.c_str());
            }
        }

        for (auto& i : hdmap) {
            if (i.second.serializeCpp(fp, i.first.c_str(), tname))
                return -1;
        }

        fprintf(fp, "    ns.addSystemHashDecl(hd);\n    return hd;\n}\n\n");
        return 0;
    }

    virtual int serializeDox(FILE* fp) override {
        if (ns.empty())
            fputs("\n//! main Qore-language namespace\nnamespace Qore {\n", fp);
        else {
            outputNamespaceStart(fp);
        }

        // serialize hashdecl doc
        process_comment(comment);
        fprintf(fp, "%s", comment.c_str());
        std::string qore_name = getQoreName();
        if (!parent_name.empty()) {
            fprintf(fp, "struct %s : %s {\n", qore_name.c_str(), parent_name.c_str());
        } else {
            fprintf(fp, "struct %s {\n", qore_name.c_str());
        }
        for (auto& i : hdmap)
            if (i.second.serializeDox(fp, i.first.c_str()))
                return -1;
        fputs("};\n", fp);
        outputNamespaceEnd(fp);
        return 0;
    }

    // Emit a Qore-syntax `public hashdecl Name [inherits Parent] { ... }`
    // stub with each member's type/name/initializer.  Three forms:
    //   - `Type name;`      (plain — no initializer)
    //   - `Type name();`    (default-construct — Qore auto-invokes
    //                        the member type's default constructor
    //                        when the containing hashdecl is
    //                        instantiated; distinct from the plain
    //                        form, which leaves the member as
    //                        NOTHING)
    //   - `Type name = val;` (explicit initializer expression,
    //                        passed through from qpp verbatim)
    virtual int serializeStub(FILE* fp) override {
        int ns_depth = outputQoreNamespaceStart(fp);

        fputs("public hashdecl ", fp);
        std::string qore_name = getQoreName();
        fputs(qore_name.c_str(), fp);
        if (!parent_name.empty()) {
            fputs(" inherits ", fp);
            fputs(parent_name.c_str(), fp);
        }
        fputs(" {\n", fp);
        for (auto& i : hdmap) {
            fputs("    ", fp);
            fputs(i.second.type.c_str(), fp);
            fputc(' ', fp);
            fputs(i.first.c_str(), fp);
            if (!i.second.value.empty()) {
                fputs(" = ", fp);
                fputs(i.second.value.c_str(), fp);
            } else if (i.second.default_construct) {
                fputs("()", fp);
            }
            fputs(";\n", fp);
        }
        fputs("}\n", fp);
        outputQoreNamespaceEnd(fp, ns_depth);
        return 0;
    }

    virtual int serializeUnitTest(FILE* fp) override {
        return 0;
    }

    virtual int serializeJavadoc() override {
        return 0;
    }

    virtual strlist_t precalculateUnitTest() override {
        return strlist_t();
    }

    operator bool() const {
        return valid;
    }

    void serializeMetadataJson(FILE* fp, bool& first) const {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        if (!ns.empty()) {
            fprintf(fp, ",\"namespace_path\":\"%s\"", json_escape_string(ns).c_str());
        }
        if (!type_params.empty()) {
            fputs(",\"type_parameters\":[", fp);
            for (unsigned i = 0; i < type_params.size(); ++i) {
                if (i) {
                    fputc(',', fp);
                }
                fprintf(fp, "\"%s\"", json_escape_string(type_params[i]).c_str());
            }
            fputc(']', fp);
            if (!type_param_defaults.empty()) {
                fputs(",\"type_parameter_defaults\":{", fp);
                bool first_default = true;
                for (const std::string& p : type_params) {
                    strmap_t::const_iterator def = type_param_defaults.find(p);
                    if (def == type_param_defaults.end()) {
                        continue;
                    }
                    if (!first_default) {
                        fputc(',', fp);
                    }
                    first_default = false;
                    fprintf(fp, "\"%s\":\"%s\"", json_escape_string(p).c_str(),
                        json_escape_string(def->second).c_str());
                }
                fputc('}', fp);
            }
            if (!type_param_bounds.empty()) {
                fputs(",\"type_parameter_bounds\":{", fp);
                bool first_bound = true;
                for (const std::string& p : type_params) {
                    strmap_t::const_iterator bound = type_param_bounds.find(p);
                    if (bound == type_param_bounds.end()) {
                        continue;
                    }
                    if (!first_bound) {
                        fputc(',', fp);
                    }
                    first_bound = false;
                    fprintf(fp, "\"%s\":\"%s\"", json_escape_string(p).c_str(),
                        json_escape_string(bound->second).c_str());
                }
                fputc('}', fp);
            }
        }
        serialize_metadata_description(fp, comment);
        if (!parent_name.empty()) {
            fprintf(fp, ",\"parent_name\":\"%s\"", json_escape_string(parent_name).c_str());
        }
        fputs(",\"members\":[", fp);
        bool first_member = true;
        for (auto& i : hdmap) {
            if (!first_member) {
                fputc(',', fp);
            }
            first_member = false;
            fprintf(fp, "{\"name\":\"%s\",\"type_name\":\"%s\"",
                json_escape_string(i.first).c_str(),
                json_escape_string(i.second.type).c_str());
            serialize_metadata_description(fp, i.second.comment);
            if (!i.second.value.empty()) {
                fprintf(fp, ",\"default_value\":\"%s\"", json_escape_string(i.second.value).c_str());
            }
            fputc('}', fp);
        }
        fputs("]}", fp);
    }

protected:
    std::string comment;
    std::string name;
    std::string parent_name;  // parent hashdecl name for inheritance
    strlist_t type_params;
    strmap_t type_param_defaults;
    strmap_t type_param_bounds;
    typedef std::map<std::string, HashDeclInfo> hdmap_t;
    hdmap_t hdmap;
    bool valid = true;

    std::string getQoreName() const {
        std::string rv = name;
        if (!type_params.empty()) {
            rv += "<";
            for (unsigned i = 0; i < type_params.size(); ++i) {
                if (i) {
                    rv += ", ";
                }
                rv += type_params[i];
                strmap_t::const_iterator bound = type_param_bounds.find(type_params[i]);
                if (bound != type_param_bounds.end()) {
                    rv += ": ";
                    rv += bound->second;
                }
                strmap_t::const_iterator def = type_param_defaults.find(type_params[i]);
                if (def != type_param_defaults.end()) {
                    rv += " = ";
                    rv += def->second;
                }
            }
            rv += ">";
        }
        return rv;
    }

    int getType(std::string& line, std::string& type, const char* fileName, unsigned& lineNumber) {
        int bc = 0;
        unsigned i = 0;

        while (i < line.size() && whitespace(line[i]))
            ++i;

        while (i < line.size()) {
            switch (line[i]) {
                case '<':
                    ++bc;
                    break;
                case '>':
                    if (!bc) {
                        error("%s:%d: error reading key type in hashdecl declaration (%s)\n", fileName, lineNumber, line.c_str());
                        valid = false;
                        return -1;
                    }
                    --bc;
            }
            if (!bc && whitespace(line[i]))
                break;
            type += line[i];

            ++i;
        }
        line.erase(0, i);
        //log(LL_DEBUG, "hashdecl key type '%s'\n", type.c_str());
        return 0;
    }

    int getName(std::string& line, std::string& name, const char* fileName, unsigned& lineNumber) {
        unsigned i = 0;
        while (i < line.size() && whitespace(line[i]))
            ++i;
        while (i < line.size()) {
            if (!idchar(line[i]))
                break;
            name += line[i];
            ++i;
        }
        if (name.empty()) {
            valid = false;
            error("%s:%d: error reading key name in hashdecl declaration ('%s')\n", fileName, lineNumber, line.c_str());
            return -1;
        }
        line.erase(0, i);
        //log(LL_DEBUG, "hashdecl key name '%s'\n", name.c_str());
        return 0;
    }

    int getKeyExp(std::string& line, std::string& exp, bool& default_construct,
            const char* fileName, unsigned& lineNumber, FILE* fp) {
        //log(LL_DEBUG, "line: '%s'\n", line.c_str());
        // trim off trailing newline and spaces
        line.erase(line.size() - 1);
        trim(line);
        // issue #2838 line could be empty by this point
        if (line.empty() || line[line.size() - 1] != ';') {
            // re-add newline
            line += '\n';
            if (read_until_close(fileName, lineNumber, line, fp, ';')) {
                error("%s:%d: expecting hashdecl key definition; got: %s (%c)\n", fileName, lineNumber, line.c_str(),
                    line[line.size() - 1]);
                valid = false;
                return -1;
            }
        }

        size_t i = line.find('=');
        if (i != std::string::npos) {
            line.erase(line.size() - 1);
            line.erase(0, i + 1);
            trim(line);

            exp = line;
        } else {
            // No `=`: distinguish `Type name;` from `Type name();`.
            // The latter is Qore syntax for "default-construct this
            // member when the containing hashdecl is instantiated",
            // and must round-trip into the .stub.qc output to preserve
            // observed runtime behaviour (qore -Me 'hashdecl T {
            // Mutex m(); } hash<T> h(); printf("%Y\n", h);' ->
            // m: {<Mutex object>}).
            std::string probe = line;
            // strip trailing `;`
            if (!probe.empty() && probe.back() == ';') {
                probe.pop_back();
            }
            trim(probe);
            if (probe == "()") {
                default_construct = true;
            }
        }
        return 0;
    }
};

struct EnumMemberInfo {
    std::string comment;
    std::string value;           // explicit value (may be empty for auto-increment)
    std::string computed_value;  // computed value (set during parsing for auto-increment)

    EnumMemberInfo(std::string&& c, std::string&& v, std::string&& cv)
        : comment(std::move(c)), value(std::move(v)), computed_value(std::move(cv)) {}

    int serializeCpp(FILE* fp, const char* n, const std::string& baseType) const {
        // Use computed_value which handles auto-increment
        // For string enums, wrap the value in QoreStringNode to avoid implicit bool conversion
        if (baseType == "string") {
            fprintf(fp, "    ed->addMember(\"%s\", new QoreStringNode(%s));\n", n, computed_value.c_str());
        } else {
            fprintf(fp, "    ed->addMember(\"%s\", %s);\n", n, computed_value.c_str());
        }
        return 0;
    }

    int serializeDox(FILE* fp, const char* n) const {
        if (!comment.empty()) {
            std::string c = comment;
            process_comment(c);
            fprintf(fp, "%s\n", c.c_str());
        }
        fprintf(fp, "    %s", n);
        // Show explicit value in docs if provided
        if (!value.empty()) {
            fprintf(fp, " = %s", value.c_str());
        }
        fprintf(fp, ",\n");
        return 0;
    }
};

class Enum : public AbstractElement, protected NamespaceElement {
public:
    Enum(std::string&& c, std::string& str, FILE* fp, const char* fileName, unsigned& lineNumber)
        : comment(std::move(c)), baseType("int") {
        const char* p = str.c_str();
        while (*p && *p == ' ') {
            ++p;
        }

        // Extract enum name
        const char* p1 = p;
        while (*p1 && idnschar(*p1)) {
            ++p1;
        }

        if (p1 == p) {
            error("%s:%d: missing enum name\n", fileName, lineNumber);
            valid = false;
            return;
        }

        name.assign(p, p1 - p);

        // Handle namespace prefix
        {
            size_t i = name.rfind(':');
            if (i != std::string::npos) {
                ns = name.substr(0, i - 1);
                name.erase(0, i + 1);
            }
        }

        while (whitespace(*p1)) {
            ++p1;
        }

        // Check for optional base type
        if (*p1 == ':') {
            ++p1;
            while (whitespace(*p1)) {
                ++p1;
            }

            const char* type_start = p1;
            while (*p1 && idchar(*p1)) {
                ++p1;
            }

            baseType.assign(type_start, p1 - type_start);

            // Validate base type
            if (baseType != "int" && baseType != "string" && baseType != "float" && baseType != "number") {
                error("%s:%d: invalid enum base type '%s'; must be int, string, float, or number\n",
                      fileName, lineNumber, baseType.c_str());
                valid = false;
                return;
            }

            while (whitespace(*p1)) {
                ++p1;
            }
        }

        if (*p1 != '{') {
            error("%s:%d: missing '{' after enum declaration\n", fileName, lineNumber);
            valid = false;
            return;
        }

        {
            std::string key = name;
            enum_base_type_map[key] = baseType;
            if (!ns.empty()) {
                enum_base_type_map[ns + "::" + name] = baseType;
            }
        }

        if (parseMembers(fp, fileName, lineNumber)) {
            valid = false;
        }
    }

    virtual int serializeCpp(FILE* fp) override {
        std::string ns_path;
        if (ns.empty()) {
            ns_path = "::Qore::" + name;
        } else {
            ns_path = (ns[0] == ':') ? ns : ("::" + ns);
            ns_path += "::" + name;
        }

        // Map base type to C++ type info
        std::string base_type_info;
        if (baseType == "int") {
            base_type_info = "bigIntTypeInfo";
        } else if (baseType == "string") {
            base_type_info = "stringTypeInfo";
        } else if (baseType == "float") {
            base_type_info = "floatTypeInfo";
        } else if (baseType == "number") {
            base_type_info = "numberTypeInfo";
        }

        fprintf(fp, "QoreEnumDecl* init_enum_%s(QoreNamespace& ns) {\n", name.c_str());
        fprintf(fp, "    QoreEnumDecl* ed = new QoreEnumDecl(\"%s\", \"%s\", %s);\n",
                name.c_str(), ns_path.c_str(), base_type_info.c_str());

        for (auto& m : members) {
            m.second.serializeCpp(fp, m.first.c_str(), baseType);
        }

        fprintf(fp, "    ns.addSystemEnum(ed);\n    return ed;\n}\n\n");
        return 0;
    }

    virtual int serializeDox(FILE* fp) override {
        if (ns.empty()) {
            fputs("\n//! main Qore-language namespace\nnamespace Qore {\n", fp);
        } else {
            outputNamespaceStart(fp);
        }

        // serialize enum doc
        process_comment(comment);
        fprintf(fp, "%s", comment.c_str());

        if (baseType == "int") {
            fprintf(fp, "enum %s {\n", name.c_str());
        } else {
            fprintf(fp, "enum %s : %s {\n", name.c_str(), baseType.c_str());
        }

        for (auto& m : members) {
            m.second.serializeDox(fp, m.first.c_str());
        }

        fputs("};\n", fp);
        outputNamespaceEnd(fp);
        return 0;
    }

    // Emit a Qore-syntax `public enum Name : base { A = v, ... }` stub.
    // For `int`-based enums the grammar allows omitting the base type;
    // every other base (`string`/`float`/`number`) needs an explicit
    // colon annotation.
    virtual int serializeStub(FILE* fp) override {
        int ns_depth = outputQoreNamespaceStart(fp);

        fputs("public enum ", fp);
        fputs(name.c_str(), fp);
        if (baseType != "int") {
            fprintf(fp, " : %s", baseType.c_str());
        }
        fputs(" {\n", fp);
        bool first = true;
        for (auto& m : members) {
            if (!first) {
                fputs(",\n", fp);
            }
            first = false;
            fprintf(fp, "    %s", m.first.c_str());
            // computed_value is always populated (handles auto-increment);
            // value may be empty for auto-assigned members.
            if (!m.second.computed_value.empty()) {
                fputs(" = ", fp);
                if (baseType == "string") {
                    // computed_value for string base is a bare C++ expr
                    // like "abc"; emit verbatim (qpp parses Qore-syntax
                    // strings already).
                    fputs(m.second.computed_value.c_str(), fp);
                } else {
                    fputs(m.second.computed_value.c_str(), fp);
                }
            }
        }
        if (!first) {
            fputs("\n", fp);
        }
        fputs("}\n", fp);
        outputQoreNamespaceEnd(fp, ns_depth);
        return 0;
    }

    virtual int serializeUnitTest(FILE* fp) override {
        return 0;
    }

    virtual int serializeJavadoc() override {
        return 0;
    }

    virtual strlist_t precalculateUnitTest() override {
        return strlist_t();
    }

    operator bool() const {
        return valid;
    }

    void serializeMetadataJson(FILE* fp, bool& first) const {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        if (!ns.empty()) {
            fprintf(fp, ",\"namespace_path\":\"%s\"", json_escape_string(ns).c_str());
        }
        serialize_metadata_description(fp, comment);
        fprintf(fp, ",\"base_type\":\"%s\"", json_escape_string(baseType).c_str());
        fputs(",\"values\":[", fp);
        bool first_val = true;
        for (auto& m : members) {
            if (!first_val) {
                fputc(',', fp);
            }
            first_val = false;
            fprintf(fp, "{\"name\":\"%s\"", json_escape_string(m.first).c_str());
            if (!m.second.computed_value.empty()) {
                fprintf(fp, ",\"value\":\"%s\"", json_escape_string(m.second.computed_value).c_str());
            }
            if (!m.second.comment.empty()) {
                serialize_metadata_description(fp, m.second.comment);
            }
            fputc('}', fp);
        }
        fputs("]}", fp);
    }

protected:
    std::string comment;
    std::string name;
    std::string baseType;  // "int" (default), "string", "float", "number"
    std::vector<std::pair<std::string, EnumMemberInfo>> members;
    bool valid = true;

    int parseMembers(FILE* fp, const char* fileName, unsigned& lineNumber) {
        int64_t next_int_value = 0;  // for auto-increment

        while (true) {
            std::string line;
            if (read_line(lineNumber, line, fp)) {
                error("%s:%d: premature EOF reading enum\n", fileName, lineNumber);
                return -1;
            }

            trim(line);

            // Skip empty lines
            if (line.empty()) {
                continue;
            }

            // End of enum
            if (line == "}" || line == "};") {
                break;
            }

            // Handle documentation comment
            std::string cdoc;
            if (!line.compare(0, 3, "//!")) {
                cdoc = line;
                line.clear();
                if (read_line(lineNumber, line, fp)) {
                    error("%s:%d: premature EOF reading enum\n", fileName, lineNumber);
                    return -1;
                }
                trim(line);
            }

            // Parse: IDENTIFIER [= expression] [,]
            const char* p = line.c_str();

            // Get member name
            const char* p1 = p;
            while (*p1 && idchar(*p1)) {
                ++p1;
            }

            if (p1 == p) {
                error("%s:%d: expected enum member name\n", fileName, lineNumber);
                return -1;
            }

            std::string member_name(p, p1 - p);
            p = p1;

            while (whitespace(*p)) {
                ++p;
            }

            // Check for explicit value
            std::string explicit_value;
            std::string computed_value;

            if (*p == '=') {
                ++p;
                while (whitespace(*p)) {
                    ++p;
                }

                // Read value until comma or end
                const char* val_start = p;
                while (*p && *p != ',' && *p != '\n') {
                    ++p;
                }
                explicit_value.assign(val_start, p);
                trim(explicit_value);

                // For int base type, try to parse for next auto-increment
                if (baseType == "int") {
                    try {
                        next_int_value = std::stoll(explicit_value) + 1;
                    } catch (...) {
                        // Non-integer expression, just use as-is
                    }
                }
                computed_value = explicit_value;
            } else {
                // Auto-increment (only for numeric types)
                if (baseType == "string") {
                    error("%s:%d: string enum members require explicit values\n", fileName, lineNumber);
                    return -1;
                }
                computed_value = std::to_string(next_int_value);
                next_int_value++;
            }

            members.push_back({member_name, EnumMemberInfo(std::move(cdoc),
                              std::move(explicit_value), std::move(computed_value))});

            // Skip trailing comma
            while (*p == ',' || whitespace(*p)) {
                ++p;
            }
        }

        return 0;
    }
};

class TextElement : public AbstractElement {
protected:
    std::string buf;

public:
    TextElement(const std::string& n_buf):buf(n_buf) {
        //log(LL_DEBUG, "TextElement::TextElement() str=%s", n_buf.c_str());
    }

    virtual int serializeJavadoc() {
        return 0;
    }

    virtual int serializeCpp(FILE* fp) {
        output_file(fp, buf);
        return 0;
    }

    virtual int serializeDox(FILE* fp) {
        //return serialize_dox_comment(fp, buf);
        return 0;
    }

    virtual strlist_t precalculateUnitTest() {
        strlist_t ret;
        return ret;
    }

    virtual int serializeUnitTest(FILE* fp) {
        return 0;
    }
};

class Method : public CodeBase {
protected:
    std::string pseudo_arg;
    std::string pseudo_var;
    //! true if the receiver of the pseudo-method is a pointer, which is null if it is not of the class's type
    bool pseudo_ptr = false;
    //! the condition that a receiver that is not a pointer is valid (the "argcheck" attribute of the class)
    std::string pseudo_argcheck;
    //! the guard call that the method's stub makes first, if any (qore#7338)
    std::string guard_call;
    bool const_method;

    void serializeCppConstructor(FILE* fp, const char* cname) const {
        serializeQoreConstructorPrototypeComment(fp, cname);
        fprintf(fp,
            "static void %s_%s(QoreObject* self, const QoreListNode* args, RuntimeConfig& runtime_cfg, ExceptionSink* xsink) {\n",
            cname, vname.c_str());
        serializeArgs(fp, cname, false);
        fprintf(fp, "# %d \"%s\"\n", line, fileName.c_str());
        output_file(fp, code);
        fputs("\n}\n\n", fp);
    }

    void serializeCppDestructor(FILE* fp, const char* cname, const char* arg) const {
        serializeQoreDestructorCopyPrototypeComment(fp, cname);
        fprintf(fp,
            "static void %s_destructor(QoreObject* self, %s, RuntimeConfig& runtime_cfg, ExceptionSink* xsink) {\n",
            cname, arg);
        fprintf(fp, "# %d \"%s\"\n", line, fileName.c_str());
        output_file(fp, code);
        fputs("\n}\n\n", fp);
    }

    void serializeCppCopy(FILE* fp, const char* cname, const char* arg) const {
        serializeQoreDestructorCopyPrototypeComment(fp, cname);
        fprintf(fp,
            "static void %s_copy(QoreObject* self, QoreObject* old, %s, RuntimeConfig& runtime_cfg, ExceptionSink* xsink) {\n",
            cname, arg);
        fprintf(fp, "# %d \"%s\"\n", line, fileName.c_str());
        output_file(fp, code);
        fputs("\n}\n\n", fp);
    }

    int serializeCppConstructorBinding(FILE* fp, const char* cname, const char* UC) const {
        fputc('\n', fp);
        serializeQoreConstructorPrototypeComment(fp, cname, 4);

        // Wrap in QoreBuiltinSrcLocHelper scope so reflection can report
        // the declaring .qpp file+line — see serializeCppBinding above.
        fprintf(fp, "    {\n");
        fprintf(fp, "        QoreBuiltinSrcLocHelper _qpp_src_loc_h(\"%s\", %u);\n",
            cpp_source_path(fileName).c_str(), line);
        fprintf(fp, "        QC_%s->%s(%s_%s, %s, ", UC, "addConstructor", cname, vname.c_str(), get_access(attr));
        flags_output_cpp(fp, flags, attr & QCA_USES_EXTRA_ARGS);
        fputs(", ", fp);
        dom_output_cpp(fp, dom);

        if (serializeBindingArgs(fp))
            return -1;

        fputs(");\n", fp);
        fputs("    }\n", fp);

        return 0;
    }

    int serializeCppDestructorBinding(FILE* fp, const char* cname, const char* UC) const {
        fputc('\n', fp);
        serializeQoreDestructorCopyPrototypeComment(fp, cname, 4);
        fprintf(fp, "    QC_%s->setDestructor((q_destructor_t)%s_destructor);\n", UC, cname);
        return 0;
    }

    int serializeCppCopyBinding(FILE* fp, const char* cname, const char* UC) const {
        fputc('\n', fp);
        serializeQoreDestructorCopyPrototypeComment(fp, cname, 4);
        fprintf(fp, "    QC_%s->setCopy((q_copy_t)%s_copy);\n", UC, cname);
        return 0;
    }

    void serializeQoreDestructorCopyPrototypeComment(FILE* fp, const char* cname, unsigned indent = 0, const char* comment_str = "//") const {
        serializeQoreAttrComment(fp, indent, comment_str);
        fprintf(fp, "%s::%s() {}\n", cname, name.c_str());
    }

    void serializeQoreConstructorPrototypeComment(FILE* fp, const char* cname, unsigned indent = 0, const char* comment_str = "//") const {
        serializeQoreAttrComment(fp, indent, comment_str);
        fprintf(fp, "%s::constructor(", cname);
        serializeQoreParams(fp);
        fputs(") {}\n", fp);
    }

    void serializeQorePrototypeComment(FILE* fp, const char* cname, unsigned indent = 0, const char* comment_str = "//") const {
        serializeQoreAttrComment(fp, indent, comment_str);
        fprintf(fp, "%s %s::%s(", return_type.empty()? "nothing" : return_type.c_str(), cname, name.c_str());
        serializeQoreParams(fp);
        fputs(")", fp);
        if (const_method) {
            fputs(" const", fp);
        }
        if (attr & QCA_ABSTRACT)
            fputc(';', fp);
        else
            fputs("{}", fp);
        fputc('\n', fp);
    }

    const char* getMethodType() const {
        return "q_method_t";
    }

    std::string getJavaAttrs() const {
        std::string attrs;
        if (!(attr & (QCA_PRIVATE | QCA_PRIVATE_INTERNAL))) {
            attrs += "public ";
        }
        if (attr & QCA_SYNCHRONIZED) {
            attrs += "synchronized ";
        }
        if (attr & QCA_ABSTRACT) {
            attrs += "abstract ";
        }
        return attrs;
    }

    std::string getJavaDoc() const {
        return get_java_doc(docs, 4);
    }

    std::string getJavaArgs() const {
        std::string rv;
        size_t size = params.size();
        if (size && params[size - 1].type == "...") {
            --size;
        }

        if (size) {
            for (unsigned i = 0; i < size; ++i) {
                std::string javatype = CodeBase::getJavaType(params[i].type);
                // FIXME: process default args and add variants
                rv += javatype.c_str();
                rv += " ";
                rv += params[i].name;
                if (i != (size - 1)) {
                    rv += ", ";
                }
            }
        }
        return rv;
    }

    void serializeJavadocConstructor(FILE* fp, const char* cname) const {
        serializeQoreConstructorPrototypeComment(fp, cname, 4);

        std::string doc = getJavaDoc();
        fprintf(fp, "%s", doc.c_str());
        std::string attrs = getJavaAttrs();
        std::string args = getJavaArgs();
        fprintf(fp, "    %s%s(%s) throws Throwable {\n", attrs.c_str(), cname, args.c_str());
        fputs("    }\n\n", fp);
    }

public:
    //! sets the condition that the receiver of a pseudo-method that is not a pointer is valid (see pseudo_argcheck)
    void setPseudoArgCheck(const std::string& check) {
        pseudo_argcheck = check;
    }

    //! sets the guard call that the method's stub makes first (qore#7338)
    void setGuard(const std::string& call) {
        guard_call = call;
    }

    Method(const std::string& fn, const std::string& n_name, attr_t n_attr, const paramlist_t& n_params, const std::string& n_docs, const std::string& n_return_type, const strlist_t& n_flags, const strlist_t& n_dom, const std::string& n_code, unsigned n_line, bool n_doconly, const char* n_pseudo_arg, bool n_stub_only = false) :
               CodeBase(fn, n_name, n_attr, n_params, n_docs, n_return_type, n_flags, n_dom, n_code, n_line, n_doconly, n_stub_only),
               const_method(false) {
        if (n_pseudo_arg && n_pseudo_arg[0]) {
            pseudo_arg = n_pseudo_arg;
            std::string::size_type i = pseudo_arg.find('=');
            if (i != std::string::npos) {
                bool valid = true;
                --i;
                bool found = false;
                size_t end = 0;
                while (true) {
                    if (!i) {
                        valid = false;
                        break;
                    }
                    if (found) {
                        if (pseudo_arg[i] == ' ' || pseudo_arg[i] == '*') {
                            ++i;
                            break;
                        }
                    } else if (pseudo_arg[i] != ' ') {
                        end = i + 1;
                        found = true;
                    }
                    --i;
                }

                if (!valid) {
                    error("%s: cannot find pseudo var name in '%s'\n", getDiagLocation().c_str(),
                        pseudo_arg.c_str());
                    // the method is invalid, which stops parsing of the file
                    CodeBase::valid = false;
                    return;
                }

                pseudo_var = pseudo_arg.substr(i, end - i);
                pseudo_ptr = pseudo_arg.find('*') < i;
                //log(LL_DEBUG, "Method::Method() %s:%d '%s' pseudo_arg: '%s' pseudo_var: '%s'\n", fn.c_str(), line, name.c_str(), pseudo_arg.c_str(), pseudo_var.c_str());
            }
        }
        //log(LL_DEBUG, "Method::Method() %s:%d '%s'\n", fn.c_str(), line, name.c_str());
    }

    Method(const std::string& fn, const std::string& n_name, attr_t n_attr, const paramlist_t& n_params,
            const std::string& n_docs, const std::string& n_return_type, const strlist_t& n_flags,
            const strlist_t& n_dom, const std::string& n_code, unsigned n_line, bool n_doconly,
            const char* n_pseudo_arg, bool n_stub_only, bool n_const_method)
            : Method(fn, n_name, n_attr, n_params, n_docs, n_return_type, n_flags, n_dom, n_code, n_line,
                n_doconly, n_pseudo_arg, n_stub_only) {
        const_method = n_const_method;
    }

    virtual ~Method() {
    }

    void serializeUnitTestMethod(FILE* fp, const char* cname) const {
        serializeQorePrototypeComment(fp, cname, 8, "#");
    }

    void serializeUnitTestStatic(FILE* fp, const char* cname) const {
        serializeQorePrototypeComment(fp, cname, 8, "#");
    }

    // Emit one method as a Qore-syntax member of the class stub — access
    // modifiers first, then return type (or blank for implicit nothing),
    // then `name(params)` and either `;` (abstract) or a synthetic body
    // (see emit_stub_default_body).  constructor / destructor / copy are
    // emitted by their literal keyword with no return type.
    int serializeStubMethod(FILE* fp) const {
        if (doconly) {
            return 0;
        }

        fputs("    ", fp);

        // Abstract-ness is dropped for stub-only methods: they exist
        // solely to satisfy parse-time name lookup, and enforcing an
        // abstract slot would force derived classes to match the
        // stub's signature exactly.  The orphan-abstract pattern is
        // precisely for cases where derived classes HAVE DIFFERENT
        // signatures (different arity or param types) that only
        // co-exist because the base has no concrete abstract slot —
        // see parse()'s orphan-abstract handler and the Qorus case
        // of LocalQorusService/RemoteQorusService's callMethodImpl
        // (2-param vs 6-param).  Emitting as a concrete stub lets
        // callers through the base type resolve the name, while
        // derived overloads retain their freedom.
        if ((attr & QCA_ABSTRACT) && !stub_only) {
            fputs("abstract ", fp);
        }
        if (attr & QCA_STATIC) fputs("static ", fp);
        if (attr & QCA_PRIVATE) fputs("private ", fp);
        if (attr & QCA_PRIVATE_INTERNAL) fputs("private:internal ", fp);
        if (attr & QCA_SYNCHRONIZED) fputs("synchronized ", fp);

        if (name == "constructor") {
            fputs("constructor(", fp);
            if (serializeQoreParams(fp)) {
                return -1;
            }
            fputs(") {}\n", fp);
            return 0;
        }
        if (name == "destructor") {
            fputs("destructor() {}\n", fp);
            return 0;
        }
        if (name == "copy") {
            fputs("copy() {}\n", fp);
            return 0;
        }

        if (!return_type.empty()) {
            fputs(return_type.c_str(), fp);
            fputc(' ', fp);
        }
        fputs(name.c_str(), fp);
        fputc('(', fp);
        if (serializeQoreParams(fp)) {
            return -1;
        }
        fputc(')', fp);
        if (const_method) {
            fputs(" const", fp);
        }

        if ((attr & QCA_ABSTRACT) && !stub_only) {
            fputs(";\n", fp);
        } else {
            // stub_only abstract methods emit as concrete stubs (see
            // comment above re: derived-class signature freedom).
            fputc(' ', fp);
            emit_stub_default_body(fp, return_type);
            fputc('\n', fp);
        }
        return 0;
    }

    void serializeMetadataMethodJson(FILE* fp, const std::string& class_name, bool& first) const {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        std::string sig = buildMetadataSignature(class_name.c_str());
        if (const_method) {
            sig += " const";
        }
        fprintf(fp, ",\"signature\":\"%s\"", json_escape_string(sig).c_str());
        fprintf(fp, ",\"return_type\":\"%s\"",
            json_escape_string(return_type.empty() ? "nothing" : return_type).c_str());
        serialize_metadata_description(fp, docs);
        fputs(",\"params\":", fp);
        serializeMetadataParamsJson(fp);
        serializeMetadataNamedArgsJson(fp);

        const char* access_str = "public";
        if (attr & QCA_PRIVATE) {
            access_str = "private";
        } else if (attr & QCA_PRIVATE_INTERNAL) {
            access_str = "private:internal";
        }
        fprintf(fp, ",\"access\":\"%s\"", access_str);
        fprintf(fp, ",\"is_static\":%s", (attr & QCA_STATIC) ? "true" : "false");
        fprintf(fp, ",\"is_abstract\":%s", (attr & QCA_ABSTRACT) ? "true" : "false");
        fprintf(fp, ",\"is_const_method\":%s", const_method ? "true" : "false");
        fputs(",\"flags\":", fp);
        serializeMetadataFlagsJson(fp);
        fputs(",\"domains\":", fp);
        serializeMetadataDomainsJson(fp);
        fputc('}', fp);
    }

    void serializeNormalJavadocMethod(FILE* fp, const char* cname) const {
        if (name == "constructor") {
            serializeJavadocConstructor(fp, cname);
            return;
        }
        // ignore destructor and copy methods in Java
        if (name == "destructor" || name == "copy") {
            return;
        }

        serializeQorePrototypeComment(fp, cname, 4);

        std::string doc = getJavaDoc();
        fprintf(fp, "%s", doc.c_str());
        std::string attrs = getJavaAttrs();
        std::string args = getJavaArgs();
        std::string rt = getJavaReturnType();
        fprintf(fp, "    %s%s %s(%s) throws Throwable {\n", attrs.c_str(), rt.c_str(), name.c_str(), args.c_str());
        fputs("    }\n\n", fp);
    }

    void serializeStaticJavadocMethod(FILE* fp, const char* cname) const {
        serializeQorePrototypeComment(fp, cname, 4);

        std::string doc = getJavaDoc();
        fprintf(fp, "%s", doc.c_str());
        std::string attrs = getJavaAttrs();
        std::string args = getJavaArgs();
        std::string rt = getJavaReturnType();
        fprintf(fp, "    static %s%s %s(%s) throws Throwable {\n", attrs.c_str(), rt.c_str(), name.c_str(),
            args.c_str());
        fputs("    }\n\n", fp);
    }

    void serializeNormalCppMethod(FILE* fp, const char* cname, const char* arg) const {
        assert(!(attr & QCA_STATIC));

        if (doconly)
            return;

        // stub_only methods never get a C++ body — the Method exists
        // solely to populate the `.stub.qc` output.  Skip here so the
        // class's init function doesn't end up referencing unresolved
        // class-name types (e.g. Qore-source classes not visible to
        // qpp) in its type-vector emission.
        if (stub_only)
            return;

        if (name == "constructor") {
            serializeCppConstructor(fp, cname);
            return;
        }
        if (name == "destructor") {
            serializeCppDestructor(fp, cname, arg);
            return;
        }
        if (name == "copy") {
            serializeCppCopy(fp, cname, arg);
            return;
        }

        if (attr & QCA_ABSTRACT)
            return;

        serializeQorePrototypeComment(fp, cname);

        fprintf(fp, "static %s %s_%s(QoreObject* self, %s, const QoreListNode* args, RuntimeConfig& runtime_cfg, " \
            "ExceptionSink* xsink) {\n", getReturnType(), cname, vname.c_str(), arg);

        serializeArgs(fp, cname);
        if (!guard_call.empty()) {
            fprintf(fp, "    if (%s) {\n        return QoreValue();\n    }\n", guard_call.c_str());
        }
        if (!pseudo_arg.empty()) {
            bool found = false;
            // see if the pseudo arg is referenced
            size_t i = 0;
            //log(LL_DEBUG, "code: %s var: %s\n", code.c_str(), pseudo_var.c_str());
            while (true) {
                i = code.find(pseudo_var, i);
                if (i == std::string::npos)
                    break;
                //log(LL_DEBUG, "testing %c and %c (%s)\n", code[i - 1], code[i + pseudo_var.size()], pseudo_var.c_str());
                if ((!i || !idchar(code[i - 1])) && ((i + pseudo_var.size() == code.size())
                                                     || !idchar(code[i + pseudo_var.size()]))) {
                    found = true;
                    break;
                }
                ++i;
                if (i == code.size())
                    break;
            }
            if (found) {
                fprintf(fp, "    %s;\n", pseudo_arg.c_str());
                // the accessor of a receiver that is not of the class's type raises an exception and gives no
                // receiver (qore#7363)
                if (pseudo_ptr) {
                    fprintf(fp, "    if (!%s) {\n        return QoreValue();\n    }\n", pseudo_var.c_str());
                } else if (!pseudo_argcheck.empty()) {
                    fprintf(fp, "    if (!(%s)) {\n        return QoreValue();\n    }\n", pseudo_argcheck.c_str());
                }
            }
        }
        fprintf(fp, "# %d \"%s\"\n    ", line, fileName.c_str());
        output_file(fp, code);

        if (!has_return && returnsNothing())
            fprintf(fp, "\n    return QoreValue();");

        fputs("\n}\n\n", fp);
    }

    int serializeNormalCppBinding(FILE* fp, const char* cname, const char* UC) const {
        if (doconly)
            return 0;

        // stub_only methods have no `addMethod` / `addAbstractMethod`
        // binding: the runtime class keeps its abstract slot unset so
        // incompatible derived overrides can co-exist (the whole
        // reason stub_only exists — see parse()'s orphan-abstract
        // handler).
        if (stub_only)
            return 0;

        if (name == "constructor")
            return serializeCppConstructorBinding(fp, cname, UC);

        if (name == "destructor")
            return serializeCppDestructorBinding(fp, cname, UC);

        if (name == "copy")
            return serializeCppCopyBinding(fp, cname, UC);

        fputc('\n', fp);
        serializeQorePrototypeComment(fp, cname, 4);

        // get return type
        std::string cppt;
        if (get_qore_type(return_type, cppt))
            return -1;

        // Wrap addMethod / addAbstractMethod in a QoreBuiltinSrcLocHelper
        // scope so reflection reports the declaring .qpp file+line.
        fprintf(fp, "    {\n");
        fprintf(fp, "        QoreBuiltinSrcLocHelper _qpp_src_loc_h(\"%s\", %u);\n",
            cpp_source_path(fileName).c_str(), line);
        fprintf(fp, "        QC_%s->", UC);
        if (attr & QCA_ABSTRACT)
            fprintf(fp, "%s(\"%s\", %s, ", const_method ? "addConstAbstractMethod" : "addAbstractMethod",
                    name.c_str(), get_access(attr));
        else
            fprintf(fp, "%s(\"%s\", (%s)%s_%s, %s, ", const_method ? "addConstMethod" : "addMethod",
                    name.c_str(), getMethodType(), cname, vname.c_str(), get_access(attr));

        flags_output_cpp(fp, flags, attr & QCA_USES_EXTRA_ARGS);
        fputs(", ", fp);
        if (!(attr & QCA_ABSTRACT)) {
            dom_output_cpp(fp, dom);
            fprintf(fp, ", ");
        }
        fprintf(fp, "%s", cppt.c_str());

        // Use vector-based arguments for abstract methods to avoid varargs ABI issues
        // with NaN-boxed QoreValue across shared library boundaries
        if (attr & QCA_ABSTRACT) {
            if (serializeBindingArgsVectors(fp))
                return -1;
        } else {
            if (serializeBindingArgs(fp))
                return -1;
        }

        fputs(");\n", fp);
        fputs("    }\n", fp);

        return 0;
    }

    void serializeStaticCppMethod(FILE* fp, const char* cname, const char* arg) const {
        assert(attr & QCA_STATIC);

        if (doconly || stub_only)
            return;

        serializeQorePrototypeComment(fp, cname);

        fprintf(fp, "static %s static_%s_%s(const QoreListNode* args, RuntimeConfig& runtime_cfg, ExceptionSink* xsink) " \
            "{\n", getReturnType(), cname, vname.c_str());
        serializeArgs(fp, cname);
        fprintf(fp, "# %d \"%s\"\n", line, fileName.c_str());
        output_file(fp, code);

        if (!has_return && returnsNothing())
            fprintf(fp, "\n    return QoreValue();");

        fputs("\n}\n\n", fp);
    }

    int serializeStaticCppBinding(FILE* fp, const char* cname, const char* UC) const {
        assert(attr & QCA_STATIC);

        if (doconly || stub_only)
            return 0;

        fputc('\n', fp);
        serializeQorePrototypeComment(fp, cname, 4);

        // get return type
        std::string cppt;
        if (get_qore_type(return_type, cppt))
            return -1;

        // Wrap addStaticMethod in a QoreBuiltinSrcLocHelper scope so
        // reflection reports the declaring .qpp file+line.
        fprintf(fp, "    {\n");
        fprintf(fp, "        QoreBuiltinSrcLocHelper _qpp_src_loc_h(\"%s\", %u);\n",
            cpp_source_path(fileName).c_str(), line);
        fprintf(fp, "        QC_%s->addStaticMethod(\"%s\", (%s)static_%s_%s, %s, ",
            UC, name.c_str(), getFunctionType(), cname, vname.c_str(), get_access(attr));
        flags_output_cpp(fp, flags, attr & QCA_USES_EXTRA_ARGS);
        fputs(", ", fp);
        dom_output_cpp(fp, dom);
        fprintf(fp, ", %s", cppt.c_str());

        if (serializeBindingArgs(fp))
            return -1;

        fputs(");\n", fp);
        fputs("    }\n", fp);

        return 0;
    }

    int serializeDox(FILE* fp) {
        if (attr & QCA_PRIVATE)
            fputs("\nprotected:\n", fp);
        else if (attr & QCA_PRIVATE_INTERNAL)
            fputs("\nprivate:\n", fp);
        else
            fputs("\npublic:\n", fp);

        int rc = serialize_dox_comment(fp, docs, dom, flags, getDiagLocation());

        //fputs("    ", fp);
        if (attr & QCA_STATIC)
            fputs("static ", fp);
        else if (attr & QCA_ABSTRACT)
            fputs("abstract ", fp);

        serializeQoreCppType(fp, return_type);
        fprintf(fp, " %s(", name.c_str());

        for (unsigned i = 0; i < params.size(); ++i) {
            if (i)
                fputs(", ", fp);
            const Param& p = params[i];
            serializeQoreCppType(fp, p.type);
            fputc(' ', fp);
            fputs(p.name.c_str(), fp);
            if (!p.val.empty()) {
                fputs(" = ", fp);
                std::string qv;
                if (get_dox_value(p.val, qv))
                    return -1;
                fputs(qv.c_str(), fp);
            }
        }
        fputs(const_method ? ") const;\n" : ");\n", fp);
        return rc;
    }
};

class ClassElement : public AbstractElement, protected NamespaceElement {
protected:
    typedef std::multimap<std::string, Method*> mmap_t;

    std::string fileName,          // file name
        name,                      // class name
        doc,                       // doc string
        arg,                       // argument for non-static methods
        argcheck,                  // the condition that the receiver of a pseudo-class's method is valid
        guard,                     // the guard function called first by every non-static method (qore#7338)
        defbase,                   // default builtin base class
        scons,                     // system constructor
        serializer,                // class serializer function
        deserializer;              // class deserializer function

    strlist_t vparents;            // builtin virtual base/parent classes
    strlist_t type_params;         // formal generic type parameters
    strmap_t type_param_defaults;  // formal generic type parameter defaults
    strmap_t type_param_bounds;    // formal generic type parameter bounds

    paramlist_t public_members;    // public members
    paramlist_t private_members;   // private members
    paramlist_t internal_members;  // internal members

    strlist_t dom;                 // functional domains
    //! the functional domains that every method of the class has unless it is exempted from them (qore#9125)
    strlist_t method_dom;
    //! the functional domains that deleting an object of the class (or of a subclass) needs (qore#9125)
    strlist_t delete_dom;

    mmap_t normal_mmap,            // normal method map
        static_mmap;               // static method map

    //! a class constant (qore#1789): "const Class::NAME = value;" in the class's qpp file
    struct ClassConstant {
        std::string name, value, doc, fileName;
        unsigned line;
    };
    //! the class constants in the order of their definitions
    std::vector<ClassConstant> class_constants;
    //! the function that gives the Qore values that the private data of the class holds (qore#7745), or empty
    std::string values_visitor;

    bool valid = true,
        upm = false,               // unset public member flag
        is_pseudo = false,
        is_final = false,
        is_deprecated = false,
        //! the private data of the class holds no Qore value, object or code (qore#7745)
        no_qore_values = false,
        registrable = false,
        immutable = false,
        module_public = true,
        raw_accepts_parameterized = false,
        raw_construction_defaults_to_auto = false;

    void addElement(strlist_t& l, const std::string& str, size_t start, size_t end = std::string::npos) {
        std::string se(str, start, end);
        trim(se);
        l.push_back(se);
    }

    void parseMembers(ClassAccess access, const std::string& x) {
        strlist_t pml;
        if (get_string_list(pml, x, ',', true)) {
            valid = false;
            return;
        }

        for (unsigned i = 0; i < pml.size(); ++i) {
            bool is_static = false;
            if (pml[i].rfind("static ", 0) == 0) {
                is_static = true;
                pml[i].erase(0, 7);
            }

            size_t ab = pml[i].rfind('>');
            if (ab == std::string::npos) {
                ab = 0;
            } else {
                ++ab;
            }

            size_t p = pml[i].find(' ', ab);
            if (p == std::string::npos) {
                error("class '%s' has member without type: '%s'\n", name.c_str(), pml[i].c_str());
                valid = false;
                continue;
            }
            std::string type(pml[i], 0, p);
            std::string name(pml[i], p + 1);

            if (access == Public) {
                public_members.push_back(Param(type, name, "", "", is_static));
            } else if (access == Private) {
                private_members.push_back(Param(type, name, "", "", is_static));
            } else {
                internal_members.push_back(Param(type, name, "", "", is_static));
            }
        }
    }

public:
    ClassElement(const char* fn, const std::string& n_name, const strmap_t& props, const std::string& n_doc) :
        fileName(fn), name(n_name), doc(n_doc) {
        if (!name.empty() && name[0] != '<') {
            std::string base;
            strlist_t params;
            strmap_t defaults;
            strmap_t bounds;
            int prc = parse_parameterized_declaration(name, base, params, defaults, bounds);
            if (prc < 0) {
                valid = false;
            } else if (prc > 0) {
                name = base;
                type_params = params;
                type_param_defaults = defaults;
                type_param_bounds = bounds;

                strset_t seen;
                for (const std::string& p : type_params) {
                    if (!seen.insert(p).second) {
                        error("class '%s' has duplicate type parameter '%s'\n", name.c_str(), p.c_str());
                        valid = false;
                    }
                    if (p.empty() || (!qore_isalpha(p[0]) && p[0] != '_')) {
                        error("class '%s' has invalid type parameter name '%s'\n", name.c_str(), p.c_str());
                        valid = false;
                        continue;
                    }
                    for (char c : p) {
                        if (!idchar(c)) {
                            error("class '%s' has invalid type parameter name '%s'\n", name.c_str(), p.c_str());
                            valid = false;
                            break;
                        }
                    }
                }
            }
        }
        log(LL_DETAIL, "parsing Qore class '%s'\n", name.c_str());

        if (name.size() && name[0] == '<' && name[name.size() - 1] == '>')
            is_pseudo = true;

        // process properties
        for (strmap_t::const_iterator i = props.begin(), e = props.end(); i != e; ++i) {
            log(LL_DEBUG, "+ prop: '%s': '%s'\n", i->first.c_str(), i->second.c_str());

            // parse domain
            if (i->first == "dom") {
                if (dom_get(dom, i->second))
                    valid = false;
                continue;
            }

            // the functional domains of every method of the class, unless a method is exempted from one with
            // [dom_exempt=<domains>: <reason>] (qore#9125)
            if (i->first == "method_dom") {
                // an empty value is an unknown domain for dom_get()
                if (dom_get(method_dom, i->second)) {
                    valid = false;
                }
                continue;
            }

            // the functional domains that deleting an object of the class needs: code restricted from one of them
            // cannot delete such an object, with the delete operator or by deleting the container that holds it, and
            // only releases it (qore#9125)
            if (i->first == "delete_dom") {
                if (dom_get(delete_dom, i->second)) {
                    valid = false;
                }
                continue;
            }

            if (i->first == "arg") {
                arg = i->second;
                log(LL_DEBUG, "+ arg: %s\n", arg.c_str());
                continue;
            }

            if (i->first == "argcheck") {
                argcheck = i->second;
                log(LL_DEBUG, "+ argcheck: %s\n", argcheck.c_str());
                continue;
            }

            // the function that gives the Qore values that the private data holds, for the value-aware
            // registration checks (qore#7745)
            if (i->first == "values_visitor") {
                values_visitor = i->second;
                log(LL_DEBUG, "+ values_visitor: %s\n", values_visitor.c_str());
                continue;
            }

            // the guard function that every non-static method calls first, unless the method opts out with
            // [guard=none]: guard(self, <arg>, <kind>, xsink) returns non-zero after raising an exception (qore#7338)
            if (i->first == "guard") {
                guard = i->second;
                log(LL_DEBUG, "+ guard: %s\n", guard.c_str());
                continue;
            }

            if (i->first == "flags") {
                strlist_t l;
                get_string_list(l, i->second);

                for (unsigned i = 0; i < l.size(); ++i) {
                    if (l[i] == "unsetPublicMemberFlag") {
                        upm = true;
                        continue;
                    }
                    if (l[i] == "final") {
                        is_final = true;
                        continue;
                    }
                    if (l[i] == "deprecated") {
                        is_deprecated = true;
                        continue;
                    }
                    // the private data holds no Qore objects, closures or call references (scalar values only)
                    // (qore#7745)
                    if (l[i] == "noQoreValues") {
                        no_qore_values = true;
                        continue;
                    }
                    // an object of the class, which has a values visitor, may be held by a registered object
                    // (qore#6948)
                    if (l[i] == "registrable") {
                        registrable = true;
                        continue;
                    }
                    // the private data of the class, which has a values visitor, is never changed after its object
                    // is created (qore#6948)
                    if (l[i] == "immutable") {
                        immutable = true;
                        continue;
                    }
                    error("class '%s' has unknown flag: '%s'\n", name.c_str(), l[i].c_str());
                    valid = false;
                }
                continue;
            }

            if (i->first == "public_members") {
                parseMembers(Public, i->second);
                continue;
            }

            if (i->first == "private_members") {
                parseMembers(Private, i->second);
                continue;
            }

            if (i->first == "internal_members") {
                parseMembers(Internal, i->second);
                continue;
            }

            if (i->first == "system_constructor") {
                scons = i->second;
                log(LL_DEBUG, "+ system_constructor: %s\n", scons.c_str());
                continue;
            }

            if (i->first == "ns") {
                ns = i->second;
                log(LL_DEBUG, "+ namespace: %s\n", ns.c_str());
                continue;
            }

            if (i->first == "vparent") {
                if (get_string_list(vparents, i->second, ',', true)) {
                    valid = false;
                    continue;
                }
                for (unsigned i = 0; i < vparents.size(); ++i) {
                    trim(vparents[i]);
                    log(LL_DEBUG, "+ virtual base class: %s\n", vparents[i].c_str());
                    if (is_pseudo) {
                        size_t ps = vparents[i].size();
                        if (!ps || vparents[i][0] != '<' || vparents[i][ps - 1] != '>') {
                            error("virtual parent '%s' is invalid for a pseudo-class (must be '<name>')\n", vparents[i].c_str());
                            valid = false;
                        }
                        else if (vparents.size() > 1) {
                            error("pseudo-classes can only have 1 parent class\n");
                            valid = false;
                        }
                    }
                }
                continue;
            }

            if (i->first == "legacy_raw") {
                if (!i->second.empty() && i->second != "true") {
                    error("prop: '%s': '%s' - must be empty or \"true\"\n", i->first.c_str(), i->second.c_str());
                    valid = false;
                }
                raw_accepts_parameterized = true;
                raw_construction_defaults_to_auto = true;
                continue;
            }

            if (i->first == "legacy_raw_accepts") {
                if (!i->second.empty() && i->second != "true") {
                    error("prop: '%s': '%s' - must be empty or \"true\"\n", i->first.c_str(), i->second.c_str());
                    valid = false;
                }
                raw_accepts_parameterized = true;
                continue;
            }

            if (i->first == "legacy_raw_construct") {
                if (!i->second.empty() && i->second != "true") {
                    error("prop: '%s': '%s' - must be empty or \"true\"\n", i->first.c_str(), i->second.c_str());
                    valid = false;
                }
                raw_construction_defaults_to_auto = true;
                continue;
            }

            if (i->first == "default_base") {
                defbase = i->second;
                log(LL_DEBUG, "+ default builtin base class: %s\n", defbase.c_str());
                continue;
            }

            if (i->first == "serializer") {
                serializer = i->second;
                log(LL_DEBUG, "+ serializer function: %s\n", serializer.c_str());
                continue;
            }

            if (i->first == "deserializer") {
                deserializer = i->second;
                log(LL_DEBUG, "+ deserializer function: %s\n", deserializer.c_str());
                continue;
            }

            if (i->first == "module_public") {
                if (i->second == "false") {
                    module_public = false;
                } else if (i->second != "true") {
                    error("prop: '%s': '%s' - must be \"true\" or \"false\"\n", i->first.c_str(), i->second.c_str());
                    valid = false;
                }
                continue;
            }

            error("prop: '%s': '%s' - unknown property '%s'\n", i->first.c_str(), i->second.c_str(), i->first.c_str());
            valid = false;
        }

        if (type_params.empty() && (raw_accepts_parameterized || raw_construction_defaults_to_auto)) {
            valid = false;
            error("class '%s' has legacy raw generic compatibility properties but no type parameters\n", name.c_str());
        }

        if (arg.empty() && !is_pseudo) {
            valid = false;
            error("class '%s' has no 'arg' property\n", name.c_str());
        }
    }

    virtual ~ClassElement() {
        for (mmap_t::iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            delete i->second;
        }

        for (mmap_t::iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            delete i->second;
        }
    }

    operator bool() const {
        return valid;
    }

    const char* getName() const {
        return name.c_str();
    }

    std::string getQoreName() const {
        std::string rv = name;
        if (!type_params.empty()) {
            rv += "<";
            for (unsigned i = 0; i < type_params.size(); ++i) {
                if (i) {
                    rv += ", ";
                }
                rv += type_params[i];
                strmap_t::const_iterator bound = type_param_bounds.find(type_params[i]);
                if (bound != type_param_bounds.end()) {
                    rv += ": ";
                    rv += bound->second;
                }
                strmap_t::const_iterator def = type_param_defaults.find(type_params[i]);
                if (def != type_param_defaults.end()) {
                    rv += " = ";
                    rv += def->second;
                }
            }
            rv += ">";
        }
        return rv;
    }

    //! adds a class constant (qore#1789); its value has the syntax of the value of a namespace constant
    int addConstant(const std::string& cname, const std::string& value, const std::string& cdoc,
            const std::string& fn, unsigned line) {
        for (const ClassConstant& c : class_constants) {
            if (c.name == cname) {
                error("%s:%d: constant %s::%s is already defined on line %u\n", fn.c_str(), line, name.c_str(),
                    cname.c_str(), c.line);
                return -1;
            }
        }
        int vt = get_val_type(value);
        if (vt == T_QORE_RUNTIME || vt == T_QORE_DOMAIN) {
            error("%s:%d: constant %s::%s: qore_runtime() and qore_domain() values are only supported for namespace "
                "constants\n", fn.c_str(), line, name.c_str(), cname.c_str());
            return -1;
        }
        // the value is checked when the constant is added, so that its error has the constant's location
        std::string qv;
        const char* prefix = nullptr;
        if (get_qore_value(value, qv, cname.c_str(), &prefix)) {
            error("%s:%d: constant %s::%s has an invalid value: %s\n", fn.c_str(), line, name.c_str(),
                cname.c_str(), value.c_str());
            return -1;
        }
        class_constants.push_back({cname, value, cdoc, fn, line});
        return 0;
    }

    //! parses the value of a method's dom_exempt property: <domains>: <reason> (qore#9125)
    /** The domains must be domains of the class's method_dom property, and the reason why the method does not need
        them must be given, so that every exemption states it where it is made

        @return 0 for OK, -1 for error (reported)
    */
    int parseDomainExemption(const std::string& mname, const std::string& value, strlist_t& exempt) {
        if (method_dom.empty()) {
            error("method %s::%s() gives dom_exempt, but class %s has no method_dom property\n", name.c_str(),
                mname.c_str(), name.c_str());
            return -1;
        }
        size_t colon = value.find(':');
        std::string reason = colon == std::string::npos ? std::string() : value.substr(colon + 1);
        trim(reason);
        if (reason.empty()) {
            error("method %s::%s(): dom_exempt must give the reason for the exemption after the domains, as in "
                "[dom_exempt=EMBEDDED_LOGIC: <reason>]\n", name.c_str(), mname.c_str());
            return -1;
        }
        std::string doms = value.substr(0, colon);
        trim(doms);
        if (doms.empty()) {
            error("method %s::%s(): dom_exempt gives no functional domain\n", name.c_str(), mname.c_str());
            return -1;
        }
        if (dom_get(exempt, doms)) {
            return -1;
        }
        for (const std::string& d : exempt) {
            if (std::find(method_dom.begin(), method_dom.end(), d) == method_dom.end()) {
                error("method %s::%s(): dom_exempt gives domain %s, which is not in the method_dom property of class "
                    "%s\n", name.c_str(), mname.c_str(), d.c_str(), name.c_str());
                return -1;
            }
        }
        return 0;
    }

    int addMethod(const std::string& mname, attr_t attr, const std::string& return_type, const paramlist_t& params,
            const strmap_t& flags, const std::string& code, const std::string& doc, unsigned line,
            bool stub_only = false) {
        log(LL_DETAIL, "adding method %s%s'%s'::'%s'()\n", return_type.c_str(), return_type.empty() ? "" : " ",
            name.c_str(), mname.c_str());

        strlist_t cf;
        strlist_t dom;
        // the domains of the class's method_dom property that the method is exempted from (qore#9125)
        strlist_t dom_exempt;

        bool doconly = false;
        bool const_method = false;
        // the guard kind of the method (see the class's "guard" property): 0 = normal, 1 = close, -1 = none
        int guard_kind = 0;
        // parse flags
        for (strmap_t::const_iterator i = flags.begin(), e = flags.end(); i != e; ++i) {
            //log(LL_DEBUG, "+ method %s::%s() flag '%s': '%s'\n", name.c_str(), mname.c_str(), i->first.c_str(), i->second.c_str());
            if (i->first == "guard") {
                if (i->second == "none") {
                    guard_kind = -1;
                } else if (i->second == "close") {
                    guard_kind = 1;
                } else {
                    error("invalid guard value '%s' defining method %s::%s(); use [guard=none] or [guard=close]\n",
                        i->second.c_str(), name.c_str(), mname.c_str());
                    return -1;
                }
                if (guard.empty()) {
                    error("method %s::%s() gives a guard, but class %s has no guard property\n", name.c_str(),
                        mname.c_str(), name.c_str());
                    return -1;
                }
                continue;
            }
            if (i->first == "dom") {
                if (dom_get(dom, i->second))
                    return -1;
            } else if (i->first == "dom_exempt") {
                if (parseDomainExemption(mname, i->second, dom_exempt)) {
                    return -1;
                }
            } else if (i->first == "flags") {
                if (flags_get(cf, i->second))
                    return -1;
            } else if (i->first == "doconly")
                doconly = true;
            else if (i->first == "const") {
                if (i->second.empty() || i->second == "true" || i->second == "1") {
                    const_method = true;
                } else if (i->second == "false" || i->second == "0") {
                    const_method = false;
                } else {
                    error("invalid const method property value '%s' defining method %s::%s(); use [const]\n",
                        i->second.c_str(), name.c_str(), mname.c_str());
                    return -1;
                }
            }
            else {
                error("unknown flag '%s' = '%s' defining method %s::%s()\n", i->first.c_str(), i->second.c_str(), name.c_str(), mname.c_str());
                return -1;
            }
        }

        // the domains of the class's method_dom property, except those that the method is exempted from (qore#9125)
        for (const std::string& d : method_dom) {
            if (std::find(dom_exempt.begin(), dom_exempt.end(), d) == dom_exempt.end()
                    && std::find(dom.begin(), dom.end(), d) == dom.end()) {
                dom.push_back(d);
            }
        }

        if (check_determinism_flags(cf, dom, code, "method", name + "::" + mname)) {
            return -1;
        }

        //log(LL_INFO, "+ method %s::%s() attr: 0x%x (static: %d)\n", name.c_str(), mname.c_str(), attr, attr & QCA_STATIC);

        if ((attr & QCA_STATIC) && is_pseudo) {
            error("pseudo class '%s' cannot define static method '%s'\n", name.c_str(), mname.c_str());
            return -1;
        }

        if (const_method) {
            if (attr & QCA_STATIC) {
                error("static method %s::%s() cannot be declared const\n", name.c_str(), mname.c_str());
                return -1;
            }
            if (mname == "constructor" || mname == "destructor" || mname == "copy"
                    || mname == "memberNotification") {
                error("%s::%s() cannot be declared const\n", name.c_str(), mname.c_str());
                return -1;
            }
        }

        mmap_t& mmap = (attr & QCA_STATIC) ? static_mmap : normal_mmap;

        Method* m = new Method(fileName, mname, attr, params, doc, return_type, cf, dom, code, line, doconly,
                is_pseudo ? arg.c_str() : 0, stub_only, const_method);
        if (is_pseudo && !argcheck.empty()) {
            m->setPseudoArgCheck(argcheck);
        }
        // a non-static method of a class with a guard calls it first (qore#7338)
        if (!guard.empty() && guard_kind >= 0 && !(attr & QCA_STATIC) && mname != "constructor"
                && mname != "destructor" && mname != "copy" && mname != "memberNotification") {
            // the name of the private data argument: the last identifier of the class's "arg" property
            size_t e = arg.find_last_not_of(" \t");
            size_t b = e == std::string::npos ? std::string::npos : arg.find_last_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", e);
            std::string var = e == std::string::npos ? std::string() : arg.substr(b == std::string::npos ? 0 : b + 1,
                e - (b == std::string::npos ? 0 : b + 1) + 1);
            if (var.empty()) {
                error("class %s has a guard but no private data argument\n", name.c_str());
                delete m;
                return -1;
            }
            m->setGuard(guard + "(self, " + var + ", " + std::to_string(guard_kind) + ", xsink)");
        }
        mmap.insert(mmap_t::value_type(mname, m));
        return !*m;
    }

    virtual strlist_t precalculateUnitTest() override {
        strlist_t ret;

        std::string v = "test_" + (ns.empty()? "Qore" : ns) + "_" + name;
        ret.push_back(v);

        return ret;
    }

    virtual int serializeUnitTest(FILE* fp) override {
        //fprintf(fp, "# ClassElement::serializeUnitTest\n");
        fprintf(fp, "    # Qore class %s::%s\n", ns.empty()? "Qore" : ns.c_str(), name.c_str());
        strlist_t names = precalculateUnitTest();
        fprintf(fp, "    private %s() {\n", names[0].c_str());

        for (mmap_t::const_iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            i->second->serializeUnitTestMethod(fp, name.c_str());
        }

        for (mmap_t::const_iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            i->second->serializeUnitTestStatic(fp, name.c_str());
        }

        fprintf(fp, "        assertEq(True, False, \"assertion placeholder; the real test needs to be implemented\");\n");
        fprintf(fp, "    }\n\n");
        return 0;
    }

    virtual int serializeJavadoc() override {
        // do not serialize pseudo classes
        if (is_pseudo || opts.javadoc_fn.empty()) {
            return 0;
        }

        std::string pkg;
        std::unique_ptr<OutputFile> out = get_java_file(ns, name, pkg);
        if (!out) {
            return -1;
        }
        FILE* fp = out->get();

        fprintf(fp, "// Java created from Qore class %s::%s\n", ns.empty() ? "Qore" : ns.c_str(), name.c_str());

        fprintf(fp, "package qore.%s;\n\n", pkg.c_str());

        // output class docs
        std::string javadoc = get_java_doc(doc);
        fprintf(fp, "%s", javadoc.c_str());

        // get parent class, if any
        std::string parent;
        if (!defbase.empty()) {
            parent = get_java_type_name(defbase, ns);
        } else if (!vparents.empty()) {
            parent = get_java_type_name(vparents[0], ns);
        }

        if (!parent.empty()) {
            parent = " extends " + parent;
        }

        fprintf(fp, "public class %s%s {\n", name.c_str(), parent.c_str());

        for (auto& i : normal_mmap) {
            i.second->serializeNormalJavadocMethod(fp, name.c_str());
        }

        for (auto& i : static_mmap) {
            i.second->serializeStaticJavadocMethod(fp, name.c_str());
        }

        fprintf(fp, "}\n");
        return out->close();
    }

    virtual int serializeCpp(FILE* fp) override {
        fprintf(fp, "/* Qore class %s::%s */\n\n", ns.empty()? "Qore" : ns.c_str(), name.c_str());

        std::string ns_path;
        if (ns.empty()) {
            ns_path = "::Qore::";
            ns_path += name;
        } else {
            if (ns[0] == ':') {
                ns_path = ns;
            } else {
                ns_path = "::";
                ns_path += ns;
            }
            ns_path += "::";
            ns_path += name;
        }

        std::string UC;
        for (unsigned i = 0; i < name.size(); ++i)
            UC += qore_toupper(name[i]);

        TypeParamContext type_param_context(type_params, UC);

        std::string lname = name;
        if (is_pseudo) {
            size_t nl = name.size();
            UC.erase(nl - 1);
            UC.erase(0, 1);
            UC.insert(0, "PSEUDO");

            lname.erase(nl - 1);
            char c = lname[1];
            lname.erase(0, 2);
            lname.insert((unsigned)0, (unsigned)1, (char)qore_toupper(c));
            lname.insert(0, "Pseudo");
        }

        if (upm) {
            fprintf(fp, "#include \"qore/intern/QoreClassIntern.h\"\n");
        }

        fprintf(fp, "qore_classid_t CID_%s;\nQoreClass* QC_%s;\n\n", UC.c_str(), UC.c_str());

        for (mmap_t::const_iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            i->second->serializeNormalCppMethod(fp, lname.c_str(), is_pseudo ? "const QoreValue& v" : arg.c_str());
        }

        for (mmap_t::const_iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            i->second->serializeStaticCppMethod(fp, lname.c_str(), arg.c_str());
        }

        fprintf(fp, "DLLLOCAL void preinit%sClass() {\n    QC_%s = new QoreBuiltinClass(\"%s\", \"%s\", ", lname.c_str(),
            UC.c_str(), name.c_str(), ns_path.c_str());
        dom_output_cpp(fp, dom);
        fprintf(fp, ");\n");
        for (const std::string& p : type_params) {
            strmap_t::const_iterator def = type_param_defaults.find(p);
            strmap_t::const_iterator bound = type_param_bounds.find(p);
            if (def == type_param_defaults.end() && bound == type_param_bounds.end()) {
                fprintf(fp, "    QC_%s->addTypeParameter(\"%s\");\n", UC.c_str(), p.c_str());
            } else if (bound == type_param_bounds.end()) {
                fprintf(fp, "    QC_%s->addTypeParameter(\"%s\", \"%s\");\n", UC.c_str(), p.c_str(),
                    json_escape_string(def->second).c_str());
            } else {
                std::string def_arg = def == type_param_defaults.end()
                    ? "nullptr"
                    : "\"" + json_escape_string(def->second) + "\"";
                fprintf(fp, "    QC_%s->addTypeParameter(\"%s\", %s, \"%s\");\n", UC.c_str(), p.c_str(),
                    def_arg.c_str(), json_escape_string(bound->second).c_str());
            }
        }
        if (raw_accepts_parameterized || raw_construction_defaults_to_auto) {
            fprintf(fp, "    QC_%s->setLegacyRawGenericCompatibility(%s, %s);\n", UC.c_str(),
                raw_accepts_parameterized ? "true" : "false",
                raw_construction_defaults_to_auto ? "true" : "false");
        }
        fprintf(fp, "    CID_%s = QC_%s->getID();\n", UC.c_str(), UC.c_str());
        if (!delete_dom.empty()) {
            fprintf(fp, "    qore_class_set_delete_domain(*QC_%s, ", UC.c_str());
            dom_output_cpp(fp, delete_dom);
            fprintf(fp, ");\n");
        }
        fprintf(fp, "    QC_%s->setSystem();\n", UC.c_str());
        if (!module_public) {
            fprintf(fp, "    reinterpret_cast<QoreBuiltinClass*>(QC_%s)->setModulePublic(false);\n", UC.c_str());
        }
        fprintf(fp, "}\n\n");

        if (is_pseudo) {
            fprintf(fp, "DLLLOCAL QoreClass* init%sClass() {\n", lname.c_str());
        } else {
            // the file's constant bindings are written in this function (see below)
            groups.serializeRuntimeConstantInclude(fp);
            fprintf(fp, "DLLLOCAL QoreClass* init%sClass(QoreNamespace& ns) {\n", lname.c_str());
        }
        fprintf(fp, "    if (!QC_%s)\n        preinit%sClass();\n", UC.c_str(), lname.c_str());

        if (!defbase.empty()) {
            fprintf(fp, "\n    // set default builtin base class\n    assert(%s);\n    "
                "QC_%s->addDefaultBuiltinBaseClass(%s);\n", defbase.c_str(), UC.c_str(), defbase.c_str());
        }

        if (!serializer.empty()) {
            fprintf(fp, "\n    // set serializer function\n    QC_%s->setSerializer(%s);\n", UC.c_str(), serializer.c_str());
        }

        if (!deserializer.empty()) {
            fprintf(fp, "\n    // set deserializer function\n    QC_%s->setDeserializer(%s);\n", UC.c_str(), deserializer.c_str());
        }

        for (unsigned i = 0; i < vparents.size(); ++i) {
            std::string vp;
            std::string pbase;
            strlist_t pargs;
            int prc = is_pseudo ? 0 : parse_parameterized_type(vparents[i], pbase, pargs);
            if (prc < 0) {
                valid = false;
                return -1;
            }
            if (prc > 0) {
                get_type_name(vp, pbase);
                qore_toupper(vp);

                std::string vp_type;
                if (get_qore_type(vparents[i], vp_type)) {
                    valid = false;
                    return -1;
                }
                fprintf(fp, "\n    // set parameterized parent class\n    assert(QC_%s);\n    "
                    "QC_%s->addParameterizedBuiltinVirtualBaseClass(%s);\n", vp.c_str(), UC.c_str(),
                    vp_type.c_str());
                continue;
            }

            if (is_pseudo)
                vp.assign(vparents[i], 1, vparents[i].size() - 2);
            else
                get_type_name(vp, vparents[i]);
            qore_toupper(vp);
            if (is_pseudo)
                vp.insert(0, "PSEUDO");
            fprintf(fp, "\n    // set parent class\n    assert(QC_%s);\n    QC_%s->addBuiltinVirtualBaseClass(QC_%s);\n", vp.c_str(), UC.c_str(), vp.c_str());
        }

        add_init_code(fp);

        // set system constructor if any
        if (!scons.empty())
            fprintf(fp, "\n    // set system constructor\n    QC_%s->setSystemConstructor(%s);\n", UC.c_str(), scons.c_str());

        // output public members if any
        if (!public_members.empty()) {
            fputs("\n    // public members\n", fp);
            for (paramlist_t::iterator i = public_members.begin(), e = public_members.end(); i != e; ++i) {
                std::string mt;
                get_qore_type((*i).type, mt);
                if ((*i).is_static) {
                    fprintf(fp, "    QC_%s->addBuiltinStaticVar(\"%s\", QoreValue(), Public, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                } else {
                    fprintf(fp, "    QC_%s->addMember(\"%s\", Public, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                }
            }
        }
        // output private members if any
        if (!private_members.empty()) {
            fputs("\n    // private members\n", fp);
            for (paramlist_t::iterator i = private_members.begin(), e = private_members.end(); i != e; ++i) {
                std::string mt;
                get_qore_type((*i).type, mt);
                if ((*i).is_static) {
                    fprintf(fp, "    QC_%s->addBuiltinStaticVar(\"%s\", QoreValue(), Private, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                } else {
                    fprintf(fp, "    QC_%s->addMember(\"%s\", Private, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                }
            }
        }
        // output internal members if any
        if (!internal_members.empty()) {
            fputs("\n    // private:internal members\n", fp);
            for (paramlist_t::iterator i = internal_members.begin(), e = internal_members.end(); i != e; ++i) {
                std::string mt;
                get_qore_type((*i).type, mt);
                if ((*i).is_static) {
                    fprintf(fp, "    QC_%s->addBuiltinStaticVar(\"%s\", QoreValue(), Internal, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                } else {
                    fprintf(fp, "    QC_%s->addMember(\"%s\", Internal, %s);\n", UC.c_str(), (*i).name.c_str(), mt.c_str());
                }
            }
        }

        if (upm)
            fprintf(fp, "\n    qore_class_private::get(*QC_%s)->unsetPublicMemberFlag();\n", UC.c_str());

        if (is_final)
            fprintf(fp, "\n    QC_%s->setFinal();\n", UC.c_str());

        if (is_deprecated) {
            fprintf(fp, "\n    QC_%s->setDeprecated();\n", UC.c_str());
        }
        // how the value-aware registration checks judge the private data of the class (qore#7745)
        if (no_qore_values) {
            fprintf(fp, "\n    qore_class_set_private_data_value_free(QC_%s);\n", UC.c_str());
        }
        if (registrable && values_visitor.empty()) {
            error("class '%s' has flag 'registrable' but no 'values_visitor'\n", name.c_str());
            return -1;
        }
        if (immutable && values_visitor.empty()) {
            error("class '%s' has flag 'immutable' but no 'values_visitor'\n", name.c_str());
            return -1;
        }
        if (!values_visitor.empty()) {
            fprintf(fp, "\n    qore_class_set_private_data_visitor(QC_%s, %s);\n", UC.c_str(),
                values_visitor.c_str());
            if (registrable) {
                fprintf(fp, "\n    qore_class_set_private_data_registrable(QC_%s);\n", UC.c_str());
            }
            if (immutable) {
                fprintf(fp, "\n    qore_class_set_private_data_immutable(QC_%s);\n", UC.c_str());
            }
        }

        for (mmap_t::const_iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            if (i->second->serializeNormalCppBinding(fp, lname.c_str(), UC.c_str())) {
                error("error processing bindings for %s::%s()\n", name.c_str(), i->second->getName());
                valid = false;
                return -1;
            }
        }

        for (mmap_t::const_iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            if (i->second->serializeStaticCppBinding(fp, lname.c_str(), UC.c_str())) {
                error("error processing bindings for static method %s::%s()\n", name.c_str(), i->second->getName());
                valid = false;
                return -1;
            }
        }

        // class constants (qore#1789); each in a block of its own, so that the variable of a value that needs one
        // does not clash with that of a namespace constant of the same name
        if (!class_constants.empty()) {
            fputs("\n    // class constants\n", fp);
            for (const ClassConstant& c : class_constants) {
                std::string qv;
                const char* prefix = nullptr;
                if (get_qore_value(c.value, qv, c.name.c_str(), &prefix)) {
                    valid = false;
                    return -1;
                }
                fprintf(fp, "# %u \"%s\"\n", c.line, c.fileName.c_str());
                if (prefix) {
                    fprintf(fp, "    {\n    %s\n    QC_%s->addBuiltinConstant(\"%s\", %s_%s);\n    }\n", qv.c_str(),
                        UC.c_str(), c.name.c_str(), prefix, c.name.c_str());
                } else {
                    fprintf(fp, "    QC_%s->addBuiltinConstant(\"%s\", %s);\n", UC.c_str(), c.name.c_str(),
                        qv.c_str());
                }
            }
        }

        // only serialize constants if we are not emitting a pseudo class
        if (!is_pseudo && groups.serializeCppConstantBindings(fp))
            return -1;

        fprintf(fp, "\n    return QC_%s;\n}\n", UC.c_str());
        return 0;
    }

    virtual int serializeDox(FILE* fp) override {
        if (ns.empty())
            fputs("\n//! main Qore-language namespace\nnamespace Qore {\n", fp);
        else {
            outputNamespaceStart(fp);
        }

        int rc = serialize_dox_comment(fp, doc, dom, strlist_t(), fileName + ": class " + name);

        size_t nl = name.size();
        if (name[0] == '<' && name[nl - 1] == '>') {
            std::string nn = "zzz8";
            nn.append(name, 1, nl - 2);
            nn += "zzz9";
            fprintf(fp, "class %s", nn.c_str());
        }
        else if (!type_params.empty()) {
            // emit a generic class as a doxygen class template ("template <typename T> class Name")
            // rather than the specialization-like form "class Name<T>"; the latter registers only a
            // specialization, leaving the primary class name unresolvable so that "@ref Namespace::Name"
            // references fail with "unable to resolve reference"
            fputs("template <", fp);
            for (unsigned i = 0; i < type_params.size(); ++i) {
                if (i) {
                    fputs(", ", fp);
                }
                fprintf(fp, "typename %s", type_params[i].c_str());
            }
            fprintf(fp, "> class %s", name.c_str());
        }
        else {
            std::string display_name = getQoreName();
            fprintf(fp, "class %s", display_name.c_str());
        }

        if (!vparents.empty()) {
            fprintf(fp, " : ");
            for (unsigned i = 0; i < vparents.size(); ++i) {
                if (!is_pseudo) {
                    fputs("public ", fp);
                    fputs(vparents[i].c_str(), fp);
                    if (i != (vparents.size() - 1))
                        fputs(", ", fp);
                }
                else {
                    std::string vp;
                    vp.assign(vparents[i], 1, vparents[i].size() - 2);
                    fprintf(fp, "public zzz8%szzz9", vp.c_str());
                }
            }
        }

        fputs(" {\n", fp);

        // the class constants (qore#1789)
        for (const ClassConstant& c : class_constants) {
            std::string cdoc = c.doc;
            process_comment(cdoc);
            fputs("\npublic:\n", fp);
            output_file(fp, cdoc);
            std::string qv;
            if (get_dox_value(c.value, qv)) {
                rc = -1;
                continue;
            }
            fprintf(fp, "    const %s = %s;\n", c.name.c_str(), qv.c_str());
        }

        // every method is written even if one fails, so that all errors are reported
        for (mmap_t::const_iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            if (i->second->serializeDox(fp)) {
                rc = -1;
            }
        }

        for (mmap_t::const_iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            if (i->second->serializeDox(fp)) {
                rc = -1;
            }
        }

        fputs("};\n", fp);

        if (groups.serializeConstantDox(fp)) {
            rc = -1;
        }

        outputNamespaceEnd(fp);
        return rc;
    }

    // Emit a Qore-syntax class declaration — enough signature detail for
    // qcc's parser to resolve member / method / inheritance references
    // without any C++ backing.  Bodies of concrete methods are synthetic
    // (see emit_stub_default_body); abstract methods end in `;`.
    // Pseudo-classes (name starts with '<') are skipped — they're only
    // meaningful against a live runtime.
    virtual int serializeStub(FILE* fp) override {
        if (is_pseudo) {
            return 0;
        }

        int ns_depth = outputQoreNamespaceStart(fp);

        fputs("public class ", fp);
        std::string display_name = getQoreName();
        fputs(display_name.c_str(), fp);
        if (!vparents.empty()) {
            fputs(" inherits ", fp);
            for (unsigned i = 0; i < vparents.size(); ++i) {
                if (i) {
                    fputs(", ", fp);
                }
                fputs(vparents[i].c_str(), fp);
            }
        }
        fputs(" {\n", fp);

        // Group same-access members into one `public { ... }` /
        // `private { ... }` / `private:internal { ... }` block each, so
        // the stub mirrors how qpp's `public_members=` etc. nest them.
        auto emit_member_block = [&](const char* access_kw, const paramlist_t& list) {
            if (list.empty()) {
                return;
            }
            fprintf(fp, "    %s {\n", access_kw);
            for (const Param& p : list) {
                fputs("        ", fp);
                if (p.is_static) {
                    fputs("static ", fp);
                }
                fputs(p.type.c_str(), fp);
                fputc(' ', fp);
                fputs(p.name.c_str(), fp);
                fputs(";\n", fp);
            }
            fputs("    }\n", fp);
        };
        emit_member_block("public", public_members);
        emit_member_block("private", private_members);
        emit_member_block("private:internal", internal_members);

        // the class constants (qore#1789)
        if (!class_constants.empty()) {
            fputs("    public {\n", fp);
            for (const ClassConstant& c : class_constants) {
                std::string qv;
                if (get_dox_value(c.value, qv)) {
                    return -1;
                }
                fprintf(fp, "        const %s = %s;\n", c.name.c_str(), qv.c_str());
            }
            fputs("    }\n", fp);
        }

        for (mmap_t::const_iterator i = normal_mmap.begin(), e = normal_mmap.end(); i != e; ++i) {
            if (i->second->serializeStubMethod(fp)) {
                return -1;
            }
        }
        for (mmap_t::const_iterator i = static_mmap.begin(), e = static_mmap.end(); i != e; ++i) {
            if (i->second->serializeStubMethod(fp)) {
                return -1;
            }
        }

        fputs("}\n", fp);

        outputQoreNamespaceEnd(fp, ns_depth);
        return 0;
    }

    void serializeMetadataJson(FILE* fp, bool& first) {
        if (!first) {
            fputc(',', fp);
        }
        first = false;

        fprintf(fp, "{\"name\":\"%s\"", json_escape_string(name).c_str());
        if (!ns.empty()) {
            fprintf(fp, ",\"namespace_path\":\"%s\"", json_escape_string(ns).c_str());
        }
        serialize_metadata_description(fp, doc);
        if (!type_params.empty()) {
            fputs(",\"type_parameters\":[", fp);
            for (unsigned i = 0; i < type_params.size(); ++i) {
                if (i) {
                    fputc(',', fp);
                }
                fprintf(fp, "\"%s\"", json_escape_string(type_params[i]).c_str());
            }
            fputc(']', fp);
            if (!type_param_defaults.empty()) {
                fputs(",\"type_parameter_defaults\":{", fp);
                bool first_default = true;
                for (const std::string& p : type_params) {
                    strmap_t::const_iterator def = type_param_defaults.find(p);
                    if (def == type_param_defaults.end()) {
                        continue;
                    }
                    if (!first_default) {
                        fputc(',', fp);
                    }
                    first_default = false;
                    fprintf(fp, "\"%s\":\"%s\"", json_escape_string(p).c_str(),
                        json_escape_string(def->second).c_str());
                }
                fputc('}', fp);
            }
            if (!type_param_bounds.empty()) {
                fputs(",\"type_parameter_bounds\":{", fp);
                bool first_bound = true;
                for (const std::string& p : type_params) {
                    strmap_t::const_iterator bound = type_param_bounds.find(p);
                    if (bound == type_param_bounds.end()) {
                        continue;
                    }
                    if (!first_bound) {
                        fputc(',', fp);
                    }
                    first_bound = false;
                    fprintf(fp, "\"%s\":\"%s\"", json_escape_string(p).c_str(),
                        json_escape_string(bound->second).c_str());
                }
                fputc('}', fp);
            }
            fprintf(fp, ",\"raw_accepts_parameterized\":%s", raw_accepts_parameterized ? "true" : "false");
            fprintf(fp, ",\"raw_construction_defaults_to_auto\":%s",
                raw_construction_defaults_to_auto ? "true" : "false");
        }

        // parents
        if (!vparents.empty()) {
            fputs(",\"parents\":[", fp);
            for (unsigned i = 0; i < vparents.size(); ++i) {
                if (i) {
                    fputc(',', fp);
                }
                fprintf(fp, "\"%s\"", json_escape_string(vparents[i]).c_str());
            }
            fputc(']', fp);
        }

        fprintf(fp, ",\"is_final\":%s", is_final ? "true" : "false");
        fprintf(fp, ",\"is_deprecated\":%s", is_deprecated ? "true" : "false");

        // class-level domains
        if (!dom.empty()) {
            fputs(",\"domains\":[", fp);
            for (unsigned i = 0; i < dom.size(); ++i) {
                if (i) {
                    fputc(',', fp);
                }
                fprintf(fp, "\"%s\"", json_escape_string(dom[i]).c_str());
            }
            fputc(']', fp);
        }

        // instance methods
        fputs(",\"instance_methods\":[", fp);
        bool first_method = true;
        std::string display_name = getQoreName();
        for (auto& i : normal_mmap) {
            i.second->serializeMetadataMethodJson(fp, display_name, first_method);
        }
        fputs("]", fp);

        // static methods
        fputs(",\"static_methods\":[", fp);
        first_method = true;
        for (auto& i : static_mmap) {
            i.second->serializeMetadataMethodJson(fp, display_name, first_method);
        }
        fputs("]", fp);

        // members
        fputs(",\"members\":[", fp);
        bool first_member = true;
        for (auto& m : public_members) {
            if (!first_member) {
                fputc(',', fp);
            }
            first_member = false;
            fprintf(fp, "{\"name\":\"%s\",\"type_name\":\"%s\",\"access\":\"public\",\"is_static\":%s}",
                json_escape_string(m.name).c_str(),
                json_escape_string(m.type).c_str(),
                m.is_static ? "true" : "false");
        }
        for (auto& m : private_members) {
            if (!first_member) {
                fputc(',', fp);
            }
            first_member = false;
            fprintf(fp, "{\"name\":\"%s\",\"type_name\":\"%s\",\"access\":\"private\",\"is_static\":%s}",
                json_escape_string(m.name).c_str(),
                json_escape_string(m.type).c_str(),
                m.is_static ? "true" : "false");
        }
        for (auto& m : internal_members) {
            if (!first_member) {
                fputc(',', fp);
            }
            first_member = false;
            fprintf(fp, "{\"name\":\"%s\",\"type_name\":\"%s\",\"access\":\"private:internal\",\"is_static\":%s}",
                json_escape_string(m.name).c_str(),
                json_escape_string(m.type).c_str(),
                m.is_static ? "true" : "false");
        }
        fputs("]", fp);

        // class constants (qore#1789)
        if (!class_constants.empty()) {
            fputs(",\"constants\":[", fp);
            bool first_const = true;
            for (const ClassConstant& c : class_constants) {
                if (!first_const) {
                    fputc(',', fp);
                }
                first_const = false;
                fprintf(fp, "{\"name\":\"%s\",\"value\":\"%s\"}", json_escape_string(c.name).c_str(),
                    json_escape_string(c.value).c_str());
            }
            fputc(']', fp);
        }

        fputc('}', fp);
    }
};

typedef std::map<std::string, ClassElement*> cemap_t;

typedef std::vector<AbstractElement*> source_t;

static const char* find_qclass_name_end(const char* p) {
    int angle_depth = 0;

    for (const char* q = p; *q; ++q) {
        if (*q == '<') {
            ++angle_depth;
            continue;
        }
        if (*q == '>') {
            if (angle_depth) {
                --angle_depth;
            }
            continue;
        }
        if (angle_depth) {
            continue;
        }
        if (*q == '[') {
            return q;
        }
        if (whitespace(*q)) {
            const char* next = q;
            while (*next && whitespace(*next)) {
                ++next;
            }
            if (*next == '<') {
                q = next - 1;
                continue;
            }
            return q;
        }
    }

    return p + strlen(p);
}

class Code {
protected:
    const char* fileName;
    std::string cppFileName, doxFileName, rootName, unitTestFileName, stubFileName;
    // argument to fopen()
    const char* cpp_open_flag,* dox_open_flag;
    unsigned lineNumber;
    source_t source;
    // class element map
    cemap_t cemap;
    bool valid, has_class;      // has at least 1 class element
    // preprocessor state for #ifdef/#ifndef/#if/#elif/#else/#endif
    PreprocessorState ppState;

    void checkBuf(std::string& buf) {
        if (!buf.empty()) {
            bool ws = true;
            for (unsigned i = 0, e = buf.size(); i < e; ++i) {
                if (buf[i] != '\n') {
                    ws = false;
                    break;
                }
            }
            if (ws) {
                buf.clear();
                return;
            }

            source.push_back(new TextElement(buf));
            buf.clear();
        }
    }

    int parse() {
        FILE* fp = fopen(fileName, "r");
        if (!fp) {
            error("%s: %s\n", fileName, strerror(errno));
            return -1;
        }

        lineNumber = 1;

        // Initialize preprocessor state
        ppState.setFileName(fileName);
        ppState.initFromCommandLine();

        int rc = 0;

        std::string str;
        std::string buf;
        // the state of the C++ code copied (issue #1686)
        QppCopiedCodeState copied;
        // the methods without a doc comment, checked against the classes of the file when it has been read, as a
        // method can precede its class (issue #1686)
        struct UndocumentedMethod {
            unsigned line;
            std::string text;
            std::string cls;
        };
        std::vector<UndocumentedMethod> undocumented_methods;
        while (true) {
            str.clear();
            read_line(lineNumber, str, fp);

            log(LL_DEBUG, "%d: %s", lineNumber, str.c_str());

            if (str.empty())
                break;

            // Handle preprocessor directives; a line in a block comment or a raw string literal is not one
            if (!str.empty() && str[0] == '#' && !copied.inText()) {
                if (ppState.handleDirective(str, read_line_number(str, lineNumber), buf)) {
                    // a comment can start or end in the directive line (issue #1686)
                    copied.text(str);
                    continue;
                }
                // Not a recognized/tracked directive - add to buf and continue
                // This handles unknown #ifdef/#endif macros as pass-through to C++
                copied.directive(str);
                buf += str;
                continue;
            }

            // Skip content in inactive conditional blocks
            if (ppState.isSkipping()) {
                buf += str;  // Keep the raw text for pass-through to C++
                // a comment or a raw string literal can start or end in skipped code, as for the preprocessor
                copied.text(str);
                continue;
            }

            // issue #1686: text in a block comment or an '#if 0' block of the C++ code is copied as it is
            if (copied.inactive()) {
                copied.text(str);
                buf += str;
                continue;
            }

            if (!str.compare(0, 13, "/** @defgroup")) {
                checkBuf(buf);
                // a line comment or a literal continued from the line before stays continued: the group's text is not
                // written here, so the compiler joins the line after the group to it

                if (groups.add(new Group(str, fp, fileName, lineNumber, ppState))) {
                    rc = -1;
                    break;
                }
                continue;
            }

            if (!str.compare(0, 3, "//!")) {
                // qpp reads the doc comment
                copied.endSplice();
                if (!str.compare(0, 14, "//! @qppinit: ")) {
                    str.erase(0, 14);
                    log(LL_DEBUG, "got qppinit: %s", str.c_str());

                    initcode += str;
                    continue;
                }

                if (!str.compare(0, 13, "//! @qppval: ")) {
                    str.erase(0, 13);

                    size_t i = str.find('=');
                    if (i == std::string::npos) {
                        error("%s:%d: qppval has no '=' sign for key assignment: %s", fileName, lineNumber, str.c_str());
                        rc = -1;
                        break;
                    }
                    std::string key(str, 0, i);
                    trim(key);
                    std::string val(str, i + 1);
                    trim(val);

                    log(LL_DEBUG, "got qppval: '%s' = '%s'\n", key.c_str(), val.c_str());

                    if (qppval.find(key) != qppval.end()) {
                        error("%s:%d: qppval '%s' given twice\n", fileName, lineNumber, key.c_str());
                        rc = -1;
                        break;
                    }

                    qppval[key] = val;
                    continue;
                }

                if (get_dox_comment(fileName, lineNumber, str, fp)) {
                    rc = -1;
                    break;
                }

                std::string sc;
                if (read_line(lineNumber, sc, fp)) {
                    error("%s:%d: premature EOF reading code signature line\n", fileName, lineNumber);
                    rc = -1;
                    break;
                }
                //log(LL_DEBUG, "SC: %s", sc.c_str());

                if (!sc.compare(0, 9, "hashdecl ")) {
                    sc.erase(0, 9);
                    checkBuf(buf);
                    std::unique_ptr<HashDecl> hd(new HashDecl(std::move(str), sc, fp, fileName, lineNumber));
                    // mark code as invalid if the hashdecl is invalid; the errors have been reported, and parsing
                    // continues so that any others are reported too
                    if (!*hd) {
                        valid = false;
                    }
                    source.push_back(hd.get());
                    hd.release();
                    continue;
                }

                if (!sc.compare(0, 5, "enum ")) {
                    sc.erase(0, 5);
                    checkBuf(buf);
                    std::unique_ptr<Enum> declaration(new Enum(std::move(str), sc, fp, fileName, lineNumber));
                    if (!*declaration) {
                        rc = -1;
                        break;
                    }
                    source.push_back(declaration.get());
                    declaration.release();
                    continue;
                }

                if (!strncmp(sc.c_str(), "qclass ", 7)) {
                    const char* p = sc.c_str() + 7;
                    while (*p && whitespace(*p))
                        ++p;
                    if (!*p) {
                        error("%s:%d: premature EOF reading class header line\n", fileName, lineNumber);
                        rc = -1;
                        break;
                    }
                    const char* p1 = find_qclass_name_end(p);

                    std::string cn(p, p1 - p);

                    // get class properties
                    p = strchr(sc.c_str(), '[');
                    if (p) {
                        size_t start = p - sc.c_str();
                        const char* p0 = p;
                        p1 = strchr(p0 + 1, ']');
                        while (true) {
                            if (p1) {
                                break;
                            }
                            size_t offset = sc.size();
                            if (read_line(lineNumber, sc, fp)) {
                                error("%s:%d: premature EOF reading class header line\n", fileName, lineNumber);
                                rc = -1;
                                break;
                            }
                            // reset '[' position in potentially reallocated buffer
                            p = sc.c_str() + start;
                            p1 = strchr(sc.c_str() + offset, ']');
                        }
                        if (rc == -1) {
                            break;
                        }
                    } else {
                        p1 = nullptr;
                    }
                    //p1 = p ? strchr(p + 1, ']') : 0;
                    if (!p1) {
                        error("%s:%d: missing class properties ('[...]') reading class header line\n", fileName, lineNumber);
                        rc = -1;
                        break;
                    }

                    std::string propstr(p + 1, p1 - p - 1);

                    // parse properties
                    strmap_t props;
                    if (parse_properties(fileName, lineNumber, propstr, props)) {
                        rc = -1;
                        break;
                    }

                    ClassElement* ce = new ClassElement(fileName, cn, props, str);
                    cemap[ce->getName()] = ce;
                    checkBuf(buf);
                    source.push_back(ce);
                    // mark code as invalid if class element is invalid
                    if (!*ce)
                        valid = false;
                    has_class = true;
                    continue;
                }

                // a class constant (qore#1789): "const Class::NAME = value;"
                if (qpp_line_is_class_constant(sc)) {
                    if (parseClassConstant(sc, fp, str)) {
                        valid = false;
                        break;
                    }
                    continue;
                }

                const char* p0;
                // issue #219: a constant is never a method, also with "::" in its value
                if (!sc.compare(0, 6, "const ")) {
                    p0 = nullptr;
                } else {
                    p0 = strstr(sc.c_str(), "::");
                }
                if (p0) {
                    trim_end(sc);
                    if (sc[sc.size() - 1] == ';') {
                        if (parseMethod(sc, fp, str, true)) {
                            valid = false;
                            break;
                        }
                        continue;
                    }
                    // issue #4366: read in multi-line signature
                    const char* p1;
                    while (true) {
                        // if we have no args or we have a block start, then stop reading
                        if (!(p1 = strchr(p0 + 1, '(')) || strchr(p1 + 1, '{')) {
                            break;
                        }

                        // read in a new line and add it to the signature
                        std::string sc1;
                        if (read_line(lineNumber, sc1, fp)) {
                            error("%s:%d: premature EOF reading code signature lines\n", fileName, lineNumber);
                            rc = -1;
                            break;
                        }
                        sc += sc1;
                        p0 = strstr(sc.c_str(), "::");
                    }
                    if (rc == -1) {
                        break;
                    }
                    if (strchr(sc.c_str(), '{')) {
                        if (parseMethod(sc, fp, str)) {
                            valid = false;
                            break;
                        }
                        continue;
                    }
                } else {
                    // Orphan abstract fallback: a file-scope signature
                    // line without the `::` prefix that qpp normally
                    // requires.  If the line parses as an abstract
                    // method declaration and there's a preceding
                    // qclass, associate it with that class as a
                    // stub-only method — skipped in .cpp codegen but
                    // emitted in the Qore-syntax stub.  Used for
                    // declarations whose abstract slot must stay
                    // unset at runtime (e.g. Qorus'
                    // AbstractQorusCoreServiceBase::callMethodImpl
                    // where two derived classes have incompatible
                    // signatures that only co-exist while the slot
                    // is empty).
                    std::string trimmed = sc;
                    trim_end(trimmed);
                    if (!trimmed.empty() && trimmed.back() == ';'
                            && is_orphan_abstract_line(trimmed)) {
                        // Find the most recent qclass declared in this
                        // file; orphan abstracts only bind to the
                        // preceding class, never across class
                        // boundaries.
                        ClassElement* host = nullptr;
                        for (auto rit = source.rbegin(); rit != source.rend(); ++rit) {
                            host = dynamic_cast<ClassElement*>(*rit);
                            if (host) {
                                break;
                            }
                        }
                        if (host) {
                            // Inject `ClassName::` before the method
                            // name so parseMethod's `::`-based extraction
                            // works unchanged.
                            size_t paren = trimmed.find('(');
                            if (paren != std::string::npos) {
                                size_t i = paren;
                                while (i > 0 && (idchar(trimmed[i-1]) || trimmed[i-1] == ':')) {
                                    --i;
                                }
                                std::string cls_prefix = host->getName();
                                cls_prefix += "::";
                                trimmed.insert(i, cls_prefix);
                                sc = trimmed;
                                if (parseMethod(sc, fp, str, /*abstract=*/true,
                                        /*stub_only=*/true)) {
                                    valid = false;
                                    break;
                                }
                                continue;
                            }
                        }
                    }
                }

                // issue #219: a function or a constant outside a group was dropped with its documentation; qpp
                // processes them only in a group, so this is an error; any other line (C++ code or documentation
                // markup, such as the "///@{" of an empty group) is kept with its comment
                {
                    std::string trimmed = sc;
                    trim(trimmed);
                    if (qpp_line_is_qore_declaration(trimmed)) {
                        error("%s:%d: '%s': a Qore function or constant with a doc comment must be declared in a "
                            "group ('/** @defgroup ...' followed by '//@{' ... '//@}'), a method with its class name "
                            "('Class::method(...)'); C++ code takes a '//' or '/* */' comment, not '//!'\n", fileName,
                            read_line_number(sc, lineNumber), trimmed.c_str());
                        // the other errors of the file are reported too
                        valid = false;
                        continue;
                    }
                }
                // a line with "::" has been trimmed at its end; it is copied as a line
                if (sc.empty() || sc.back() != '\n') {
                    sc += '\n';
                }
                buf += str;
                buf += sc;
                copied.text(sc);
                continue;
            }

            // issue #1686: a method of a class of the file without a doc comment is not processed by qpp, so it would
            // be copied into the C++ code as it is; checked when the classes of the file are known
            {
                std::string cls = qpp_line_method_class(str);
                if (!cls.empty() && qpp_line_has_qpp_only_syntax(str)) {
                    std::string trimmed = str;
                    trim(trimmed);
                    undocumented_methods.push_back({read_line_number(str, lineNumber), trimmed, cls});
                }
            }

            // a class constant of a class of the file must be documented (qore#1789): without its doc comment it
            // would be copied into the C++ code
            if (qpp_line_is_class_constant(str) && cemap.find(qpp_class_constant_class(str)) != cemap.end()) {
                std::string trimmed = str;
                trim(trimmed);
                error("%s:%d: '%s': a class constant must have a leading doc comment ('//! ...')\n", fileName,
                    read_line_number(str, lineNumber), trimmed.c_str());
                valid = false;
                continue;
            }

            copied.text(str);
            buf += str;
        }

        checkBuf(buf);

        for (auto& i : undocumented_methods) {
            if (cemap.find(i.cls) != cemap.end()) {
                error("%s:%d: '%s': a method of class '%s' must have a leading doc comment ('//! ...')\n",
                    fileName, i.line, i.text.c_str(), i.cls.c_str());
                valid = false;
            }
        }

        // Check for unclosed preprocessor conditionals
        if (ppState.hasUnclosedConditions()) {
            error("%s: unclosed preprocessor conditionals: %s\n", fileName, ppState.getUnclosedConditionInfo().c_str());
            rc = -1;
        }

        fclose(fp);

        return rc;
    }

    //! parses a class constant definition: "const Class::NAME = value;", on one or more lines (qore#1789)
    int parseClassConstant(std::string& sc, FILE* fp, std::string& doc) {
        // the line of the definition, which has been read
        unsigned sl = read_line_number(sc, lineNumber);
        while (sc.find(';') == std::string::npos) {
            std::string l;
            if (read_line(lineNumber, l, fp)) {
                error("%s:%d: premature EOF reading the class constant definition starting on line %d\n", fileName,
                    lineNumber, sl);
                return -1;
            }
            sc += l;
        }
        trim(sc);
        size_t eq = sc.find('=');
        size_t semi = sc.rfind(';');
        if (eq == std::string::npos || semi == std::string::npos || semi < eq || semi != sc.size() - 1) {
            error("%s:%d: invalid class constant definition (expecting 'const Class::NAME = value;'): %s\n",
                fileName, sl, sc.c_str());
            return -1;
        }
        std::string lhs(sc, 6, eq - 6);
        trim(lhs);
        std::string value(sc, eq + 1, semi - eq - 1);
        trim(value);
        size_t sep = lhs.rfind("::");
        assert(sep != std::string::npos);
        std::string cn(lhs, 0, sep);
        std::string cname(lhs, sep + 2);
        trim(cn);
        trim(cname);
        bool ident = !cname.empty() && (qore_isalpha(cname[0]) || cname[0] == '_');
        for (char c : cname) {
            if (!qore_isalnum(c) && c != '_') {
                ident = false;
            }
        }
        if (!ident || value.empty()) {
            error("%s:%d: invalid class constant definition (expecting 'const Class::NAME = value;'): %s\n",
                fileName, sl, sc.c_str());
            return -1;
        }
        cemap_t::iterator ci = cemap.find(cn);
        if (ci == cemap.end()) {
            error("%s:%d: constant of undefined class '%s'\n", fileName, sl, cn.c_str());
            return -1;
        }
        if (doc.empty()) {
            error("%s:%d: constant %s::%s must have a leading doc comment ('//! ...')\n", fileName, sl, cn.c_str(),
                cname.c_str());
            return -1;
        }
        int rc = ci->second->addConstant(cname, value, doc, fileName, sl);
        doc.clear();
        return rc;
    }

    int parseMethod(std::string& sc, FILE* fp, std::string& doc, bool abstract = false,
            bool stub_only = false) {
        unsigned sl = lineNumber;
        if (!abstract) {
            if (read_until_close(fileName, lineNumber, sc, fp)) {
                error("%s:%d: premature EOF reading method definition starting on line %d\n", fileName, lineNumber, sl);
                return -1;
            }
        }

        size_t i = sc.find("::");
        assert(i != std::string::npos);

        // save position of the '::'
        size_t p = i;

        if (!i) {
            error("%s:%d: missing class name in method definition", fileName, lineNumber);
            return -1;
        }
        // find beginning of class name
        while (i && sc[i - 1] != ' ')
            --i;

        // get class name
        std::string cn(sc, i, p - i);

        cemap_t::iterator ci = cemap.find(cn);
        if (ci == cemap.end()) {
            error("%s:%d: reference to undefined class '%s'\n", fileName, lineNumber, cn.c_str());
            return -1;
        }
        // method attributes
        attr_t attr = QCA_NONE;
        // return type
        std::string return_type;

        if (i && parse_attributes(fileName, lineNumber, attr, return_type, sc, i))
            return -1;

        if (abstract && !(attr & QCA_ABSTRACT)) {
            error("%s:%d: non-abstract method with no implementation for class '%s'\n", fileName, lineNumber, cn.c_str());
            return -1;
        }
        // get method name
        p += 2;
        i = p;
        while (i < sc.size() && sc[i] != ' ' && sc[i] != '(')
            ++i;

        if (i == sc.size()) {
            error("%s:%d: premature EOL reading method definition in class %s\n", fileName, lineNumber, cn.c_str());
            return -1;
        }

        std::string mn(sc, p, i - p);

        p = sc.find('(', i);
        if (p == std::string::npos) {
            error("%s:%d: premature EOL reading parameters for %s::%s()\n", fileName, lineNumber, cn.c_str(), mn.c_str());
            return -1;
        }
        ++p;

        strmap_t flags;
        paramlist_t params;

        std::string dn(cn);
        dn += "::";
        dn += mn;

        if (parse_params_and_flags(fileName, lineNumber, flags, params, attr, sc, p, dn, abstract))
            return -1;

        return ci->second->addMethod(mn, attr, return_type, params, flags, sc, doc, sl, stub_only);
    }

public:
    Code(const char* fn, bool cpp_append = false, bool dox_append = false) : fileName(fn),
        cpp_open_flag(cpp_append ? "a" : "w"),
        dox_open_flag(dox_append ? "a" : "w"), lineNumber(0), valid(true), has_class(false) {
        // doc comments are processed as isolated buffers, so only the file name is available for
        // documentation table diagnostics
        table_diag_file = fn;
        table_diag_base_line = 0;

        std::string base;
        std::string dir;

        std::string bnc(fn);
        base = basename((char*)bnc.c_str());
        bnc = fn;
        dir = dirname((char*)bnc.c_str());

        if (base.size() > 4 && !strcmp(base.c_str() + base.size() - 4, ".qpp")) {
            base.erase(base.size() - 4);
        } else {
            warning("'%s' does not end in extension '.qpp'\n", fn);
            size_t d = base.rfind('.');
            if (d != std::string::npos)
                base.erase(d);
        }

        cppFileName = !opts.output_fn.empty() ? opts.output_fn : dir + "/" + base + ".cpp";
        doxFileName = !opts.dox_fn.empty() ? opts.dox_fn : dir + "/" + base + ".dox.h";
        if (!opts.unit_test_fn.empty()) {
            unitTestFileName = opts.unit_test_fn;
        }
        // The stub file is only written when `--stub-output=` is given.
        // We don't default to a sibling .stub.qc path because most qpp
        // callers (core libqore, modules/*) don't need stubs — they
        // build against a live Qore and never enter an AOT pipeline
        // that consumes them.  Opt-in only.
        if (!opts.stub_fn.empty()) {
            stubFileName = opts.stub_fn;
        }

        if (parse())
            valid = false;

        size_t i = base.find('_');
        if ((i == std::string::npos) || (i == (base.size() - 1)))
            rootName = base;
        else
            rootName.assign(base, i + 1, -1);
    }

    ~Code() {
        for (source_t::iterator i = source.begin(), e = source.end(); i != e; ++i)
            delete *i;
    }

    int serializeUnitTest() {
        if (unitTestFileName.empty()) {
            return 0;
        }
        OutputFile out(unitTestFileName, cpp_open_flag);
        if (!out) {
            return -1;
        }
        FILE* fp = out.get();
        log(LL_INFO, "creating unit test file %s -> %s\n", fileName, unitTestFileName.c_str());

        fprintf(fp, "#!/usr/bin/env qore\n");
        fprintf(fp, "# -*- mode: qore; indent-tabs-mode: nil -*-\n");
        fprintf(fp, "\n");
        fprintf(fp, "%%new-style\n");
        fprintf(fp, "%%enable-all-warnings\n");
        fprintf(fp, "%%require-types\n");
        fprintf(fp, "%%strict-args\n");
        fprintf(fp, "\n");
        fprintf(fp, "%%requires ../../../qlib/QUnit.qm\n");
        fprintf(fp, "\n");
        fprintf(fp, "%%exec-class Main\n");
        fprintf(fp, "\n");
        fprintf(fp, "class Main inherits QUnit::Test {\n");
        fprintf(fp, "\n");
        fprintf(fp, "    constructor() : Test(\"Main\", \"1.0\", \\ARGV) {\n");
        fprintf(fp, "\n");

        for (source_t::const_iterator i = source.begin(), e = source.end(); i != e; ++i) {
            strlist_t names = (*i)->precalculateUnitTest();
            for (unsigned i = 0; i < names.size(); i++) {
                fprintf(fp, "        addTestCase(\"%s\", \\%s());\n", names[i].c_str(), names[i].c_str());
            }
        }

        strlist_t gnames = groups.precalculateUnitTest();
        for (unsigned i = 0; i < gnames.size(); i++) {
            fprintf(fp, "        addTestCase(\"%s\", \\%s());\n", gnames[i].c_str(), gnames[i].c_str());
        }

        fprintf(fp, "\n");
        fprintf(fp, "        # Return for compatibility with test harness that checks return value.\n");
        fprintf(fp, "        set_return_value(main());\n");
        fprintf(fp, "    }\n");
        fprintf(fp, "\n");

        // every element is written even if one fails, so that all errors are reported
        int rc = 0;
        for (source_t::const_iterator i = source.begin(), e = source.end(); i != e; ++i) {
            if ((*i)->serializeUnitTest(fp)) {
                rc = -1;
            }
        }

        if (groups.serializeUnitTest(fp)) {
            rc = -1;
        }

        fprintf(fp, "\n\n} # class Main \n");

        if (out.close()) {
            return -1;
        }

        chmod(unitTestFileName.c_str(), 0744);
        return rc;
    }

    int serializeJavadoc() {
        // every element is written even if one fails, so that all errors are reported
        int rc = 0;
        for (auto& i : source) {
            if (i->serializeJavadoc()) {
                rc = -1;
            }
        }

        return rc;
    }

    int serializeCpp() {
        OutputFile out(cppFileName, cpp_open_flag);
        if (!out) {
            return -1;
        }
        FILE* fp = out.get();
        log(LL_INFO, "creating cpp file %s -> %s\n", fileName, cppFileName.c_str());

        // every element is written even if one fails, so that all errors are reported
        int rc = 0;
        for (source_t::const_iterator i = source.begin(), e = source.end(); i != e; ++i) {
            if ((*i)->serializeCpp(fp)) {
                rc = -1;
            }
        }

        if (groups.serializeFunctionCpp(fp, rootName.c_str())) {
            rc = -1;
        }
        if (groups.serializeConstantCpp(fp, rootName.c_str())) {
            rc = -1;
        }

        if (out.close()) {
            return -1;
        }
        return rc;
    }

    int serializeDox() {
        OutputFile out(doxFileName, dox_open_flag);
        if (!out) {
            return -1;
        }
        FILE* fp = out.get();
        log(LL_INFO, "creating dox file %s -> %s\n", fileName, doxFileName.c_str());

        // every element is written even if one fails, so that all errors are reported
        int rc = 0;
        for (source_t::const_iterator i = source.begin(), e = source.end(); i != e; ++i) {
            if ((*i)->serializeDox(fp)) {
                rc = -1;
            }
        }

        if (groups.serializeFunctionDox(fp)) {
            rc = -1;
        }
        if (groups.serializeConstantDox(fp, true)) {
            rc = -1;
        }

        if (out.close()) {
            return -1;
        }
        return rc;
    }

    // Emit a Qore-syntax compile-time stub file (.stub.qc) suitable for
    // `qcc --stub=<path>` consumption.  Contains the declaration of
    // every class / hashdecl / enum / namespace-level function /
    // namespace-level constant this qpp file defines — with synthetic
    // method bodies so the file is standalone-parseable without any
    // C++ backing.  Called only when `--stub-output=` was given.
    int serializeStub() {
        if (stubFileName.empty()) {
            return 0;
        }
        // Honour the same append-on-subsequent-file semantics as the
        // .cpp/.dox outputs: when qpp is invoked with one -o/--stub-
        // output covering multiple .qpp inputs, the first iteration
        // creates and the rest append.  The caller (cmake's
        // qore_wrap_qpp_value) always uses one qpp invocation per
        // .qpp file, so this is defensive for the multi-file CLI path
        // only.
        OutputFile out(stubFileName, cpp_open_flag);
        if (!out) {
            return -1;
        }
        FILE* fp = out.get();
        log(LL_INFO, "creating stub file %s -> %s\n", fileName, stubFileName.c_str());

        // Header: identify source + declare parse directives that
        // match the conventions used by Qorus' hand-written stubs
        // (and the Qore-source they replace).  qcc's --stub= reader
        // parses each file independently, so each stub must carry
        // its own directives.
        fprintf(fp, "# Auto-generated from %s by qpp --stub-output.\n",
            json_escape_string(mapped_source_path(fileName)).c_str());
        fputs("# DO NOT EDIT; this file regenerates on every build.\n", fp);
        fputs("\n", fp);
        fputs("%new-style\n", fp);
        fputs("%strict-args\n", fp);
        fputs("%require-types\n", fp);
        fputs("\n", fp);

        // every element is written even if one fails, so that all errors are reported
        int rc = 0;
        for (source_t::const_iterator i = source.begin(), e = source.end(); i != e; ++i) {
            if ((*i)->serializeStub(fp)) {
                rc = -1;
            }
        }

        if (groups.serializeStub(fp)) {
            rc = -1;
        }

        if (out.close()) {
            return -1;
        }
        return rc;
    }

    //! Writes the metadata file and the API metadata file, each if its option names one
    int serializeMetadata() {
        if (serializeMetadata(opts.metadata_fn, false)) {
            return -1;
        }
        return serializeMetadata(opts.api_metadata_fn, true);
    }

    //! Writes a metadata file: the API metadata has no documentation and no source path (qore#7183)
    int serializeMetadata(const std::string& fn, bool api_only) {
        if (fn.empty()) {
            return 0;
        }
        OutputFile fp(fn, "w");
        if (!fp) {
            return -1;
        }
        log(LL_INFO, "creating %smetadata file %s -> %s\n", api_only ? "API " : "", fileName, fn.c_str());

        // the flag is reset however this function returns
        struct ApiOnlyScope {
            ApiOnlyScope(bool api_only) {
                metadata_api_only = api_only;
            }
            ~ApiOnlyScope() {
                metadata_api_only = false;
            }
        } api_only_scope(api_only);

        if (api_only) {
            fputs("{\"schema_version\":\"1.1\"", fp.get());
        } else {
            fprintf(fp.get(), "{\"schema_version\":\"1.1\",\"source_file\":\"%s\"",
                json_escape_string(mapped_source_path(fileName)).c_str());
        }

        // classes
        fputs(",\"classes\":[", fp.get());
        bool first = true;
        for (auto* elem : source) {
            auto* ce = dynamic_cast<ClassElement*>(elem);
            if (ce) {
                ce->serializeMetadataJson(fp.get(), first);
            }
        }
        fputs("]", fp.get());

        // hashdecls
        fputs(",\"hashdecls\":[", fp.get());
        first = true;
        for (auto* elem : source) {
            auto* hd = dynamic_cast<HashDecl*>(elem);
            if (hd) {
                hd->serializeMetadataJson(fp.get(), first);
            }
        }
        fputs("]", fp.get());

        // enums
        fputs(",\"enums\":[", fp.get());
        first = true;
        for (auto* elem : source) {
            auto* en = dynamic_cast<Enum*>(elem);
            if (en) {
                en->serializeMetadataJson(fp.get(), first);
            }
        }
        fputs("]", fp.get());

        // functions
        fputs(",\"functions\":[", fp.get());
        first = true;
        groups.serializeMetadataFunctionsJson(fp.get(), first);
        fputs("]", fp.get());

        // constants
        fputs(",\"constants\":[", fp.get());
        first = true;
        groups.serializeMetadataConstantsJson(fp.get(), first);
        fputs("]", fp.get());

        fputs("}\n", fp.get());
        return fp.close();
    }

    operator bool() const {
        return valid;
    }
};

int do_table_file() {
    std::unique_ptr<FILE, int(*)(FILE*)> ifp(fopen(opts.table_fn.c_str(), "r"), fclose);
    if (!ifp) {
        error("%s: %s\n", opts.table_fn.c_str(), strerror(errno));
        return -1;
    }

    std::string buf;
    while (true) {
        int c = fgetc(ifp.get());
        if (c == EOF)
            break;

        buf += c;
    }
    if (ferror(ifp.get())) {
        error("%s: error reading file\n", opts.table_fn.c_str());
        return -1;
    }
    ifp.reset();

    OutputFile ofp(opts.output_fn, "w");
    if (!ofp) {
        return -1;
    }

    // the whole file is processed as one buffer, so table diagnostics can report exact line numbers
    table_diag_file = opts.table_fn.c_str();
    table_diag_base_line = 1;

    serialize_dox_comment(ofp.get(), buf);

    table_diag_file = nullptr;
    table_diag_base_line = 0;

    // in strict mode, table issues are errors, so the output is removed with the other outputs of the failed run
    return ofp.close();
}

void init() {
    // initialize attribute map
    amap["public"] = QCA_PUBLIC;
    amap["private"] = QCA_PRIVATE;
    amap["private:internal"] = QCA_PRIVATE_INTERNAL;
    amap["static"] = QCA_STATIC;
    amap["synchronized"] = QCA_SYNCHRONIZED;
    amap["abstract"] = QCA_ABSTRACT;

    // initialize qore type to c++ typeinfo map
    tmap["int"] = "bigIntTypeInfo";
    mtmap["int"] = "Vi";

    tmap["softint"] = "softBigIntTypeInfo";
    mtmap["softint"] = "vi";

    tmap["*int"] = "bigIntOrNothingTypeInfo";
    mtmap["*int"] = "Ni";

    tmap["*softint"] = "softBigIntOrNothingTypeInfo";
    mtmap["*softint"] = "ni";

    tmap["float"] = "floatTypeInfo";
    mtmap["float"] = "Vf";

    tmap["softfloat"] = "softFloatTypeInfo";
    mtmap["softfloat"] = "vf";

    tmap["*float"] = "floatOrNothingTypeInfo";
    mtmap["*float"] = "Nf";

    tmap["*softfloat"] = "softFloatOrNothingTypeInfo";
    mtmap["*softfloat"] = "nf";

    tmap["number"] = "numberTypeInfo";
    mtmap["number"] = "Vn";

    tmap["softnumber"] = "softNumberTypeInfo";
    mtmap["softnumber"] = "vn";

    tmap["*number"] = "numberOrNothingTypeInfo";
    mtmap["*number"] = "Nn";

    tmap["*softnumber"] = "softNumberOrNothingTypeInfo";
    mtmap["*softnumber"] = "nn";

    tmap["bool"] = "boolTypeInfo";
    mtmap["bool"] = "Vb";

    tmap["softbool"] = "softBoolTypeInfo";
    mtmap["softbool"] = "vb";

    tmap["*bool"] = "boolOrNothingTypeInfo";
    mtmap["*bool"] = "Nb";

    tmap["*softbool"] = "softBoolOrNothingTypeInfo";
    mtmap["*softbool"] = "nb";

    tmap["char"] = "charTypeInfo";
    mtmap["char"] = "Vc";

    tmap["softchar"] = "softCharTypeInfo";
    mtmap["softchar"] = "vc";

    tmap["*char"] = "charOrNothingTypeInfo";
    mtmap["*char"] = "Nc";

    tmap["*softchar"] = "softCharOrNothingTypeInfo";
    mtmap["*softchar"] = "nc";

    tmap["string"] = "stringTypeInfo";
    mtmap["string"] = "Vs";

    tmap["softstring"] = "softStringTypeInfo";
    mtmap["softstring"] = "vs";

    tmap["*string"] = "stringOrNothingTypeInfo";
    mtmap["*string"] = "Ns";

    tmap["*softstring"] = "softStringOrNothingTypeInfo";
    mtmap["*softstring"] = "ns";

    tmap["list"] = "listTypeInfo";
    mtmap["list"] = "Vl";

    tmap["softlist"] = "softListTypeInfo";
    mtmap["softlist"] = "vl";

    tmap["*list"] = "listOrNothingTypeInfo";
    mtmap["*list"] = "Nl";

    tmap["*softlist"] = "softListOrNothingTypeInfo";
    mtmap["*softlist"] = "nl";

    tmap["date"] = "dateTypeInfo";
    mtmap["date"] = "Vd";

    tmap["softdate"] = "softDateTypeInfo";
    mtmap["softdate"] = "vd";

    tmap["*date"] = "dateOrNothingTypeInfo";
    mtmap["*date"] = "Nd";

    tmap["*softdate"] = "softDateOrNothingTypeInfo";
    mtmap["*softdate"] = "nd";

    tmap["binary"] = "binaryTypeInfo";
    mtmap["binary"] = "Vy";

    tmap["softbinary"] = "softBinaryTypeInfo";
    mtmap["softbinary"] = "vy";

    tmap["*binary"] = "binaryOrNothingTypeInfo";
    mtmap["*binary"] = "Ny";

    tmap["*softbinary"] = "softBinaryOrNothingTypeInfo";
    mtmap["*softbinary"] = "ny";

    tmap["hash"] = "hashTypeInfo";
    mtmap["hash"] = "Vh";

    tmap["*hash"] = "hashOrNothingTypeInfo";
    mtmap["*hash"] = "Nh";

    tmap["null"] = "nullTypeInfo";
    mtmap["null"] = "Vu";

    tmap["*null"] = "nullOrNothingTypeInfo";
    mtmap["*null"] = "Nu";

    tmap["timeout"] = "timeoutTypeInfo";
    mtmap["timeout"] = "Vt";

    tmap["*timeout"] = "timeoutOrNothingTypeInfo";
    mtmap["*timeout"] = "Nt";

    tmap["object"] = "objectTypeInfo";
    mtmap["object"] = "Vo";

    tmap["*object"] = "objectOrNothingTypeInfo";
    mtmap["*object"] = "No";

    tmap["code"] = "codeTypeInfo";
    mtmap["code"] = "Vc";

    tmap["*code"] = "codeOrNothingTypeInfo";
    mtmap["*code"] = "Nc";

    tmap["any"] = "anyTypeInfo";
    mtmap["any"] = "Va";

    tmap["auto"] = "autoTypeInfo";
    mtmap["auto"] = "VA";

    tmap["nothing"] = "nothingTypeInfo";
    mtmap["nothing"] = "Vn";

    tmap["reference"] = "referenceTypeInfo";
    mtmap["reference"] = "Vr";

    tmap["*reference"] = "referenceOrNothingTypeInfo";
    mtmap["*reference"] = "Nr";

    tmap["data"] = "dataTypeInfo";
    mtmap["data"] = "VD";

    tmap["*data"] = "dataOrNothingTypeInfo";
    mtmap["*data"] = "ND";

    mtmap["..."] = "VV";

    // initialize qore value to c++ value map
    valmap["0"] = "0";
    valmap["0.0"] = "(double)0.0";
    valmap["binary()"] = "new BinaryNode";
    valmap["QCS_DEFAULT->getCode()"] = "QCS_DEFAULT->getCode()";
    valmap["True"] = "true";
    valmap["False"] = "false";

    // initialize qore value to QoreSimpleValue map
    // Use constructors instead of .assign() because QoreValue::assign() returns AbstractQoreNode*
    // not a reference, so the expression value would be the wrong type for va_arg
    simple_valmap["0"] = "QoreSimpleValue((int64)0)";
    simple_valmap["0.0"] = "QoreSimpleValue((double)0.0)";
    simple_valmap["binary()"] = "QoreSimpleValue(new BinaryNode)";
    simple_valmap["True"] = "QoreSimpleValue(true)";
    simple_valmap["False"] = "QoreSimpleValue(false)";

    // initialize domain maps
    dmap["DEFAULT"] = "PO_DEFAULT";
    dmap["PROCESS"] = "PO_NO_PROCESS_CONTROL";
    dmap["NETWORK"] = "PO_NO_NETWORK";
    dmap["EXTERNAL_PROCESS"] = "PO_NO_EXTERNAL_PROCESS";
    dmap["FILESYSTEM"] = "PO_NO_FILESYSTEM";
    dmap["THREAD_CLASS"] = "PO_NO_THREAD_CLASSES";
    dmap["THREAD_CONTROL"] = "PO_NO_THREAD_CONTROL";
    dmap["DATABASE"] = "PO_NO_DATABASE";
    dmap["GUI"] = "PO_NO_GUI";
    dmap["TERMINAL_IO"] = "PO_NO_TERMINAL_IO";
    dmap["EXTERNAL_INFO"] = "PO_NO_EXTERNAL_INFO";
    dmap["THREAD_INFO"] = "PO_NO_THREAD_INFO";
    dmap["LOCALE_CONTROL"] = "PO_NO_LOCALE_CONTROL";
    dmap["MODULES"] = "PO_NO_MODULES";
    dmap["IN_MODULE"] = "PO_IN_MODULE";
    dmap["EMBEDDED_LOGIC"] = "PO_NO_EMBEDDED_LOGIC";
    dmap["REFLECTION"] = "PO_NO_REFLECTION";
    dmap["UNCONTROLLED_API"] = "PO_NO_UNCONTROLLED_APIS";

    dnmap["INJECTION"] = "PO_ALLOW_INJECTION";
    dnmap["DEBUGGER"] = "PO_ALLOW_DEBUGGER";

    // initialize code flag set
    fset.insert("NO_FLAGS");
    fset.insert("NOOP");
    fset.insert("USES_EXTRA_ARGS");
    fset.insert("CONSTANT_INTERN");
    fset.insert("DEPRECATED");
    fset.insert("RET_VALUE_ONLY");
    fset.insert("RUNTIME_NOOP");
    fset.insert("NAMED_ARGS");
    fset.insert("CONSTANT");
    fset.insert("NO_SIDE_EFFECTS");
    fset.insert("DETERMINISTIC");
    fset.insert("NO_DOMAIN_THROW");
    fset.insert("HOST_PORTABLE");
    fset.insert("OWN_PROGRAM_STATE");
    fset.insert("CURRENT_THREAD_ONLY");
    fset.insert("MODULE_OWNED");
    fset.insert("NO_PARTIAL_ARGS");
    fset.insert("CONDITIONAL_ACCESS");
    fset.insert("PURE");
    fset.insert("TOTAL");
}

void usage() {
    printf(usage_str, pn.c_str());
    exit(1);
}

void process_command_line(int& argc, char**& argv) {
    pn = basename(argv[0]);

    int ch;
    int long_index = -1;
    while ((ch = getopt_long(argc, argv, "d:D:hj:m:o:s:t:Tu:v::V", pgm_opts, &long_index)) != -1) {
        // the index of a long option, or -1 for a short option
        int long_opt = long_index;
        long_index = -1;
        //log(LL_INFO, "ch=%c optarg=%p (%s)\n", ch, optarg, optarg ? optarg : "(null)");

        switch (ch) {
            case 'd':
                opts.dox_fn = optarg;
                break;

            case 'D':
                cmdline_defines.insert(optarg);
                log(LL_INFO, "defined preprocessor macro: %s\n", optarg);
                break;

            case 'h':
                usage();
                break;

            case 'j':
                opts.javadoc_fn = optarg;
                break;

            case 'm':
                opts.metadata_fn = optarg;
                break;

            case 257:
                opts.api_metadata_fn = optarg;
                break;

            case 256: {
                std::string mapping(optarg);
                // Like the native compiler, split at the last '=' so OLD can
                // itself name a checkout containing '='.
                size_t equals = mapping.rfind('=');
                if (equals == std::string::npos || !equals) {
                    error("--file-prefix-map requires OLD=NEW with a nonempty OLD prefix\n");
                    exit(1);
                }
                opts.file_prefix_maps.emplace_back(mapping.substr(0, equals), mapping.substr(equals + 1));
                break;
            }

            case 'o':
                opts.output_fn = optarg;
                break;

            case 's':
                opts.stub_fn = optarg;
                break;

            case 't':
                opts.table_fn = optarg;
                break;

            case 'T':
                opts.table_strict = true;
                break;

            case 'u':
                opts.unit_test_fn = optarg;
                break;

            case 'v': {
                // issue #1686: "-v" increases the level, as does each "v" of "-vv...", and "-v<n>" or
                // "--verbose=<n>" sets it; the short option took a required argument, so "-v" used the next
                // argument and "-vv" set the level to 0
                if (!optarg) {
                    ++opts.verbose;
                    break;
                }
                const char* p = optarg;
                // "-vv...": the short option only
                if (long_opt < 0) {
                    while (*p == 'v') {
                        ++p;
                    }
                    if (!*p) {
                        opts.verbose += 1 + static_cast<int>(p - optarg);
                        break;
                    }
                }
                char* end;
                errno = 0;
                long long level = strtoll(optarg, &end, 10);
                if (end == optarg || *end || errno || level < 0 || level > LL_DEBUG) {
                    fprintf(stderr, "%s: invalid verbosity level '%s'; expecting an integer from 0 to %d\n",
                        pn.c_str(), optarg, LL_DEBUG);
                    exit(1);
                }
                opts.verbose = static_cast<int>(level);
                break;
            }
        }
    }

    argc -= optind;
    argv += optind;

    if (!argc) {
        if (opts.table_fn.empty()) {
            error("at least one input file must be given\n");
            usage();
        }
        else if (opts.output_fn.empty()) {
            error("output file name must be given with -t\n");
            usage();
        }
    } else if (!opts.table_fn.empty()) {
        error("table file name must not be given along with an input file list\n");
        usage();
    }
}

int main(int argc, char* argv[]) {
    process_command_line(argc, argv);

    // initialize static reference data
    init();

    // true if an output could not be generated completely
    bool failed = false;

    for (int i = 0; i < argc; ++i) {
        Code code(argv[i], i && !opts.output_fn.empty(), i && !opts.dox_fn.empty());
        if (!code) {
            // parsing stops at an error it cannot recover from; later input files are not processed, because the
            // definitions collected from a file (function groups, qppval and qppinit values) are global
            failed = true;
            break;
        }

        // every output is written even if one fails, so that all errors are reported in one run

        // create cpp output file
        if (code.serializeCpp())
            failed = true;

        // create unit test output file
        if (code.serializeUnitTest())
            failed = true;

        // create dox output file
        if (code.serializeDox())
            failed = true;

        // create javadoc output file
        if (code.serializeJavadoc())
            failed = true;

        // create metadata output file
        if (code.serializeMetadata())
            failed = true;

        // create Qore-syntax compile-time stub output (--stub-output=)
        if (code.serializeStub())
            failed = true;
    }

    if (!opts.table_fn.empty() && do_table_file())
        failed = true;

    // every failure is reported where it is found; this makes sure that one that was not still fails the run
    if (failed && !error_count) {
        error("an output could not be generated\n");
    }

    if (error_count) {
        // the summary lines below are not counted
        unsigned errors = error_count;
        bool removed = !output_files.empty();
        remove_output_files();
        // in strict mode, every table issue has been reported as an error
        if (opts.table_strict && table_issues) {
            error("%u documentation table issue%s found; see design/doc-tables.md\n", table_issues,
                table_issues == 1 ? "" : "s");
        }
        error("%u error%s found%s; please correct the error%s above and try again\n", errors,
            errors == 1 ? "" : "s", removed ? " and the output files of this run were removed" : "",
            errors == 1 ? "" : "s");
        return 1;
    }

    return 0;
}
