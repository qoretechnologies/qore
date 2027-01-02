# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DebugMcpSession.qc the debug session of the DebugMcpServer module

/*  DebugMcpSession.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the DebugMcpServer namespace contains all the definitions in the DebugMcpServer module
public namespace DebugMcpServer {
#! The debug session of a DebugMcpServer: a debugger whose output is collected as JSON objects
/** The session processes the commands of the \c qdbg command-line debugger with JSON output (see
    @ref DebugCmdLine::DebugCommandLine::jsonOutput "jsonOutput"); a command that resumes a thread returns when a thread
    pauses, when the program ends, or when the wait timeout passes, and then the program is paused (see
    @ref DebugCmdLine::DebugCommandLine::waitTimeout "waitTimeout").  The events and the output of the program are
    collected until the next report; see makeReport()

    A subclass connects the session to a debugger: see DebugMcpLocalSession and DebugMcpRemoteSession
*/
public class DebugMcpSession inherits DebugCmdLine::DebugCommandLine {
    public {
        #! the default time that a command that resumes a thread waits for a thread to pause, in milliseconds
        const DefaultWaitTimeout = 30000;

        #! the most elements, keys or members of a value that are returned at once
        const MaxChildren = 100;

        #! the longest text of a value that a report gives in full, in characters; see describeValue()
        const MaxValueText = 2000;

        #! the most elements, keys or members of a variable whose whole value a report gives; see getVariables()
        const MaxInlineSize = 50;

        #! the most lines of the output of the program, and of logpoints, that a report gives; see makeReport()
        const MaxOutputLines = 50;

        #! the most frames of the call stack that the details of a pause give; see getPauseDetails()
        const MaxDetailFrames = 20;
    }

    private {
        #! the objects of the JSON output that are not reported yet
        list<hash<auto>> objects = ();
        #! serializes the access to objects
        Mutex objectLock();
    }

    #! Creates the session
    /** @param logger the logger of the session
    */
    constructor(*Logger::LoggerInterface logger) : DebugCommandLine(logger, False) {
        jsonOutput = True;
        waitsForStops = True;
        waitTimeout = DefaultWaitTimeout;
    }

    #! Passes text that a command prints to the output of the command; see DebugCmdLine::DebugCommandLine::printJsonText()
    public printfImpl(string fmt, ...) {
        printJsonText(vsprintf(fmt, argv));
    }

    #! Keeps an object of the JSON output for the next report
    public writeJson(hash<auto> h) {
        AutoLock al(objectLock);
        push objects, h;
    }

    #! Processes data that the debugger sends: its events are shown and update the state of the threads
    public handleEvent(auto data) {
        handleDebugEvent(data);
    }

    #! Returns @ref True if the debugged program ended
    abstract public bool isProgramEnded();

    #! Ends the session: a launched program ends, and the connection to a debug server is closed
    abstract public close();

    #! Runs commands of the \c qdbg command-line debugger, until one fails, and returns the report
    /** @param cmds the commands
        @param wait_timeout the time that a command that resumes a thread waits for a thread to pause, in
        milliseconds, if not the default

        @return the report, including any command failure (see makeReport())
        @throw DEBUG-MCP-ERROR a negative wait timeout was supplied
    */
    public hash<auto> execute(softlist<string> cmds, *int wait_timeout) {
        int old_timeout = waitTimeout;
        if (exists wait_timeout) {
            if (wait_timeout < 0) {
                throw "DEBUG-MCP-ERROR", sprintf("the timeout cannot be negative: %d", wait_timeout);
            }
            waitTimeout = wait_timeout;
        }
        on_exit waitTimeout = old_timeout;
        foreach string cmd in (cmds) {
            processCmdLine(cmd);
            if (exists commandError) {
                break;
            }
        }
        commandsDone();
        return makeReport();
    }

    #! Called after the commands of execute() before the report is made; does nothing by default
    /** A subclass waits for the end of a program whose thread left it, so that the report gives the end
    */
    private commandsDone() {
    }

