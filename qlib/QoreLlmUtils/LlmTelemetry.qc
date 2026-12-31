# -*- mode: qore; indent-tabs-mode: nil -*-

/*  LlmTelemetry.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace QoreLlmUtils {

#! Provider-neutral helpers for LLM observability
/** The helpers in this class deliberately avoid raw prompt / completion
    capture.  They produce safe summaries and normalized usage counters that
    applications can persist, price, filter, or export according to their own
    security policy.

    @note This class is policy-free: it does not calculate costs, make access
        control decisions, or persist telemetry.

    @par Example
    @code{.py}
hash<LlmTokenUsage> usage = LlmTelemetry::normalizeUsage(provider_usage);
    @endcode
*/
public class LlmTelemetry {
    #! Normalizes provider usage counters into a stable token accounting shape
    /** \c output_tokens keeps the meaning of the provider's own count: OpenAI reports its reasoning tokens as
        part of the completion / output count, while formats such as Gemini report thinking tokens separately;
        \c reasoning_in_output in the result says which applies, so cost calculations add \c reasoning_tokens to
        \c output_tokens only when it is @ref False.  Usage that was already normalized by a provider module, such
        as \c GeminiBodyShape::normalizeUsage(), keeps its explicit \c reasoning_in_output.
        A total reported by the provider is preserved; a missing total is derived without adding a reasoning
        count that the provider already includes in its output count.  The cached input tokens are read from the
        counters of each provider format, including DeepSeek's \c prompt_cache_hit_tokens; a count that a provider
        reports in more than one counter is counted once.

        @param raw provider-specific usage hash or @ref NOTHING

        @return normalized token counters

        @see @ref QoreLlmUtils::LlmTokenUsage
    */
    static hash<LlmTokenUsage> normalizeUsage(auto raw) {
        if (raw.typeCode() != NT_HASH) {
            return <LlmTokenUsage>{};
        }
        hash<auto> usage = cast<hash>(raw);
        int input_tokens = firstInt(usage, (
            "input_tokens", "prompt_tokens", "inputTokens",
            "promptTokenCount", "prompt_token_count", "tokens_in"));
        int output_tokens = firstInt(usage, (
            "output_tokens", "completion_tokens", "outputTokens",
            "candidatesTokenCount", "completion_token_count",
            "tokens_out"));
        int cached_input_tokens = firstInt(usage, (
            "cached_input_tokens", "cache_read_input_tokens",
            "cachedInputTokens", "cacheReadInputTokens",
            "cached_content_token_count", "cachedContentTokenCount", "prompt_cache_hit_tokens"));
        int cache_creation_input_tokens = firstInt(usage, (
            "cache_creation_input_tokens", "cache_write_input_tokens",
            "cacheCreationInputTokens", "cacheWriteInputTokens"));
        # formats such as Gemini report their thinking tokens separately from the output count
        int separate_reasoning_tokens = firstInt(usage, ("thoughtsTokenCount",));
        # OpenAI reports its reasoning tokens as part of the completion / output count; usage that was already
        # normalized says explicitly whether its reasoning count is part of the output count
        int included_reasoning_tokens = firstInt(usage, (
            "reasoning_tokens", "thinking_tokens", "reasoningTokens"));
        if (usage.reasoning_in_output === False) {
            separate_reasoning_tokens = max(separate_reasoning_tokens, included_reasoning_tokens);
            included_reasoning_tokens = 0;
        }
        int embedding_tokens = firstInt(usage, ("embedding_tokens", "embeddingTokens"));
        int reranker_tokens = firstInt(usage, (
            "reranker_tokens", "rerank_tokens", "rerankerTokens",
            "rerankTokens"));

        if (usage.prompt_tokens_details.typeCode() == NT_HASH) {
            hash<auto> details = cast<hash>(usage.prompt_tokens_details);
            cached_input_tokens = max(cached_input_tokens,
                firstInt(details, ("cached_tokens", "cachedTokens")));
            cache_creation_input_tokens = max(cache_creation_input_tokens,
                firstInt(details, ("cache_write_tokens", "cache_creation_input_tokens")));
        }
        if (usage.input_token_details.typeCode() == NT_HASH) {
            hash<auto> details =
                cast<hash>(usage.input_token_details);
            cached_input_tokens = max(cached_input_tokens,
                firstInt(details, ("cache_read", "cache_read_input_tokens",
                    "cached_tokens")));
            cache_creation_input_tokens = max(cache_creation_input_tokens,
                firstInt(details, ("cache_creation",
                    "cache_creation_input_tokens", "cache_write")));
        }
        # the Responses API reports the cached input tokens of a request in its own detail object
        if (usage.input_tokens_details.typeCode() == NT_HASH) {
            hash<auto> details = cast<hash>(usage.input_tokens_details);
            cached_input_tokens = max(cached_input_tokens,
                firstInt(details, ("cached_tokens", "cachedTokens")));
            cache_creation_input_tokens = max(cache_creation_input_tokens,
                firstInt(details, ("cache_write_tokens", "cache_creation_input_tokens")));
        }
        foreach string key in (("completion_tokens_details", "output_tokens_details")) {
            if (usage{key}.typeCode() != NT_HASH) {
                continue;
            }
            hash<auto> details = cast<hash>(usage{key});
            included_reasoning_tokens = max(included_reasoning_tokens,
                firstInt(details, ("reasoning_tokens", "thinking_tokens")));
        }
        int reasoning_tokens = max(separate_reasoning_tokens, included_reasoning_tokens);
        if (!embedding_tokens && !output_tokens && !reasoning_tokens) {
            # an embedding response reports only its input and total counts; the total of a response with
            # generated output is not an embedding count
            embedding_tokens = firstInt(usage, ("total_tokens", "totalTokens"));
        }
        int total_tokens = firstInt(usage, (
            "total_tokens", "totalTokens", "totalTokenCount"));
        if (!total_tokens) {
            # a reasoning count that the provider reports as part of its output count must not be added again
            total_tokens = input_tokens + output_tokens + separate_reasoning_tokens;
        }

        hash<LlmTokenUsage> rv = <LlmTokenUsage>{
            "input_tokens": input_tokens,
            "output_tokens": output_tokens,
            "total_tokens": total_tokens,
            "cached_input_tokens": cached_input_tokens,
            "cache_creation_input_tokens": cache_creation_input_tokens,
            "reasoning_tokens": reasoning_tokens,
            "embedding_tokens": embedding_tokens,
            "reranker_tokens": reranker_tokens,
        };
        # no value when no tokens were reported
        if (input_tokens || output_tokens || total_tokens || reasoning_tokens) {
            rv.reasoning_in_output = !separate_reasoning_tokens && usage.reasoning_in_output !== False;
        }
        return rv;
    }

