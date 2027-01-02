# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreRepl class definition

/* QoreRepl.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace QoreRepl {

#! QoreRepl module version; the same as the version of the module
public const Version = "1.8.1";

#! REPL result indicating the command requests exit
public const ReplExit = {"exit": True};

#! Classification for an embedding UI before submitting input; this does not mutate the session.
public hashdecl ReplRequestInfo {
    *string command;
    bool requires_idle;
    bool help;
}

#! Core REPL class providing evaluation functionality
/** This class can be used standalone for programmatic REPL integration
    (e.g., WebSocket handlers) or with QoreReplClient for CLI usage.

    @par Example: Basic Usage
    @code{.py}
QoreRepl repl();
*hash<auto> result = repl.eval("1 + 1");
if (result.value) {
    printf("=> %s\n", QoreRepl::formatValue(result.value));
}
    @endcode

    @par Example: Multi-line Input
    @code{.py}
QoreRepl repl();
repl.eval("class Foo {");      # Returns NOTHING - incomplete
repl.eval("    int x = 1;");   # Still incomplete
*hash<auto> result = repl.eval("}");  # Now complete
    @endcode
*/
public class QoreRepl {
    public {
        #! Default prompt for new input
        const DefaultPrompt = "qore> ";

        #! Continuation prompt for multi-line input
        const ContinuationPrompt = "    > ";

        #! The module's version; the same as @ref QoreRepl::Version
        const Version = ::QoreRepl::Version;
    }

    private:internal {
        #! The Program instance for evaluation; only this class sets it (from the \c program and
        #! \c program_factory options, or a Program that it creates), so that a subclass cannot give the REPL a
        #! Program that its creator did not
        Program pgm;
    }

    private {

        #! Accumulated input for multi-line statements
        string pending_input = "";

        #! Counter for generating unique labels
        int eval_counter = 0;

        #! Options hash
        hash<auto> opts;

        #! Command history (legacy - kept for backward compatibility)
        list<string> history = ();

        #! Shared history manager
        QoreHistory::History qhistory({"utf8_entries": True});

        #! Whether to show execution timing
        bool show_timing = False;

        #! Path to history file
        *string history_file;

        #! Default history file name
        const HistoryFile = ".qore-repl-history";

        #! The parse options that the REPL gives a Program that it creates: each input is parsed as a new commit, and
        #! an expression that cannot be evaluated as a function's return value is parsed as a statement
        const ReplProgramParseOptions = PO_ALLOW_REPARSE | PO_ALLOW_STATEMENT_NO_EFFECT;

        #! Maximum history length
        const MaxHistoryLen = 500;

        #! Color output helper
        Util::TerminalColor color();

        #! Pending indent level for the next continuation line
        int pending_indent_level = 0;

        #! delivers the session events and keeps the state of the Program's background threads
        ReplEventDispatcher dispatcher;

        #! the level of thread notices; see ThreadNoticeLevels
        string thread_notice_level = DefaultThreadNoticeLevel;

        #! Completion context: REPL command starting with /
        const CC_COMMAND = 5;

        #! List of all REPL commands for completion
        const ReplCommands = (
            "/help", "/?",
            "/quit", "/exit", "/q",
            "/version",
            "/reset", "/clear",
            "/threads", "/cancel", "/join", "/notify",
            "/vars",
            "/functions", "/funcs",
            "/classes",
            "/constants", "/consts",
            "/namespaces", "/ns",
            "/modules",
            "/type",
            "/describe",
            "/history",
            "/timing",
            "/load",
            "/save",
            "/pwd",
            "/cd",
        );

        #! Canonical commands for abbreviation resolution (excludes short aliases like /q, /?, /ns)
        const CanonicalCommands = (
            "/help",
            "/quit",
            "/exit",
            "/version",
            "/reset",
            "/clear",
            "/threads", "/cancel", "/join", "/notify",
            "/vars",
            "/functions",
            "/classes",
            "/constants",
            "/namespaces",
            "/modules",
            "/type",
            "/describe",
            "/history",
            "/timing",
            "/load",
            "/save",
            "/pwd",
            "/cd",
        );
    }

    #! Returns a new Program for the REPL to own, with the parse options of the \c parse_options option
    private:internal Program newOwnProgram() {
        # Default parse options for REPL:
        # - PO_NEW_STYLE for modern Qore syntax
        # - PO_ALLOW_REPARSE to enable multiple parse/commit cycles
        # - PO_ALLOW_STATEMENT_NO_EFFECT to allow expression evaluation (e.g., "1 + 1")
        int parse_opts = (opts.parse_options ?? PO_NEW_STYLE) | ReplProgramParseOptions;
        # Create as independent Program (True = no parent) to avoid inheriting restrictions
        return new Program(parse_opts, True);
    }

    #! Returns the Program that replaces the REPL's Program at @c /reset
    /** A Program that the REPL created is replaced by a new one with its full parse options and its sandbox manager
        (the same manager, which code can give it with getProgram()).  A Program given with
        the \c program option is replaced by the one that the \c program_factory option returns: the REPL cannot
        make it, as it cannot see all that governs the given Program's code (the sandbox of the code that created it,
        which a Program that sandboxed code creates keeps without a manager of its own, or its locked options).

        @throw REPL-ERROR the REPL was given a Program without the \c program_factory option; the factory did not
        return a new Program with @ref Qore::PO_ALLOW_REPARSE "PO_ALLOW_REPARSE"
    */
    private:internal Program newProgramForReset() {
        if (!opts.program) {
            Program new_pgm(pgm.getFullParseOptions(), True);
            *SandboxManager sm = pgm.getSandboxManager();
            if (sm) {
                new_pgm.setSandboxManager(sm);
            }
            return new_pgm;
        }
        if (!opts.program_factory) {
            throw "REPL-ERROR", "/reset cannot replace a Program given with the 'program' option without the "
                "'program_factory' option, which creates its replacement";
        }
        auto rv = opts.program_factory();
        if (!(rv instanceof Program)) {
            throw "REPL-ERROR", sprintf("the 'program_factory' option returned %y; expecting a Program",
                rv.fullType());
        }
        Program new_pgm = rv;
        if (new_pgm == pgm) {
            throw "REPL-ERROR", "the 'program_factory' option returned the REPL's current Program; expecting a new "
                "Program";
        }
        checkGivenProgram(new_pgm, "the Program that the 'program_factory' option returned");
        return new_pgm;
    }

    #! Checks a Program that the REPL is given: it must have @ref Qore::PO_ALLOW_REPARSE "PO_ALLOW_REPARSE"
    private:internal static checkGivenProgram(Program p, string what) {
        # the REPL parses each input as a new commit in the Program, whose run must execute only the new input
        if (!(p.getParseOptions() & PO_ALLOW_REPARSE)) {
            throw "REPL-ERROR", sprintf("%s needs the parse option PO_ALLOW_REPARSE for the REPL; create it with it",
                what);
        }
    }

    #! Creates a new REPL instance
    /** @param options Optional configuration:
        - \c capture_output: Deliver standard output and error as \c output events to session listeners.
          Requires a Program created by this session. Disabled by default. Before the first listener is
          added, the queue buffers up to 256 writes. Further writes raise PROGRAM-OUTPUT-ERROR until there
          is room. Once started, the delivery thread drains the queue until close(), discarding events
          processed while no listener is registered. Closing the session discards pending events.
        - \c program: Use an existing Program instead of creating a new one; it must have the parse option
          @ref Qore::PO_ALLOW_REPARSE "PO_ALLOW_REPARSE" (each input is parsed as a new commit, and a run executes
          only the statements of the new input); without
          @ref Qore::PO_ALLOW_STATEMENT_NO_EFFECT "PO_ALLOW_STATEMENT_NO_EFFECT", an input that is a statement
          without an effect, which the REPL cannot evaluate as an expression, is a parse error; @c /reset replaces
          it only with a Program that the \c program_factory option returns
        - \c program_factory: with \c program, a closure or call reference without arguments that returns the new
          Program that replaces the REPL's Program at @c /reset; without it, @c /reset raises \c REPL-ERROR for a
          given Program.  The REPL cannot copy all that governs the given Program's code (a Program that sandboxed
          code creates keeps the sandbox of that code without a manager of its own, see
          @ref Qore::Program::getSandboxManager() "Program::getSandboxManager()"; its options can be locked with
          @ref Qore::Program::lockOptions() "Program::lockOptions()"), so the code that creates the given Program
          creates its replacement too, with the same parse options, sandbox and locks: a closure runs in the
          Program and so under the sandbox of the code that created it.  The new Program must be another Program
          with @ref Qore::PO_ALLOW_REPARSE "PO_ALLOW_REPARSE"; otherwise @c /reset raises \c REPL-ERROR and the
          REPL keeps its Program
        - \c parse_options: Parse options for the new Program (default: PO_NEW_STYLE); @c /reset replaces the
          Program that the REPL creates with a new one with its full parse options and its sandbox manager
          (@ref Qore::Program::setSandboxManager() "Program::setSandboxManager()" through getProgram()), but not with
          its other settings, such as locked options (@ref Qore::Program::lockOptions() "Program::lockOptions()") or
          its temporary directory (@ref Qore::Program::setTempDir() "Program::setTempDir()"): a REPL whose Program
          needs them is given its Program with the \c program and \c program_factory options
        - \c thread_notifications: the level of thread notices (see @ref qorerepl_thread_events): \c "all",
          \c "summary" (the default), \c "failures" or \c "off"

        @throw REPL-ERROR the \c thread_notifications option is not a valid level; the Program given with the
        \c program option does not have @ref Qore::PO_ALLOW_REPARSE "PO_ALLOW_REPARSE"; the \c program_factory
        option is given without \c program, or is not a closure or call reference

        @note When creating a new Program, PO_ALLOW_REPARSE is enabled to allow multiple
        parse/commit cycles required for REPL functionality. The Program is created as
        independent (no parent) to avoid inheriting restrictive parse options.

        @par Restrictions:
        @ref Qore::PO_NO_EMBEDDED_LOGIC: the REPL parses and runs code in its Program, which can be one that the
        caller gives
    */
    constructor(*hash<auto> options) [dom=EMBEDDED_LOGIC] {
        opts = options ?? {};
        if (opts.program) {
            if (opts.capture_output) {
                throw "REPL-ERROR", "output capture requires a session-owned Program";
            }
            checkGivenProgram(opts.program, "the Program given with the 'program' option");
            if (exists opts.program_factory && !opts.program_factory.callp()) {
                throw "REPL-ERROR", sprintf("the 'program_factory' option has type %y; expecting a closure or call "
                    "reference that returns a Program", opts.program_factory.fullType());
            }
            pgm = opts.program;
        } else {
            if (exists opts.program_factory) {
                throw "REPL-ERROR", "the 'program_factory' option creates the replacement of a Program given with "
                    "the 'program' option, which is missing";
            }
            pgm = newOwnProgram();
        }
        dispatcher = new ReplEventDispatcher(pgm, opts.capture_output ?? False);
        if (exists opts.thread_notifications) {
            setThreadNoticeLevel(opts.thread_notifications);
        }

        # Initialize history file path (only if filesystem access is allowed)
        if (!isFilesystemRestricted()) {
            if (exists opts.history_file) {
                # Use explicit value (can be NOTHING to disable history)
                history_file = opts.history_file;
            } else {
                # Default to $HOME/.qore-repl-history (or $USERPROFILE on Windows); not for a REPL whose code or
                # caller may not read the environment (qore#7586)
                *string home = isExternalInfoRestricted() ? NOTHING : (ENV.HOME ?? ENV.USERPROFILE);
                if (home) {
                    history_file = home + DirSep + HistoryFile;
                }
            }
        }
    }

    #! Stops the delivery of session events
    destructor() {
        dispatcher.stop();
    }