    #! Returns the report of what happened since the last report, and the state of the debugger
    /** @param extra keys that are added to the report, such as the result of a tool

        @return a hash with the keys:
        - \c ok: @ref False if a command failed
        - \c error: the error of the command that failed
        - \c text: the text that the commands and the debugger printed
        - \c timedOut: @ref True if no thread paused before the time of a command passed, so that the program was
          paused
        - \c events: the events of the debugger, each with its \c text, such as
          <tt>Paused at breakpoint 1 at main.q:3 (thread 2)</tt>, and its \c tid, \c file, \c line, \c function, the
          \c reason of a stop, the \c exception of a stop at an exception with the \c hint of a common pitfall, and the
          \c breakpoint of an event of a breakpoint
        - \c programOutput: the output of the program, and \c logOutput: the messages of logpoints, each with its
          thread, where consecutive identical messages are given once with their count, as
          <tt>[thread 2] i=3 (x48)</tt>; each gives the last @ref MaxOutputLines lines, after a line such as
          <tt>[12 earlier lines are omitted]</tt>, and \c programOutputOmitted or \c logOutputOmitted the number of
          lines before them that are left out (see limitOutput())
        - \c programEnd: the end of the program, with the \c exception that ended it, or \c terminated if the debugger
          ended it
        - \c state: the state of the debugger; see getState()

        The text that the debugger printed outside of a command, as for a pause, is a part of \c text
    */
    public hash<auto> makeReport(*hash<auto> extra) {
        list<hash<auto>> objs;
        {
            AutoLock al(objectLock);
            objs = objects;
            objects = ();
        }
        hash<auto!> rv = {"ok": True};
        list<hash<auto>> events = ();
        string text = "";
        string output = "";
        string log = "";
        foreach hash<auto> o in (objs) {
            switch (o.type) {
                case "result":
                    text += o.output;
                    if (!o.ok && rv.ok) {
                        rv.ok = False;
                        rv.error = o.error;
                    }
                    if (o.timedOut) {
                        rv.timedOut = True;
                    }
                    break;
                case "event":
                    # that a thread continues is the result of the tool that resumed it
                    if (o.event != DebugEventCmd::Run) {
                        push events, DebugMcpSession::summarizeEvent(o);
                    }
                    break;
                case "output":
                    # the messages of logpoints are output of the debugger; each line tells its thread
                    if (o.category == "console") {
                        log += o.tid
                            ? (map sprintf("[thread %d] %s\n", o.tid, $1), o.text.split("\n")).join("")
                            : o.text;
                    } else {
                        output += o.text;
                    }
                    break;
                case "end":
                    rv.programEnd = o - "type";
                    break;
                case "message":
                    text += o.text;
                    break;
                case "error":
                    text += sprintf("error of the debug server: %s: %s\n", o.command, o.error);
                    break;
            }
        }
        if (text.val()) {
            rv.text = text;
        }
        if (events) {
            rv.events = events;
        }
        if (output.val()) {
            rv += DebugMcpSession::limitOutput("programOutput", output);
        }
        # a logpoint in a loop logs the same message again and again: repeated messages are given once
        if (log.val()) {
            rv += DebugMcpSession::limitOutput("logOutput", log, True);
        }
        rv += extra;
        rv.state = getState();
        return rv;
    }

    #! Returns the state of the debugger
    /** @return a hash with the keys \c programId and \c threadId, the current program and thread, if any;
        \c paused, @ref True if the current thread is paused; and \c programEnded, @ref True if the program ended
    */
    public hash<auto> getState() {
        *softint pgm_id = getContextValue('programId');
        *softint tid = getContextValue('threadId');
        hash<auto!> rv = {
            "programEnded": isProgramEnded(),
        };
        if (exists pgm_id) {
            rv.programId = pgm_id;
            if (exists tid) {
                rv.threadId = tid;
                rv.paused = isThreadPaused(pgm_id, tid);
            }
        }
        return rv;
    }

    #! Returns the filters of the exceptions that pause threads, as given to the exception filter tool
    /** @return the filters, as \c "user", \c "system", \c "uncaught" or exception codes; <tt>(&quot;none&quot;,)</tt> if no
        exception pauses threads
    */
    public list<string> getExceptionFilters() {
        *list<auto> l = doCommand({"cmd": "exception/filter/get"}, False).result;
        return l ? (map string($1), l) : ("none",);
    }

    #! Makes a thread the current thread, if given, and returns the current thread
    /** @throw DEBUG-COMMAND there is no current thread
    */
    public int selectThread(*int tid) {
        if (exists tid) {
            setContextValue('threadId', tid);
        }
        return checkThreadId();
    }