    #! Builds a safe summary for @ref LlmBackend::complete()
    /** @param system_prompt system prompt text; only length-derived counts are returned
        @param user_prompt user prompt text; only length-derived counts are returned
        @param output_schema optional structured-output schema
        @param opts optional request options

        @return safe request summary with no raw prompt content
    */
    static hash<auto> completionRequestSummary(string system_prompt,
            string user_prompt, *hash<auto> output_schema,
            *hash<LlmRequestOptions> opts) {
        hash<auto!> rv = {
            "message_count": 2,
            "system_prompt_bytes": system_prompt.length(),
            "user_prompt_bytes": user_prompt.length(),
            "estimated_input_tokens": estimateTextTokens(system_prompt)
                + estimateTextTokens(user_prompt),
            "structured_output": output_schema ? True : False,
        };
        addRequestOptions(\rv, opts);
        return rv;
    }

    #! Builds a safe summary for chat requests
    /** @param messages chat messages; only aggregate counts are returned
        @param tools optional tool definitions
        @param opts optional request options
        @param streaming True when summarizing a streaming request

        @return safe request summary with no raw message content
    */
    static hash<auto> chatRequestSummary(list<hash<ChatMessage>> messages,
            *list<hash<ToolDefinition>> tools,
            *hash<LlmRequestOptions> opts, bool streaming) {
        hash<auto!> role_counts = {};
        int text_bytes = 0;
        int content_part_count = 0;
        int image_part_count = 0;
        int file_part_count = 0;
        int tool_call_count = 0;
        foreach hash<ChatMessage> msg in (messages) {
            role_counts{msg.role} = (role_counts{msg.role} ?? 0) + 1;
            if (msg.content.val()) {
                text_bytes += msg.content.length();
            }
            if (msg.content_parts) {
                foreach hash<ContentPart> part in (msg.content_parts) {
                    ++content_part_count;
                    if (part.type == "text" && part.text.val()) {
                        text_bytes += part.text.length();
                    } else if (part.type == "image") {
                        ++image_part_count;
                    } else if (part.type == "file") {
                        ++file_part_count;
                    }
                }
            }
            if (msg.tool_calls) {
                tool_call_count += msg.tool_calls.size();
            }
        }

        list<string> tool_names = ();
        if (tools) {
            foreach hash<ToolDefinition> tool in (tools) {
                push tool_names, tool.name;
            }
        }

        hash<auto!> rv = {
            "message_count": messages.size(),
            "role_counts": role_counts,
            "text_bytes": text_bytes,
            "estimated_input_tokens": estimateTextTokensByBytes(text_bytes),
            "content_part_count": content_part_count,
            "image_part_count": image_part_count,
            "file_part_count": file_part_count,
            "tool_count": tools ? tools.size() : 0,
            "tool_names": tool_names,
            "assistant_tool_call_count": tool_call_count,
            "streaming": streaming,
        };
        addRequestOptions(\rv, opts);
        return rv;
    }