    #! Adds a listener for the events of this session and starts their delivery
    /** Events report the background threads that the session's code starts (when they start, when cancellation is
        requested and when and how they end), when the Program becomes idle or active, the session's own
        evaluations, and the replacement of the Program by @c /reset; see @ref QoreRepl::ReplEvent "ReplEvent" and
        @ref qorerepl_thread_events.

        @param listener called with each event, on a thread of the session that delivers the events in order; it
        must return quickly (a UI posts the event to its event loop), and it is called without any lock of the
        session held, so it can call the session's methods; an exception that it raises is ignored
        @param activity @ref True to receive the Program's activity events (\c "program-busy" and
        \c "program-idle"), which every call into the Program produces; see
        @ref QoreRepl::QoreRepl::setEventListenerActivity() "setEventListenerActivity()"

        @return the ID of the listener, for @ref QoreRepl::QoreRepl::removeEventListener() "removeEventListener()"

        @par Example:
        @code{.py}
QoreRepl repl();
Queue notices();
repl.addEventListener(sub (hash<ReplEvent> ev) { notices.push(ev); });
        @endcode

        @throw REPL-ERROR the session has been closed

        @note
        - only background threads started in the session's Program are reported: the threads of the embedding
          application, such as a worker that calls @ref QoreRepl::QoreRepl::eval() "eval()" or a thread that reads
          captured output, are not
        - the session runs a thread while it has listeners or is draining captured output. It stops before the
          process waits for its threads to end, so a session kept until then does not keep the process from ending
          (unless the module was loaded by code that a sandbox governs, which cannot register the exit hook that
          stops it: call @ref QoreRepl::QoreRepl::close() "close()" then)
        - a listener that refers to this object keeps it alive until the listener is removed or the session is
          closed with @ref QoreRepl::QoreRepl::close() "close()"
    */
    int addEventListener(code<nothing(hash<ReplEvent>)> listener, bool activity = False) {
        return dispatcher.addListener(listener, activity);
    }

    #! Sets whether a listener receives the Program's activity events (\c "program-busy" and \c "program-idle")
    /** @param id the ID returned by @ref QoreRepl::QoreRepl::addEventListener() "addEventListener()"
        @param activity @ref True to receive them

        @return @ref True if the listener exists, @ref False if not
    */
    bool setEventListenerActivity(int id, bool activity) {
        return dispatcher.setListenerActivity(id, activity);
    }

    #! Removes a listener added with @ref QoreRepl::QoreRepl::addEventListener() "addEventListener()"
    /** With output capture enabled the thread keeps draining output until close(). Otherwise the last removal
        stops the thread and waits for it unless called by a listener.

        @param id the listener ID returned by addEventListener()

        @return @ref True if the listener was removed, @ref False if there is no such listener
    */
    bool removeEventListener(int id) {
        return dispatcher.removeListener(id);
    }

    #! Returns the background threads running in the session's Program, in the order they started
    /** While the session has listeners, the state is that of the last event delivered, so a thread that has just
        been started may not be reported yet; without listeners, it is a snapshot taken when called.

        @throw REPL-ERROR the session has been closed
    */
    list<hash<ProgramThreadInfo>> getBackgroundThreads() {
        return dispatcher.getThreads();
    }

    #! Returns @ref True if no code runs in the session's Program
    /** While a listener receives activity events, the state is that of the last one delivered; otherwise it is a
        snapshot taken when called.  An idle Program can become active at any time, as when a callback runs in it, so code that needs an idle
        Program checks again when it parses: @ref QoreRepl::QoreRepl::eval() "eval()" does

        @throw REPL-ERROR the session has been closed
    */
    bool isProgramIdle() {
        return dispatcher.isIdle();
    }

    #! Ends the session's event delivery: removes the listeners and stops the thread that delivers the events
    /** Background threads of the Program keep running.  Called by the destructor; after it, the methods that
        deliver events or report threads raise \c REPL-ERROR.
    */
    close() {
        dispatcher.stop();
    }

    #! Returns the level of thread notices; see @ref qorerepl_thread_events
    string getThreadNoticeLevel() {
        return thread_notice_level;
    }

    #! Sets the level of thread notices: \c "all", \c "summary", \c "failures" or \c "off"
    /** @param level the level; see @ref QoreRepl::ThreadNoticeLevels "ThreadNoticeLevels"

        @throw REPL-ERROR the level is not valid
    */
    setThreadNoticeLevel(string level) {
        if (!inlist(level, ThreadNoticeLevels)) {
            throw "REPL-ERROR", sprintf("unknown thread notice level %y; expecting one of: %s", level,
                ThreadNoticeLevels.join(", "));
        }
        thread_notice_level = level;
    }

    #! Returns the notices of a batch of events at this session's level; see formatThreadNotices()
    /** @param events the events, in the order they were delivered

        @return the notices, one line each
    */
    list<string> getThreadNotices(list<hash<ReplEvent>> events) {
        return formatThreadNotices(events, thread_notice_level);
    }

    #! Returns the notices of a batch of events, for a frontend to display
    /** A frontend passes the events it received since it last displayed notices; the notices of a burst of
        activity are grouped:
        - \c "all": a notice for each thread event
        - \c "summary": starts, ends and cancellation requests are grouped by kind (for example
          <tt>3 threads started (17, 18, 19)</tt>); a thread that started and ended in the batch is reported once,
          when it ended; failures are reported one by one
        - \c "failures": only threads that ended with an exception, were interrupted or failed to start, and
          errors in a thread's cleanup
        - \c "off": nothing

        Events other than thread events produce no notices.

        @param events the events, in the order they were delivered
        @param level the level of the notices

        @return the notices, one line each

        @par Example:
        @code{.py}
foreach string line in (QoreRepl::formatThreadNotices(events, "summary")) {
    printf("%s\n", line);
}
        @endcode

        @throw REPL-ERROR the level is not valid
    */
    static list<string> formatThreadNotices(list<hash<ReplEvent>> events, string level = DefaultThreadNoticeLevel) {
        return ReplThreadNoticeFormatter::format(events, level);
    }

    #! Returns the list of the threads running the Program's code, for /threads
    /** The threads are those that block parsing (see @ref Qore::Program::getThreadList() "Program::getThreadList()");
        background threads started by the session's code are listed with how long they have run, the thread that
        started them and whether cancellation was requested
    */
    private string formatThreadList() {
        list<int> tids = pgm.getThreadList();
        if (!tids) {
            return "No running threads in this Program";
        }
        hash<string, hash<ProgramThreadInfo>> bg;
        try {
            bg = map {$1.tid: $1}, getBackgroundThreads();
        } catch (hash<ExceptionInfo> ex) {
            # the session has been closed; the threads are listed without their details
        }
        date now = now_us();
        list<string> lines = (sprintf("%-7s %-9s %-16s %s", "TID", "Running", "Name", "Notes"),);
        foreach int tid in (tids) {
            *hash<ProgramThreadInfo> t = bg{tid};
            if (t) {
                list<string> notes();
                if (t.parent_thread_id) {
                    notes += sprintf("started by thread %d", t.parent_tid);
                }
                if (t.cancel_requested) {
                    notes += "cancellation requested";
                }
                lines += trim(sprintf("%-7d %-9s %-16s %s", tid, ReplThreadNoticeFormatter::formatDuration(
                    (now - t.start).durationMicroseconds()), t.name, notes.join("; ")));
            } else {
                lines += sprintf("%-7d %-9s %-16s %s", tid, "-", get_thread_name(tid) ?? "(unnamed)",
                    "calling the Program's code");
            }
        }
        return lines.join("\n");
    }

    #! Returns True if filesystem access is restricted by parse options
    private bool isFilesystemRestricted() {
        return (pgm.getParseOptions() & PO_NO_FILESYSTEM) != 0;
    }

    #! Returns True if external information (the current working directory, the environment) may not be shown
    /** True if the REPL's Program is restricted from external information or the code that calls the REPL may not
        read it (qore#7586)
    */
    private bool isExternalInfoRestricted() {
        return (pgm.getParseOptions() & PO_NO_EXTERNAL_INFO) != 0 || !SandboxManager::callerMayReadExternalInfo();
    }

    #! Keywords that indicate the code is a statement, not a pure expression
    const StatementKeywords = {
        # Declarations
        "our": True,
        "my": True,
        "const": True,
        "class": True,
        "sub": True,
        "namespace": True,
        "hashdecl": True,
        "public": True,
        "private": True,
        "static": True,
        "abstract": True,
        "final": True,
        "synchronized": True,
        "deprecated": True,
        "@override": True,
        "module": True,
        # Type declarations (used in typed function/variable declarations)
        "int": True,
        "float": True,
        "number": True,
        "string": True,
        "bool": True,
        "date": True,
        "binary": True,
        "hash": True,
        "list": True,
        "object": True,
        "auto": True,
        "any": True,
        "nothing": True,
        "softint": True,
        "softfloat": True,
        "softnumber": True,
        "softstring": True,
        "softbool": True,
        "softdate": True,
        "softlist": True,
        "timeout": True,
        "code": True,
        "reference": True,
        "data": True,
        # Control flow
        "if": True,
        "while": True,
        "do": True,
        "for": True,
        "foreach": True,
        "switch": True,
        "try": True,
        "throw": True,
        "rethrow": True,
        "return": True,
        "break": True,
        "continue": True,
        "thread_exit": True,
        # Context statements
        "context": True,
        "summarize": True,
        "subcontext": True,
        # On-block statements
        "on_exit": True,
        "on_error": True,
        "on_success": True,
        # Other
        "delete": True,
        "background": True,
    };