    #! Returns the call stack of a thread, without the frames of the debugger
    /** @param tid the thread; the current thread if not given

        @return the frames from the top, each with a zero-based \c frame number and a \c function.
        A frame can omit its \c file, \c line or \c column when the location is unavailable.
        A mapped source supplies the file and adjusted line without a column. When present, the column
        counts characters from 1. Only the current frame has \c current set to @ref True.
    */
    public list<hash<auto>> getStack(*int tid) {
        return getFrames(selectThread(tid));
    }

    #! Returns the call stack of a paused thread, without the frames of the debugger; see getStack()
    private list<hash<auto>> getFrames(int t) {
        list<auto> stack = doCommand({"cmd": "thread/stack", "tid": t}, False).result ?? ();
        list<hash<auto>> rv = ();
        foreach hash<auto> frame in (DebugCommandLine::getShownFrames(stack)) {
            hash<auto!> f = {
                "frame": $#,
                "function": frame.name,
            };
            if (frame.source) {
                f.file = frame.source;
                f.line = frame.line + frame.offset;
            } else if (frame.file && frame.file != "<builtin>") {
                # a thread at the start of a program has no file and line
                f.file = frame.file;
                if (frame.line > 0) {
                    f.line = frame.line;
                    if (exists frame.column && frame.column >= 0) {
                        f.column = DebugCommandLine::getCharColumn(getSourceLine(frame.file, frame.line),
                            frame.column);
                    }
                }
            }
            if (frame.current) {
                f.current = True;
            }
            push rv, f;
        }
        return rv;
    }

    #! Returns where the current thread is paused and its variables, for the report of a pause
    /** A pause stops a thread wherever it is, as in a loop that does not end, so its report tells where it is

        @return \c frames: the call stack of the current thread, as getStack() gives it, at most
        @ref MaxDetailFrames frames from the top, with \c framesOmitted giving the count only when frames are omitted, and
        \c variables: the local variables of its top frame, as getVariables() gives them; nothing if the current
        thread is not paused, or \c detailsError if they could not be read, as when the thread ended meanwhile
    */
    public *hash<auto> getPauseDetails() {
        if (!getState().paused) {
            return;
        }
        try {
            list<hash<auto>> frames = getStack();
            hash<auto!> rv = {
                "variables": getVariables(NOTHING, 0).variables,
            };
            if (frames.size() > MaxDetailFrames) {
                rv.framesOmitted = frames.size() - MaxDetailFrames;
                frames = frames[0..MaxDetailFrames - 1];
            }
            return {"frames": frames} + rv;
        } catch (hash<ExceptionInfo> ex) {
            # the thread can continue or end before the details are read; the report tells why they are missing
            return {"detailsError": sprintf("%s: %s", ex.err, ex.desc)};
        }
    }

    #! Returns the local variables of a frame, or the elements, keys or members of a value
    /** @param tid the thread; the current thread if not given
        @param frame the frame, as given by getStack(); the current frame of the thread if not given
        @param path the path of a value, as \c "h", \c "h.lines[1]" or \c "obj.member{key}", whose elements, keys or
        members are returned; the local variables of the frame if not given
        @param start the index of the first element, key or member that is returned

        @return the description of the value of the path, with its \c type and \c value, and its elements, keys or
        members in \c children (at most @ref MaxChildren), or the local variables of the frame in \c variables; each
        child or variable has its \c name, \c type and \c value, \c size if it has elements, keys or members, and a
        local variable has its \c declaredType, and \c unassigned if it was declared but not assigned

        @throw DEBUG-ERROR the path does not exist
    */
    public hash<auto> getVariables(*int tid, *int frame, *string path, int start = 0) {
        int t = selectThread(tid);
        hash<auto!> cmd = {"tid": t};
        if (exists frame) {
            cmd.frameid = frame;
        }
        *list<auto> locals = doCommand(cmd + {"cmd": "thread/local//list"}, False).result;
        if (!path.val()) {
            list<hash<auto>> vars = ();
            foreach string name in (sort(locals ?? ())) {
                hash<auto> d = doCommand(cmd + {"cmd": "thread/variable/get", "root": {"local": name},
                    "serialize": True, "serializeMax": MaxInlineSize}, False).result;
                # the implicit argument list of a function without arguments says nothing
                if (name == "argv" && d.type == "nothing") {
                    continue;
                }
                push vars, {"name": name} + DebugMcpSession::describeValue(d, d.serialized);
            }
            return {"variables": vars};
        }
        hash<auto> pv = DebugCommandLine::parseVariablePath(path);
        cmd += {
            "cmd": "thread/variable/get",
            "root": inlist(pv.name, locals ?? ()) ? {"local": pv.name} : {"global": pv.name},
            "path": pv.path,
        };
        hash<auto> d = doCommand(cmd + {"serialize": True, "serializeMax": MaxInlineSize}, False).result;
        hash<auto!> rv = {"path": path} + DebugMcpSession::describeValue(d, d.serialized);
        if (d.indexed || d.named) {
            d = doCommand(cmd + {"children": True, "start": start, "count": MaxChildren}, False).result;
            rv.children = map {"name": $1.name} + DebugMcpSession::describeValue($1), d.children;
            int total = d.indexed ?? d.named;
            if (start + rv.children.size() < total) {
                rv.more = total - start - rv.children.size();
            }
        }
        return rv;
    }