    #! Builds a safe summary for completion responses
    /** @param res completion response

        @return safe response summary with no raw response content
    */
    static hash<auto> completionResponseSummary(hash<LlmCompletionResult> res) {
        hash<auto!> rv = {
            "content_bytes": res.content.length(),
            "estimated_output_tokens": estimateTextTokens(res.content),
        };
        if (res.stop_reason.val()) {
            rv.stop_reason = res.stop_reason;
        }
        return rv;
    }

    #! Builds a safe summary for chat responses
    /** @param res chat response

        @return safe response summary with no raw response content
    */
    static hash<auto> chatResponseSummary(hash<ChatResponse> res) {
        hash<auto!> rv = {
            "stop_reason": res.stop_reason,
            "content_bytes": res.content.val() ? res.content.length() : 0,
            "estimated_output_tokens": res.content.val()
                ? estimateTextTokens(res.content) : 0,
            "tool_call_count": res.tool_calls ? res.tool_calls.size() : 0,
        };
        if (res.id.val()) {
            rv.id = res.id;
        }
        if (res.model.val()) {
            rv.model = res.model;
        }
        return rv;
    }

    #! Builds a safe summary for a streaming event
    /** @param event stream event; only aggregate delta metadata is returned
        @param delta_index zero-based stream delta index

        @return safe stream delta summary with no raw delta content
    */
    static hash<auto> streamDeltaSummary(hash<ChatStreamEvent> event,
            int delta_index) {
        hash<auto!> rv = {
            "delta_index": delta_index,
            "done": event.done,
            "delta_bytes": event.delta.val() ? event.delta.length() : 0,
        };
        if (event.event.val()) {
            rv.event = event.event;
        }
        if (event.raw.typeCode() == NT_HASH) {
            *string finish_reason = extractFinishReason(event.raw);
            if (finish_reason.val()) {
                rv.finish_reason = finish_reason;
            }
            if (event.raw.usage.typeCode() == NT_HASH) {
                rv.has_usage = True;
            }
        }
        return rv;
    }

    #! Dispatches a telemetry event to an observer
    /** @param observer optional observer callbacks
        @param event event to dispatch

        @note Observer exceptions are caught and ignored.
    */
    static notify(*hash<LlmTelemetryObserver> observer,
            hash<LlmTelemetryEvent> event) {
        if (!observer) {
            return;
        }
        callObserver(observer.event_callback, event);
        switch (event.type) {
            case "start":
                callObserver(observer.start_callback, event);
                break;
            case "stream_delta":
                callObserver(observer.stream_delta_callback, event);
                break;
            case "end":
                callObserver(observer.end_callback, event);
                break;
            case "error":
                callObserver(observer.error_callback, event);
                break;
            case "retry":
                callObserver(observer.retry_callback, event);
                break;
        }
    }

    #! Returns True if \a observer listens for physical attempt records (zero allocations)
    static bool hasAttemptListener(*hash<LlmTelemetryObserver> observer) {
        return observer && observer.attempt_callback ? True : False;
    }

    #! Maps an exception error code through @ref LlmAttemptKnownErrorCodes
    /** Returns a hash with \c error_code (the allow-listed code or @ref nothing) and \c error_code_unlisted
        (@ref True when a non-empty code was present but not in @ref LlmAttemptKnownErrorCodes).
    */
    static hash<auto> sanitizeAttemptErrorCode(*string err) {
        if (!err.val()) {
            return {"error_code": NOTHING, "error_code_unlisted": False};
        }
        if (LlmAttemptKnownErrorCodes{err}) {
            return {"error_code": err, "error_code_unlisted": False};
        }
        return {"error_code": NOTHING, "error_code_unlisted": True};
    }