    #! Wraps pure expressions in return() so their value is displayed
    /** This method detects if the code is a pure expression (vs a statement)
        and wraps it in "return (...);" so the REPL can display the result.

        @param code The code to potentially wrap (already terminated with ;)
        @return The wrapped code if it's a pure expression, otherwise unchanged

        @par Examples
        - "1 + 1;" -> "return (1 + 1);"
        - "myFunc();" -> "return (myFunc());"
        - "our int x = 5;" -> "our int x = 5;" (unchanged - declaration)
        - "if (True) { }" -> "if (True) { }" (unchanged - control flow)
    */
    private string wrapExpressionIfNeeded(string code) {
        string trimmed = trim(code);

        # Empty or just semicolon
        if (trimmed == "" || trimmed == ";") {
            return code;
        }

        # Multi-statement code (contains ; before the end) - don't wrap
        # This is a simple heuristic; we look for ; not at the end
        string without_trailing = trimmed;
        if (without_trailing.endsWith(";")) {
            without_trailing = without_trailing.substr(0, without_trailing.length() - 1);
        }
        if (without_trailing =~ /;/) {
            return code;
        }

        # Check if it starts with a statement keyword
        # Extract the first word (identifier) from the code
        *list<*string> match = (trimmed =~ x/^([a-zA-Z_][a-zA-Z0-9_]*)/);
        if (match && StatementKeywords{match[0]}) {
            return code;
        }

        # Check for block statements (starts with {)
        if (trimmed =~ /^\{/) {
            return code;
        }

        # It looks like a pure expression - mark it for special handling
        # We return a special marker that eval() will detect
        string expr = without_trailing;
        return sprintf("__REPL_EXPR__:%s", expr);
    }

    #! Evaluates input and returns the result
    /** @param input The code to evaluate

        @return A hash with the result:
        - \c value: The result value (if successful)
        - \c error: Exception info hash (if an error occurred)
        - \c exit: True if the user requested exit
        - Returns NOTHING if more input is needed (multi-line)

        @par Example
        @code{.py}
*hash<auto> result = repl.eval("1 + 1");
if (!exists result) {
    # Need more input
} else if (result.exit) {
    # User wants to exit
} else if (result.error) {
    # Handle error
} else {
    # Use result.value
}
        @endcode
    */
    *hash<auto> eval(string input) {
        # Only new requests interpret history shortcuts; continuation lines are literal Qore source.
        if (!needsMoreInput() && input.size() >= 2 && input[0] == "!") {
            input = qhistory.expand(input) ?? input;
        }
        hash<ReplRequestInfo> request = inspectRequest(input);
        # Reject before changing history or the multi-line buffer. Embedders can wait and retry the exact request.
        if (request.requires_idle && pgm.getThreadCount()) {
            return {"error": <ExceptionInfo>{"err": "REPL-THREADS-ACTIVE",
                "desc": "Running threads prevent parsing or resetting this Program. Wait, cancel this request, "
                    "or use /cancel all to request thread termination.", "arg": pgm.getThreadList()}};
        }
        # Commands are available only at the primary prompt, never inside unfinished source.
        if (request.command) {
            input = trim(input);
            # Add command to history
            history += input;
            qhistory.add(input);
            if (request.requires_idle) {
                # the command runs code in the Program, or replaces it
                dispatcher.pushSessionEvent("eval-started", input);
                on_exit dispatcher.pushSessionEvent("eval-finished", input);
                return processCommand(input);
            }
            return processCommand(input);
        }

        # Accumulate input
        if (pending_input.length()) {
            pending_input += "\n" + input;
        } else {
            pending_input = input;
        }

        # Check if input is complete
        if (!isComplete(pending_input)) {
            # Calculate indent level for the next continuation line
            pending_indent_level = QoreCodeFormat::CodeFormatter::calculateIndentLevel(pending_input);
            return NOTHING;
        }

        # Get the complete input and reset
        string code = pending_input;
        pending_input = "";
        pending_indent_level = 0;

        # Add to history
        history += code;
        qhistory.add(code);

        # Empty input
        if (trim(code) == "") {
            return {"value": NOTHING};
        }

        # the session's code runs in the Program from here on (foreground evaluation)
        dispatcher.pushSessionEvent("eval-started", code);
        on_exit dispatcher.pushSessionEvent("eval-finished", code);

        # Ensure code ends with proper terminator to avoid parse errors
        # that would roll back program state. We add a semicolon proactively
        # for expressions that don't already have a terminator.
        code = ensureTerminated(code);

        # Auto-promote variable declarations to global scope so they persist
        code = autoPromoteToGlobal(code);

        # Try to detect pure expressions so their value is displayed
        # This makes the REPL more intuitive - "1 + 1" will show "=> 2"
        string wrapped_code = wrapExpressionIfNeeded(code);

        # Generate unique label
        string label = sprintf("<repl:%d>", ++eval_counter);

        # Check if this is a pure expression (marked by wrapExpressionIfNeeded)
        bool is_expression = False;
        string expr_func_name = "";
        if (wrapped_code =~ /^__REPL_EXPR__:/) {
            is_expression = True;
            # Extract the expression (everything after the marker)
            string expr = wrapped_code.substr(14);  # len("__REPL_EXPR__:") = 14
            expr_func_name = sprintf("__repl_expr_%d__", eval_counter);
            # Create a temporary function that returns the expression value
            wrapped_code = sprintf("auto sub %s() { return (%s); }", expr_func_name, expr);
        }

        # Parse the code - use parse() which combines parsePending + parseCommit
        # Note: With PO_ALLOW_REPARSE, parse failures perform atomic rollback that
        # preserves previously committed program state (variables, functions, classes).
        # The ensureTerminated() call above helps avoid common parse errors like
        # "unexpected end of file" when users enter expressions without a trailing semicolon.
        #
        # For expression evaluation: if parsing as a function fails, fall back to
        # treating it as a regular statement
        try {
            pgm.parse(wrapped_code, label);
        } catch (hash<ExceptionInfo> ex) {
            # If expression wrapping failed, try original code
            if (is_expression) {
                is_expression = False;
                try {
                    pgm.parse(code, label);
                } catch (hash<ExceptionInfo> ex2) {
                    return {"error": ex2};
                }
            } else {
                return {"error": ex};
            }
        }

        # Execute with optional timing
        try {
            date start;
            if (show_timing) {
                start = now_us();
            }

            # Run the program to register any new definitions
            runInput();

            # If this was an expression, call the temporary function to get the result
            auto result;
            if (is_expression) {
                result = pgm.callFunction(expr_func_name);
            }

            if (show_timing) {
                date elapsed = now_us() - start;
                return {"value": result, "timing": elapsed, "is_eval": True};
            }
            return {"value": result, "is_eval": True};
        } catch (hash<ExceptionInfo> ex) {
            return {"error": ex};
        }
    }

    #! Ensures code ends with a proper statement terminator
    /** Adds a semicolon to code that doesn't end with a terminator character.
        This prevents parse errors like "unexpected end of file" that would
        roll back program state.

        @param code The code to check
        @return The code with terminator added if needed
    */
    private string ensureTerminated(string code) {
        string trimmed = rtrim(code);
        if (trimmed.length() == 0) {
            return code;
        }

        string last = trimmed[trimmed.length() - 1];
        # These characters indicate the code is already properly terminated
        if (last == ";" || last == "}") {
            return code;
        }

        # Add semicolon for expressions and statements without terminator
        return trimmed + ";";
    }

    #! Type keywords that indicate a typed variable declaration
    const TypeKeywords = {
        "int": True,
        "float": True,
        "number": True,
        "string": True,
        "bool": True,
        "date": True,
        "binary": True,
        "hash": True,
        "list": True,
        "object": True,
        "auto": True,
        "any": True,
        "nothing": True,
        "softint": True,
        "softfloat": True,
        "softnumber": True,
        "softstring": True,
        "softbool": True,
        "softdate": True,
        "softlist": True,
        "timeout": True,
        "code": True,
        "reference": True,
        "data": True,
    };

    #! Auto-promotes bare variable declarations to global scope
    /** Detects patterns like "Type varName ..." and prepends "our " so the variable
        persists across REPL evaluations. Without this, typed variable declarations
        like "Mutex m()" or "int x = 1" would be local to the parse unit and lost.

        @param code The code to check (already terminated with ;)
        @return The code with "our " prepended if it's a variable declaration

        @par Detection rules
        - Skip if already has "our" or "my" prefix
        - Extract first word (ignoring leading * for nullable types)
        - Check if it's a known type keyword or starts with uppercase (class name)
        - Verify the next identifier starts lowercase (variable name)
        - Pattern: [*]Type[&lt;params&gt;] varName [= | ( | ;]
    */
    private string autoPromoteToGlobal(string code) {
        string trimmed = ltrim(code);

        # Skip if empty or already has scope qualifier
        if (trimmed.length() == 0) {
            return code;
        }

        # Check first word - skip if already scoped
        *list<*string> first_match = (trimmed =~ x/^([a-zA-Z_][a-zA-Z0-9_]*)/);
        if (first_match) {
            string first_word = first_match[0];
            if (first_word == "our" || first_word == "my") {
                return code;
            }
        }

        # Match pattern: [*]TypeName[<...>] varName
        # The type can be a keyword (int, string, etc.) or start uppercase (class name)
        # Allow leading * for nullable types
        *list<*string> match = (trimmed =~ x/^\*?([a-zA-Z_][a-zA-Z0-9_]*)\s*(<[^>]*>)?\s+([a-zA-Z_][a-zA-Z0-9_]*)/);
        if (!match) {
            return code;
        }

        string type_name = match[0];
        string var_name = match[2];

        # Check if the first identifier is a type
        bool is_type = TypeKeywords{type_name} ?? False;
        if (!is_type) {
            # Class names start with uppercase
            if (type_name[0] >= "A" && type_name[0] <= "Z") {
                is_type = True;
            }
        }

        if (!is_type) {
            return code;
        }

        # Variable name should start with lowercase or underscore (not another type/class)
        if (var_name[0] >= "A" && var_name[0] <= "Z") {
            return code;
        }

        # Don't promote if the "variable name" is actually a keyword (e.g., "int sub foo()")
        if (StatementKeywords{var_name}) {
            return code;
        }

        # This looks like a variable declaration - promote to global
        # Ensure it ends with ; since declarations always need a terminator
        # (ensureTerminated may have skipped it for code ending with "}")
        string promoted = "our " + code;
        string trimmed_end = rtrim(promoted);
        if (!trimmed_end.endsWith(";")) {
            promoted = trimmed_end + ";";
        }
        return promoted;
    }

    #! Returns True if the REPL is waiting for more input
    bool needsMoreInput() {
        return pending_input.length() > 0;
    }

    #! Returns the current prompt string
    /** @return DefaultPrompt for new input, ContinuationPrompt for multi-line
    */
    string getPrompt() {
        return needsMoreInput() ? ContinuationPrompt : DefaultPrompt;
    }

    #! Cancels unfinished source and returns to the primary prompt without resetting the Program
    /** Call this method to cancel multiline input before submitting a slash command.
        @note Interactive frontends bind this action to Ctrl+C. */
    reset() {
        pending_input = "";
        pending_indent_level = 0;
    }

    #! Returns the underlying Program instance
    /** Useful for inspection or advanced manipulation
    */
    Program getProgram() {
        return pgm;
    }

    /** Classifies input without parsing or changing session state.
        @param input source or command @return command metadata; ambiguous commands are left for eval() to report
        @note While needsMoreInput() is true, every input is source. Code execution and /load, /reset, /type
        require an idle Program. Native parsing retains its own guard.
    */
    hash<ReplRequestInfo> inspectRequest(string input) {
        if (needsMoreInput()) { return <ReplRequestInfo>{"requires_idle": True}; }
        input = trim(input);
        if (input.size() >= 2 && input[0] == "!") { input = qhistory.expand(input) ?? input; }
        if (!input.startsWith("/")) { return <ReplRequestInfo>{"requires_idle": !!input}; }
        string command = input.split(" ")[0].lwr();
        *hash<auto> resolved = resolveCommandAbbreviation(command);
        if (resolved.error) { return <ReplRequestInfo>{"command": command}; }
        command = resolved.command ?? command;
        return <ReplRequestInfo>{"command": command, "requires_idle": inlist(command, ("/reset", "/load", "/type")),
            "help": command == "/help" || command == "/?"};
    }

    /** Requests cooperative cancellation of this session's current threads.
        @param reason explanation delivered to workers @return number of requests delivered
        @note Completion is separate: use getProgram().waitForThreads() from a worker and deliver an idle event.
    */
    int cancelThreads(string reason = "REPL requested thread termination") [dom=THREAD_CONTROL,EMBEDDED_LOGIC] {
        return pgm.cancelThreads(reason);
    }

    #! Returns the current indent level for continuation lines
    /** This is useful for WebSocket/action clients that need to know the
        indent level to provide auto-indentation on the client side.

        @return The indent level (number of indent steps) for the next line,
            or 0 if not in multi-line mode
    */
    int getIndentLevel() {
        return pending_indent_level;
    }

    #! Formats a value for display
    /** @param val The value to format
        @return A string representation suitable for REPL output
    */
    static string formatValue(auto val) {
        switch (val.typeCode()) {
            case NT_NOTHING:
                return "";
            case NT_STRING:
                return val;
            case NT_HASH:
            case NT_LIST:
                return sprintf("%Y", val);
            default:
                return sprintf("%y", val);
        }
    }

    #! Formats an exception for display
    /** @param ex The exception info hash
        @return A formatted error message
    */
    static string formatError(hash<ExceptionInfo> ex) {
        string msg = sprintf("%s: %s", ex.err, ex.desc);
        if (ex.arg) {
            msg += sprintf(" (%y)", ex.arg);
        }
        return msg;
    }

    #! Pads a colored string to a visible width
    private string padColored(string text, string visible_text, int width) {
        int padding = width - visible_text.length();
        if (padding > 0) {
            return text + strmul(" ", padding);
        }
        return text;
    }

    #! Formats a help line with proper alignment
    private string helpLine(string cmd, string desc, int width = 18) {
        return sprintf("  %s %s\n", padColored(color.value(cmd), cmd, width), desc);
    }

    #! Returns help text for special commands
    /** @param keyboard include linenoise shortcuts; other frontends supply their own
        @return command reference, including aliases and Program-scoped thread commands */
    string getHelpText(bool keyboard = True) {
        string help = sprintf("%s\n", color.key("Commands:"));
        help += helpLine("/help", "Show this help (also /?)");
        help += helpLine("/quit", "Exit the REPL (also /exit, /q)");
        help += helpLine("/version", "Show QoreRepl and Qore version");
        help += sprintf("\n%s\n", color.key("Session:"));
        help += helpLine("/reset", "Reset the Program state");
        help += helpLine("/clear", "Reset input state at the primary prompt");
        help += helpLine("/history", "Show command history");
        help += helpLine("/timing", "Toggle execution timing display");
        help += sprintf("\n%s\n", color.key("Threads (current Program only):"));
        help += helpLine("/threads", "List running thread IDs and names");
        help += helpLine("/cancel <tid|all>", "Request cooperative thread termination");
        help += helpLine("/join <tid|all>", "Wait for threads to leave the Program");
        help += helpLine("/notify [level]", "Show or set thread notices: " + ThreadNoticeLevels.join(", "));
        help += "Parsing, /type, /load and /reset require an idle Program.\n";
        help += sprintf("\n%s\n", color.key("Introspection:"));
        help += helpLine("/vars", "List global variables");
        help += helpLine("/functions", "List user-defined functions (also /funcs)");
        help += helpLine("/classes", "List user-defined classes");
        help += helpLine("/constants", "List user-defined constants (also /consts)");
        help += helpLine("/namespaces", "List namespaces (also /ns)");
        help += helpLine("/modules", "List loaded modules");
        help += helpLine("/type <expr>", "Show the type of an expression");
        help += helpLine("/describe <name>", "Describe a symbol (class, function, namespace, enum, constant, hashdecl)");
        help += sprintf("\n%s\n", color.key("Files:"));
        help += helpLine("/load <file>", "Load and execute a file");
        help += helpLine("/save <file>", "Save session history to a file");
        help += helpLine("/pwd", "Show current working directory");
        help += helpLine("/cd <dir>", "Change working directory");
        help += "\nQore expressions and statements are evaluated directly.\n";
        help += sprintf("Multi-line input is supported - the prompt changes to '%s' when more input is needed.\n",
            color.value("    >"));
        help += "Continuation lines are Qore source, including /commands and history shortcuts.\n"
            "Cancel unfinished input before using commands at the qore> prompt.\n";
        if (!keyboard) { return help; }
        help += sprintf("\n%s\n", color.key("Keyboard shortcuts (linenoise):"));
        help += helpLine("Up/Down", "Navigate history");
        help += helpLine("Ctrl+R", "Reverse search history");
        help += helpLine("Tab", "Complete commands, keywords, symbols, and members");
        help += helpLine("Ctrl+C", "Cancel current input / exit");
        return help;
    }

    #! Resolves abbreviated commands to their full form
    /** @param command The command to resolve (e.g., "/desc", "/cl")
        @return A hash with either:
            - "command": the resolved full command if unambiguous
            - "error": an error hash if ambiguous or nothing if no resolution needed
    */
    private *hash<auto> resolveCommandAbbreviation(string command) {
        # Check if it's already a known command (exact match in ReplCommands)
        if (inlist(command, ReplCommands)) {
            return NOTHING;
        }

        # Must start with / to be a command abbreviation
        if (!command.startsWith("/")) {
            return NOTHING;
        }

        # Find all canonical commands that start with this prefix
        list<string> matches = ();
        foreach string canonical in (CanonicalCommands) {
            if (canonical.equalPartial(command)) {
                matches += canonical;
            }
        }

        if (matches.size() == 0) {
            # No matches - let the switch handle the "unknown command" error
            return NOTHING;
        }

        if (matches.size() == 1) {
            # Unambiguous match
            return {"command": matches[0]};
        }

        # Ambiguous - multiple matches
        string msg = sprintf("Ambiguous command '%s'. Did you mean: %s?", command, matches.join(", "));
        return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": msg}};
    }

    #! Processes special commands starting with /
    private *hash<auto> processCommand(string cmd) {
        # Parse command and arguments
        list<string> parts = cmd.split(" ");
        string command = parts[0].lwr();
        list<string> args = parts.size() > 1 ? parts[1..] : ();

        # Try to resolve abbreviated commands
        *hash<auto> resolved = resolveCommandAbbreviation(command);
        if (resolved.error) {
            return resolved;
        }
        if (resolved.command) {
            command = resolved.command;
        }

        switch (command) {
            case "/help":
            case "/?":
                return {"value": getHelpText(), "help": True};

            case "/threads":
                if (args.size()) { return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "Usage: /threads"}}; }
                return {"value": formatThreadList()};

            case "/notify":
                if (args.size() > 1) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "Usage: /notify [" +
                        ThreadNoticeLevels.join("|") + "]"}};
                }
                if (args) {
                    try {
                        setThreadNoticeLevel(args[0].lwr());
                    } catch (hash<ExceptionInfo> ex) {
                        return {"error": ex};
                    }
                }
                return {"value": "Thread notices: " + thread_notice_level};

            case "/cancel":
            case "/join":
                if (args.size() != 1 || (args[0] != "all" && !(args[0] =~ /^[1-9][0-9]*$/))) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "Usage: " + command + " <tid|all>"}};
                }
                if (args[0] == "all") {
                    if (command == "/cancel") { return {"value": sprintf("Cancellation requested for %d thread(s)", cancelThreads())}; }
                    pgm.waitForThreads();
                } else {
                    int tid = int(args[0]);
                    if (string(tid) != args[0]) {
                        return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "Thread ID is out of range"}};
                    }
                    if (!inlist(tid, pgm.getThreadList())) {
                        return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "Thread is not active in this Program"}};
                    }
                    if (command == "/cancel") {
                        return {"value": pgm.cancelThread(tid, "REPL /cancel") ? "Cancellation requested" : "Thread already finished"};
                    }
                    pgm.waitForThread(tid);
                }
                return {"value": "Requested threads have left the Program"};

            case "/quit":
            case "/exit":
            case "/q":
                return ReplExit;

            case "/version":
                return {"value": sprintf("QoreRepl %s (Qore %s)", ::QoreRepl::Version, Qore::VersionString)};

            case "/reset": {
                # the REPL keeps its Program if the new one cannot be made; the error is the command's result, also
                # an exception of the program_factory option
                Program new_pgm;
                try {
                    new_pgm = newProgramForReset();
                } catch (hash<ExceptionInfo> ex) {
                    return {"error": ex};
                }
                pgm = new_pgm;
                dispatcher.setProgram(pgm);
                eval_counter = 0;
                reset();
                return {"value": "Program state reset"};
            }

            case "/clear":
                reset();
                return {"value": "Pending input cleared"};

            case "/vars":
                return {"value": formatGlobalVars()};

            case "/functions":
            case "/funcs":
                return {"value": formatFunctions()};

            case "/classes":
                return {"value": formatClasses()};

            case "/constants":
            case "/consts":
                return {"value": formatConstants()};

            case "/namespaces":
            case "/ns":
                return {"value": formatNamespaces()};

            case "/modules":
                return {"value": formatModules()};

            case "/type":
                if (!args.size()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/type requires an expression"}};
                }
                return getExpressionType(args.join(" "));

            case "/describe":
                if (!args.size()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/describe requires a name"}};
                }
                # Join args to support namespace-qualified names like "Qore::File" typed with spaces
                string name = args.size() == 1 ? args[0] : args.join("");
                return describeSymbol(name);

            case "/history":
                return {"value": formatHistory()};

            case "/timing":
                show_timing = !show_timing;
                return {"value": sprintf("Timing display %s", show_timing ? "enabled" : "disabled")};

            case "/load":
                if (isFilesystemRestricted()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/load is disabled: filesystem access is restricted (PO_NO_FILESYSTEM)"}};
                }
                if (!args.size()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/load requires a filename"}};
                }
                # Join args to support paths with spaces
                return loadFile(args.join(" "));

            case "/save":
                if (isFilesystemRestricted()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/save is disabled: filesystem access is restricted (PO_NO_FILESYSTEM)"}};
                }
                if (!args.size()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/save requires a filename"}};
                }
                # Join args to support paths with spaces
                return saveHistory(args.join(" "));

            case "/pwd":
                if (isFilesystemRestricted()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/pwd is disabled: filesystem access is restricted (PO_NO_FILESYSTEM)"}};
                }
                # the current working directory is external information (qore#7586)
                if (isExternalInfoRestricted()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/pwd is disabled: external "
                        "information is restricted (PO_NO_EXTERNAL_INFO)"}};
                }
                return {"value": getcwd()};

            case "/cd":
                if (isFilesystemRestricted()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/cd is disabled: filesystem access is restricted (PO_NO_FILESYSTEM)"}};
                }
                if (!args.size()) {
                    return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": "/cd requires a directory"}};
                }
                # Join args to support paths with spaces; a caller restricted from the domains of the working
                # directory is refused when changeDirectory() is entered, before the directory is changed, and gets
                # the error as the other commands do
                try {
                    return changeDirectory(args.join(" "));
                } catch (hash<ExceptionInfo> ex) {
                    return {"error": ex};
                }

            default:
                return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": sprintf("Unknown command: %s (try /help)", command)}};
        }
    }

    #! Formats global variables for display
    private string formatGlobalVars() {
        hash<auto> vars = pgm.getGlobalVars();
        if (!vars) {
            return "No global variables defined";
        }
        # Filter out system variables (Qore::*)
        hash<auto> user_vars = {};
        foreach string name in (keys vars) {
            if (name !~ /^Qore::/) {
                user_vars{name} = vars{name};
            }
        }
        if (!user_vars) {
            return "No user-defined global variables";
        }
        string result = sprintf("%s\n", color.key("Global variables:"));
        foreach string name in (keys user_vars) {
            result += sprintf("  %s = %s\n", color.value(name), formatValue(user_vars{name}));
        }
        return result;
    }

    #! Runs the code of the last input or file
    /** The code of an input is one unit: when one of its statements raises an exception, the statements after it are
        skipped, and the run of the next input does not execute them (Program::skipPendingStatements())
    */
    private runInput() {
        try {
            pgm.run();
        } catch (hash<ExceptionInfo> ex) {
            # the exception of the input is the one reported, also if skipping raises one
            try {
                pgm.skipPendingStatements();
            } catch (hash<ExceptionInfo> ex2) {
            }
            rethrow;
        }
    }

    #! Loads and executes a file
    /** @param filename The file path to load
        @return A result hash with either 'value' (success message) or 'error' (exception info)

        @note Parsing is only allowed when there are no active background threads
        in the Program. If threads are active, an error is returned.
    */
    private *hash<auto> loadFile(string filename) {
        try {
            # Check for active threads before parsing
            if (pgm.getThreadCount() > 0) {
                return {"error": <ExceptionInfo>{
                    "err": "REPL-ERROR",
                    "desc": "Cannot load file while background threads are active. Wait for threads to complete first.",
                }};
            }
            string code = binary_to_string(ReadOnlyFile::readBinaryFile(filename), "UTF-8");
            pgm.parse(code, filename);
            runInput();
            return {"value": sprintf("Loaded: %s", filename)};
        } catch (hash<ExceptionInfo> ex) {
            return {"error": ex};
        }
    }

    #! Checks if the input is syntactically complete
    /** This is a heuristic check that tracks brace/bracket/paren depth
        and string state to determine if more input is needed.

        @param code The accumulated code to check
        @return True if the code appears complete, False if more input is needed
    */
    private bool isComplete(string code) {
        int braces = 0;     # { }
        int brackets = 0;   # [ ]
        int parens = 0;     # ( )
        bool in_string = False;
        bool in_regex = False;
        string string_char;
        bool escape_next = False;

        for (int i = 0; i < code.length(); i++) {
            string c = code[i];

            # Handle escape sequences
            if (escape_next) {
                escape_next = False;
                continue;
            }

            if (c == "\\") {
                escape_next = True;
                continue;
            }

            # Inside string
            if (in_string) {
                if (c == string_char) {
                    in_string = False;
                }
                continue;
            }

            # Inside regex
            if (in_regex) {
                if (c == "/") {
                    in_regex = False;
                }
                continue;
            }

            # Check for comments - skip to end of line
            if (c == "#") {
                # Find end of line
                int eol = code.find("\n", i);
                if (eol < 0) {
                    break;
                }
                i = eol;
                continue;
            }

            # Check for string start
            if (c == '"' || c == "'") {
                in_string = True;
                string_char = c;
                continue;
            }

            # Track depth
            switch (c) {
                case "{": braces++; break;
                case "}": braces--; break;
                case "[": brackets++; break;
                case "]": brackets--; break;
                case "(": parens++; break;
                case ")": parens--; break;
            }
        }

        # Incomplete if any depth is positive or still in string
        if (braces > 0 || brackets > 0 || parens > 0 || in_string) {
            return False;
        }

        # Check for trailing operators that suggest continuation
        # These operators at the end of a line typically indicate the expression continues
        # on the next line. This list covers:
        #   - comma (,): list/argument continuation
        #   - arithmetic (+, -, *, /): binary operators
        #   - member access (.): object member continuation
        #   - assignment (=): right-hand side expected
        #   - line continuation (\): explicit continuation
        #   - bitwise operators (&, |, ^): often split across lines in complex expressions
        #   - ternary operator (?): right-hand side expected
        # Operators NOT included (these typically end expressions):
        #   - semicolon (;): statement terminator
        #   - closing brackets/parens (], )): end of expression
        #   - increment/decrement (++, --): unary postfix, usually end expressions
        # Note: Two-character operators like && and || are not detected by single-char check,
        # but the component chars (& and |) will trigger continuation when they appear alone.
        string trimmed = rtrim(code);
        if (trimmed.length() > 0) {
            string last = trimmed[trimmed.length() - 1];
            if (last == "," || last == "+" || last == "-" || last == "*" ||
                last == "/" || last == "." || last == "=" || last == "\\" ||
                last == "&" || last == "|" || last == "^" || last == "?") {
                return False;
            }
        }

        return True;
    }

    #! Formats user-defined functions for display
    private string formatFunctions() {
        *list<string> funcs = pgm.getUserFunctionList();
        if (!funcs) {
            return "No user-defined functions";
        }
        string result = sprintf("%s\n", color.key("User-defined functions:"));
        foreach string name in (funcs) {
            result += sprintf("  %s()\n", color.value(name));
        }
        return result;
    }

    #! Formats user-defined classes for display
    private string formatClasses() {
        Reflection::Namespace root = Reflection::Namespace::forName(pgm, "::");
        list<Reflection::Class> classes = root.getClasses();
        # Filter to user-defined classes (no module name)
        list<string> user_classes = ();
        foreach Reflection::Class cls in (classes) {
            if (!cls.getModuleName()) {
                user_classes += cls.getName();
            }
        }
        if (!user_classes) {
            return "No user-defined classes";
        }
        string result = sprintf("%s\n", color.key("User-defined classes:"));
        foreach string name in (user_classes) {
            result += sprintf("  %s\n", color.type(name));
        }
        return result;
    }

    #! Formats user-defined constants for display
    private string formatConstants() {
        Reflection::Namespace root = Reflection::Namespace::forName(pgm, "::");
        list<Reflection::Constant> constants = root.getConstants();
        # Filter to user-defined constants (no module name)
        list<string> user_consts = ();
        foreach Reflection::Constant c in (constants) {
            if (!c.getModuleName()) {
                user_consts += c.getName();
            }
        }
        if (!user_consts) {
            return "No user-defined constants";
        }
        string result = sprintf("%s\n", color.key("User-defined constants:"));
        foreach string name in (user_consts) {
            result += sprintf("  %s\n", color.value(name));
        }
        return result;
    }

    #! Formats namespaces for display
    private string formatNamespaces() {
        Reflection::Namespace root = Reflection::Namespace::forName(pgm, "::");
        list<Reflection::Namespace> namespaces = root.getNamespaces();
        if (!namespaces) {
            return "No namespaces defined (only root ::)";
        }
        string result = sprintf("%s\n", color.key("Namespaces:"));
        foreach Reflection::Namespace ns in (namespaces) {
            result += sprintf("  %s\n", color.type(ns.getPathName()));
        }
        return result;
    }

    #! Formats loaded modules for display
    private string formatModules() {
        *list<string> features = pgm.getFeatureList();
        if (!features) {
            return "No modules loaded";
        }
        string result = sprintf("%s\n", color.key("Loaded modules:"));
        foreach string name in (features) {
            result += sprintf("  %s\n", name);
        }
        return result;
    }

    #! Gets the type of an expression
    private *hash<auto> getExpressionType(string expr) {
        # Parse and evaluate to get the type
        # Use a unique variable name for each invocation to avoid conflicts
        try {
            string var_name = sprintf("__type_var_%d__", ++eval_counter);
            string code = sprintf("our auto %s = (%s);", var_name, expr);
            string label = sprintf("<type:%d>", eval_counter);
            pgm.parse(code, label);
            runInput();
            auto result = pgm.getGlobalVariable(var_name);
            # Use Reflection to get the full type name (e.g., hash<StatInfo> instead of just hash)
            Reflection::Type t = Reflection::Type::getType(result);
            string type_name = t.getName();
            return {"value": sprintf("%s %s", color.key("Type:"), color.type(type_name))};
        } catch (hash<ExceptionInfo> ex) {
            return {"error": ex};
        }
    }

    #! Describes a symbol (class, function, or namespace)
    private *hash<auto> describeSymbol(string name) {
        # Check for hash<TypeName> or *hash<TypeName> syntax
        *list<*string> match = (name =~ x/^\*?hash<([^>]+)>$/);
        if (match) {
            name = match[0];
        }

        # Try as a hashdecl first (try standard library, then REPL program)
        try {
            Reflection::TypedHash th = Reflection::TypedHash::forName(name);
            return {"value": formatHashdeclDescription(th)};
        } catch () {
            try {
                Reflection::TypedHash th = Reflection::TypedHash::forName(pgm, name);
                return {"value": formatHashdeclDescription(th)};
            } catch () {
                # Not a hashdecl, continue
            }
        }

        # Try as a class (try standard library, then REPL program)
        try {
            Reflection::Class cls = Reflection::Class::forName(name);
            return {"value": formatClassDescription(cls)};
        } catch () {
            try {
                Reflection::Class cls = Reflection::Class::forName(pgm, name);
                return {"value": formatClassDescription(cls)};
            } catch () {
                # Not a class, continue
            }
        }

        # Try as a function (try standard library, then REPL program)
        try {
            Reflection::Function func = Reflection::Function::forName(name);
            return {"value": formatFunctionDescription(func)};
        } catch () {
            try {
                Reflection::Function func = Reflection::Function::forName(pgm, name);
                return {"value": formatFunctionDescription(func)};
            } catch () {
                # Not a function, continue
            }
        }

        # Try as a constant (try standard library, then REPL program)
        try {
            Reflection::Constant c = Reflection::Constant::forName(name);
            return {"value": formatConstantDescription(c)};
        } catch () {
            try {
                Reflection::Constant c = Reflection::Constant::forName(pgm, name);
                return {"value": formatConstantDescription(c)};
            } catch () {
                # Not a constant, continue
            }
        }

        # Try as an enum (try standard library, then REPL program)
        # Note: Check enums BEFORE namespaces since enums are more specific
        try {
            Reflection::Enum en = Reflection::Enum::forName(name);
            return {"value": formatEnumDescription(en)};
        } catch () {
            try {
                Reflection::Enum en = Reflection::Enum::forName(pgm, name);
                return {"value": formatEnumDescription(en)};
            } catch () {
                # Not an enum, continue
            }
        }

        # Try as a namespace (try standard library, then REPL program)
        try {
            Reflection::Namespace ns = Reflection::Namespace::forName(name);
            return {"value": formatNamespaceDescription(ns)};
        } catch () {
            try {
                Reflection::Namespace ns = Reflection::Namespace::forName(pgm, name);
                return {"value": formatNamespaceDescription(ns)};
            } catch () {
                # Not a namespace either
            }
        }

        return {"error": <ExceptionInfo>{"err": "REPL-ERROR", "desc": sprintf("Symbol not found: %s", name)}};
    }

    #! Formats a hashdecl description
    private string formatHashdeclDescription(Reflection::TypedHash th) {
        string result = sprintf("%s %s\n", color.key("Hashdecl:"), color.type(th.getName()));

        *string mod = th.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        # Show members
        list<Reflection::TypedHashMember> members = th.getMembers();
        if (members) {
            result += sprintf("  %s\n", color.key("Members:"));
            foreach Reflection::TypedHashMember m in (members) {
                Reflection::Type t = m.getType();
                string line = sprintf("%s %s", color.type(t.getName()), m.getName());
                # Add default value if present
                auto def = m.getDefaultValue();
                if (exists def) {
                    line += sprintf(" = %s", color.value(formatValue(def)));
                }
                result += sprintf("    %s\n", line);
            }
        }

        return result;
    }

    #! Formats an enum description
    private string formatEnumDescription(Reflection::Enum en) {
        string result = sprintf("%s %s\n", color.key("Enum:"), color.type(en.getName()));

        *string mod = en.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        # Show base type
        Reflection::Type baseType = en.getBaseType();
        result += sprintf("  %s %s\n", color.key("Base type:"), color.type(baseType.getName()));

        # Show all values
        list<Reflection::EnumMember> members = en.getMembers();
        if (members) {
            result += sprintf("  %s\n", color.key("Values:"));
            foreach Reflection::EnumMember m in (members) {
                auto val = m.getValue();
                result += sprintf("    %s = %s\n", m.getName(), color.value(formatValue(val)));
            }
        }

        return result;
    }

    #! Formats a constant description
    private string formatConstantDescription(Reflection::Constant c) {
        string result = sprintf("%s %s\n", color.key("Constant:"), color.value(c.getName()));

        *string mod = c.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        Reflection::Type t = c.getType();
        result += sprintf("  %s %s\n", color.key("Type:"), color.type(t.getName()));

        auto val = c.getValue();
        result += sprintf("  %s %s\n", color.key("Value:"), formatValue(val));

        return result;
    }

    #! Formats a class description
    private string formatClassDescription(Reflection::Class cls) {
        string result = sprintf("%s %s\n", color.key("Class:"), color.type(cls.getPathName()));

        *string mod = cls.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        list<string> mods = cls.getModifierList();
        if (mods) {
            result += sprintf("  %s %s\n", color.key("Modifiers:"), mods.join(" "));
        }

        # Show parent classes if any
        list<hash<auto>> parents = cls.getParentClasses();
        if (parents) {
            list<string> parent_names = ();
            foreach hash<auto> p in (parents) {
                parent_names += color.type(p.cls.getPathName());
            }
            result += sprintf("  %s %s\n", color.key("Inherits:"), parent_names.join(", "));
        }

        # List methods with full signatures
        list<Reflection::AbstractMethod> methods = cls.getMethods();
        if (methods) {
            result += sprintf("  %s\n", color.key("Methods:"));
            foreach Reflection::AbstractMethod m in (methods) {
                # Get all variants for this method to show full signatures
                list<Reflection::AbstractMethodVariant> variants = m.getVariants();
                foreach Reflection::AbstractMethodVariant v in (variants) {
                    result += sprintf("    %s\n", formatMethodSignature(v));
                }
            }
        }

        # List members with types
        list<Reflection::AbstractClassMember> members = cls.getMembers();
        if (members) {
            result += sprintf("  %s\n", color.key("Members:"));
            foreach Reflection::AbstractClassMember m in (members) {
                Reflection::Type t = m.getType();
                list<string> modifiers = m.getModifierList();
                # Remove "public" from modifiers (default visibility)
                modifiers = (map $1, modifiers, $1 != "public");
                string mod_str = modifiers ? modifiers.join(" ") + " " : "";
                result += sprintf("    %s%s %s\n", mod_str, color.type(t.getName()), m.getName());
            }
        }

        return result;
    }

    #! Formats a function description
    private string formatFunctionDescription(Reflection::Function func) {
        string result = sprintf("%s %s\n", color.key("Function:"), color.value(func.getName()));

        *string mod = func.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        # Get variants
        list<Reflection::FunctionVariant> variants = func.getVariants();
        if (variants) {
            result += sprintf("  %s\n", color.key("Variants:"));
            foreach Reflection::FunctionVariant v in (variants) {
                result += sprintf("    %s\n", formatFunctionSignature(v));
            }
        }

        return result;
    }

    #! Formats a namespace description
    private string formatNamespaceDescription(Reflection::Namespace ns) {
        string result = sprintf("%s %s\n", color.key("Namespace:"), color.type(ns.getPathName()));

        *string mod = ns.getModuleName();
        if (mod) {
            result += sprintf("  %s %s\n", color.key("Module:"), mod);
        }

        list<Reflection::Class> classes = ns.getClasses();
        if (classes) {
            result += sprintf("  %s %s\n", color.key("Classes:"), color.number(string(classes.size())));
        }

        list<Reflection::Function> funcs = ns.getFunctions();
        if (funcs) {
            result += sprintf("  %s %s\n", color.key("Functions:"), color.number(string(funcs.size())));
        }

        list<Reflection::Constant> consts = ns.getConstants();
        if (consts) {
            result += sprintf("  %s %s\n", color.key("Constants:"), color.number(string(consts.size())));
        }

        list<Reflection::Namespace> subns = ns.getNamespaces();
        if (subns) {
            result += sprintf("  %s %s\n", color.key("Sub-namespaces:"), color.number(string(subns.size())));
        }

        return result;
    }

    #! Formats a method signature with colors
    private string formatMethodSignature(Reflection::AbstractMethodVariant v) {
        string sig = v.toString();
        # Remove "public " prefix (default visibility)
        sig =~ s/^public //;
        # Remove "nothing " return type (void)
        sig =~ s/^nothing //;
        return colorizeSignature(sig);
    }

    #! Formats a function variant signature with colors
    private string formatFunctionSignature(Reflection::FunctionVariant v) {
        string sig = v.toString();
        return colorizeSignature(sig);
    }

    #! Colorizes a method/function signature string
    /** Takes a signature like "int ClassName::methodName(string arg)" and colorizes it
    */
    private string colorizeSignature(string sig) {
        # Pattern: [modifiers] [return_type] name(params)
        # Split into parts before and after the opening paren
        int paren_pos = sig.find("(");
        if (paren_pos < 0) {
            return sig;
        }

        string before_paren = sig.substr(0, paren_pos);
        string params_part = sig.substr(paren_pos);

        # Split before_paren into words
        list<string> words = before_paren.split(" ");
        words = (map trim($1), words, trim($1).length() > 0);

        if (!words) {
            return sig;
        }

        # Last word is the method/function name (possibly with Class::)
        string name = words[words.size() - 1];
        list<string> colored_parts = ();

        # Process words before the name (modifiers and return type)
        # Known modifiers that should NOT be colorized as types
        hash<string, bool> modifiers = {
            "private": True, "public": True, "abstract": True, "static": True,
            "final": True, "synchronized": True, "deprecated": True, "@override": True,
        };
        for (int i = 0; i < words.size() - 1; i++) {
            string word = words[i];
            # Check if it's a known modifier first
            if (modifiers{word}) {
                colored_parts += word;
            } else {
                # Assume it's a type (return type, generic type, namespaced type, etc.)
                colored_parts += color.type(word);
            }
        }

        # Colorize the method/function name
        colored_parts += color.value(name);

        # Colorize parameters
        string colored_params = colorizeParams(params_part);

        return colored_parts.join(" ") + colored_params;
    }

    #! Colorizes the parameters part of a signature
    private string colorizeParams(string params_str) {
        # params_str is like "(type1 name1, type2 name2 = default)"
        if (!params_str.startsWith("(") || !params_str.endsWith(")")) {
            return params_str;
        }

        string inner = params_str.substr(1, params_str.length() - 2);
        if (inner.length() == 0) {
            return "()";
        }

        # Split by comma, but be careful of nested types like hash<string, int>
        list<string> params = splitParams(inner);
        list<string> colored_params = ();

        foreach string param in (params) {
            param = trim(param);
            if (param.length() == 0) {
                continue;
            }

            # Find the parameter name (last identifier before any = sign)
            int eq_pos = param.find("=");
            string type_and_name;
            string default_part = "";
            if (eq_pos >= 0) {
                type_and_name = trim(param.substr(0, eq_pos));
                default_part = " =" + param.substr(eq_pos + 1);
            } else {
                type_and_name = param;
            }

            # Split type and name - name is the last word
            int last_space = type_and_name.rfind(" ");
            if (last_space >= 0) {
                string type_part = type_and_name.substr(0, last_space);
                string name_part = type_and_name.substr(last_space + 1);
                colored_params += color.type(type_part) + " " + name_part + default_part;
            } else {
                # No space, might just be a type or name
                colored_params += param;
            }
        }

        return "(" + colored_params.join(", ") + ")";
    }

    #! Splits parameter string by comma, respecting nested brackets and string literals
    private list<string> splitParams(string params) {
        list<string> result = ();
        int depth = 0;  # Tracks nesting depth for < > ( ) { } [ ]
        int start = 0;
        *string in_string;  # Tracks if we're inside a string literal (' or ")

        for (int i = 0; i < params.length(); i++) {
            string c = params[i];

            # Handle string literals
            if (in_string) {
                if (c == in_string) {
                    # Check for escape (preceding backslash)
                    if (i > 0 && params[i - 1] != "\\") {
                        in_string = NOTHING;
                    }
                }
                continue;
            }

            # Check for string start
            if (c == "\"" || c == "'") {
                in_string = c;
                continue;
            }

            # Track nesting for all bracket types
            if (c == "<" || c == "(" || c == "{" || c == "[") {
                depth++;
            } else if (c == ">" || c == ")" || c == "}" || c == "]") {
                depth--;
            } else if (c == "," && depth == 0) {
                result += params.substr(start, i - start);
                start = i + 1;
            }
        }

        # Add the last parameter
        if (start < params.length()) {
            result += params.substr(start);
        }

        return result;
    }

    #! Formats command history for display
    private string formatHistory() {
        list<hash<QoreHistory::HistoryEntry>> items = qhistory.getItems();
        if (!items) {
            return "No command history";
        }
        string result = sprintf("%s\n", color.key("Command history:"));
        int i = 1;
        foreach hash<QoreHistory::HistoryEntry> item in (items) {
            # Truncate long commands and show first line only
            string display = item.text;
            int nl = display.find("\n");
            if (nl >= 0) {
                display = display.substr(0, nl) + "...";
            }
            if (display.length() > 60) {
                display = display.substr(0, 57) + "...";
            }
            string ts = format_date("YYYY-MM-DD HH:mm:SS", item.timestamp);
            result += sprintf("  %s  %s  %s\n", color.number(sprintf("%3d", i++)),
                color.info(ts), display);
        }
        return result;
    }

    #! Saves session history to a file
    private *hash<auto> saveHistory(string filename) {
        try {
            File f();
            f.open2(filename, O_CREAT | O_WRONLY | O_TRUNC);
            foreach string cmd in (history) {
                # Skip commands starting with / (they're REPL commands, not Qore code)
                if (cmd !~ /^\//) {
                    # Match evaluation: interactive input may omit the statement terminator.
                    f.write(ensureTerminated(cmd) + "\n");
                }
            }
            return {"value": sprintf("Session saved to: %s", filename)};
        } catch (hash<ExceptionInfo> ex) {
            return {"error": ex};
        }
    }

    #! Changes the current working directory
    /** The working directory is shared by the process: the functional domains are checked against the code that
        calls the REPL before the directory is changed (qore#8205)
    */
    private:internal *hash<auto> changeDirectory(string dir) [dom=FILESYSTEM,PROCESS_CONTROL] {
        try {
            if (chdir(dir)) {
                throw "REPL-ERROR", sprintf("Cannot change directory to %y: %s", dir, strerror());
            }
            # the current working directory is external information (qore#7586)
            if (isExternalInfoRestricted()) {
                return {"value": "Changed directory"};
            }
            return {"value": sprintf("Changed to: %s", getcwd())};
        } catch (hash<ExceptionInfo> ex) {
            return {"error": ex};
        }
    }

    #! Runs the interactive REPL loop
    /** This method provides a complete interactive loop with optional linenoise support
        for line editing and persistent history.

        @param options Optional configuration:
        - \c no_banner: If True, don't print the welcome banner

        @note When linenoise is available, provides:
        - Line editing with arrow keys
        - Persistent history (Up/Down)
        - Reverse history search (Ctrl+R)
        - Tab completion for REPL commands
    */
    run(*hash<auto> options) [dom=TERMINAL_IO] {
        # Print banner unless disabled
        if (!options.no_banner) {
            printOutput(sprintf("%s %s %s\n%s %s %s %s %s\n",
                color.info("Qore"), color.value(Qore::VersionString), color.info("Interactive Shell"),
                "Type", color.value("/help"), "for commands,", color.value("/quit"), "to exit"));
        }

        # Load persistent history
        bool history_loaded = loadHistoryFile();

        # Initialize linenoise
        Linenoise::set_callback(\completion());
        Linenoise::set_hints_callback(\hintsForInput());
        Linenoise::set_auto_dedent(QoreCodeFormat::SourceEmitter::INDENT_STR, "}");
        # Delegate history navigation to QoreHistory (single source of truth)
        Linenoise::set_history_provider(new QoreHistory::QoreHistoryProvider(qhistory));

        # thread notices are printed before each prompt
        Mutex notice_lock();
        list<hash<ReplEvent>> notice_events();
        *int listener_id;
        if (thread_notice_level != "off") {
            listener_id = addEventListener(sub (hash<ReplEvent> ev) {
                notice_lock.lock();
                on_exit notice_lock.unlock();
                notice_events += ev;
            });
        }
        on_exit if (listener_id) {
            removeEventListener(listener_id);
        }

        # Main REPL loop
        int input_line = 0;
        # Piped input has no terminal editing. Read complete physical lines, including embedded NUL,
        # so malformed input can be diagnosed before any command or expression consumes it.
        *StreamReader redirected;
        if (!stdin.isTty()) {
            redirected = new StreamReader(stdin_stream, "UTF-8", "keep");
        }
        while (True) {
            {
                list<hash<ReplEvent>> events;
                {
                    notice_lock.lock();
                    on_exit notice_lock.unlock();
                    events = notice_events;
                    notice_events = ();
                }
                foreach string notice in (getThreadNotices(events)) {
                    printOutput(color.info(notice) + "\n");
                }
            }
            *string line = redirected ? redirected.readLine() : readLine(getPrompt());

            # Handle EOF or Ctrl+C
            if (!exists line) {
                if (needsMoreInput()) {
                    # In multi-line mode, cancel and reset
                    printOutput("\n");
                    reset();
                    continue;
                }
                # Exit the REPL
                break;
            }

            ++input_line;
            # Linenoise returns terminal bytes tagged with the runtime default.
            line = force_encoding(line, "UTF-8");
            if (!line.isEncodingValid()) {
                printError(sprintf("PARSE-EXCEPTION at <stdin>:%d: invalid UTF-8 in source\n", input_line));
                reset();
                continue;
            }
            # Evaluate the input
            *hash<auto> result = eval(line);

            # Handle exit request
            if (result.exit) {
                break;
            }

            # Display error or result
            if (result.error) {
                printError(color.error("Error: ") + formatError(result.error) + "\n");
            } else if (exists result.value) {
                string output = formatValue(result.value);
                # Add "=> " prefix for evaluated expressions (not command output)
                if (result.is_eval) {
                    output = "=> " + output;
                }
                # Only add newline if output doesn't already end with one
                if (!output.endsWith("\n")) {
                    output += "\n";
                }
                printOutput(output);
            }

            # Display timing if enabled
            if (result.timing) {
                printOutput(sprintf("   (%s)\n", result.timing.format("HH:mm:SS.xx")));
            }
        }

        # Save persistent history
        if (history_loaded) {
            saveHistoryFile();
        }
    }

    #! Reads a line of input from the user
    /** @param prompt The prompt to display
        @return The line read, or NOTHING on EOF/Ctrl+C
    */
    private *string readLine(string prompt) {
        if (pending_indent_level > 0) {
            Linenoise::preload_buffer(strmul(QoreCodeFormat::SourceEmitter::INDENT_STR,
                pending_indent_level));
        }
        return Linenoise::line(prompt);
    }

    #! Prints output to stdout with CRLF handling for linenoise
    /** @param text The text to print
    */
    private printOutput(string text) {
        # Linenoise requires CRLF for proper line handling in raw mode
        # First normalize any existing \r\n to \n to avoid \r\r\n
        text = replace(text, "\r\n", "\n");
        stdout.print(replace(text, "\n", "\r\n"));
    }

    #! Prints error output to stderr with CRLF handling for linenoise
    /** @param text The text to print
    */
    private printError(string text) {
        # Linenoise requires CRLF for proper line handling in raw mode
        # First normalize any existing \r\n to \n to avoid \r\r\n
        text = replace(text, "\r\n", "\n");
        stderr.print(replace(text, "\n", "\r\n"));
    }

    #! Linenoise tab completion callback
    /** @param input The full line up to cursor position (from linenoise)
        @return A list of word-level replacement strings for linenoise

        @note Linenoise passes the full line buffer up to the cursor position and
        replaces the current word (from the last break character to the cursor) with
        the returned completion strings. This method uses the full line for context
        detection but returns word-level completions.
    */
    private softlist<string> completion(string input) {
        try {
            list<string> full_completions = completionForContext(input);

            # Compute the word start position (same algorithm as linenoise's breakChars)
            # to determine what prefix linenoise will replace
            int strip_len = computeWordStart(input);
            if (strip_len == 0) {
                return full_completions;
            }

            # Strip the line_before prefix that linenoise handles itself
            # The full completions include line_before + word; linenoise only wants the word
            list<string> result = ();
            foreach string c in (full_completions) {
                if (c.length() > strip_len) {
                    result += c.substr(strip_len);
                } else {
                    result += c;
                }
            }
            return result;
        } catch () {
            # Never let completion crash the REPL
            return ();
        }
    }

    #! Linenoise hints callback for inline argument display
    /** @param input The current input line
        @return A hint string to display after the cursor, or NOTHING
    */
    private auto hintsForInput(string input) {
        try {
            return getHintText(input);
        } catch () {
            # Never let hints crash the REPL
        }
    }

    #! Computes hint text for the current input
    /** Looks for an open function/method call and returns the signature.
        @param input The current input line
        @return A hint string, or NOTHING
    */
    private *string getHintText(string input) {
        string trimmed = rtrim(input);
        if (trimmed.length() == 0) {
            return NOTHING;
        }

        # Find the function/method name before an unbalanced open paren
        # Walk backward to find unbalanced '('
        int depth = 0;
        int paren_pos = -1;
        for (int i = trimmed.length() - 1; i >= 0; i--) {
            string c = trimmed[i];
            if (c == ")") {
                depth++;
            } else if (c == "(") {
                if (depth == 0) {
                    paren_pos = i;
                    break;
                }
                depth--;
            }
        }

        if (paren_pos < 0) {
            return NOTHING;
        }

        # Extract the function/method name before the paren
        string before_paren = trimmed.substr(0, paren_pos);
        before_paren = rtrim(before_paren);
        if (before_paren.length() == 0) {
            return NOTHING;
        }

        # Collect the identifier (and possible . or :: qualifier)
        int name_end = before_paren.length();
        int pos = name_end - 1;
        while (pos >= 0 && (before_paren[pos] =~ /[a-zA-Z_0-9]/)) {
            pos--;
        }
        string func_name = before_paren.substr(pos + 1);
        if (func_name.length() == 0) {
            return NOTHING;
        }

        # Check for . or :: before the name
        string before_name = pos >= 0 ? before_paren.substr(0, pos + 1) : "";
        before_name = rtrim(before_name);

        *string sig;
        if (before_name.length() > 0 && before_name[before_name.length() - 1] == ".") {
            # Instance method call: target.method(
            string target_before = before_name.substr(0, before_name.length() - 1);
            string target = QoreCodeCompletion::CompletionEngine::collectTargetBackward(target_before);
            sig = getMethodSignature(target, func_name);
        } else if (before_name.length() >= 2
                && before_name.substr(before_name.length() - 2) == "::") {
            # Static method call: Class::method(
            string target_before = before_name.substr(0, before_name.length() - 2);
            string target = QoreCodeCompletion::CompletionEngine::collectTargetBackward(target_before);
            sig = getStaticMethodSignature(target, func_name);
        } else {
            # Plain function call: func(
            sig = getFunctionSignature(func_name);
            if (!sig) {
                # Try as a code variable (closure/callref)
                sig = getCodeVariableSignature(func_name);
            }
        }

        if (!sig) {
            return NOTHING;
        }

        # Count the number of commas at depth 0 after the open paren to determine
        # which parameter the user is currently typing
        string after_paren = trimmed.substr(paren_pos + 1);
        return " " + sig;
    }

    #! Gets the signature for a plain function
    private *string getFunctionSignature(string name) {
        try {
            Reflection::Function f;
            try {
                f = Reflection::Function::forName(pgm, name);
            } catch () {
                f = Reflection::Function::forName(name);
            }
            list<Reflection::FunctionVariant> variants = f.getVariants();
            list<string> sigs = ();
            foreach Reflection::FunctionVariant v in (variants) {
                sigs += formatVariantParams(v);
            }
            return sigs.join(" | ");
        } catch () {
            # Not found
        }
        return NOTHING;
    }

    #! Gets the signature hint for a code variable (closure or callref)
    private *string getCodeVariableSignature(string name) {
        try {
            Reflection::GlobalVar gv = Reflection::GlobalVar::forName(pgm, name);
            Reflection::Type t = gv.getType();
            string type_name = t.getName();
            # Parse code<ReturnType(ParamTypes)> pattern
            *list<*string> match = (type_name =~ x/^code<(.+)\(([^)]*)\)>$/);
            if (match) {
                *string params = match[1];
                if (!params || params.length() == 0) {
                    return "(no args)";
                }
                return params;
            }
            # Bare "code" type — no signature info available
            if (type_name == "code") {
                return "(code - signature unknown)";
            }
        } catch () {
            # Not found
        }
        return NOTHING;
    }

    #! Resolves a variable or type name to a Reflection::Class
    private *Reflection::Class resolveTypeForHints(string name) {
        # Try from global variables first
        try {
            hash<auto> vars = pgm.getGlobalVars();
            if (exists vars{name}) {
                auto val = vars{name};
                if (val.typeCode() == NT_OBJECT) {
                    string class_name = val.className();
                    try {
                        return Reflection::Class::forName(pgm, class_name);
                    } catch () {
                        return Reflection::Class::forName(class_name);
                    }
                }
            }
        } catch () {
            # Ignore
        }

        # Fall back: try as a class name
        try {
            return Reflection::Class::forName(pgm, name);
        } catch () {
            try {
                return Reflection::Class::forName(name);
            } catch () {
                # Not resolvable
            }
        }
        return NOTHING;
    }

    #! Gets the signature for an instance method
    private *string getMethodSignature(string target, string method_name) {
        *Reflection::Class cls = resolveTypeForHints(target);
        if (!cls) {
            return NOTHING;
        }
        try {
            Reflection::AbstractMethod m = cls.getNormalMethod(method_name);
            list<Reflection::AbstractMethodVariant> variants = m.getVariants();
            list<string> sigs = ();
            foreach Reflection::AbstractMethodVariant v in (variants) {
                sigs += formatMethodVariantParams(v);
            }
            return sigs.join(" | ");
        } catch () {
            # Not found
        }
        return NOTHING;
    }

    #! Gets the signature for a static method
    private *string getStaticMethodSignature(string target, string method_name) {
        try {
            Reflection::Class cls;
            try {
                cls = Reflection::Class::forName(pgm, target);
            } catch () {
                cls = Reflection::Class::forName(target);
            }
            Reflection::AbstractMethod m = cls.getStaticMethod(method_name);
            list<Reflection::AbstractMethodVariant> variants = m.getVariants();
            list<string> sigs = ();
            foreach Reflection::AbstractMethodVariant v in (variants) {
                sigs += formatMethodVariantParams(v);
            }
            return sigs.join(" | ");
        } catch () {
            # Not found
        }
        return NOTHING;
    }

    #! Formats the parameter list of a function variant for hint display
    private string formatVariantParams(Reflection::FunctionVariant v) {
        list<Reflection::Type> param_types = v.getParamTypes();
        if (param_types.size() == 0) {
            return "(no args)";
        }
        list<string> param_names = v.getParamNames();
        list<string> parts = ();
        for (int i = 0; i < param_types.size(); i++) {
            string type_name = param_types[i].getName();
            *string param_name = i < param_names.size() ? param_names[i] : NOTHING;
            if (param_name) {
                parts += type_name + " " + param_name;
            } else {
                parts += type_name;
            }
        }
        return parts.join(", ");
    }

    #! Formats the parameter list of a method variant for hint display
    private string formatMethodVariantParams(Reflection::AbstractMethodVariant v) {
        list<Reflection::Type> param_types = v.getParamTypes();
        if (param_types.size() == 0) {
            return "(no args)";
        }
        list<string> param_names = v.getParamNames();
        list<string> parts = ();
        for (int i = 0; i < param_types.size(); i++) {
            string type_name = param_types[i].getName();
            *string param_name = i < param_names.size() ? param_names[i] : NOTHING;
            if (param_name) {
                parts += type_name + " " + param_name;
            } else {
                parts += type_name;
            }
        }
        return parts.join(", ");
    }

    #! Returns full-line completions for a given input using context detection
    /** @param input The full input line
        @return A list of full-line completion strings
    */
    private list<string> completionForContext(string input) {
        # Handle REPL-specific command completion
        if (!needsMoreInput() && input.startsWith("/") && input.find(" ") == -1) {
            return completeCommand({"prefix": input});
        }

        # Delegate to shared engine
        hash<auto> ctx = QoreCodeCompletion::CompletionEngine::extractCompletionContext(input);
        QoreCodeCompletion::CompletionEngine engine(new ReflectionCompletionProvider(pgm));
        list<hash<QoreCodeCompletion::CompletionItem>> items = engine.completeForContext(ctx);

        # Convert to full-line strings with suffixes
        list<string> result = ();
        hash<string, bool> seen;
        foreach hash<QoreCodeCompletion::CompletionItem> item in (items) {
            string label = item.label;
            if (item.isCallable) {
                label += item.noArgsOnly ? "()" : "(";
            } else if (item.kind == "namespace") {
                label += "::";
            }
            string full = ctx.line_before + label;
            if (!seen{full}) {
                seen{full} = True;
                result += full;
            }
            # For class items in CC_IDENTIFIER context, also offer ClassName::
            if (item.kind == "class" && ctx.kind == QoreCodeCompletion::CC_IDENTIFIER) {
                string scope_full = ctx.line_before + item.label + "::";
                if (!seen{scope_full}) {
                    seen{scope_full} = True;
                    result += scope_full;
                }
            }
        }
        return result;
    }

    #! Computes the word start position using the same break characters as linenoise
    /** @param input The full input line
        @return The position of the first character of the current word

        @note Break characters must match linenoise's breakChars in linenoise.cpp
    */
    static int computeWordStart(string input) {
        return QoreCodeCompletion::CompletionEngine::computeWordStart(input);
    }

    #! Extracts completion context from the current input line
    /** @param input The current input line
        @return A hash with keys: kind (int), prefix (string), target (*string), line_before (string)

        @note This method adds REPL-specific CC_COMMAND detection on top of the shared
        QoreCodeCompletion::CompletionEngine::extractCompletionContext() logic.
    */
    hash<auto> extractCompletionContext(string input) {
        # Command completion: only if input starts with "/" and has no space
        # (a space indicates command arguments, which should be completed as identifiers)
        if (!needsMoreInput() && input.startsWith("/") && input.find(" ") == -1) {
            return {
                "kind": CC_COMMAND,
                "prefix": input,
                "line_before": "",
            };
        }

        return QoreCodeCompletion::CompletionEngine::extractCompletionContext(input);
    }

    #! Completes REPL commands starting with /
    private list<string> completeCommand(hash<auto> ctx) {
        string input_lower = ctx.prefix.lwr();
        list<string> matches = ();
        foreach string cmd in (ReplCommands) {
            if (cmd.equalPartial(input_lower)) {
                matches += cmd;
            }
        }
        return matches;
    }


    #! Returns rich completion details for WebSocket/action clients
    /** @param input The current input string
        @return A list of structured CompletionItem hashes
    */
    list<hash<QoreCodeCompletion::CompletionItem>> getCompletionDetails(string input) {
        try {
            # Handle REPL-specific command completion
            if (!needsMoreInput() && input.startsWith("/") && input.find(" ") == -1) {
                return getCommandDetails({"prefix": input});
            }

            # Delegate to shared engine
            hash<auto> ctx = QoreCodeCompletion::CompletionEngine::extractCompletionContext(input);
            QoreCodeCompletion::CompletionEngine engine(new ReflectionCompletionProvider(pgm));
            return engine.completeForContext(ctx);
        } catch () {
            return ();
        }
    }

    #! Returns rich completion details for REPL commands
    private list<hash<QoreCodeCompletion::CompletionItem>> getCommandDetails(hash<auto> ctx) {
        string input_lower = ctx.prefix.lwr();
        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        foreach string cmd in (ReplCommands) {
            if (cmd.equalPartial(input_lower)) {
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": cmd,
                    "kind": "keyword",
                };
            }
        }
        return result;
    }

    #! Loads history from the history file
    /** QoreHistory owns persistence and file format. When linenoise is
        available, a history provider is registered so linenoise delegates
        Up/Down/Ctrl+R navigation directly to QoreHistory.
    */
    private bool loadHistoryFile() {
        if (!history_file) {
            return False;
        }
        try {
            # Load history via QoreHistory (owns persistence and file format)
            qhistory.load(history_file);
            return True;
        } catch (hash<ExceptionInfo> ex) {
            # Warn but don't fail - history is optional
            printError(sprintf("Warning: Could not load history file: %s\n", ex.desc));
            return False;
        }
    }

    #! Saves history to the history file
    private saveHistoryFile() {
        if (!history_file) {
            return;
        }
        try {
            # Save via QoreHistory (new timestamp-delimited format)
            qhistory.save(history_file);
        } catch (hash<ExceptionInfo> ex) {
            # Warn but don't fail - history is optional
            printError(sprintf("Warning: Could not save history file: %s\n", ex.desc));
        }
    }

    #! Returns hint text for the current input
    /** @param input The current input line
        @return A hint string, or NOTHING
    */
    *string getHints(string input) {
        try {
            return getHintText(input);
        } catch () {
            return NOTHING;
        }
    }

    #! Returns full-line completions for a given input
    /** @param input The input string to complete
        @return A list of full-line matching completions
    */
    softlist<string> getCompletions(string input) {
        try {
            return completionForContext(input);
        } catch () {
            return ();
        }
    }

    #! Returns word-level completions as linenoise would receive them
    /** @param input The full line input (as linenoise passes to the callback)
        @return A list of word-level completion strings
    */
    softlist<string> getLinenoiseCompletions(string input) {
        return completion(input);
    }
}

