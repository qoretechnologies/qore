# -*- mode: qore; indent-tabs-mode: nil -*-

/*  AbstractAgentStrategy.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see AbstractAgentStrategy
public namespace QoreAgentStrategies {

#! Context hash passed to agent strategies
public hashdecl AgentContext {
    #! The user message to process
    string message;
    #! Conversation history (list of ChatMessage hashes); when non-empty,
    #! @ref AbstractAgentStrategy::buildInitialMessages() appends \c message as
    #! a user turn without prepending \c system_prompt (callers supplying history
    #! should include any system message in \c history)
    *list<hash<QoreLlmUtils::ChatMessage>> history;
    #! Available tools (list of ToolDefinition hashes)
    *list<hash<QoreLlmUtils::ToolDefinition>> tools;
    #! Tool dispatch callable: auto sub (string tool_name, hash<auto> args)
    *code tool_dispatch;
    #! System prompt for the agent; default is a generic assistant prompt
    *string system_prompt;
    #! Additional user context (e.g., user_id, session_id)
    *hash<auto> user_context;
}

#! Result from an agent strategy execution
public hashdecl AgentResult {
    #! The final response text
    string response;
    #! Tool calls made during execution (list of {tool, args, *result, *error, *id, *thought_signature} hashes)
    /** \c result is @ref NOTHING on error and \c error is @ref NOTHING on success;
        \c id is the provider's id for the call and \c thought_signature its opaque reasoning signature
        (Gemini 3.x); both are present only when the provider supplied them.  A caller that stores the
        turn as conversation history must replay both so the provider sees the call as it was made.
    */
    list<hash<auto>> tool_calls;
    #! Total tokens consumed
    int total_tokens;
    #! Number of LLM calls made
    int llm_calls;
    #! Strategy-specific metadata
    *hash<auto> metadata;
}

#! An event emitted during strategy execution for observability
/** Applications can register a callback to receive these events
    for audit logging, UI updates, or debugging.
*/
public hashdecl AgentEvent {
    #! Event type: "strategy_started", "llm_called", "tool_dispatched",
    #! "tool_completed", "iteration_completed", "strategy_completed", "error"
    string event_type;
    #! Strategy name: "simple", "planning", "reflexion"
    string strategy;
    #! Current iteration number (for loop-based strategies)
    *int iteration;
    #! Tool name (for tool_dispatched, tool_completed, and tool error events)
    *string tool_name;
    #! Tool arguments (for tool_dispatched events)
    *hash<auto> tool_args;
    #! Tool result (for tool_completed events)
    *auto tool_result;
    #! Error message (for error events)
    *string error;
    #! Additional metadata
    *hash<auto> metadata;
    #! When the event occurred
    date timestamp;
}

#! Abstract base class for agent execution strategies
/** Subclasses define how the agent's reasoning loop operates — how tools
    are dispatched, whether to plan first, whether to reflect on results, etc.

    All strategies support:
    - Token budget tracking with \c AGENT-BUDGET-EXCEEDED enforcement
    - Event callbacks for observability (audit, logging, UI)
    - Multi-turn conversation helper via @ref buildInitialMessages() and
      @ref AgentContext::history (used by @ref SimpleAgentStrategy and the
      initial pass of @ref ReflexionAgentStrategy; @ref PlanningAgentStrategy
      does not read \c history)

    @par Subclassing
    Override the \c execute() method to implement your strategy. Use
    \c callChat() for multi-turn LLM calls with tool support, or
    \c callLlm() for simple single-shot completions.
*/
public class AbstractAgentStrategy {
    private {
        #! The LLM backend for making completion calls
        QoreLlmUtils::LlmBackend llm;
        #! Total token budget (0 = unlimited)
        int token_budget;
        #! Tokens consumed so far
        int tokens_consumed = 0;
        #! Optional event callback for observability
        *code event_callback;
    }

    #! Creates the strategy with an LLM backend
    /** @param llm_backend the LLM backend to use
        @param options strategy options:
            - \c token_budget (int): total token budget; default 0 (unlimited)
            - \c event_callback (code): callable receiving @ref AgentEvent hashes
    */
    constructor(QoreLlmUtils::LlmBackend llm_backend, *hash<auto> options) {
        llm = llm_backend;
        token_budget = options.token_budget ?? 0;
        event_callback = options.event_callback;
    }