    #! Extracts only \c host and \c port from a URL, stripping userinfo, path, query, and fragment
    static hash<auto> extractAttemptEndpoint(*string url) {
        if (!url.val()) {
            return {};
        }
        try {
            hash<UrlInfo> u = parse_url(url);
            hash<auto!> rv = {};
            if (u.host.val()) {
                rv.host = u.host;
            }
            if (exists u.port) {
                rv.port = u.port;
            } else if (u.host.val()) {
                string proto = (u.protocol ?? "").lwr();
                if (proto == "https" || proto == "wss") {
                    rv.port = 443;
                } else if (proto == "http" || proto == "ws") {
                    rv.port = 80;
                }
            }
            return rv;
        } catch () {
            return {};
        }
    }

    #! Classifies an exception into attempt outcome, send_state, http_status, error_code, and error_code_unlisted
    /** Uses \c ex.arg.request_sent (Batch VII's single source of truth) to distinguish \c NothingSent from
        \c Unknown; never reports \c NothingSent unless the transport proved nothing was written or the failure
        occurred before opening a connection.
    */
    static hash<auto> classifyAttemptException(hash<ExceptionInfo> ex, bool stream_had_delta = False,
            bool caller_callback_error = False) {
        hash<auto> err_info = sanitizeAttemptErrorCode(ex.err);
        *int http_status;
        *bool request_sent;
        if (ex.arg.typeCode() == NT_HASH) {
            hash<auto> arg = cast<hash>(ex.arg);
            if (exists arg.status_code && arg.status_code.toInt() > 0) {
                http_status = arg.status_code.toInt();
            }
            if (exists arg.request_sent && arg.request_sent.typeCode() == NT_BOOLEAN) {
                request_sent = arg.request_sent;
            }
        }

        enum<LlmAttemptOutcome> outcome;
        enum<LlmAttemptSendState> send_state = LlmAttemptSendState::Unknown;

        if (caller_callback_error) {
            outcome = LlmAttemptOutcome::CallerError;
            if (stream_had_delta) {
                send_state = LlmAttemptSendState::CompletelySent;
            }
        } else if (ex.err == "LLM-CANCELLED" || ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
            outcome = LlmAttemptOutcome::Cancelled;
            if (stream_had_delta) {
                send_state = LlmAttemptSendState::CompletelySent;
            } else if (request_sent === False) {
                send_state = LlmAttemptSendState::NothingSent;
            }
        } else if (exists http_status && http_status >= 400) {
            outcome = LlmAttemptOutcome::HttpError;
            send_state = LlmAttemptSendState::CompletelySent;
        } else {
            outcome = LlmAttemptOutcome::TransportError;
            if (stream_had_delta) {
                send_state = LlmAttemptSendState::CompletelySent;
            } else if (request_sent === False
                    || ex.err == "SOCKET-CONNECT-ERROR"
                    || ex.err == "QOREADDRINFO-GETINFO-ERROR"
                    || ex.err == "NETWORK-ACCESS-DENIED"
                    || ex.err == "LLM-CONFIG-ERROR") {
                send_state = LlmAttemptSendState::NothingSent;
            }
        }

        return {
            "outcome": outcome,
            "send_state": send_state,
            "http_status": http_status,
            "error_code": err_info.error_code,
            "error_code_unlisted": err_info.error_code_unlisted,
        };
    }

    #! Dispatches a single @ref LlmAttemptRecord to \a observer.attempt_callback outside locks
    /** Physical attempt records are delivered exclusively to \c attempt_callback; \c event_callback is
        not invoked so existing lifecycle-event listeners remain unchanged.
    */
    static notifyAttempt(*hash<LlmTelemetryObserver> observer, hash<LlmAttemptRecord> record,
            *code<nothing(string)> log_err) {
        if (!hasAttemptListener(observer)) {
            return;
        }
        callAttemptObserver(observer.attempt_callback, record, log_err ?? observer.error_log_callback);
    }

    #! Converts an exception to safe telemetry metadata
    /** @param ex caught exception info

        @return safe error metadata with selected non-sensitive exception
            argument fields, and as \c retry the retry record of the error from
            @ref LlmBackend::getRetryRecord(), when it has one
    */
    static hash<auto> errorInfo(hash<ExceptionInfo> ex) {
        hash<auto!> rv = {
            "err": ex.err,
            "desc": ex.desc,
        };
        if (ex.arg.typeCode() == NT_HASH) {
            hash<auto> arg = cast<hash>(ex.arg);
            list<string> arg_keys = keys arg;
            foreach string key in (("status_code", "code", "type",
                    "retryable", "provider", "backend", "model")) {
                if (inlist(key, arg_keys)) {
                    rv{key} = arg{key};
                }
            }
        }
        *hash<auto> retry = LlmBackend::getRetryRecord(ex);
        if (retry) {
            rv.retry = retry;
        }
        return rv;
    }

