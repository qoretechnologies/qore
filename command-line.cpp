/*
    command-line.cpp

    Qore Programming Language

    this whole file comes out of a very old getopt-stype implementation

    it should offer POSIX style command-line handling on any platform...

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
#include <qore/ParseOptionMap.h>
#include <qore/safe_dslist>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/qore_debug_narrowing.h"
#include "qore/intern/qore_stdio.h"

#include "command-line.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libgen.h>
#include <ctype.h>
#include <strings.h>
#include <unistd.h>
#include <cerrno>
#include <sys/stat.h>
#include <termios.h>
#include <poll.h>
#include <sys/ioctl.h>

#include "version_animation_frames.h"
#include <string>
#include <vector>
#include <map>

#define is_assign_char(a) ((((a) == '=') || ((a) == ':')))

// license type for initializing the library
static qore_license_t license = QL_GPL;

// list of modules to load after library initialization
typedef safe_dslist<std::string> cl_mod_list_t;
static cl_mod_list_t cl_mod_list;

// global parse_option
static QoreParseOptions parse_options = PO_DEFAULT;
// -M: %modern is set after the Program is created with the other options, so that a compatibility option that it does
// not allow, given with -p, is refused (issue #5682)
static bool cmd_modern = false;
static int warnings = QP_WARN_DEFAULT;
static int qore_lib_options = QLO_NONE;
static qore_exec_mode_t exec_mode = QEM_AST;
static bool user_requested_exec_mode = false;

// lock options
static bool lock_options = false;

// command-line specified default character set
static const char* def_charset = 0;

// classname to instantiate as program
static const char* exec_class_name = 0;

// time zone to set after initialization
const char* cmd_zone = 0;

// show module errors
static bool show_mod_errs = false;

// execute class
static bool exec_class = false;

// treat warnings as errors
static bool warnings_are_errors = false;

// stop writing parse exceptions after 1st one
static bool only_first_except = false;

// Text and legacy report diagnostics during a normal invocation. JSON parses without executing.
enum class DiagnosticFormat { Text, Legacy, Json };
static constexpr DiagnosticFormat DefaultDiagnosticFormat = DiagnosticFormat::Text;
static DiagnosticFormat diagnostic_format = DefaultDiagnosticFormat;
static bool diagnostic_format_given = false;

// when true, parse the program and render human-readable code frames for any parse diagnostics instead
// of executing it; set by --code-frames or QORE_CODE_FRAMES
static bool code_frames = false;

// force interactive REPL mode
static bool interactive_mode = false;

// disable automatic REPL mode when stdin is a tty
static bool no_repl = false;

// dump IR before execution
static bool ir_dump = false;

// warn on IR fallback to AST
static bool ir_fallback_warn = false;

// report IR fallback counts at exit
static bool ir_fallback_report = false;

// tiered compilation thresholds (0 = use defaults)
static uint64_t jit_ir_threshold = 0;
static uint64_t jit_jit_threshold = 0;

// AOT compilation mode
static bool compile_mode = false;

// AOT output file
static const char* aot_output = nullptr;

// AOT optimization level (0-3, default 2)
static int aot_opt_level = 2;
//! --compile-debugging: compile with debugging, as qcc -g (qore#7676)
static bool aot_debugging = false;

// AOT target triple for cross-compilation
static const char* aot_target = nullptr;

// AOT static linking
static bool aot_static = false;

// AOT module compilation mode
static bool compile_module_mode = false;

// AOT include source for fallback (default: source is stripped)
static bool aot_include_source = false;

// show supported target architectures
static bool show_targets = false;

// program text given on the command-line
static const char* cl_pgm = 0;

// REPL program that is executed when entering interactive mode
static const char repl_pgm[] =
   "%new-style\n"
   "%require-types\n"
   "%strict-args\n"
   "%requires QoreRepl\n"
   "\n"
   "QoreRepl::QoreRepl repl();\n"
   "repl.run();\n";

// argument to evaluate given on the command-line
static const char* eval_arg = 0;

// program name
static char* pn;

// define map type
typedef std::map<std::string, std::string> defmap_t;

// parse define map
static defmap_t defmap;

static int opt_errors = 0;

//! Check if a path is a directory
static bool is_directory(const char* path) {
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

//! Returns true when the global legacy escape hatch is enabled.
static bool old_style_default_enabled() {
    QoreEnvironmentValue env_holder("QORE_OLD_STYLE_DEFAULT");
    const char* env = env_holder.c_str();
    return env && *env && strcmp(env, "0") != 0;
}

//! Auto-enable %modern for non-file command-line sources unless globally disabled.
static void auto_enable_modern_for_command_line_source(QoreProgram* pgm) {
    if (!old_style_default_enabled()) {
        pgm->parseSetParseOptions(PO_MODERN);
        // Preserve strict warnings explicitly requested on the command line. Modern mode contributes the
        // non-strict default set; it must not replace warning bits already selected by the user.
        warnings |= QP_WARN_ALL;
    }
}

static const char usage[] = "usage: %s [option(s)]... [program file]\n";
static const char suggest[] = "try '%s -h' for more information.\n";

static const char helpstr[] =
   "  -a, --show-aliases           displays the list of character sets aliases\n"
   "  -b, --disable-signals        disables signal handling\n"
   "  -B, --show-build-options     show Qore build options and quit\n"
   "  -c, --charset=arg            sets default run-time encoding for strings and I/O (source is UTF-8)\n"
   "  -D, --define=arg             sets the value of a parse define\n"
   "      --diag-format=FORMAT     format of the parse diagnostics:\n"
   "                               text: one line each on stderr, then execute the\n"
   "                                 program if it parses (default)\n"
   "                               legacy: multi-line reports on stderr, then execute\n"
   "                                 the program if it parses\n"
   "                               json: a JSON array on stdout; parse only, the\n"
   "                                 program is not executed\n"
   "      --code-frames            parse only and render parse diagnostics as code frames\n"
   "                               on stderr; the program is not executed\n"
   "                               (to check a file without executing it, use\n"
   "                               --code-frames or --diag-format=json)\n"
   "  -e, --exec=arg               execute program given on command-line\n"
   "      --exec-mode=arg          execution mode: ast, ir, jit, or tiered\n"
   "                               (default: tiered for %modern, ast otherwise)\n"
   "      --ir-dump                dump IR representation before execution\n"
   "      --ir-fallback-warn       warn on stderr when IR falls back to AST\n"
   "      --ir-fallback-report     print IR fallback counts by category at exit\n"
   "      --jit-ir-threshold=N     ir, jit and tiered modes: AST-tier calls before IR\n"
   "                               promotion when threshold-based (default: 100)\n"
   "      --jit-jit-threshold=N    tiered mode: calls before JIT promotion (default:\n"
   "                               1000)\n"
   "  -g, --disable-gc             disable the garbage collector\n"
   "  -h, --help                   shows this help text and exit\n"
   "  -i, --list-warnings          list all warnings and quit\n"
   "  -l, --load=arg               load module 'arg' immediately\n"
   "      --lgpl,--mit             sets the library's license flag to LGPL or\n"
   "                               MIT; GPL modules cannot be loaded\n"
   "  -m, --show-module-errors     shows error messages related to loading and\n"
   "                               initializing qore modules\n"
   "      --module-cleanup-handover-grace=arg\n"
   "                               the time in milliseconds that the module\n"
   "                               cleanup waits after its deadline for work\n"
   "                               handed over to other threads (default: the\n"
   "                               deadline, at least 5000)\n"
   "      --module-cleanup-timeout=arg\n"
   "                               the deadline in milliseconds of the async I/O\n"
   "                               work of the module cleanup at the end of the\n"
   "                               process (default: 5000)\n"
   "      --module-dir             show qore binary module directory and exit\n"
   "      --user-module-dir        show qore user module directory and exit\n"
   "      --module-path            show qore module search path and exit\n"
   "      --module-api             show compatible qore module API version and\n"
   "                               exit\n"
   "      --module-apis            show all qore module API versions\n"
   "      --latest-module-api      show most recent module API version and exit\n"
   "  -o, --list-parse-options     list all parse options\n"
   "  -p, --set-parse-option=arg   set parse option (ex: -penable-debug)\n"
   "  -r, --warnings-are-errors    treat warnings as errors\n"
   "      --only-first-exception   don't write all parsing exceptions\n"
   "                               stop after 1st one\n"
   "  -s, --show-charsets          displays known character encodings\n"
   "  -V, --version                show program version information and quit\n"
   "      --version-animation      show animated version display and quit\n"
   "      --short-version          show short version information and quit\n"
   "  -W, --enable-all-warnings    turn on all non-strict warnings (recommended)\n"
   "      --strict-warnings        turn on strict warnings (ambiguity and language traps)\n"
   "  -w, --enable-warning=arg     turn on warning given by argument\n"
   "  -x, --exec-class[=arg]       instantiate class with same name as file name\n"
   "                               (override with arg, also sets --no-top-level)\n"
   "  -X, --eval=arg               evaluates argument and displays result\n"
   "  -z, --time-zone=arg          sets the time zone from the argument; can be\n"
   "                               either a region name (ex: 'Europe/Prague') or a\n"
   "                               UTC offset with format S[DD[:DD[:DD]]], S=+ or -\n"
   "\n"
   " AOT COMPILATION:\n"
   "      --compile                compile to a standalone executable\n"
   "      --output=file            set output file for --compile (default: strip\n"
   "                               extension from input file)\n"
   "      --opt-level=N            optimization level for --compile (0-3,\n"
   "                               default: 2)\n"
   "      --target=TRIPLE          target triple for cross-compilation\n"
   "                               (default: native host)\n"
   "      --show-targets           show supported target architectures and quit\n"
   "      --static                 statically link libqore (requires\n"
   "                               BUILD_STATIC_LIBQORE=ON in CMake)\n"
   "      --compile-module         compile a .qm user module to a native\n"
   "                               shared library (.so) binary module\n"
   "      --compile-debugging      compile with debugging, as qcc -g: calls report\n"
   "                               their entry and exit to any debugger, at a cost\n"
   "                               in performance\n"
   "      --strip-source           omit source code from compiled binary\n"
   "                               (default)\n"
   "      --include-source         embed source code in compiled binary\n"
   "\n"
   " REPL OPTIONS:\n"
   "      --interactive            force interactive REPL mode\n"
   "      --no-repl                disable automatic REPL when stdin is a terminal\n"
   "\n"
   " PARSE OPTIONS:\n"
   "  -G, --enable-debug           enable @debug and @assert statements\n"
   "  -M, --modern                 turn on recommended parse options\n"
   "      --no-global-vars         make global variable definitions illegal\n"
   "  -H, --parse-option-help      display options controlling parse options";

static const char parseopts[] =    "qore options controlling parse options:\n"
   "  -o, --list-parse-options     list all parse options\n"
   "  -p, --set-parse-option=arg   set parse option (ex: -pno-database)\n"
   "\n PARSE OPTIONS:\n"
   "  -A, --lock-warnings          do not allow changes in warning levels\n"
   "  -G, --enable-debug           enable @debug and @assert statements\n"
   "      --lockdown               only allow single-threaded code execution with\n"
   "                               no external access or terminal or GUI I/O\n"
   "      --allow-bare-refs        allow refs to vars without '$' and refs to\n"
   "                               class members without '$.'\n"
   "      --allow-reparse          allow multiple parse cycles (for REPL)\n"
   "      --assume-local           assume local scope for variables declared\n"
   "                               without 'my' or 'our'\n"
   "      --no-database            disallow access to database functionality\n"
   "      --no-external-access     disallow all external access (filesystem,\n"
   "                               network, external processes, etc)\n"
   "      --no-external-info       disallow access to external info\n"
   "  -E, --no-external-process    make access to external processes illegal\n"
   "  -F, --no-filesystem          disallow access to the local filesystem\n"
   "      --no-class-defs           disallow class definitions\n"
   "      --no-constant-defs       disallow constant definitions\n"
   "      --no-global-vars         make global variable definitions illegal\n"
   "      --no-gui                 do not allow access to GUI functionality\n"
   "      --no-io                  do not allow any I/O of any sort,\n"
   "  -I, --no-child-restrictions  do not restrict subprograms' parse options\n"
   "  -K, --lock-options           disable changes to parse options in program\n"
   "  -L, --no-top-level           make top-level statements illegal\n"
   "  -M, --modern                 turns on 'new-style', 'require-types', and\n"
   "                               'strict-args' (recommended)\n"
   "  -n, --new-style              turns on 'allow-bare-refs' and 'assume-local'\n"
   "                               for programming style more similar to C++/Java\n"
   "  -O, --require-our            require 'our' with global vars (recommended)\n"
   "      --require-types          require type declarations\n"
   "      --require-prototypes     require type declarations in method and function\n"
   "                               signatures\n"
   "      --no-locale-control      make locale control illegal (time zone, etc)\n"
   "      --no-namespace-defs      disallow namespace definitions\n"
   "  -N, --no-new                 disallow use of the 'new' operator\n"
   "  -P, --no-process-control     make process control illegal (fork(), exit(),\n"
   "                               etc)\n"
   "      --strict-args            do not ignore type errors or excess args in\n"
   "                               function and method calls\n"
   "      --no-terminal-io         do not allow access to the text terminal\n"
   "  -R, --no-thread-control      make thread control operations illegal\n"
   "      --no-thread-info         disallow access to thread info\n"
   "  -S, --no-subroutine-defs     make subroutine definitions illegal\n"
   "  -T, --no-threads             disallow thread access and control\n"
   "      --no-thread-classes      disallow access to thread classes\n"
   "  -Y, --no-network             disallow access to the network";
////12345678901234567890123456789012345678901234567890123456789012345678901234567890
static const char debugstr[] = "\n DEBUGGING OPTIONS:\n"
   "  -d, --debug=arg              sets debugging level (higher number = more output)\n"
   "  -t, --trace                  turns on function tracing"
   ;

static inline void show_usage() {
   printf(usage, pn);
}

static void show_parse_option_help(const char* arg) {
   printf("%s\n", parseopts);
   exit(0);
}

static void do_debug(const char* arg) {
   debug = atoi(arg);
}

static void set_eval_arg(const char* arg) {
   eval_arg = arg;
}

static void do_trace(const char* arg) {
   qore_trace = 1;
}

static void show_module_path(const char* arg) {
   printf("%s:%s:%s:%s\n", qore_user_module_ver_dir, qore_user_module_dir, qore_module_ver_dir, qore_module_dir);
   exit(0);
}

static void show_binary_module_dir(const char* arg) {
   printf("%s\n", qore_module_dir);
   exit(0);
}

static void show_user_module_dir(const char* arg) {
   printf("%s\n", qore_user_module_dir);
   exit(0);
}

static void show_module_api(const char* arg) {
   printf("%d.%d\n", qore_min_mod_api_major, qore_min_mod_api_minor);
   exit(0);
}

static void show_module_apis(const char* arg) {
   // show all module apis
   printf("%d.%d", qore_mod_api_list[0].major, qore_mod_api_list[0].minor);
   for (unsigned i = 1; i < qore_mod_api_list_len; ++i)
      printf(", %d.%d", qore_mod_api_list[i].major, qore_mod_api_list[i].minor);
   printf("\n");

   exit(0);
}

static void show_latest_module_api(const char* arg) {
   printf("%d.%d\n", qore_mod_api_list[0].major, qore_mod_api_list[0].minor);
   exit(0);
}

static void set_parse_option(const char* arg) {
   QoreParseOptions code = ParseOptionMap::find_code(arg);
   if (code == QoreParseOptions(-1)) {
      fprintf(stderr, "unknown parse option '%s', use -o or --list-parse-options\n", arg);
      exit(1);
   }
   parse_options |= code;
}

static void only_first_exception(const char* arg) {
   only_first_except = true;
}

static void do_interactive(const char* arg) {
   interactive_mode = true;
}

static void do_no_repl(const char* arg) {
   no_repl = true;
}

static void list_parse_options(const char* arg) {
   ParseOptionMap::list_options();
   exit(0);
}

static void do_help(const char* arg) {
   show_usage();
   puts(helpstr);
   if (qore_has_debug())
      puts(debugstr);
   exit(0);
}

static void disable_signals(const char* arg) {
   qore_lib_options |= QLO_DISABLE_SIGNAL_HANDLING;
}

static void load_module(const char* arg) {
   cl_mod_list.push_back(arg);
}

static void warn_to_err(const char* arg) {
   warnings_are_errors = true;
}

static void enable_warnings(const char* arg) {
   warnings = QP_WARN_ALL;
}

static void enable_warning(const char* arg) {
   int code = get_warning_code(arg);
   if (!code) {
      printf("cannot enable unknown warning '%s'\n", arg);
      exit(1);
   }
   warnings |= code;
}

static void list_warnings(const char* arg) {
   for (unsigned i = 0; i < qore_num_warnings; i++)
      printf("%s\n", qore_warnings[i]);
   exit(0);
}

static void do_no_terminal_io(const char* arg) {
   parse_options |= PO_NO_TERMINAL_IO;
}

static void do_no_io(const char* arg) {
   parse_options |= PO_NO_IO;
}

static void do_no_gui(const char* arg) {
   parse_options |= PO_NO_GUI;
}

static void do_no_class_defs(const char* arg) {
   parse_options |= QoreParseOptions::NO_CLASS_DEFS;
}

static void do_no_constant_defs(const char* arg) {
   parse_options |= QoreParseOptions::NO_CONSTANT_DEFS;
}

static void do_no_namespace_defs(const char* arg) {
   parse_options |= QoreParseOptions::NO_NAMESPACE_DEFS;
}

static void do_no_new(const char* arg) {
   parse_options |= QoreParseOptions::NO_NEW;
}

static void do_no_database(const char* arg) {
   parse_options |= PO_NO_DATABASE;
}

static void do_lockdown(const char* arg) {
   parse_options |= PO_LOCKDOWN;
}

static void do_lock_warnings(const char* arg) {
   parse_options |= PO_LOCK_WARNINGS;
}

static void do_no_global_vars(const char* arg) {
   parse_options |= PO_NO_GLOBAL_VARS;
}

static void do_no_subroutine_defs(const char* arg) {
   parse_options |= PO_NO_SUBROUTINE_DEFS;
}

static void do_no_network(const char* arg) {
   parse_options |= PO_NO_NETWORK;
}

static void do_no_threads(const char* arg) {
   parse_options |= PO_NO_THREADS;
}

static void do_no_thread_control(const char* arg) {
   parse_options |= PO_NO_THREAD_CONTROL;
}

static void do_no_thread_classes(const char* arg) {
   parse_options |= PO_NO_THREAD_CLASSES;
}

static void do_no_top_level(const char* arg) {
   parse_options |= PO_NO_TOP_LEVEL_STATEMENTS;
}

static void do_allow_reparse(const char* arg) {
   parse_options |= PO_ALLOW_REPARSE;
}

static bool parse_diag_format(const char* arg) {
   if (arg && !strcmp(arg, "json")) {
      diagnostic_format = DiagnosticFormat::Json;
   } else if (arg && !strcmp(arg, "legacy")) {
      diagnostic_format = DiagnosticFormat::Legacy;
   } else if (arg && !strcmp(arg, "text")) {
      diagnostic_format = DiagnosticFormat::Text;
   } else {
      return false;
   }
   return true;
}

static void set_diag_format(const char* arg) {
   if (!parse_diag_format(arg)) {
      fprintf(stderr, "unknown diagnostic format '%s'; supported formats: text, legacy, json\n", arg ? arg : "");
      exit(1);
   }
   diagnostic_format_given = true;
}

static void do_code_frames(const char* arg) {
   code_frames = true;
}

static void do_no_filesystem(const char* arg) {
   parse_options |= PO_NO_FILESYSTEM;
}

static void do_no_child_po_restrictions(const char* arg) {
   parse_options |= PO_NO_CHILD_PO_RESTRICTIONS;
}

static void do_no_external_access(const char* arg) {
   parse_options |= PO_NO_EXTERNAL_ACCESS;
}

static void do_no_external_info(const char* arg) {
   parse_options |= PO_NO_EXTERNAL_INFO;
}

static void do_no_external_process(const char* arg) {
   parse_options |= PO_NO_EXTERNAL_PROCESS;
}

static void do_no_locale_control(const char* arg) {
   parse_options |= PO_NO_LOCALE_CONTROL;
}

static void do_no_process_control(const char* arg) {
   parse_options |= PO_NO_PROCESS_CONTROL;
}

static void do_no_thread_info(const char* arg) {
   parse_options |= PO_NO_THREAD_INFO;
}

static void do_require_our(const char* arg) {
   parse_options |= PO_REQUIRE_OUR;
}

static void do_require_types(const char* arg) {
   parse_options |= PO_REQUIRE_TYPES;
}

static void do_require_prototypes(const char* arg) {
   parse_options |= PO_REQUIRE_PROTOTYPES;
}

static void do_strict_args(const char* arg) {
   parse_options |= PO_STRICT_ARGS;
}

static void do_strict_warnings(const char* arg) {
   warnings |= QP_WARN_STRICT;
}

static void do_lock_options(const char* arg) {
   lock_options = true;
}

static void allow_bare_refs(const char* arg) {
   parse_options |= PO_ALLOW_BARE_REFS;
}

static void assume_local(const char* arg) {
   parse_options |= PO_ASSUME_LOCAL;
}

static void new_style(const char* arg) {
   parse_options |= PO_NEW_STYLE;
}

static void do_modern(const char* arg) {
   cmd_modern = true;
}

static void do_enable_debug(const char* arg) {
   parse_options |= PO_ENABLE_DEBUG;
}

static void short_version(const char* arg) {
   printf("%s\n", qore_version_string);
   exit(0);
}

static void set_time_zone(const char* arg) {
   cmd_zone = arg;
}

static void set_define(const char* carg) {
   QoreString str(carg);
   // trim trailing and leading whitespace
   str.trim();
   // find assignment character, if any
   const char* p = strchr(str.getBuffer(), '=');
   QoreString arg;
   if (p) {
      // copy arg to arg string
      arg.set(p + 1);
      // trim leading whitespace, if any
      arg.trim_leading();
      // remove argument from define string
      str.terminate(p - str.getBuffer());
   }
   // check define string
   if (str.empty()) {
      fprintf(stderr, "missing argument for --define\n");
      exit(1);
   }

   if (defmap.find(str.getBuffer()) != defmap.end()) {
      fprintf(stderr, "more than one definition for parse define '%s' given\n", str.getBuffer());
      exit(1);
   }

   defmap[str.getBuffer()] = arg.getBuffer();
}

static const char* tlist[] = { "OPTION", "ALGORITHM", "FUNCTION", "UNKNOWN" };

static void show_build_options(const char* arg) {
   printf("this build has options:\n");
   // find longest option name
   int len = 0;
   for (size_t j = 0; j < qore_option_list_size; ++j) {
      int ilen = strlen(qore_option_list[j].option);
      if (ilen > len)
         len = ilen;
   }
   // create format string
   QoreString fmt(" %9s %-");
   fmt.sprintf("%d", len + 1);
   fmt.concat("s = %s\n");

   for (unsigned j = 0; j < qore_option_list_size; ++j) {
      int type = qore_option_list[j].type;
      if (type > QO_FUNCTION)
         type = QO_FUNCTION + 1;
      printf(fmt.getBuffer(), tlist[type], qore_option_list[j].option,
             qore_option_list[j].value ? "true" : "false");
   }
   exit(0);
}

// word-wrap a string to max_width, returning wrapped lines
// indent is prepended to continuation lines
static std::vector<std::string> wrap_line(const std::string& line, int max_width,
        const std::string& indent) {
    std::vector<std::string> result;
    if (max_width <= 0 || (int)line.size() <= max_width) {
        result.push_back(line);
        return result;
    }

    std::string remaining = line;
    bool first = true;
    while (!remaining.empty()) {
        int width = first ? max_width : max_width - (int)indent.size();
        if (width <= 0) {
            width = 1;
        }
        if ((int)remaining.size() <= width) {
            result.push_back(first ? remaining : indent + remaining);
            break;
        }
        // find last space within width
        int split = width;
        while (split > 0 && remaining[split] != ' ') {
            --split;
        }
        if (split == 0) {
            // no space found; hard break
            split = width;
        }
        result.push_back((first ? "" : indent) + remaining.substr(0, split));
        // skip the space at the split point
        remaining = remaining.substr(remaining[split] == ' ' ? split + 1 : split);
        first = false;
    }
    return result;
}

static const int ART_LINES = ANIM_FRAME_HEIGHT;
static const int ART_WIDTH = ANIM_FRAME_WIDTH;
static const int ART_GAP = 2;

// Build version info lines, word-wrapped to fit the terminal
static void build_version_info(std::vector<std::string>& info, int max_info, bool show_anim_hint = true) {
    std::vector<std::string> raw_info;

    QoreString buf;
    buf.sprintf("QORE for %s %s (%d-bit build), Copyright (C) 2003 - 2026 David Nichols",
        qore_target_os, qore_target_arch, qore_target_bits);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("version %s", qore_version_string);
    FeatureList::iterator i = qoreFeatureList.begin();
    if (i != qoreFeatureList.end()) {
        buf.concat(" (builtin features: ");
        while (i != qoreFeatureList.end()) {
            buf.concat((*i).c_str());
            i++;
            if (i != qoreFeatureList.end()) {
                buf.concat(", ");
            }
        }
        buf.concat(')');
    }
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("git hash: %s", qore_git_hash);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("module API: %d.%d", qore_mod_api_list[0].major, qore_mod_api_list[0].minor);
    if (qore_mod_api_list_len > 1) {
        buf.concat(" (");
        for (unsigned j = 1; j < qore_mod_api_list_len; ++j) {
            buf.sprintf("%d.%d", qore_mod_api_list[j].major, qore_mod_api_list[j].minor);
            if (j != (qore_mod_api_list_len - 1)) {
                buf.concat(", ");
            }
        }
        buf.concat(")");
    }
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("build host: %s", qore_build_host);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("C++ compiler: %s", qore_cplusplus_compiler);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("CFLAGS: %s", qore_cflags);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("LDFLAGS: %s", qore_ldflags);
    raw_info.push_back(buf.c_str());

    buf.clear();
    buf.sprintf("MPFR: %s", mpfrInfo.getBuffer());
    raw_info.push_back(buf.c_str());

    raw_info.push_back("use -B to show build options");
    if (show_anim_hint) {
        raw_info.push_back("");
        raw_info.push_back("run qore --version-animation to see a 3D version of the logo");
    }

    for (const auto& line : raw_info) {
        std::string indent;
        size_t pos = line.find_first_not_of(' ');
        if (pos != std::string::npos && pos > 0) {
            indent = std::string(pos + 2, ' ');
        } else {
            indent = "    ";
        }
        auto wrapped = wrap_line(line, max_info, indent);
        for (const auto& wl : wrapped) {
            info.push_back(wl);
        }
    }
}

// Render static colored ASCII art with info text on the right
static void render_static_version(const char* qc, const char* reset, bool use_color,
                                  const std::vector<std::string>& info, int info_start,
                                  int total_lines) {
    for (int line = 0; line < total_lines; ++line) {
        if (line < ART_LINES) {
            bool in_color = false;
            for (int c = 0; c < ART_WIDTH; ++c) {
                char ch = anim_frames[0][line][c];
                if (ch != ' ') {
                    if (!in_color && use_color) {
                        fputs(qc, stdout);
                        in_color = true;
                    }
                    putchar(ch);
                } else {
                    if (in_color) {
                        fputs(reset, stdout);
                        in_color = false;
                    }
                    putchar(' ');
                }
            }
            if (in_color) {
                fputs(reset, stdout);
            }
        } else {
            printf("%-*s", ART_WIDTH, "");
        }

        int info_idx = line - info_start;
        if (info_idx >= 0 && info_idx < (int)info.size()) {
            printf("  %s", info[info_idx].c_str());
        }

        putchar('\n');
    }
}

static void do_version(const char* arg) {
    bool is_tty = isatty(STDOUT_FILENO);

    // Non-TTY: plain text output for machine parseability
    if (!is_tty) {
        printf("QORE for %s %s (%d-bit build), Copyright (C) 2003 - 2026 David Nichols\n",
            qore_target_os, qore_target_arch, qore_target_bits);

        printf("version %s", qore_version_string);
        FeatureList::iterator i = qoreFeatureList.begin();
        if (i != qoreFeatureList.end()) {
            printf(" (builtin features: ");
            while (i != qoreFeatureList.end()) {
                fputs((*i).c_str(), stdout);
                i++;
                if (i != qoreFeatureList.end()) {
                    printf(", ");
                }
            }
            putchar(')');
        }

        printf("\n  git hash: %s", qore_git_hash);

        printf("\n  module API: %d.%d", qore_mod_api_list[0].major, qore_mod_api_list[0].minor);
        if (qore_mod_api_list_len > 1) {
            printf(" (");
            for (unsigned j = 1; j < qore_mod_api_list_len; ++j) {
                printf("%d.%d", qore_mod_api_list[j].major, qore_mod_api_list[j].minor);
                if (j != (qore_mod_api_list_len - 1)) {
                    printf(", ");
                }
            }
            printf(")");
        }

        printf("\n  build host: %s\n  C++ compiler: %s\n  CFLAGS: %s\n  LDFLAGS: %s\n  MPFR: %s\n",
            qore_build_host, qore_cplusplus_compiler, qore_cflags, qore_ldflags, mpfrInfo.getBuffer());

        printf("use -B to show build options\n");
        printf("\nrun qore --version-animation to see a 3D version of the logo\n");

        exit(0);
    }

    // TTY: colored ASCII art with version info on the right
    bool use_color = !SystemEnvironment::isSet("NO_COLOR");
    const char* qc = use_color ? "\033[1;38;2;255;50;140m" : "";
    const char* reset = use_color ? "\033[0m" : "";

    // Determine terminal width
    int term_width = 0;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        term_width = ws.ws_col;
    }
    int max_info = term_width > ART_WIDTH + ART_GAP ? term_width - ART_WIDTH - ART_GAP : 0;

    std::vector<std::string> info;
    build_version_info(info, max_info);

    int info_start = (ART_LINES - (int)info.size()) / 2;
    if (info_start < 0) {
        info_start = 0;
    }

    int total_lines = ART_LINES;
    if (info_start + (int)info.size() > total_lines) {
        total_lines = info_start + (int)info.size();
    }

    render_static_version(qc, reset, use_color, info, info_start, total_lines);

    exit(0);
}

static void do_version_animation(const char* arg) {
    bool is_tty = isatty(STDOUT_FILENO);

    // Non-TTY: fall back to static version
    if (!is_tty) {
        do_version(arg);
        return;
    }

    // TTY: spinning coin animation followed by static art
    bool use_color = !SystemEnvironment::isSet("NO_COLOR");
    const char* qc = use_color ? "\033[1;38;2;255;50;140m" : "";
    const char* reset = use_color ? "\033[0m" : "";

    // Determine terminal width
    int term_width = 0;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        term_width = ws.ws_col;
    }
    int max_info = term_width > ART_WIDTH + ART_GAP ? term_width - ART_WIDTH - ART_GAP : 0;

    // Set stdin to raw non-blocking mode so we can detect keypress
    struct termios orig_termios, raw_termios;
    bool raw_mode = (tcgetattr(STDIN_FILENO, &orig_termios) == 0);
    if (raw_mode) {
        raw_termios = orig_termios;
        raw_termios.c_lflag &= ~(ICANON | ECHO);
        raw_termios.c_cc[VMIN] = 0;
        raw_termios.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw_termios);
    }

    std::vector<std::string> info;
    build_version_info(info, max_info, false);
    if (raw_mode) {
        info.push_back("");
        info.push_back("press any key to exit");
    }

    int info_start = (ART_LINES - (int)info.size()) / 2;
    if (info_start < 0) {
        info_start = 0;
    }

    int total_lines = ART_LINES;
    if (info_start + (int)info.size() > total_lines) {
        total_lines = info_start + (int)info.size();
    }

    // Per-frame interval for ~30 fps (180 frames over 6 seconds)
    static const long FRAME_NS = 6000000000L / ANIM_FRAME_COUNT;

    // --- Playback ---

    // Hide cursor
    fputs("\033[?25l", stdout);

    struct timespec anim_start;
    clock_gettime(CLOCK_MONOTONIC, &anim_start);

    // Rolling frame deadline; incremented by FRAME_NS each iteration to avoid
    // overflow from multiplying FRAME_NS * frame_num in unbounded raw_mode
    struct timespec next_deadline = anim_start;

    for (long frame_num = 0; raw_mode || frame_num < ANIM_FRAME_COUNT; ++frame_num) {
        int frame = (int)(frame_num % ANIM_FRAME_COUNT);

        // Move cursor up to top of art area (except for first frame)
        if (frame_num > 0) {
            printf("\033[%dA", total_lines);
        }

        for (int line = 0; line < total_lines; ++line) {
            if (line < ART_LINES) {
                bool in_color = false;
                for (int x = 0; x < ART_WIDTH; ++x) {
                    char ch = anim_frames[frame][line][x];
                    if (ch != ' ') {
                        if (!in_color && use_color) {
                            fputs(qc, stdout);
                            in_color = true;
                        }
                        putchar(ch);
                    } else {
                        if (in_color) {
                            fputs(reset, stdout);
                            in_color = false;
                        }
                        putchar(' ');
                    }
                }
                if (in_color) {
                    fputs(reset, stdout);
                }
            } else {
                printf("%-*s", ART_WIDTH, "");
            }

            // Print info text only on first frame (it stays in place)
            if (frame_num == 0) {
                int info_idx = line - info_start;
                if (info_idx >= 0 && info_idx < (int)info.size()) {
                    printf("  %s", info[info_idx].c_str());
                }
            }

            putchar('\n');
        }

        fflush(stdout);

        // Check for keypress to exit
        if (raw_mode) {
            struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
            if (poll(&pfd, 1, 0) > 0) {
                // Consume the key and break to final frame
                char discard;
                while (read(STDIN_FILENO, &discard, 1) > 0) {
                }
                break;
            }
        }

        // Advance rolling deadline by one frame interval
        next_deadline.tv_nsec += FRAME_NS;
        if (next_deadline.tv_nsec >= 1000000000L) {
            next_deadline.tv_sec++;
            next_deadline.tv_nsec -= 1000000000L;
        }
        // Sleep until the target time (portable: works on macOS and Linux)
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long sleep_ns = (next_deadline.tv_sec - now.tv_sec) * 1000000000L
            + (next_deadline.tv_nsec - now.tv_nsec);
        if (sleep_ns > 0) {
            struct timespec rem, req;
            req.tv_sec = sleep_ns / 1000000000L;
            req.tv_nsec = sleep_ns % 1000000000L;
            while (nanosleep(&req, &rem) != 0) {
                req = rem;
            }
        }
    }

    // Restore terminal mode
    if (raw_mode) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_termios);
    }

    // Final frame: render the face-on pre-rendered frame (frame 0)
    printf("\033[%dA", total_lines);
    for (int line = 0; line < total_lines; ++line) {
        if (line < ART_LINES) {
            bool in_color = false;
            for (int x = 0; x < ART_WIDTH; ++x) {
                char ch = anim_frames[0][line][x];
                if (ch != ' ') {
                    if (!in_color && use_color) {
                        fputs(qc, stdout);
                        in_color = true;
                    }
                    putchar(ch);
                } else {
                    if (in_color) {
                        fputs(reset, stdout);
                        in_color = false;
                    }
                    putchar(' ');
                }
            }
            if (in_color) {
                fputs(reset, stdout);
            }
        } else {
            printf("%-*s", ART_WIDTH, "");
        }
        putchar('\n');
    }

    // Show cursor
    fputs("\033[?25h", stdout);
    fflush(stdout);

    exit(0);
}

static void set_charset(const char* arg) {
    def_charset = arg;
}

static void show_charsets(const char* arg) {
    QEM.showEncodings();
    exit(0);
}

static void show_charset_aliases(const char* arg) {
    QEM.showAliases();
    exit(0);
}

static void set_exec(const char* arg) {
    cl_pgm = arg;
}

static void set_exec_mode(const char* arg) {
    if (!arg || !*arg) {
        printe("error: --exec-mode requires a value (ast, ir, jit, or tiered)\n");
        opt_errors++;
        return;
    }
    user_requested_exec_mode = true;
    if (!strcasecmp(arg, "ast")) {
        exec_mode = QEM_AST;
        return;
    }
    if (!strcasecmp(arg, "ir")) {
        exec_mode = QEM_IR;
        return;
    }
    if (!strcasecmp(arg, "jit")) {
        exec_mode = QEM_JIT;
        return;
    }
    if (!strcasecmp(arg, "tiered")) {
        exec_mode = QEM_TIERED;
        return;
    }
    printe("error: invalid --exec-mode value '%s' (use ast, ir, jit, or tiered)\n", arg);
    opt_errors++;
}
static void set_module_cleanup_timeout(const char* arg) {
    // a non-negative decimal integer of milliseconds, nothing else
    char* end = nullptr;
    errno = 0;
    long long v = arg && *arg >= '0' && *arg <= '9' ? strtoll(arg, &end, 10) : -1;
    if (v < 0 || errno || !end || *end || qore_set_module_cleanup_timeout(v)) {
        printe("error: invalid --module-cleanup-timeout value '%s' (expecting a non-negative integer number of "
            "milliseconds)\n", arg ? arg : "");
        opt_errors++;
    }
}

static void set_module_cleanup_handover_grace(const char* arg) {
    // a non-negative decimal integer of milliseconds, nothing else
    char* end = nullptr;
    errno = 0;
    long long v = arg && *arg >= '0' && *arg <= '9' ? strtoll(arg, &end, 10) : -1;
    if (v < 0 || errno || !end || *end || qore_set_module_cleanup_handover_grace(v)) {
        printe("error: invalid --module-cleanup-handover-grace value '%s' (expecting a non-negative integer number of "
            "milliseconds)\n", arg ? arg : "");
        opt_errors++;
    }
}

static void set_ir_dump(const char* arg) {
    ir_dump = true;
}

static void set_ir_fallback_warn(const char* arg) {
    ir_fallback_warn = true;
}

static void set_ir_fallback_report(const char* arg) {
    ir_fallback_report = true;
}

static void set_jit_ir_threshold(const char* arg) {
    if (!arg || !*arg) {
        printe("error: --jit-ir-threshold requires a numeric value\n");
        opt_errors++;
        return;
    }
    jit_ir_threshold = strtoull(arg, nullptr, 10);
}

static void set_jit_jit_threshold(const char* arg) {
    if (!arg || !*arg) {
        printe("error: --jit-jit-threshold requires a numeric value\n");
        opt_errors++;
        return;
    }
    jit_jit_threshold = strtoull(arg, nullptr, 10);
}

static void set_compile_mode(const char* arg) {
    compile_mode = true;
}

static void set_aot_debugging(const char* arg) {
    aot_debugging = true;
}

static void set_aot_output(const char* arg) {
    aot_output = arg;
}

static void set_opt_level(const char* arg) {
    if (!arg || !*arg) {
        printe("error: --opt-level requires a value (0-3)\n");
        opt_errors++;
        return;
    }
    int level = atoi(arg);
    if (level < 0 || level > 3 || (strlen(arg) != 1) || !qore_isdigit(arg[0])) {
        printe("error: invalid --opt-level value '%s' (use 0, 1, 2, or 3)\n", arg);
        opt_errors++;
        return;
    }
    aot_opt_level = level;
}

static void set_aot_target(const char* arg) {
    if (!arg || !*arg) {
        printe("error: --target requires a target triple\n");
        opt_errors++;
        return;
    }
    aot_target = arg;
}

static void set_show_targets(const char* arg) {
    show_targets = true;
}

static void set_aot_static(const char* arg) {
    aot_static = true;
}

static void set_compile_module(const char* arg) {
    compile_module_mode = true;
    compile_mode = true;
}

static void set_strip_source(const char* arg) {
    // Source stripping is the default; this flag is a no-op for backward compatibility
    aot_include_source = false;
}

static void set_include_source(const char* arg) {
    aot_include_source = true;
}

static bool qcc_output_verbose() {
    QoreEnvironmentValue verbose_holder("QORE_AOT_VERBOSE");
    const char* verbose = verbose_holder.c_str();
    return debug > 0 || (verbose && *verbose && strcmp(verbose, "0")) || SystemEnvironment::isSet("QORE_AOT_DEBUG");
}

static const char* qcc_source_mode_suffix(bool include_source) {
    return include_source ? ", include-source" : "";
}

static void set_debug_show_narrowing(const char* arg) {
    qore_debug_narrowing = true;
}

static void disable_gc(const char* arg) {
    qore_lib_options |= QLO_DISABLE_GARBAGE_COLLECTION;
}

static void show_module_errors(const char* arg) {
    show_mod_errs = true;
}

static void do_exec_class(const char* arg) {
    //printf("do_exec_class(%s)\n", arg);
    exec_class = true;
    exec_class_name = arg;
    parse_options |= PO_NO_TOP_LEVEL_STATEMENTS;
}

static void set_lgpl(const char* arg) {
    license = QL_LGPL;
}

static void set_mit(const char* arg) {
    license = QL_MIT;
}

#define ARG_NONE 0
#define ARG_MAND 1
#define ARG_OPT  2

static struct opt_struct_s {
      char short_opt;
      const char* long_opt;
      int arg;
      void (*opt_func)(const char* arg);
} options[] = {
   { 'a', "show-aliases",          ARG_NONE, show_charset_aliases },
   { 'B', "show-built-options",    ARG_NONE, show_build_options },
   { 'c', "charset",               ARG_MAND, set_charset },
   { 'e', "exec",                  ARG_MAND, set_exec },
   { '\0', "exec-mode",            ARG_MAND, set_exec_mode },
   { '\0', "ir-dump",              ARG_NONE, set_ir_dump },
   { '\0', "ir-fallback-warn",    ARG_NONE, set_ir_fallback_warn },
   { '\0', "ir-fallback-report", ARG_NONE, set_ir_fallback_report },
   { '\0', "jit-ir-threshold",    ARG_MAND, set_jit_ir_threshold },
   { '\0', "jit-jit-threshold",   ARG_MAND, set_jit_jit_threshold },
   { 'g', "disable-gc",            ARG_NONE, disable_gc },
   { 'h', "help",                  ARG_NONE, do_help },
   { 'i', "list-warnings",         ARG_NONE, list_warnings },
   { 'l', "load",                  ARG_MAND, load_module },
   { 'm', "show-module-errors",    ARG_NONE, show_module_errors },
   { 'o', "list-parse-options",    ARG_NONE, list_parse_options },
   { 'p', "set-parse-option",      ARG_MAND, set_parse_option },
   { '\0', "only-first-exception", ARG_NONE, only_first_exception },
   { '\0', "interactive",          ARG_NONE, do_interactive },
   { '\0', "no-repl",              ARG_NONE, do_no_repl },
   { 'r', "warnings-are-errors",   ARG_NONE, warn_to_err },
   { 's', "show-charsets",         ARG_NONE, show_charsets },
   { '\0', "strict-warnings",      ARG_NONE, do_strict_warnings },
   { 'w', "enable-warning",        ARG_MAND, enable_warning },
   { 'x', "exec-class",            ARG_OPT,  do_exec_class },
   { '\0', "lockdown",             ARG_NONE, do_lockdown },
   { 'A', "lock-warnings",         ARG_NONE, do_lock_warnings },
   { '\0', "allow-bare-refs",      ARG_NONE, allow_bare_refs },
   { '\0', "allow-reparse",        ARG_NONE, do_allow_reparse },
   { '\0', "diag-format",          ARG_MAND, set_diag_format },
   { '\0', "code-frames",          ARG_NONE, do_code_frames },
   { '\0', "assume-local",         ARG_NONE, assume_local },
   { 'M', "modern",                ARG_NONE, do_modern },
   { 'n', "new-style",             ARG_NONE, new_style },
   { '\0', "no-class-defs",        ARG_NONE, do_no_class_defs },
   { '\0', "no-constant-defs",    ARG_NONE, do_no_constant_defs },
   { 'G', "enable-debug",          ARG_NONE, do_enable_debug },
   { '\0', "no-database",          ARG_NONE, do_no_database },
   { 'D', "define",                ARG_MAND, set_define },
   { 'E', "no-external-process",   ARG_NONE, do_no_external_process },
   { '\0', "no-external-access",   ARG_NONE, do_no_external_access },
   { '\0', "no-external-info",     ARG_NONE, do_no_external_info },
   { 'F', "no-filesystem",         ARG_NONE, do_no_filesystem },
   { '\0', "no-global-vars",       ARG_NONE, do_no_global_vars },
   { 'H', "parse-option-help",     ARG_NONE, show_parse_option_help },
   { 'I', "no-child-restrictions", ARG_NONE, do_no_child_po_restrictions },
   { 'K', "lock-options",          ARG_NONE, do_lock_options },
   { 'L', "no-top-level",          ARG_NONE, do_no_top_level },
   { 'O', "require-our",           ARG_NONE, do_require_our },
   { '\0', "require-types",        ARG_NONE, do_require_types },
   { '\0', "no-locale-controle",   ARG_NONE, do_no_locale_control },
   { '\0', "no-namespace-defs",   ARG_NONE, do_no_namespace_defs },
   { 'N', "no-new",               ARG_NONE, do_no_new },
   { '\0', "require-prototypes",   ARG_NONE, do_require_prototypes },
   { '\0', "strict-args",          ARG_NONE, do_strict_args },
   { 'P', "no-process-control",    ARG_NONE, do_no_process_control },
   { 'R', "no-thread-control",     ARG_NONE, do_no_thread_control },
   { 'S', "no-subroutine-defs",    ARG_NONE, do_no_subroutine_defs },
   { 'T', "no-threads",            ARG_NONE, do_no_threads },
   { 'V', "version",               ARG_NONE, do_version },
   { '\0', "version-animation",    ARG_NONE, do_version_animation },
   { 'W', "enable-all-warnings",   ARG_NONE, enable_warnings },
   { '\0', "no-thread-classes",    ARG_NONE, do_no_thread_classes },
   { '\0', "no-thread-info",       ARG_NONE, do_no_thread_info },
   { 'X', "eval",                  ARG_MAND, set_eval_arg },
   { 'Y', "no-network",            ARG_NONE, do_no_network },
   { 'z', "time-zone",             ARG_MAND, set_time_zone },
   { '\0', "no-terminal-io",       ARG_NONE, do_no_terminal_io },
   { '\0', "no-gui",               ARG_NONE, do_no_gui },
   { '\0', "no-io",                ARG_NONE, do_no_io },
   { '\0', "lgpl",                 ARG_NONE, set_lgpl },
   { '\0', "mit",                  ARG_NONE, set_mit },
   { '\0', "module-cleanup-handover-grace", ARG_MAND, set_module_cleanup_handover_grace },
   { '\0', "module-cleanup-timeout", ARG_MAND, set_module_cleanup_timeout },
   { '\0', "module-dir",           ARG_NONE, show_binary_module_dir },
   { '\0', "user-module-dir",      ARG_NONE, show_user_module_dir },
   { '\0', "module-path",          ARG_NONE, show_module_path },
   { '\0', "short-version",        ARG_NONE, short_version },
   { '\0', "module-api",           ARG_NONE, show_module_api },
   { '\0', "module-apis",          ARG_NONE, show_module_apis },
   { '\0', "latest-module-api",    ARG_NONE, show_latest_module_api },
   // AOT compilation
   { '\0', "compile",              ARG_NONE, set_compile_mode },
   { '\0', "output",               ARG_MAND, set_aot_output },
   { '\0', "opt-level",            ARG_MAND, set_opt_level },
   { '\0', "target",               ARG_MAND, set_aot_target },
   { '\0', "show-targets",         ARG_NONE, set_show_targets },
   { '\0', "static",               ARG_NONE, set_aot_static },
   { '\0', "compile-module",       ARG_NONE, set_compile_module },
   { '\0', "compile-debugging",    ARG_NONE, set_aot_debugging },
   { '\0', "strip-source",         ARG_NONE, set_strip_source },
   { '\0', "include-source",       ARG_NONE, set_include_source },
   // debugging options
   { '\0', "debug-show-narrowing", ARG_NONE, set_debug_show_narrowing },
   { 'b', "disable-signals",       ARG_NONE, disable_signals },
   { 'd', "debug",                 ARG_MAND, do_debug },
   { 't', "trace",                 ARG_NONE, do_trace },
};

#define NUM_OPTS (sizeof(options) / sizeof(struct opt_struct_s))

static inline void missing_char_option(int i) {
   printe("option '%c' requires an argument.\n", options[i].short_opt);
   opt_errors++;
}

static inline void missing_str_option(int i) {
   printe("option '%s' requires an argument.\n", options[i].long_opt);
   opt_errors++;
}

static inline void excess_option(int i) {
   printe("option '%s' does not take an argument.\n", options[i].long_opt);
   opt_errors++;
}

static inline void invalid_option(const char* opt) {
   printe("error: '--%s' is not a valid long option.\n", opt);
   opt_errors++;
}

static inline void invalid_option(char opt) {
   if (!opt)
      printe("error: '-' is not followed by an option.\n");
   else
      printe("error: '-%c' is not a valid short option.\n", opt);
   opt_errors++;
}

// *i is the argument position, *j is the index in the string
static const char* get_arg(char* argv[], unsigned *i, unsigned *j, unsigned argc) {
   if (*i >= argc)
      return 0;
   // if next character is an assignment character, then advance character pointer
   if (is_assign_char(argv[*i][*j]))
      (*j)++;
   // if at end of argument string, try next one
   if (!argv[*i][*j])
   {
      // increment argument pointer
      (*i)++;
      // set character pointer to first character
      (*j) = 0;
      // if there are no more strings then return 0!
      if ((*i) == argc)
         return 0;
   }
   return &argv[*i][*j];
}

// skips the blanks at *j in the argument *i
static void skip_blanks(char* argv[], unsigned i, unsigned* j) {
   while (qore_isblank(argv[i][*j]))
      ++(*j);
}

// processes a long option that follows short options and blanks in the same argument, as a #! line gives the options
// after the interpreter in one argument ("-b --exec-mode=jit"); *j is the index of the option's name, after the "--";
// a value is taken as in an argument of its own (after an assignment character: the rest of the argument, or the next
// argument if nothing follows it), and a mandatory value with no assignment character is the rest of the argument
// after the blanks that end the name, or the next argument if nothing follows them (qore#8557)
// returns 1 if the rest of the argument was taken, 0 if the short options go on after the option (*j is then the
// index of the last character of the name)
static int process_grouped_str_opt(char* argv[], unsigned *i, unsigned *j, unsigned argc) {
   const char* str = argv[*i];
   unsigned end = *j;
   while (str[end] && !is_assign_char(str[end]) && !qore_isblank(str[end]))
      ++end;
   std::string opt(&str[*j], end - *j);

   unsigned x;
   for (x = 0; x < NUM_OPTS; x++) {
      if (opt == options[x].long_opt)
         break;
   }
   if (x == NUM_OPTS) {
      invalid_option(opt.c_str());
      return 1;
   }

   if (is_assign_char(str[end])) {
      unsigned v = end + 1;
      if (!options[x].arg) {
         excess_option(x);
         options[x].opt_func(0);
      }
      else if (options[x].arg == ARG_OPT)
         options[x].opt_func(get_arg(argv, i, &v, argc));
      else {
         const char* arg = get_arg(argv, i, &v, argc);
         if (!arg)
            missing_str_option(x);
         else
            options[x].opt_func(arg);
      }
      return 1;
   }

   if (options[x].arg == ARG_MAND) {
      unsigned v = end;
      skip_blanks(argv, *i, &v);
      // nothing follows: the value is the next argument, where one leading assignment character is skipped, as for
      // an option in an argument of its own
      if (!str[v]) {
         ++(*i);
         v = 0;
      }
      const char* arg = get_arg(argv, i, &v, argc);
      if (!arg)
         missing_str_option(x);
      else
         options[x].opt_func(arg);
      return 1;
   }

   // no value: the short options go on after the name
   options[x].opt_func(0);
   *j = end - 1;
   return 0;
}

// *i is the argument position, *j is the index in the string
static int process_char_opt(char* argv[], unsigned *i, unsigned *j, unsigned argc) {
   unsigned x;

   // blanks in an argument of short options separate further options, as when a #! line gives them (qore#8557)
   if (qore_isblank(argv[*i][*j])) {
      skip_blanks(argv, *i, j);
      // trailing blanks
      if (!argv[*i][*j])
         return 1;
      // a word that is not an option, such as the value of an option that takes none after blanks (the value of
      // --exec-class follows an assignment character)
      if (argv[*i][*j] != '-') {
         printe("error: '%s' in an argument of options is not an option.\n", &argv[*i][*j]);
         opt_errors++;
         return 1;
      }
      if (argv[*i][*j + 1] == '-') {
         *j += 2;
         return process_grouped_str_opt(argv, i, j, argc);
      }
      (*j)++;
      // a '-' that is not followed by an option character
      if (!argv[*i][*j] || qore_isblank(argv[*i][*j])) {
         invalid_option('\0');
         return 1;
      }
   }

   char c = argv[*i][*j];

   // the options with no short form have '\0' as their short option, which is not an option character
   if (c && !qore_isblank(c)) {
      for (x = 0; x < NUM_OPTS; x++)
         if (options[x].short_opt == c) {
            //printf("found '%c' %s (%d)\n", c, options[x].long_opt, options[x].arg);
            if (options[x].arg == ARG_MAND ||
                (options[x].arg == ARG_OPT && (argv[*i][(*j) + 1] == '='))) {
               const char* arg;

               // increment string index
               (*j)++;
               // the value may follow blanks in the same argument (qore#8557)
               if (options[x].arg == ARG_MAND)
                  skip_blanks(argv, *i, j);
               if (!(arg = get_arg(argv, i, j, argc)))
                  missing_char_option(x);
               else
                  options[x].opt_func(arg);
               /* as the argument pointer always advances to the next argument
                * due to the get_arg() function, return 1 to break out of the
                * character loop for the current arg */
               return 1;
            }
            options[x].opt_func(0);
            return 0;
         }
   }
   // if the option is not present, then raise an error
   invalid_option(c);
   return 0;
}