    #! Evaluates an expression with the variables of a frame
    /** @param expr the expression
        @param tid the thread; the current thread if not given
        @param frame the frame, as given by getStack(); the current frame of the thread if not given

        @return the description of the value with its \c type and \c value, and \c size if it has elements, keys or
        members; see getVariables() for them
    */
    public hash<auto> evaluate(string expr, *int tid, *int frame) {
        int t = selectThread(tid);
        hash<auto!> cmd = {"cmd": "thread/evaluate", "tid": t, "expression": expr, "serialize": True};
        if (exists frame) {
            cmd.frameid = frame;
        }
        hash<auto> d = doCommand(cmd, False).result;
        return {"expression": expr} + DebugMcpSession::describeValue(d, d.serialized);
    }

    #! Sets a data breakpoint, which pauses the thread that changes a variable or an element or key of its value
    /** @param variable the variable, with an optional path into its value, as \c "h.lines[1]" (see
        @ref DebugCmdLine::DebugCommandLine::parseVariablePath() "DebugCommandLine::parseVariablePath()"): a local
        variable of the frame, or a global variable
        @param tid the thread, which becomes the current thread; the current thread if not given; when neither
        \a tid nor \a frame is given and the current thread is not paused, a global variable is watched without a
        thread
        @param frame the frame, as given by getStack(); the current frame of the thread if not given
        @param condition an expression that must be true, with the variables of the frame of the thread that changed
        the value, for the thread to pause
        @param hit_condition a hit condition, as for breakpoints, counting the changes with the condition true
        @param max_elements the most elements and keys in all that the value can have (at most 100000, the default)

        @return the report (see makeReport()) with \c dataBreakpoint, the number of the data breakpoint, which
        qore_debug_delete_breakpoint deletes, \c description, the variable and its path, and \c local, @ref True for
        a local variable; or with \c ok @ref False and the \c error if it cannot be set
    */
    public hash<auto> setDataBreakpoint(string variable, *int tid, *int frame, *string condition,
            *string hit_condition, *int max_elements) {
        hash<auto> info;
        hash<auto> opts = {
            "condition": condition,
            "hitCondition": hit_condition,
            "maxElements": max_elements,
        };
        try {
            hash<auto> pv = DebugCommandLine::parseVariablePath(variable);
            int pgm_id = checkProgramId();
            *softint t = tid ?? getContextValue('threadId');
            if (exists t && isThreadPaused(pgm_id, t)) {
                setContextValue('threadId', t);
                hash<auto!> cmd = {"tid": t};
                if (exists frame) {
                    cmd.frameid = frame;
                }
                *list<auto> locals = doCommand(cmd + {"cmd": "thread/local//list"}, False).result;
                info = doCommand(cmd + {
                    "cmd": "thread/databreakpoint/create",
                    "root": inlist(pv.name, locals ?? ()) ? {"local": pv.name} : {"global": pv.name},
                    "path": pv.path,
                } + opts, False).result;
            } else {
                if (exists tid || exists frame) {
                    throw "DEBUG-MCP-ERROR", sprintf("%s; a variable of the frames of a thread is watched while the "
                        "thread is paused", exists t ? sprintf("thread %d is not paused", t) : "no thread is paused");
                }
                # without a paused thread, a global variable
                info = doCommand({
                    "cmd": "program/" + pgm_id + "/databreakpoint//create",
                    "root": {"global": pv.name},
                    "path": pv.path,
                } + opts, False).result;
            }
        } catch (hash<ExceptionInfo> ex) {
            return makeReport({"ok": False, "error": DebugCommandLine::getErrorText(ex)});
        }
        return makeReport({
            "dataBreakpoint": info.id,
            "description": info.description,
            "local": info.local,
        });
    }