    private static callObserver(
            *code<nothing(hash<LlmTelemetryEvent>)> cb,
            hash<LlmTelemetryEvent> event,
            *code<nothing(string)> log_err) {
        if (!cb) {
            return;
        }
        try {
            cb(event);
        } catch (hash<ExceptionInfo> ex) {
            if (log_err) {
                try {
                    log_err(sprintf("LLM telemetry observer failed: %s: %s", ex.err, ex.desc));
                } catch () {
                }
            }
        }
    }

    private static callAttemptObserver(
            *code<nothing(hash<LlmAttemptRecord>)> cb,
            hash<LlmAttemptRecord> record,
            *code<nothing(string)> log_err) {
        if (!cb) {
            return;
        }
        try {
            cb(record);
        } catch (hash<ExceptionInfo> ex) {
            if (log_err) {
                try {
                    log_err(sprintf("LLM attempt observer failed: %s", ex.err));
                } catch () {
                }
            } else {
                @debug("LLM attempt observer failed: %s", ex.err);
            }
        }
    }

    private static addRequestOptions(reference<hash<auto!>> rv,
            *hash<LlmRequestOptions> opts) {
        if (!opts) {
            return;
        }
        foreach string key in (("model", "max_tokens", "max_output_tokens",
                "reasoning_token_budget", "temperature")) {
            if (exists opts{key}) {
                rv{key} = opts{key};
            }
        }
        rv.has_body_options = opts.body_options ? True : False;
        rv.has_output_schema = opts.output_schema ? True : False;
    }

    private static int estimateTextTokens(string text) {
        return (text.length() + 3) / 4;
    }

    private static int estimateTextTokensByBytes(int bytes) {
        return (bytes + 3) / 4;
    }

    private static int firstInt(hash<auto> h, list<string> names) {
        foreach string name in (names) {
            if (!exists h{name}) {
                continue;
            }
            try {
                int v = h{name}.toInt();
                if (v > 0) {
                    return v;
                }
            } catch () {
            }
        }
        return 0;
    }

    private static *string extractFinishReason(hash<auto> raw) {
        if (raw.choices.typeCode() == NT_LIST && raw.choices.size()) {
            auto choice = raw.choices[0];
            if (choice.typeCode() == NT_HASH) {
                hash<auto> choice_h = cast<hash>(choice);
                if (choice_h.finish_reason.val()) {
                    return choice_h.finish_reason;
                }
            }
        }
        if (raw.finish_reason.val()) {
            return raw.finish_reason;
        }
        if (raw.finishReason.val()) {
            return raw.finishReason;
        }
        return NOTHING;
    }
}

#! Per-call tracker emitting exactly one @ref LlmAttemptRecord per physical attempt (qore#9838)
/** Allocated ONLY when @ref LlmTelemetry::hasAttemptListener() is True; never stored on a shared client.
    Mutable state is guarded by an internal mutex which is always released before invoking callbacks.
*/
public class LlmAttemptTracker {
    private {
        static Mutex alloc_lock();
        static int alloc_count = 0;
        static int seq = 0;

        Mutex lock();
        string correlation_id;
        *hash<LlmTelemetryObserver> observer;
        string operation;
        string provider_mode;
        *string model;
        *hash<auto> telemetry_context;
        *string host;
        *int port;
        *code<nothing(string)> log_err;

        int ordinal = 0;
        enum<LlmAttemptCause> current_cause = LlmAttemptCause::First;
        *string current_cause_reason;
        date attempt_started;
        *hash<auto> pending_transport_facts;
    }

    constructor(*hash<LlmTelemetryObserver> observer, string operation, string provider_mode,
            *string model, *hash<auto> telemetry_context, *string url,
            *code<nothing(string)> log_err, *string correlation_id,
            enum<LlmAttemptCause> initial_cause = LlmAttemptCause::First,
            *string initial_cause_reason) {
        int id_num;
        {
            AutoLock al(alloc_lock);
            ++alloc_count;
            id_num = ++seq;
        }
        self.correlation_id = correlation_id.val() ? correlation_id : sprintf("llm-%d-%d", getpid(), id_num);
        self.observer = observer;
        self.operation = operation;
        self.provider_mode = provider_mode;
        self.model = model;
        self.telemetry_context = telemetry_context;
        self.log_err = log_err ?? observer.error_log_callback;
        hash<auto> ep = LlmTelemetry::extractAttemptEndpoint(url);
        self.host = ep.host;
        self.port = ep.port;
        self.current_cause = initial_cause;
        self.current_cause_reason = initial_cause_reason;
        self.attempt_started = now_us();
    }