#! Completion provider using Qore's Reflection API for runtime symbol resolution
/** This provider is used by the QoreRepl class to provide context-aware code completion
    based on the runtime state of the Program object (functions, classes, namespaces, etc.).
*/
class ReflectionCompletionProvider inherits QoreCodeCompletion::AbstractCompletionProvider {
    private {
        Program pgm;
    }

    constructor(Program pgm) {
        self.pgm = pgm;
    }

    int getParseOptions() {
        return pgm.getParseOptions();
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getVisibleSymbols(string prefix) {
        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;

        # Functions, classes, constants, and namespace names from all namespaces (recursively)
        int po = pgm.getParseOptions();
        try {
            Reflection::Namespace root = Reflection::Namespace::forName(pgm, "::");
            collectAllSymbolDetails(root, prefix, \result, \seen, po);
        } catch () {
            # Ignore
        }

        # Global variables
        try {
            hash<auto> vars = pgm.getGlobalVars();
            foreach string name in (keys vars) {
                if (name !~ /^__/ && name !~ /^Qore::/ && !seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "variable",
                    };
                }
            }
        } catch () {
            # Ignore
        }

        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getClassNames(string prefix) {
        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;
        int po = pgm.getParseOptions();
        try {
            Reflection::Namespace root = Reflection::Namespace::forName(pgm, "::");
            collectClassDetails(root, "", prefix, \result, \seen, po);
        } catch () {
            # Ignore
        }
        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getInstanceMembers(string target, string prefix) {
        *Reflection::Class cls = resolveType(target);
        if (!cls) {
            return ();
        }

        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;
        int po = pgm.getParseOptions();

        # Normal methods (skip constructor/destructor/copy)
        try {
            foreach Reflection::AbstractMethod m in (cls.getNormalMethods()) {
                string name = m.getName();
                if (name != "constructor" && name != "destructor" && name != "copy"
                        && !seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "method",
                        "isCallable": True,
                        "noArgsOnly": isMethodNoArgsOnly(m),
                        "detail": formatMethodVariantDetail(m, po),
                    };
                }
            }
        } catch () {
            # Ignore
        }

        # Members (non-static)
        try {
            foreach Reflection::AbstractClassMember m in (cls.getMembers()) {
                list<string> mods = m.getModifierList();
                string name = m.getName();
                if (!inlist("static", mods) && !seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    string type_name;
                    try {
                        type_name = m.getType().getName();
                    } catch () {
                        type_name = "";
                    }
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "member",
                        "detail": type_name,
                    };
                }
            }
        } catch () {
            # Ignore
        }

        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getScopeMembers(string target, string prefix) {
        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;
        int po = pgm.getParseOptions();

        auto addItem = sub (string label, string kind, *string detail, bool callable = False,
                bool no_args = False) {
            if (!seen{label}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(label, prefix)) {
                seen{label} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": label,
                    "kind": kind,
                    "detail": detail,
                    "isCallable": callable,
                    "noArgsOnly": no_args,
                };
            }
        };

        # Try as namespace
        try {
            Reflection::Namespace ns;
            try {
                ns = Reflection::Namespace::forName(pgm, target);
            } catch () {
                ns = Reflection::Namespace::forName(target);
            }
            foreach Reflection::Namespace child in (ns.getNamespaces()) {
                addItem(child.getName(), "namespace");
            }
            foreach Reflection::Class cls in (ns.getClasses()) {
                if (!isClassRestricted(cls, po)) {
                    addItem(cls.getName(), "class");
                }
            }
            foreach Reflection::Function f in (ns.getFunctions()) {
                if (!isFunctionRestricted(f, po)) {
                    addItem(f.getName(), "function", formatVariantDetail(f, po), True, isNoArgsOnly(f));
                }
            }
            foreach Reflection::Constant c in (ns.getConstants()) {
                addItem(c.getName(), "constant");
            }
        } catch () {
            # Not a namespace
        }

        # Try as class (static members/constants)
        try {
            Reflection::Class cls;
            try {
                cls = Reflection::Class::forName(pgm, target);
            } catch () {
                cls = Reflection::Class::forName(target);
            }
            try {
                foreach Reflection::Constant c in (cls.getConstants()) {
                    addItem(c.getName(), "constant");
                }
            } catch () {
                # Ignore
            }
            try {
                foreach Reflection::AbstractMethod m in (cls.getMethods()) {
                    if (m.isStatic()) {
                        addItem(m.getName(), "method", formatMethodVariantDetail(m, po), True,
                            isMethodNoArgsOnly(m));
                    }
                }
            } catch () {
                # Ignore
            }
        } catch () {
            # Not a class
        }

        # Try as enum
        try {
            Reflection::Enum en;
            try {
                en = Reflection::Enum::forName(pgm, target);
            } catch () {
                en = Reflection::Enum::forName(target);
            }
            foreach Reflection::EnumMember m in (en.getMembers()) {
                addItem(m.getName(), "enum_value");
            }
        } catch () {
            # Not an enum
        }

        return result;
    }