    #! Executes the strategy
    /** @param ctx the agent context with message, tools, and dispatch callable
        @return an @ref AgentResult hash

        @throw AGENT-ERROR if execution fails
        @throw AGENT-BUDGET-EXCEEDED if the token budget is exhausted
    */
    abstract hash<AgentResult> execute(hash<AgentContext> ctx);

    #! Sets or clears the event callback
    /** @param cb callable receiving @ref AgentEvent hashes, or NOTHING to clear
    */
    setEventCallback(*code cb) {
        event_callback = cb;
    }

    #! Makes a multi-turn chat call with tool support and tracks token usage
    /** @param messages list of ChatMessage hashes
        @param tools optional list of ToolDefinition hashes
        @return a ChatResponse hash

        @throw AGENT-BUDGET-EXCEEDED if the budget would be exceeded
    */
    hash<QoreLlmUtils::ChatResponse> callChat(
            list<hash<QoreLlmUtils::ChatMessage>> messages,
            *list<hash<QoreLlmUtils::ToolDefinition>> tools) {
        checkBudget();
        hash<QoreLlmUtils::ChatResponse> result = llm.chat(messages, tools);
        int used = result.usage.total_tokens ?? 0;
        tokens_consumed += used;
        return result;
    }

    #! Makes a streaming multi-turn chat call, accumulating into a ChatResponse
    /** Bridge from streaming-aware strategies (e.g.
        @ref SimpleAgentStrategy::executeStream()) to
        @ref QoreLlmUtils::LlmBackend::chatStream().  Accumulates the per-chunk
        events into a final @ref QoreLlmUtils::ChatResponse so the strategy loop sees the
        same shape as @ref callChat() — the only difference is that each
        chunk is also forwarded to @a on_event for live consumption (e.g.,
        SSE forwarding to a chat client).

        The events are accumulated with
        @ref QoreLlmUtils::LlmBackend::chatStreamCollect(), which reads each
        provider's native events through its stream hooks, so tool calls
        split across chunks (as with OpenAI) or delivered whole (as with
        Gemini) are rebuilt the same way, including any reasoning signatures
        and reasoning blocks the provider requires on replay.

        @param messages list of @ref QoreLlmUtils::ChatMessage hashes for this turn
        @param on_event called once per @ref QoreLlmUtils::ChatStreamEvent; callers
            decide what to do with each event (content delta forwarding,
            tool-call delta surfacing, etc.).  May be @ref nothing to
            silence the live channel and use this purely as a buffering
            adapter
        @param tools optional list of @ref QoreLlmUtils::ToolDefinition hashes

        @return a @ref QoreLlmUtils::ChatResponse with @c content (accumulated text),
            @c tool_calls (rebuilt from the streamed events), @c stop_reason,
            @c usage, and @c raw (the last provider-native event)

        @throw AGENT-BUDGET-EXCEEDED if the budget would be exceeded

        @par Example: stream content deltas to a live UI while still
        accumulating the full @ref QoreLlmUtils::ChatResponse for the strategy loop

        @code{.py}
hash<ChatResponse> resp = callChatStream(messages,
    sub (hash<ChatStreamEvent> ev) {
        if (ev.delta.val()) {
            sse_queue.push(sprintf("data: %s\n\n",
                make_json({"delta": ev.delta})));
        }
    }, ctx.tools);
if (resp.stop_reason == "tool_use") {
    # resp.tool_calls holds the complete tool calls
    foreach hash<auto> tc in (resp.tool_calls) {
        dispatchTool(ctx, tc.name, tc.arguments ?? {});
    }
}
        @endcode
    */
    hash<QoreLlmUtils::ChatResponse> callChatStream(
            list<hash<QoreLlmUtils::ChatMessage>> messages,
            *code on_event,
            *list<hash<QoreLlmUtils::ToolDefinition>> tools) {
        checkBudget();

        # the backend accumulates text, tool calls, finish reason, usage, and reasoning blocks through the
        # provider's stream hooks, so every provider's native event format is handled
        *code<nothing(hash<QoreLlmUtils::ChatStreamEvent>)> event_cb;
        if (on_event) {
            event_cb = sub (hash<QoreLlmUtils::ChatStreamEvent> event) {
                on_event(event);
            };
        }
        hash<QoreLlmUtils::ChatResponse> result = llm.chatStreamCollect(messages,
            event_cb, tools);

        int used = result.usage.total_tokens ?? 0;
        tokens_consumed += used;
        return result;
    }