    #! Returns the process-wide number of LlmAttemptTracker instances allocated (for zero-listener tests)
    static int getAllocationCount() {
        AutoLock al(alloc_lock);
        return alloc_count;
    }

    #! Generates a fresh correlation ID for callers coordinating multi-backend failover
    static string generateCorrelationId() {
        int id_num;
        {
            AutoLock al(alloc_lock);
            id_num = ++seq;
        }
        return sprintf("llm-%d-%d", getpid(), id_num);
    }

    string getCorrelationId() {
        return correlation_id;
    }

    #! Sets the cause for the next attempt (e.g. LlmAttemptCause::Fallback)
    setNextCause(enum<LlmAttemptCause> cause, *string reason, *string next_operation) {
        AutoLock al(lock);
        current_cause = cause;
        current_cause_reason = reason;
        if (next_operation.val()) {
            operation = next_operation;
        }
        remove pending_transport_facts;
        attempt_started = now_us();
    }

    #! Returns a transport-level attempt callback bound to @ref recordTransportAttempt()
    code<nothing(hash<HttpClientIo::HttpClientAttemptInfo>)> getTransportCallback() {
        return sub (hash<HttpClientIo::HttpClientAttemptInfo> info) {
            recordTransportAttempt(info);
        };
    }

    #! Records authoritative transport-level facts for a physical wire attempt (qore#9838)
    /** Single-writer coordination: the latest physical attempt is buffered until either another physical
        attempt begins within the same provider call (e.g. an HTTP redirect, 401 auth replay, or transport
        retry — in which case the previous attempt is flushed immediately with its own ordinal), or until
        @ref recordRetryFailure(), @ref finishSuccess(), or @ref finishError() merges the buffered transport
        facts with LLM-level fields (usage, outcome, cause) and emits exactly one @ref LlmAttemptRecord.
    */
    recordTransportAttempt(hash<auto> facts) {
        *hash<LlmAttemptRecord> flushed;
        {
            AutoLock al(lock);
            if (pending_transport_facts) {
                flushed = buildIntermediateTransportRecordLocked(pending_transport_facts);
            }
            pending_transport_facts = facts;
        }
        if (flushed) {
            emit(flushed);
        }
    }

    #! Emits one failed attempt record when a provider retry is scheduled, and advances to the next attempt
    recordRetryFailure(hash<auto> retry_attrs, *hash<ExceptionInfo> retry_ex) {
        hash<LlmAttemptRecord> rec;
        {
            AutoLock al(lock);
            *hash<auto> tf = remove pending_transport_facts;
            int ord = ++ordinal;
            *int http_status = tf && exists tf.http_status
                ? tf.http_status.toInt()
                : (exists retry_attrs.status && retry_attrs.status.toInt() > 0
                    ? retry_attrs.status.toInt()
                    : NOTHING);
            enum<LlmAttemptOutcome> outcome = exists http_status && http_status >= 400
                ? LlmAttemptOutcome::HttpError
                : LlmAttemptOutcome::TransportError;
            enum<LlmAttemptSendState> send_state;
            if (tf && tf.send_state.val()) {
                send_state = mapTransportSendState(tf.send_state);
            } else {
                *bool request_sent;
                if (retry_ex && retry_ex.arg.typeCode() == NT_HASH && retry_ex.arg.hasKey("request_sent")
                        && retry_ex.arg.request_sent.typeCode() == NT_BOOLEAN) {
                    request_sent = retry_ex.arg.request_sent;
                }
                if (request_sent === False) {
                    send_state = LlmAttemptSendState::NothingSent;
                } else if (exists http_status && http_status >= 400) {
                    send_state = LlmAttemptSendState::CompletelySent;
                } else {
                    send_state = LlmAttemptSendState::Unknown;
                }
            }
            *string raw_err = tf && tf.error_code.val() ? tf.error_code : (retry_ex ? retry_ex.err : NOTHING);
            hash<auto> err_info = LlmTelemetry::sanitizeAttemptErrorCode(raw_err);
            int dur = tf && exists tf.duration_ms
                ? max(0, tf.duration_ms.toInt())
                : max(0, (now_us() - attempt_started).durationMicroseconds() / 1000);
            hash<auto> cause_info = resolveAttemptCauseLocked(tf);
            rec = <LlmAttemptRecord>{
                "correlation_id": correlation_id,
                "attempt_id": sprintf("%s:%d", correlation_id, ord),
                "ordinal": ord,
                "cause": cause_info.cause,
                "cause_reason": cause_info.reason,
                "send_state": send_state,
                "outcome": outcome,
                "host": (tf && tf.host.val()) ? tf.host : host,
                "port": (tf && exists tf.port) ? tf.port.toInt() : port,
                "http_status": http_status,
                "error_code": err_info.error_code,
                "error_code_unlisted": err_info.error_code_unlisted,
                "duration_ms": dur,
            };
            # Next attempt is a retry; exclude the backoff wait from the next attempt's duration_ms
            current_cause = LlmAttemptCause::Retry;
            current_cause_reason = exists http_status ? sprintf("http_%d", http_status) : "retry";
            int wait_ms = exists retry_attrs.wait_ms && retry_attrs.wait_ms.toInt() > 0
                ? retry_attrs.wait_ms.toInt()
                : 0;
            attempt_started = now_us() + milliseconds(wait_ms);
        }
        emit(rec);
    }