    #! Resolves a variable or type name to a Reflection::Class for dot-completion
    private *Reflection::Class resolveType(string name) {
        # Try to resolve from global variables
        try {
            hash<auto> vars = pgm.getGlobalVars();
            if (exists vars{name}) {
                auto val = vars{name};
                if (val.typeCode() == NT_OBJECT) {
                    string class_name = val.className();
                    try {
                        return Reflection::Class::forName(pgm, class_name);
                    } catch () {
                        return Reflection::Class::forName(class_name);
                    }
                }
            }
        } catch () {
            # Ignore
        }

        # Fall back: try as a class name
        try {
            return Reflection::Class::forName(pgm, name);
        } catch () {
            try {
                return Reflection::Class::forName(name);
            } catch () {
                # Not resolvable
            }
        }
        return NOTHING;
    }

    #! Checks if a function has only a single no-argument variant
    private bool isNoArgsOnly(Reflection::Function f) {
        try {
            list<Reflection::FunctionVariant> variants = f.getVariants();
            if (variants.size() == 1 && variants[0].getParamTypes().size() == 0) {
                return True;
            }
        } catch () {
            # Ignore
        }
        return False;
    }

    #! Checks if a method has only a single no-argument variant
    private bool isMethodNoArgsOnly(Reflection::AbstractMethod m) {
        try {
            list<Reflection::AbstractMethodVariant> variants = m.getVariants();
            if (variants.size() == 1 && variants[0].getParamTypes().size() == 0) {
                return True;
            }
        } catch () {
            # Ignore
        }
        return False;
    }

