# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreReplWebSocketConnection class definition

/** QoreReplWebSocketConnection.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! WebSocket connection for remote REPL access
/** Each connection gets its own QoreRepl instance for session isolation.

    @par Message Protocol
    All messages are JSON-encoded with a \c type field indicating the message type.

    @par Client to Server Messages
    - \c eval: Evaluate code
    - \c command: Execute REPL command
    - \c interrupt: Interrupt execution (not yet implemented)
    - \c subscribe: Selects the optional asynchronous messages: \c activity (boolean) enables \c activity messages
    - \c ping: Keepalive ping

    @par Server to Client Messages
    - \c result: Evaluation result
    - \c error: Error response
    - \c prompt: Current prompt state
    - \c output: Captured output (stdout/stderr)
    - \c pong: Response to ping
    - \c session: Session info on connect
    - \c exit: Session termination notification
    - \c thread: A background thread started by the session's code started, was asked to cancel, or ended
    - \c activity: The session's Program became idle or active (only after a \c subscribe message enabling it)
    - \c subscribed: The optional messages selected, in response to \c subscribe
    - \c programReplaced: \c /reset replaced the session's Program

    Each connection creates a Program with @ref Qore::Program::setOutput() "Program::setOutput()".
    Its standard output and error are delivered in queue order, asynchronously with respect to results and
    prompts. A slow consumer causes writes to raise PROGRAM-OUTPUT-ERROR at 256 pending events. Each write
    must be UTF-8 and at most 65536 bytes. Direct native descriptor writes remain process-wide.

    Separately, the handler's default transport limit disconnects a client at 256 queued HTTP/1.1 frames
    or a full HTTP/2 or HTTP/3 stream buffer. Disconnect closes the session and discards pending output.
    Background code can continue running, but its output cannot reach another connection or fall back to
    the process streams. Without a reader its writes are subject to the same 256-entry queue limit.

    @see QoreReplWebSocketHandler
*/
public class QoreReplWebSocketConnection inherits WebSocketHandler::WebSocketConnection {
    public {
        #! Protocol version
        const ProtocolVersion = "1.0";
    }

    private {
        #! Action session implementation
        QoreReplActionSession session;
    }

    #! Creates a new REPL WebSocket connection
    /** @param handler The parent WebSocket handler
        @param repl_options Optional configuration for the QoreRepl instance
    */
    constructor(WebSocketHandler::WebSocketHandler handler, *hash<auto> repl_options)
            : WebSocketConnection(handler) {
        session = new QoreReplActionSession((repl_options ?? {}) + {"capture_output": True});
    }

    #! Called when the connection is registered and ready
    /** Sends session info to the client
    */
    registered() {
        # thread and activity events are sent as they happen, from the session's delivering thread; the emitter is
        # set once the connection is registered, as only a registered connection is closed with connectionClosed(),
        # which ends them
        session.setEmitter(\emitEvent());
        hash<auto> info = session.getSessionInfo();
        sendMessage({
            "type": "session",
            "sessionId": info.sessionId,
            "version": info.version,
            "qoreVersion": info.qoreVersion,
        });
        sendEvents(session.getPromptEvents(NOTHING));
    }