    #! Returns True if a debugged program has a data breakpoint with the given number
    public bool isDataBreakpoint(int id) {
        try {
            *list<auto> l = doCommand({"cmd": "program//databreakpoint//list"}, False).result;
            return boolean(select l ?? (), $1.id == id);
        } catch (hash<ExceptionInfo> ex) {
            # a debug server that has no data breakpoints
            return False;
        }
    }

    #! Pauses the current program, and waits for a thread to pause as long as the wait timeout
    /** @return the report; see makeReport()
    */
    public hash<auto> pause() {
        int pgm_id = checkProgramId();
        # a paused thread is not paused again
        *softint tid = getContextValue('threadId');
        if (exists tid && isThreadPaused(pgm_id, tid)) {
            printfImpl("thread %d is paused\n", tid);
            return makeReport();
        }
        expectStop();
        {
            on_error cancelStop();
            doCommand({"cmd": "program/" + pgm_id + "/stop"}, False);
        }
        waitForStop();
        return makeReport();
    }

    #! Returns the output in a report: its last lines, and the number of the lines before them
    /** @param key the key of the output in the report, as \c "logOutput"
        @param output the output
        @param collapse if @ref True, consecutive identical lines are given once with their count, as
        <tt>[thread 2] i=3 (x48)</tt>; the lines stay in their order, as the order of the lines of threads matters

        @return the output in \c key, as @ref MaxOutputLines lines at most, after a line that tells how many lines
        of the output are omitted before them, and their number in <tt>key + "Omitted"</tt>; a line that is given
        with its count counts as that many lines of the output
    */
    static hash<auto> limitOutput(string key, string output, bool collapse = False) {
        list<string> lines = output.split("\n");
        # the output that ends with a line ends with an empty element
        if (lines && lines.last() == "") {
            pop lines;
        }
        # the lines of the output with the number of times that each is repeated
        list<hash<auto>> runs = ();
        foreach string line in (lines) {
            if (collapse && runs && runs.last().line == line) {
                ++runs[runs.size() - 1].count;
            } else {
                push runs, {"line": line, "count": 1};
            }
        }
        hash<auto> rv = {};
        if (runs.size() > MaxOutputLines) {
            # the lines of the output that are omitted, also those of repeated lines
            int omitted = 0;
            map omitted += $1.count, runs[0..runs.size() - MaxOutputLines - 1];
            rv{key + "Omitted"} = omitted;
            runs = runs[runs.size() - MaxOutputLines..];
            # the output tells itself that it is the end only
            unshift runs, {"line": sprintf("[%d earlier line%s omitted]", omitted, omitted == 1 ? " is" : "s are"),
                "count": 1};
        }
        rv{key} = (map $1.count > 1 ? sprintf("%s (x%d)", $1.line, $1.count) : $1.line, runs).join("\n") + "\n";
        return rv;
    }

    #! Returns the description of a value for a tool, with its whole value in \c text if it is given
    /** @param d the description of the value by the debugger
        @param full the serialized value, as given by the debugger, if available

        @return the \c type and the short \c value, \c size for a value with elements, keys or members, the
        \c declaredType and \c unassigned of a local variable, and \c text, the whole value written as in %Qore, or
        the string itself for a string, with \c truncated if it is longer than @ref MaxValueText characters
    */
    static hash<auto> describeValue(hash<auto> d, *hash<auto> full) {
        hash<auto!> rv = {"type": d.type, "value": d.value};
        if (full) {
            auto v = AbstractDebugControl::unserialize(full);
            string text = v.typeCode() == NT_STRING ? v : AbstractDebugControl::formatValue(v);
            if (text.length() > MaxValueText) {
                text = text.substr(0, MaxValueText);
                rv.truncated = True;
            }
            # the text is given when it says more than the short value
            if (text != d.value) {
                rv.text = text;
            }
        }
        if (d.indexed || d.named) {
            rv.size = d.indexed ?? d.named;
        }
        if (exists d.declaredType) {
            rv.declaredType = d.declaredType;
        }
        if (d.unassigned) {
            rv.unassigned = True;
        }
        return rv;
    }