    #! Checks if a function is restricted by the active parse options
    /** @param f the function to check
        @param po active parse option flags
        @return True if the function should be hidden from completions
    */
    private bool isFunctionRestricted(Reflection::Function f, int po) {
        # Domain check: the parse options do not allow the function's domain
        if (isDomainRestricted(f.getDomain(), po)) {
            return True;
        }
        # RUNTIME_NOOP check: when strict-args or require-types is set,
        # hide functions where ALL variants have CF_RUNTIME_NOOP
        if ((po & (PO_STRICT_ARGS | PO_REQUIRE_TYPES)) != 0) {
            try {
                list<Reflection::FunctionVariant> variants = f.getVariants();
                if (variants.size() > 0) {
                    bool all_noop = True;
                    foreach Reflection::FunctionVariant v in (variants) {
                        if ((v.getCodeFlags() & CF_RUNTIME_NOOP) == 0) {
                            all_noop = False;
                            break;
                        }
                    }
                    if (all_noop) {
                        return True;
                    }
                }
            } catch () {
                # Ignore
            }
        }
        return False;
    }

    #! Checks if a class is restricted by the active parse options
    /** @param cls the class to check
        @param po active parse option flags
        @return True if the class should be hidden from completions
    */
    private bool isClassRestricted(Reflection::Class cls, int po) {
        return isDomainRestricted(cls.getDomain(), po);
    }