// *i is the argument position
static void process_str_opt(char* argv[], unsigned *i, unsigned j, unsigned argc)
{
   // the index of the option's value in the option's own argument (after the assignment character), or 0 if the
   // argument has no assignment character, in which case the value, if any, is the next argument; get_arg() advances
   // this index, so it is not a flag of the option string's storage (qore#8528)
   unsigned x, option_present = 0;
   // the option string: a copy, as the argument pointer moves on
   std::string opt(&argv[*i][j]);

   // find option string (left side of string if there is an assignment char)
   for (x = 2; x < strlen(argv[*i]); x++) {
      if (is_assign_char(argv[*i][x])) {
         option_present = x + 1;
         opt.assign(&argv[*i][2], x - 2);
         break;
      }
   }
   // if the option is not in the same argument, then increment the argument pointer
   if (!option_present)
      ++(*i);

   for (x = 0; x < NUM_OPTS; x++) {
      if (opt == options[x].long_opt) {
         if (!options[x].arg) {
            if (option_present)
               excess_option(x);
            else
               --(*i);
            options[x].opt_func(0);
         }
         else if (options[x].arg == ARG_OPT) {
            const char* arg = 0;

            if (option_present)
               arg = get_arg(argv, i, &option_present, argc);
            else
               --(*i);
            options[x].opt_func(arg);
         }
         else {
            const char* arg;

            if (!(arg = get_arg(argv, i, &option_present, argc)))
               missing_str_option(x);
            else
               options[x].opt_func(arg);
         }
         break;
      }
   }

   // if the option is not present, then raise an error
   if (x == NUM_OPTS)
      invalid_option(opt.c_str());
}