    #! Called when a message is received from the client
    /** @param msg The JSON message string
    */
    gotMessage(string msg) {
        hash<auto> request;
        try {
            request = parse_json(msg, json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            sendError(NOTHING, "JSON-PARSE-ERROR", sprintf("Invalid JSON: %s", ex.desc));
            return;
        }

        try {
            handleRequest(request);
        } catch (hash<ExceptionInfo> ex) {
            # a value of the request has a wrong type; any other exception closes the connection
            if (ex.err != "RUNTIME-TYPE-ERROR" && ex.err != "RUNTIME-OVERLOAD-ERROR") {
                rethrow;
            }
            sendError(request.id.typeCode() == NT_STRING ? request.id : NOTHING, "INVALID-REQUEST",
                "a value of the request has a wrong type");
        }
    }

    #! Handles a request
    /** @param request the request

        @throw RUNTIME-TYPE-ERROR a value of the request has a wrong type
        @throw RUNTIME-OVERLOAD-ERROR a value given to a method has a wrong type
    */
    private handleRequest(hash<auto> request) {
        string type = request.type ?? "";
        *string id = request.id;

        switch (type) {
            case "eval":
                handleEval(id, request.code);
                break;

            case "command":
                handleCommand(id, request.command);
                break;

            case "complete":
                handleComplete(id, request.input);
                break;

            case "interrupt":
                handleInterrupt(id);
                break;

            case "subscribe":
                handleSubscribe(id, request.activity);
                break;

            case "ping":
                sendMessage({"type": "pong", "id": id});
                break;

            default:
                sendError(id, "UNKNOWN-MESSAGE-TYPE", sprintf("Unknown message type: %y", type));
        }
    }

    #! Called when the connection is closed
    /** Ends the session's events; the session's Program is released with the connection
    */
    connectionClosed() {
        session.close();
    }

    #! Returns the session ID
    string getSessionId() {
        return session.getSessionId();
    }

    #! Returns the REPL instance
    QoreRepl getRepl() {
        return session.getRepl();
    }

    #! Handles an eval request
    /** @param id Optional request ID for correlation
        @param code The code to evaluate
    */
    private handleEval(*string id, *string code) {
        if (!exists code) {
            sendError(id, "MISSING-PARAMETER", "Missing 'code' parameter");
            return;
        }
        sendEvents(session.handleAction("repl-eval", {
            "code": code,
            "id": id,
        }));
    }

    #! Handles a command request
    /** @param id Optional request ID for correlation
        @param command The REPL command to execute
    */
    private handleCommand(*string id, *string command) {
        if (!exists command) {
            sendError(id, "MISSING-PARAMETER", "Missing 'command' parameter");
            return;
        }
        sendEvents(session.handleAction("repl-command", {
            "command": command,
            "id": id,
        }));
    }

    #! Handles a completion request
    /** @param id Optional request ID for correlation
        @param input The current input string to complete
    */
    private handleComplete(*string id, *string input) {
        if (!exists input) {
            sendError(id, "MISSING-PARAMETER", "Missing 'input' parameter");
            return;
        }
        list<hash<CompletionItem>> items = session.getRepl().getCompletionDetails(input);
        sendMessage({
            "type": "completion",
            "id": id,
            "items": items,
        });
    }

    #! Handles a subscribe request
    /** @param id Optional request ID for correlation
        @param activity True to send \c activity messages
    */
    private handleSubscribe(*string id, auto activity) {
        if (exists activity && activity.typeCode() != NT_BOOLEAN) {
            sendError(id, "INVALID-PARAMETER", "Parameter 'activity' must be a boolean");
            return;
        }
        bool enabled = activity ?? False;
        session.setActivityEvents(enabled);
        sendMessage({"type": "subscribed", "id": id, "activity": enabled});
    }

    #! Handles an interrupt request
    /** @param id Optional request ID for correlation

        @note Currently not implemented - Qore doesn't support thread interruption
    */
    private handleInterrupt(*string id) {
        sendEvents(session.handleAction("repl-interrupt", {"id": id}));
    }

    #! Sends the current prompt state
    private sendPrompt() {
        sendEvents(session.getPromptEvents(NOTHING));
    }

    #! Sends an error response
    /** @param id Optional request ID for correlation
        @param error Error code
        @param description Error description
        @param ex Optional exception info for location
    */
    private sendError(*string id, string error, string description, *hash<ExceptionInfo> ex) {
        # Use += to initialize msg so that the variable type stays hash<auto> rather than
        # being inferred as a more specific hash type that wouldn't allow adding .location
        hash<auto> msg += {
            "type": "error",
            "id": id,
            "error": error,
            "description": description,
        };

        if (ex && ex.file) {
            msg.location = {
                "file": ex.file,
                "line": ex.line,
            };
        }

        sendMessage(msg);
    }

    #! Sends a JSON message to the client
    /** @param data The data to send as JSON
    */
    private sendMessage(hash<auto> data) {
        send(make_json(data));
    }

    #! Sends output to the client
    /** @param stream The output stream (stdout or stderr)
        @param text The output text
    */
    sendOutput(string stream, string text) {
        sendMessage({
            "type": "output",
            "stream": stream,
            "text": text,
        });
    }

    #! Sends an asynchronous event of the session; called on the session's delivering thread
    private emitEvent(hash<auto> event) {
        sendEvents((event,));
    }

    #! Returns the wire form of a thread's summary
    private static hash<auto> makeThreadInfo(hash<auto> t) {
        return {
            "tid": t.tid,
            "threadId": t.thread_id,
            "parentTid": t.parent_tid,
            "parentThreadId": t.parent_thread_id,
            "name": t.name,
            "start": t.start,
        };
    }

    private sendEvents(list<hash<auto>> events) {
        foreach hash<auto> evt in (events) {
            string ev = evt.event ?? "";
            hash<auto> data = evt.data ?? {};
            switch (ev) {
                case "repl-output":
                    sendOutput(data.stream, data.text);
                    break;
                case "result":
                case "repl-result":
                    sendMessage({
                        "type": "result",
                        "id": data.request_id,
                        "value": data.value,
                        "valueType": data.value_type,
                        "duration": data.duration_ms,
                    });
                    break;

                case "error":
                case "repl-error":
                    sendError(data.request_id, data.code ?? "REPL-ERROR", data.message ?? "REPL error",
                        data.details);
                    break;

                case "prompt":
                case "repl-prompt":
                    sendMessage({
                        "type": "prompt",
                        "value": data.value,
                        "needsMoreInput": data.needs_more_input,
                        "indentLevel": data.indent_level ?? 0,
                    });
                    break;

                case "completion":
                case "repl-completion":
                    sendMessage({
                        "type": "completion",
                        "id": data.request_id,
                        "items": data.items ?? (),
                    });
                    break;

                case "repl-thread": {
                    hash<auto> msg = {"type": "thread", "event": data.kind} + makeThreadInfo(data) + {
                        "running": data.running,
                        "notices": data.notices,
                    };
                    if (data.kind == "finished") {
                        msg += {
                            "outcome": data.outcome,
                            "durationMs": data.duration_ms,
                            "error": data.error,
                            "cleanupError": data.cleanup_error,
                        };
                    } else if (data.kind == "cancel-requested") {
                        msg.cancelReason = data.cancel_reason;
                    }
                    sendMessage(msg);
                    break;
                }

                case "repl-activity":
                    sendMessage({
                        "type": "activity",
                        "idle": data.idle,
                        "running": data.running,
                    });
                    break;

                case "repl-program-replaced":
                    sendMessage({
                        "type": "programReplaced",
                        "programId": data.program_id,
                        "running": data.running,
                        "threads": (map makeThreadInfo($1) + {"cancelRequested": $1.cancel_requested},
                            data.threads) ?? (),
                    });
                    break;

                case "exit":
                case "repl-exit":
                    sendMessage({
                        "type": "exit",
                        "reason": data.reason ?? "user_request",
                    });
                    stop();
                    break;
            }
        }
    }
}

} # namespace QoreRepl