    #! Checks if a functional domain is not allowed by the active parse options
    /** The rule is the one the parser applies to code that uses a class or function: a domain that parse options
        can restrict (for example \c FILESYSTEM, excluded by \c PO_NO_FILESYSTEM) must not be excluded, and a domain
        that parse options have to allow explicitly (for example \c DEBUGGER, allowed by \c PO_ALLOW_DEBUGGER) must be
        allowed

        @param domain the functional domain of a class or function
        @param po active parse option flags
        @return True if the parse options do not allow the domain
    */
    private static bool isDomainRestricted(int domain, int po) {
        int allow = domain & PO_POSITIVE_OPTIONS;
        return (domain & ~PO_POSITIVE_OPTIONS & po) != 0 || (allow & po) != allow;
    }

    #! Formats variant signatures for detail display
    /** @param f the function to format
        @param po active parse option flags; when strict-args/require-types is set,
               RUNTIME_NOOP variants are omitted from the signature display
    */
    private *string formatVariantDetail(Reflection::Function f, int po = 0) {
        try {
            bool filter_noop = (po & (PO_STRICT_ARGS | PO_REQUIRE_TYPES)) != 0;
            list<Reflection::FunctionVariant> variants = f.getVariants();
            list<string> sigs = ();
            foreach Reflection::FunctionVariant v in (variants) {
                if (filter_noop && (v.getCodeFlags() & CF_RUNTIME_NOOP) != 0) {
                    continue;
                }
                sigs += v.toString();
            }
            if (sigs.size() > 0) {
                return sigs.join("; ");
            }
        } catch () {
            # Ignore
        }
        return NOTHING;
    }