// returns either 0 or a string that must be freed with free()
// also sets up the global ARGV argument list
static char* parse_command_line(unsigned argc, char* argv[]) {
   pn = basename(argv[0]);

   // file name to return, if any
   char* fn = 0;

   unsigned i = 1;

   // check all arguments
   for (; i < argc; i++) {
      printd(5, "parse_command_line() %d/%d=%s\n", i, argc, argv[i]);
      if (argv[i][0] == '-') {
         if (!argv[i][1]) {
            i++;
            break;
         }
         else {
            if (argv[i][1] == '-') {
               if (!argv[i][2]) {
                  i++;
                  break;
               }
               process_str_opt(argv, &i, 2, argc);
            }
            else {
               unsigned j;

               for (j = 1; j < strlen(argv[i]); j++)
                  if (process_char_opt(argv, &i, &j, argc))
                     break;
            }
         }
      }
      else {
         // only set the file name if the --exec option has not been set
         if (!cl_pgm)
            fn = strdup(argv[i++]);
         break;
      }
   }

   // the process ends for an invalid option before ARGV and QORE_ARGV are made, as exit() does not release them
   // (qore#7000)
   if (opt_errors) {
      printe(suggest, pn);
      exit(1);
   }

// pvanek - argc check removed, just because the i value is checked
// directly in qore_setup_argv(). ARGV and mainly QORE_ARGV should
// be set in any case.
   qore_setup_argv(i, argc, argv);
   return fn;
}