    #! Makes a simple LLM completion call and tracks token usage
    /** @param system_prompt the system prompt
        @param user_prompt the user message
        @param output_schema optional JSON schema for structured output
        @return an LlmCompletionResult hash

        @throw AGENT-BUDGET-EXCEEDED if the budget would be exceeded
    */
    hash<QoreLlmUtils::LlmCompletionResult> callLlm(string system_prompt,
            string user_prompt, *hash<auto> output_schema) {
        checkBudget();
        hash<QoreLlmUtils::LlmCompletionResult> result =
            llm.complete(system_prompt, user_prompt, output_schema);
        int used = result.usage.total_tokens ?? 0;
        tokens_consumed += used;
        return result;
    }

    #! Returns the total tokens consumed
    int getTokensConsumed() {
        return tokens_consumed;
    }

    #! Resets the token counter
    resetTokenCounter() {
        tokens_consumed = 0;
    }

    #! Dispatches a tool call via the context's tool_dispatch callable
    /** @param ctx the agent context
        @param tool_name name of the tool to call
        @param args arguments hash for the tool
        @return the tool's return value

        @throw AGENT-ERROR if no tool_dispatch callable is set
    */
    auto dispatchTool(hash<AgentContext> ctx, string tool_name, hash<auto> args) {
        if (!ctx.tool_dispatch) {
            throw "AGENT-ERROR",
                sprintf("no tool_dispatch callable provided for tool %y", tool_name);
        }
        return ctx.tool_dispatch(tool_name, args);
    }

    #! Emits an event to the callback (if set)
    /** Catches and silently ignores any exceptions from the callback to
        avoid disrupting the strategy execution loop.
    */
    emitEvent(hash<AgentEvent> event) {
        if (event_callback) {
            try {
                event_callback(event);
            } catch () {
                # Callback errors must not disrupt the strategy
            }
        }
    }

    #! Checks the token budget and throws if exceeded
    private checkBudget() {
        if (token_budget > 0 && tokens_consumed >= token_budget) {
            throw "AGENT-BUDGET-EXCEEDED",
                sprintf("token budget exhausted: %d/%d tokens consumed",
                    tokens_consumed, token_budget);
        }
    }

    #! Returns the remaining shared token budget for an inner strategy (0 when unlimited)
    /** @return 0 when no token budget is configured; otherwise the positive remaining token count

        @throw AGENT-BUDGET-EXCEEDED if a positive token budget is configured and already exhausted
    */
    private int remainingTokenBudget() {
        if (token_budget <= 0) {
            return 0;
        }
        int remaining = token_budget - tokens_consumed;
        if (remaining <= 0) {
            throw "AGENT-BUDGET-EXCEEDED",
                sprintf("token budget exhausted: %d/%d tokens consumed",
                    tokens_consumed, token_budget);
        }
        return remaining;
    }

    #! Builds initial messages from an AgentContext
    /** If \c ctx.history is non-empty, appends \c ctx.message as a \c "user"
        message to \c ctx.history without adding \c ctx.system_prompt.
        Otherwise creates a \c "system" message (\c ctx.system_prompt or a
        default assistant prompt) followed by the \c "user" message.
        @param ctx the agent context
        @return list of ChatMessage hashes
    */
    list<hash<QoreLlmUtils::ChatMessage>> buildInitialMessages(hash<AgentContext> ctx) {
        if (ctx.history) {
            # Append user message to existing history
            list<hash<QoreLlmUtils::ChatMessage>> messages = ctx.history;
            push messages, <QoreLlmUtils::ChatMessage>{
                "role": "user",
                "content": ctx.message,
            };
            return messages;
        }

        # Build fresh conversation
        list<hash<QoreLlmUtils::ChatMessage>> messages = ();
        string sys = ctx.system_prompt ?? "You are a helpful assistant.";
        push messages, <QoreLlmUtils::ChatMessage>{
            "role": "system",
            "content": sys,
        };
        push messages, <QoreLlmUtils::ChatMessage>{
            "role": "user",
            "content": ctx.message,
        };
        return messages;
    }
}

} # namespace QoreAgentStrategies