    #! Formats method variant signatures for detail display
    /** @param m the method to format
        @param po active parse option flags; when strict-args/require-types is set,
               RUNTIME_NOOP variants are omitted from the signature display
    */
    private *string formatMethodVariantDetail(Reflection::AbstractMethod m, int po = 0) {
        try {
            bool filter_noop = (po & (PO_STRICT_ARGS | PO_REQUIRE_TYPES)) != 0;
            list<Reflection::AbstractMethodVariant> variants = m.getVariants();
            list<string> sigs = ();
            foreach Reflection::AbstractMethodVariant v in (variants) {
                if (filter_noop && (v.getCodeFlags() & CF_RUNTIME_NOOP) != 0) {
                    continue;
                }
                sigs += v.toString();
            }
            if (sigs.size() > 0) {
                return sigs.join("; ");
            }
        } catch () {
            # Ignore
        }
        return NOTHING;
    }

    #! Recursively collects all symbol details from a namespace tree
    private collectAllSymbolDetails(Reflection::Namespace ns, string prefix,
            reference<list<hash<QoreCodeCompletion::CompletionItem>>> result,
            reference<hash<string, bool>> seen, int po) {
        foreach Reflection::Function f in (ns.getFunctions()) {
            string name = f.getName();
            if (name !~ /^__repl_expr_/ && !seen{name}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)
                    && !isFunctionRestricted(f, po)) {
                seen{name} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": name,
                    "kind": "function",
                    "isCallable": True,
                    "noArgsOnly": isNoArgsOnly(f),
                    "detail": formatVariantDetail(f, po),
                };
            }
        }
        foreach Reflection::Class cls in (ns.getClasses()) {
            string name = cls.getName();
            if (!seen{name}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)
                    && !isClassRestricted(cls, po)) {
                seen{name} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": name,
                    "kind": "class",
                };
            }
        }
        foreach Reflection::Constant c in (ns.getConstants()) {
            string name = c.getName();
            if (!seen{name}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                seen{name} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": name,
                    "kind": "constant",
                };
            }
        }
        foreach Reflection::Namespace child in (ns.getNamespaces()) {
            string name = child.getName();
            if (!seen{name}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                seen{name} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": name,
                    "kind": "namespace",
                };
            }
            collectAllSymbolDetails(child, prefix, \result, \seen, po);
        }
    }

    #! Recursively collects class details for new-completion
    private collectClassDetails(Reflection::Namespace ns, string ns_prefix, string prefix,
            reference<list<hash<QoreCodeCompletion::CompletionItem>>> result,
            reference<hash<string, bool>> seen, int po) {
        foreach Reflection::Class cls in (ns.getClasses()) {
            string name = cls.getName();
            if (!seen{name}
                    && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)
                    && !isClassRestricted(cls, po)) {
                seen{name} = True;
                result += <QoreCodeCompletion::CompletionItem>{
                    "label": name,
                    "kind": "class",
                    "isCallable": True,
                };
            }
            if (ns_prefix.length() > 0) {
                string qname = ns_prefix + name;
                if (!seen{qname}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(qname, prefix)) {
                    seen{qname} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": qname,
                        "kind": "class",
                        "isCallable": True,
                    };
                }
            }
        }
        foreach Reflection::Namespace child in (ns.getNamespaces()) {
            string sub_prefix = ns_prefix.length() > 0
                ? ns_prefix + child.getName() + "::"
                : child.getName() + "::";
            collectClassDetails(child, sub_prefix, prefix, \result, \seen, po);
        }
    }
}

} # namespace QoreRepl