    #! Returns the reason of an interrupt event of the debugger for a report
    /** @return \c "start" (the start of the program), \c "thread start", \c "breakpoint", \c "step", \c "pause" (a
        pause that was requested, as when the time of a command passed), \c "function entry", \c "function exit",
        \c "exception", \c "end of code", \c "thread end" or \c "data breakpoint". For other events the result is \c d.func,
        falling back to \c "stop" when absent.
    */
    static string getStopReason(hash<auto> d) {
        switch (d.func) {
            case "attach": return d.programstart === False ? "thread start" : "start";
            case "step": return (d.bkptid || d.bkptids) ? "breakpoint" : (d.pause ? "pause" : "step");
            case "funcEnter": return (d.bkptid || d.bkptids) ? "breakpoint" : "function entry";
            case "funcExit": return "function exit";
            case "exception": return "exception";
            case "exit": return "end of code";
            case "detach": return "thread end";
            case DebugDataBreakpointFunc: return "data breakpoint";
        }
        return d.func ?? "stop";
    }

    #! Returns the summary of an event object of the JSON output for a report
    static hash<auto> summarizeEvent(hash<auto> o) {
        hash<auto!> rv = {"text": o.text};
        hash<auto> d = o.data ?? {};
        switch (o.event) {
            case DebugEventCmd::Interrupt:
                rv.reason = DebugMcpSession::getStopReason(d);
                if (exists d.tid) {
                    rv.tid = d.tid;
                }
                if (exists d.file) {
                    rv.file = d.file;
                }
                if (d.line > 0) {
                    rv.line = d.line;
                }
                # the function of the statement, as the stack tool gives it
                if (d.stack) {
                    *string func = DebugCommandLine::getShownFrames(d.stack)[0].name;
                    if (func) {
                        rv.function = func;
                    }
                }
                if (d.bkptids) {
                    rv.breakpoints = d.bkptids;
                } else if (d.bkptid) {
                    rv.breakpoints = (d.bkptid,);
                }
                # the data breakpoints whose values changed, with the old and new values
                if (d.hits) {
                    rv.dataBreakpoints = map (
                        "id": $1.id,
                        "variable": $1.description,
                        "old": {"type": $1.old.type, "value": $1.old.text},
                        "new": {"type": $1.new.type, "value": $1.new.text},
                    ), d.hits;
                }
                # the value that the function returned to a thread that ran until it returned
                if (d.returned) {
                    rv.returned = {"function": d.returned.function} + DebugMcpSession::describeValue(
                        AbstractDebugControl::describe(AbstractDebugControl::unserialize(d.returned.value)),
                        d.returned.value);
                }
                if (d.func == "exception") {
                    rv.exception = d.exception{"err", "desc"};
                    if (d.uncaught) {
                        rv.exception.uncaught = True;
                    }
                    if (o.hint) {
                        rv.hint = o.hint;
                    }
                }
                break;
            case DebugEventCmd::Breakpoint:
                rv.breakpoint = d.info.id;
                rv.change = d.event;
                if (*hash<auto> st = d.info.statements[0]) {
                    rv.file = st.file;
                    rv.line = st.start_line + st.offset;
                }
                break;
            case DebugEventCmd::DataBreakpoint:
                rv.dataBreakpoint = d.info.id;
                rv.change = d.event;
                rv.variable = d.info.description;
                switch (d.event) {
                    case DebugDataBreakpointChange::Removed:
                        # why it ended, with the last value of the variable
                        if (d.reason) {
                            rv.reason = d.reason;
                        }
                        if (d.last) {
                            rv.last = {"type": d.last.type, "value": d.last.text};
                        }
                        break;
                    case DebugDataBreakpointChange::Changed:
                        # a change made by a thread that cannot be paused; no thread pauses
                        rv.old = {"type": d.old.type, "value": d.old.text};
                        rv.new = {"type": d.new.type, "value": d.new.text};
                        rv.foreign = True;
                        if (exists d.writertid) {
                            rv.writerTid = d.writertid;
                        }
                        break;
                }
                break;
            case DebugEventCmd::Run:
                rv.tid = d.tid;
                break;
        }
        return rv;
    }
}
}