    #! Emits one succeeded attempt record for the current attempt
    finishSuccess(*hash<auto> raw_usage, *string response_model, *int http_status) {
        hash<LlmAttemptRecord> rec;
        {
            AutoLock al(lock);
            *hash<auto> tf = remove pending_transport_facts;
            int ord = ++ordinal;
            int wall_dur = max(0, (now_us() - attempt_started).durationMicroseconds() / 1000);
            int dur = tf && exists tf.duration_ms
                ? (operation == "chat_stream" ? max(tf.duration_ms.toInt(), wall_dur) : max(0, tf.duration_ms.toInt()))
                : wall_dur;
            hash<auto> cause_info = resolveAttemptCauseLocked(tf);
            *int eff_status = exists http_status
                ? http_status
                : (tf && exists tf.http_status ? tf.http_status.toInt() : NOTHING);
            rec = <LlmAttemptRecord>{
                "correlation_id": correlation_id,
                "attempt_id": sprintf("%s:%d", correlation_id, ord),
                "ordinal": ord,
                "cause": cause_info.cause,
                "cause_reason": cause_info.reason,
                "send_state": LlmAttemptSendState::CompletelySent,
                "outcome": LlmAttemptOutcome::Succeeded,
                "host": (tf && tf.host.val()) ? tf.host : host,
                "port": (tf && exists tf.port) ? tf.port.toInt() : port,
                "http_status": eff_status,
                "usage": raw_usage ? LlmTelemetry::normalizeUsage(raw_usage) : NOTHING,
                "duration_ms": dur,
            };
            if (response_model.val()) {
                model = response_model;
            }
        }
        emit(rec);
    }

    #! Emits one failed/cancelled/caller-error attempt record for the current attempt
    finishError(hash<ExceptionInfo> ex, bool stream_had_delta = False, *hash<auto> raw_usage,
            bool caller_callback_error = False) {
        hash<LlmAttemptRecord> rec;
        {
            AutoLock al(lock);
            *hash<auto> tf = remove pending_transport_facts;
            int ord = ++ordinal;
            hash<auto> cls = LlmTelemetry::classifyAttemptException(ex, stream_had_delta, caller_callback_error);
            int wall_dur = max(0, (now_us() - attempt_started).durationMicroseconds() / 1000);
            int dur = tf && exists tf.duration_ms
                ? (operation == "chat_stream" ? max(tf.duration_ms.toInt(), wall_dur) : max(0, tf.duration_ms.toInt()))
                : wall_dur;
            hash<auto> cause_info = resolveAttemptCauseLocked(tf);
            *int eff_status = tf && exists tf.http_status ? tf.http_status.toInt() : cls.http_status;
            enum<LlmAttemptSendState> send_state = tf && tf.send_state.val()
                ? mapTransportSendState(tf.send_state)
                : cls.send_state;
            if (stream_had_delta || (exists eff_status && eff_status >= 200)) {
                send_state = LlmAttemptSendState::CompletelySent;
            }
            *string err_code = cls.error_code;
            bool err_unlisted = cls.error_code_unlisted;
            if (tf && tf.error_code.val() && !caller_callback_error) {
                hash<auto> tf_err = LlmTelemetry::sanitizeAttemptErrorCode(tf.error_code);
                if (tf_err.error_code.val()) {
                    err_code = tf_err.error_code;
                    err_unlisted = False;
                }
            }
            enum<LlmAttemptOutcome> outcome = cls.outcome;
            if (!caller_callback_error && outcome == LlmAttemptOutcome::TransportError
                    && exists eff_status && eff_status >= 400) {
                outcome = LlmAttemptOutcome::HttpError;
            }
            rec = <LlmAttemptRecord>{
                "correlation_id": correlation_id,
                "attempt_id": sprintf("%s:%d", correlation_id, ord),
                "ordinal": ord,
                "cause": cause_info.cause,
                "cause_reason": cause_info.reason,
                "send_state": send_state,
                "outcome": outcome,
                "host": (tf && tf.host.val()) ? tf.host : host,
                "port": (tf && exists tf.port) ? tf.port.toInt() : port,
                "http_status": eff_status,
                "error_code": err_code,
                "error_code_unlisted": err_unlisted,
                "usage": raw_usage ? LlmTelemetry::normalizeUsage(raw_usage) : NOTHING,
                "duration_ms": dur,
            };
        }
        emit(rec);
    }