int qore_main_intern(int argc, char* argv[], int other_po) {
   qore_ensure_standard_fds();

   int rc = 0;
   // the number of unhandled exceptions reported in this thread before the teardown
   uint64_t teardown_exception_count = 0;

   if (other_po)
      parse_options |= other_po;

   // parse the command line
   char* program_file_name = parse_command_line(argc, argv);
   ON_BLOCK_EXIT(free, program_file_name);

   // initialize Qore subsystem
   qore_init(license, def_charset, show_mod_errs, qore_lib_options);

   if (show_targets) {
       QoreAOT::printSupportedTargets();
       qore_cleanup();
       return 0;
   }

   // apply tiered compilation thresholds from command-line
   if (jit_ir_threshold) {
       QoreJIT::setIRThreshold(jit_ir_threshold);
   }
   if (jit_jit_threshold) {
       QoreJIT::setJITThreshold(jit_jit_threshold);
   }

   // %modern from -M, or by default for code given on the command line or read from stdin, cannot be in effect with a
   // compatibility option given with -p that it does not allow (issue #5682); this is refused before the Program is
   // created, with one message that says how to run the code without %modern
   {
      bool cl_source_modern = (eval_arg || cl_pgm || !program_file_name) && !old_style_default_enabled();
      // %modern given with -p (its parts, or "modern")
      bool po_modern = (parse_options & QoreParseOptions(PO_MODERN)) == QoreParseOptions(PO_MODERN);
      std::string po_error;
      if ((po_modern || cmd_modern || cl_source_modern)
            && !qore_check_modern_parse_options(parse_options | QoreParseOptions(PO_MODERN), po_error)) {
         fprintf(stderr, "%s: %s; %s\n", pn, po_error.c_str(), po_modern
            ? "remove the option, or the %modern options given with -p"
            : (cmd_modern
               ? "remove the option, or -M (a file is also parsed in %modern mode by its extension unless it is a .q "
                 "file)"
               : "code given on the command line or read from stdin is parsed in %modern mode; remove the option, "
                 "or set QORE_OLD_STYLE_DEFAULT=1 to parse it without %modern"));
         qore_cleanup();
         qore_fork_child_quick_exit(2);
         return 2;
      }
   }

   // allow enabling diagnostic modes via the environment (for tooling that cannot pass flags)
   if (!diagnostic_format_given) {
      QoreEnvironmentValue df_holder("QORE_DIAG_FORMAT");
      parse_diag_format(df_holder.c_str());
   }
   const bool diag_json = diagnostic_format == DiagnosticFormat::Json;
   if (!code_frames && SystemEnvironment::isSet("QORE_CODE_FRAMES")) {
      code_frames = true;
   }
   std::string diag_module_name;
   const bool diag_module_mode = (diag_json || code_frames) && !compile_module_mode && !eval_arg && !cl_pgm
      && program_file_name && qore_detect_module_file_name(program_file_name, diag_module_name);

   ExceptionSink wsink, xsink;
   // the mode requested with --exec-mode applies to every Program of the process, also to one that has no parent and to
   // a module loaded without a requesting Program
   if (user_requested_exec_mode) {
      qore_set_default_exec_mode(exec_mode);
   }
   {
      QoreParseOptions pgm_po = diag_module_mode
         ? (parse_options | QoreParseOptions(PO_NO_TOP_LEVEL_STATEMENTS | PO_REQUIRE_PROTOTYPES | PO_REQUIRE_OUR
            | PO_IN_MODULE))
         : parse_options;
      QoreProgramHelper qpgm(pgm_po, xsink);
      bool mod_errs = false;
      if (cmd_modern) {
         // before the execution mode is set, as before: -M selects the default mode of %modern code only through it
         qpgm->parseSetParseOptions(PO_MODERN);
      }
      qpgm->setExecMode(exec_mode, user_requested_exec_mode);
      if (ir_dump) {
          qpgm->setIRDump(true);
      }
      if (ir_fallback_warn) {
          qpgm->setIRFallbackWarn(true);
      }
      if (ir_fallback_report) {
          qpgm->setIRFallbackReport(true);
      }
      if (diag_json || code_frames) {
          qore_program_private::get(**qpgm)->setParseDiagnosticsCollected(true);
      }

      // set parse defines
      qpgm->parseCmdLineDefines(xsink, wsink, warnings, defmap);

      if (xsink.isException()) {
         rc = 2;
         if (diagnostic_format == DiagnosticFormat::Text && !code_frames) {
            qore_report_parse_diagnostics(xsink, false);
         } else {
            xsink.handleExceptions();
         }
         goto exit;
      }

      // load any modules requested on the command-line
      for (cl_mod_list_t::iterator i = cl_mod_list.begin(), e = cl_mod_list.end(); i != e; ++i) {
         // display any error messages
         SimpleRefHolder<QoreStringNode> err(MM.parseLoadModule((*i).c_str(), *qpgm));
         if (err) {
            printf("cannot load '%s': %s\n", (*i).c_str(), err->getBuffer());
            mod_errs = true;
         }
      }

      cl_mod_list.clear();
      if (mod_errs) {
         printf("please fix the errors listed above and try again.\n");
         rc = 2;
         goto exit;
      }

      // set time zone if requested
      if (cmd_zone)
         qpgm->parseSetTimeZone(cmd_zone);

      // Named files are handled by parseFile(), which preserves the legacy
      // .q opt-out.  Other entry points do not carry an extension, so they
      // follow the modern default unless the environment disables it.
      if (eval_arg || cl_pgm || !program_file_name) {
         auto_enable_modern_for_command_line_source(*qpgm);
      }

      // lock the parse options if necessary
      if (lock_options)
         qpgm->lockOptions();

      // parse immediate argument if any
      if (eval_arg) {
         QoreString str("printf(\"%N\\n\", (");
         str.concat(eval_arg);
         str.concat("));");
         qpgm->parse(str.getBuffer(), "<command-line>", &xsink, &wsink, warnings);
      }
      else  {
         // set for program class execution if "exec_class" is set
         if (exec_class) {
            if (exec_class_name)
               qpgm->setExecClass(exec_class_name);
            else if (program_file_name) {
               char* cn = make_class_name(program_file_name);
               qpgm->setExecClass(cn);
               free(cn);
            }
            else {
               fprintf(stderr, "error, missing class name to instantiate as application\n");
               rc = 1;
               goto exit;
            }
         }

         // parse the program (skip for --compile-module which handles its own parsing)
         if (compile_module_mode) {
            // compileModule() creates its own QoreProgram with PO_IN_MODULE
         } else if (cl_pgm) {
            qpgm->parse(cl_pgm, "<command-line>", &xsink, &wsink, warnings);
         } else if (diag_module_mode) {
            qore_parse_module_file_for_diagnostics(**qpgm, program_file_name, diag_module_name.c_str(), &xsink,
                &wsink, warnings);
         } else if (program_file_name) {
            qpgm->parseFile(program_file_name, &xsink, &wsink, warnings, only_first_except);
         } else if (interactive_mode || (!no_repl && isatty(STDIN_FILENO))) {
            // enter REPL mode
            qpgm->parse(repl_pgm, "<repl>", &xsink, &wsink, warnings);
         } else {
            qpgm->parse(stdin, "<stdin>", &xsink, &wsink, warnings);
         }
      }

      // the exceptions raised before the parse started (ex: a script file that cannot be opened) are diagnostics of
      // it too in the diagnostic modes (issue #6516)
      if (diag_json || code_frames) {
         qore_add_parse_exception_diagnostics(**qpgm, xsink);
      }

      // structured-diagnostics mode: emit the collected diagnostics as JSON and exit without executing
      if (diag_json) {
         printf("%s\n", qore_get_parse_diagnostics_json(**qpgm).c_str());
         rc = xsink.isException() ? 2 : 0;
         // suppress the default human-readable error/warning output
         xsink.clear();
         wsink.clear();
         goto exit;
      }

      // code-frames mode: render the collected diagnostics as human-readable code frames and exit
      if (code_frames) {
         // obtain the main source text so the frame can show the offending source line
         std::string src_text;
         const char* src_ptr = nullptr;
         if (cl_pgm) {
            src_ptr = cl_pgm;
         } else if (program_file_name) {
            if (FILE* f = fopen(program_file_name, "r")) {
               char buf[4096];
               size_t n;
               while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                  src_text.append(buf, n);
               }
               fclose(f);
               src_ptr = src_text.c_str();
            }
         }
         unsigned errs = qore_render_parse_diagnostic_frames(**qpgm, src_ptr, stderr);
         // a parse can also fail with an exception that is not a diagnostic of the parse (ex: an exception in the
         // initialization of a constant): the parse failed, and the exception is shown as without --code-frames when
         // no error diagnostic stands for it (issue #6509)
         rc = (errs || xsink.isException()) ? 2 : 0;
         if (!errs && xsink.isException()) {
            xsink.handleExceptions();
         }
         // suppress the default human-readable error/warning output (frames replace it)
         xsink.clear();
         wsink.clear();
         goto exit;
      }

      // display any warnings now
      if (wsink.isException()) {
         if (diagnostic_format == DiagnosticFormat::Text) {
            qore_report_parse_diagnostics(wsink, true);
         } else {
            wsink.handleWarnings();
         }
         if (warnings_are_errors && !xsink.isException()) {
            printf("exiting due to the above warnings...\n");
            rc = 2; // set return code to 2 if there were parse warnings to be treated as errors
            goto exit;
         }
      }

      // AOT compilation mode: compile to standalone executable
      if (compile_mode && !xsink.isException()) {
         if (!program_file_name && !cl_pgm) {
            fprintf(stderr, "error: --compile requires a source file or -e argument\n");
            rc = 1;
            goto exit;
         }

         // Check if input is a directory (split module)
         bool is_split_module = program_file_name && is_directory(program_file_name);
         // Holds the resolved directory path when auto-detecting a .qm file as part
         // of a separated module; empty when the user already passed a directory.
         std::string split_module_dir;

         // Auto-detect separated modules: if input is a .qm file whose basename
         // matches its parent directory name (e.g., DataProvider/DataProvider.qm),
         // treat the parent directory as a separated module directory.
         if (!is_split_module && program_file_name && compile_module_mode) {
            std::string pf(program_file_name);
            size_t dot = pf.rfind('.');
            if (dot != std::string::npos && pf.substr(dot) == ".qm") {
               size_t last_slash = pf.rfind('/', dot);
               if (last_slash != std::string::npos) {
                  std::string parent = pf.substr(0, last_slash);
                  std::string file_base = pf.substr(last_slash + 1, dot - last_slash - 1);
                  // Get parent directory's basename
                  size_t prev_slash = parent.rfind('/');
                  std::string dir_base = (prev_slash != std::string::npos)
                     ? parent.substr(prev_slash + 1) : parent;
                  if (file_base == dir_base && is_directory(parent.c_str())) {
                     is_split_module = true;
                     split_module_dir = std::move(parent);
                  }
               }
            }
         }

         // Auto-enable module mode for directories
         if (is_split_module && !compile_module_mode) {
            compile_module_mode = true;
         }

         // Read source text (skip for split modules)
         std::string source_text;
         std::string source_label;
         if (!is_split_module) {
            if (cl_pgm) {
               source_text = cl_pgm;
               source_label = "<command-line>";
            } else {
               // Read the source file
               FILE* f = fopen(program_file_name, "rb");
               if (!f) {
                  fprintf(stderr, "error: cannot open '%s': %s\n", program_file_name, strerror(errno));
                  rc = 1;
                  goto exit;
               }
               fseek(f, 0, SEEK_END);
               long fsize = ftell(f);
               fseek(f, 0, SEEK_SET);
               source_text.resize(fsize);
               size_t nread = fread(&source_text[0], 1, fsize, f);
               fclose(f);
               source_text.resize(nread);
               source_label = program_file_name;
            }
         }

         // Determine output path
         std::string output_path;
         if (aot_output) {
            output_path = aot_output;
         } else if (program_file_name) {
            if (is_split_module) {
               // For split modules, derive output from directory basename
               std::string dir_str(split_module_dir.empty() ? program_file_name : split_module_dir.c_str());
               // Remove trailing slashes
               while (!dir_str.empty() && dir_str.back() == '/') {
                  dir_str.pop_back();
               }
               // Extract basename
               size_t last_slash = dir_str.rfind('/');
               std::string basename = (last_slash != std::string::npos)
                  ? dir_str.substr(last_slash + 1)
                  : dir_str;
               output_path = basename + ".qmod";
            } else {
               output_path = program_file_name;
               // Strip extension
               size_t dot = output_path.rfind('.');
               if (dot != std::string::npos && dot > 0) {
                  output_path = output_path.substr(0, dot);
               }
               // For module compilation, add .qmod extension (binary module format)
               if (compile_module_mode) {
                  output_path += ".qmod";
               }
            }
         } else {
            output_path = compile_module_mode ? "module.qmod" : "a.out";
         }

         // Allow environment variable to override optimization level for debugging/testing
         QoreEnvironmentValue opt_override_holder("QORE_AOT_OPT_LEVEL");
         const char* opt_override = opt_override_holder.c_str();
         if (opt_override) {
            aot_opt_level = atoi(opt_override);
         }

         // the compilation has debugging exactly when --compile-debugging is given, as with qcc -g (qore#7676)
         if (aot_debugging) {
            SystemEnvironment::set("QORE_AOT_DEBUGGING", "1", 1);
         } else {
            SystemEnvironment::unset("QORE_AOT_DEBUGGING");
         }

         std::string error;
         // the options given on the command line, with %modern if -M was given
         QoreParseOptions cmd_po = cmd_modern ? parse_options | QoreParseOptions(PO_MODERN) : parse_options;
         if (is_split_module) {
            // Compile split module directory (use resolved dir when auto-detected from .qm path)
            const char* split_dir = split_module_dir.empty() ? program_file_name : split_module_dir.c_str();
            if (!QoreAOT::compileSeparatedModule(split_dir, output_path, cmd_po, error,
                     aot_opt_level, aot_target, aot_include_source)) {
               fprintf(stderr, "qcc: split module compilation failed: %s\n", error.c_str());
               rc = 1;
            } else {
               if (qcc_output_verbose()) {
                  printf("qcc: compiled split module (-O%d%s): %s\n", aot_opt_level,
                     qcc_source_mode_suffix(aot_include_source), output_path.c_str());
               }
            }
         } else if (compile_module_mode) {
            if (!QoreAOT::compileModule(source_text.c_str(), (int)source_text.size(),
                     source_label.c_str(), output_path, cmd_po, error,
                     aot_opt_level, aot_target, aot_include_source)) {
               fprintf(stderr, "qcc: module compilation failed: %s\n", error.c_str());
               rc = 1;
            } else {
               if (qcc_output_verbose()) {
                  printf("qcc: compiled module (-O%d%s): %s\n", aot_opt_level,
                     qcc_source_mode_suffix(aot_include_source), output_path.c_str());
               }
            }
         } else {
            // Use the program's parse options (includes %modern, %new-style, etc.)
            // merged with command-line options, not just command-line options alone; the compatibility options that the
            // code's %modern reset are not added back (issue #6382)
            QoreParseOptions aot_po = qore_aot_merge_parse_options(qpgm->getParseOptions(), cmd_po);
            if (!QoreAOT::compile(*qpgm, source_text.c_str(), (int)source_text.size(),
                     source_label.c_str(), output_path, aot_po, error,
                     aot_opt_level, aot_target, aot_static, aot_include_source)) {
               fprintf(stderr, "qcc: compilation failed: %s\n", error.c_str());
               rc = 1;
            } else {
               if (qcc_output_verbose()) {
                  printf("qcc: compiled executable (-O%d%s): %s\n", aot_opt_level,
                     qcc_source_mode_suffix(aot_include_source), output_path.c_str());
               }
            }
         }
         goto exit;
      }

      // if there were no parse exceptions, execute the program
      if (!xsink.isException()) {
         {
            // execute the program and get the return value
            QoreValue rv = qpgm->run(&xsink);
            // set the return code for this program from the core returned by the Qore program
            rc = rv.getAsBigInt();
            rv.discard(&xsink);
         }

         // if there is any unhandled exception, set the return code to 3
         if (xsink.isException())
            rc = 3;
      }
      else {
         rc = 2;
         if (diagnostic_format == DiagnosticFormat::Text) {
            qore_report_parse_diagnostics(xsink, false);
         }
      }

      // run the default exception handler on any unhandled exceptions in the primary thread or during parsing
      xsink.handleExceptions();

      // print IR fallback report if enabled
      qpgm->printIRFallbackReport();

exit:
      // an unhandled exception reported in this thread from here on is raised by the teardown: by the destructors run
      // when the Program or the modules are deleted
      teardown_exception_count = qore_get_thread_unhandled_exception_count();
   }
   // run the default exception handler on any unhandled exceptions if necessary (again)
   // -- exceptions could have been thrown in the QoreProgram object's destructor
   xsink.handleExceptions();

   // cleanup Qore subsystem (deallocate memory, etc)
   qore_cleanup();

   // an unhandled exception in the teardown makes the exit status non-zero, as one in the program does
   rc = qore_teardown_exit_status(rc, teardown_exception_count);

   // a child process created with fork() ends without running exit-time handlers (see
   // qore_fork_child_exits_quickly())
   qore_fork_child_quick_exit(rc);

   return rc;
}