    private hash<LlmAttemptRecord> buildIntermediateTransportRecordLocked(hash<auto> tf) {
        int ord = ++ordinal;
        hash<auto> cause_info = resolveAttemptCauseLocked(tf);
        *int http_status = exists tf.http_status ? tf.http_status.toInt() : NOTHING;
        enum<LlmAttemptSendState> send_state = tf.send_state.val()
            ? mapTransportSendState(tf.send_state)
            : (exists http_status ? LlmAttemptSendState::CompletelySent : LlmAttemptSendState::Unknown);
        enum<LlmAttemptOutcome> outcome;
        if (exists http_status) {
            outcome = http_status >= 400 ? LlmAttemptOutcome::HttpError : LlmAttemptOutcome::Succeeded;
        } else if (tf.error_code == "HTTPCLIENT-CANCELLED" || tf.error_code == "LLM-CANCELLED"
                || tf.error_code == "THREAD-CANCELLED" || tf.error_code == "PROGRAM-INTERRUPTED") {
            outcome = LlmAttemptOutcome::Cancelled;
        } else {
            outcome = LlmAttemptOutcome::TransportError;
        }
        hash<auto> err_info = LlmTelemetry::sanitizeAttemptErrorCode(tf.error_code);
        return <LlmAttemptRecord>{
            "correlation_id": correlation_id,
            "attempt_id": sprintf("%s:%d", correlation_id, ord),
            "ordinal": ord,
            "cause": cause_info.cause,
            "cause_reason": cause_info.reason,
            "send_state": send_state,
            "outcome": outcome,
            "host": tf.host.val() ? tf.host : host,
            "port": exists tf.port ? tf.port.toInt() : port,
            "http_status": http_status,
            "error_code": err_info.error_code,
            "error_code_unlisted": err_info.error_code_unlisted,
            "duration_ms": exists tf.duration_ms ? max(0, tf.duration_ms.toInt()) : 0,
        };
    }

    private hash<auto> resolveAttemptCauseLocked(*hash<auto> tf) {
        if (tf && tf.cause.val() && tf.cause != "first") {
            enum<LlmAttemptCause> mapped = mapTransportCause(tf.cause);
            return {
                "cause": mapped,
                "reason": tf.cause_reason.val() ? tf.cause_reason : current_cause_reason,
            };
        }
        return {
            "cause": current_cause,
            "reason": current_cause_reason,
        };
    }

    private static enum<LlmAttemptCause> mapTransportCause(string cause) {
        switch (cause) {
            case "redirect":
                return LlmAttemptCause::Redirect;
            case "auth_replay":
                return LlmAttemptCause::AuthReplay;
            case "retry":
                return LlmAttemptCause::Retry;
            case "fallback":
                return LlmAttemptCause::Fallback;
            case "first":
                return LlmAttemptCause::First;
            default:
                return LlmAttemptCause::Unknown;
        }
    }

    private static enum<LlmAttemptSendState> mapTransportSendState(string state) {
        switch (state) {
            case "nothing_sent":
                return LlmAttemptSendState::NothingSent;
            case "partly_sent":
                return LlmAttemptSendState::PartlySent;
            case "completely_sent":
                return LlmAttemptSendState::CompletelySent;
            default:
                return LlmAttemptSendState::Unknown;
        }
    }

    private emit(hash<LlmAttemptRecord> rec) {
        LlmTelemetry::notifyAttempt(observer, rec, log_err);
    }
}

} # namespace QoreLlmUtils
