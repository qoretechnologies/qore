# -*- mode: qore; indent-tabs-mode: nil -*-

/*  ParallelToolDispatcher.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see ParallelToolDispatcher
public namespace QoreAgentStrategies {

#! The state of a run of a dispatcher (qore#8815): one call of dispatchToolsParallel()
/** The close request of the run sets only its own state, so that it stops only that run
*/
class PtdRunState {
    public {
        Mutex m();
        #! signaled when a tool of the run returns and when the run is asked to close
        Condition cond();
        #! set by the close request
        bool closing = False;
    }

    #! the close signal: wakes the caller, which stops dispatching
    signal() {
        AutoLock al(m);
        closing = True;
        cond.broadcast();
    }
}

#! The results of a batch of tool calls (qore#8815)
/** A tool whose result was given up after the timeout does not write it any more
*/
class PtdBatchResults {
    public {
        #! the number of the batch's tools in progress; protected by the run state's lock
        /** Per batch: a tool given up after the timeout keeps only its own batch's count, so that it does not hold the
            wait of a later batch (its thread still holds the run)
        */
        int pending = 0;
        bool dropped = False;
        list<hash<auto>> results = ();
        #! set when the caller has taken the results
        bool collected = False;
    }
}

#! Dispatches multiple tool calls concurrently
/** When an LLM returns multiple tool calls in a single response, this
    dispatcher executes them in parallel using background threads. Results
    are collected and returned in the original order.

    This dispatcher works alongside any agent strategy — any strategy can
    use the dispatcher via the \c dispatchToolsParallel() method.

    @par Limits
    - \c max_concurrent (int): maximum parallel tool calls; default 5
    - \c tool_timeout_ms (int): per-tool timeout; default 30000: a tool of a batch that has not returned when it
      expires gets an \c AGENT-TIMEOUT error in its result, and the next batch is started
    - \c max_total_time_ms (int): total time budget for all tools; default 120000

    @par Closing
    A dispatcher keeps the close contract of producers of the @ref producercloseintro "ProducerClose" module, if the
    host offers the \c "register_producer_close" capability (@ref Qore::Thread::ThreadCapabilityScope
    "ThreadCapabilityScope") when the dispatcher is created:
    - each non-empty call of dispatchToolsParallel() is a run, registered with the host before a tool is called; a host
      that is closing refuses it, and the call raises the host's error unchanged
    - the host's close request returns at once: no tool is called after it, the call of dispatchToolsParallel() in
      progress raises \c PARALLEL-DISPATCH-CLOSED without waiting for the tools in progress, and the run completes,
      and the host is told so, when the last tool in progress has returned, also a tool whose result was given up
      after its timeout
    - close() closes the dispatcher in the same way, without a host, and waits for the tools in progress (except for
      runs the calling thread is currently in)

    @par Example: Dispatch three tools concurrently
    @code{.py}
ParallelToolDispatcher dispatcher({"max_concurrent": 5});

code my_dispatch = auto sub (string name, hash<auto> args) {
    # call the tool and return its result
    return call_tool(name, args);
};

list<hash<auto>> results = dispatcher.dispatchToolsParallel(
    ({"name": "search_db", "args": {"query": "revenue"}},
     {"name": "web_search", "args": {"query": "market trends"}},
     {"name": "get_calendar", "args": {"date": "2026-04-11"}}),
    my_dispatch,
);
foreach hash<auto> r in (results) {
    printf("Tool %s: %y\n", r.name, r.result ?? r.error);
}
    @endcode
*/
public class ParallelToolDispatcher {
    public {
        #! Known constructor options
        const Options = (
            "max_concurrent",
            "tool_timeout_ms",
            "max_total_time_ms",
            "start_thread",
        );
    }

    private {
        #! Maximum concurrent tool dispatches
        int max_concurrent;
        #! Per-tool timeout in milliseconds
        int tool_timeout_ms;
        #! Total time budget for all tools
        int max_total_time_ms;
        #! Optional thread-start callable for parallel tool dispatch
        *code<int(code<nothing()>)> start_thread;

        #! The producer close contract of the dispatcher (qore#8815)
        ProducerClose::ProducerCloseControl close_ctl;

        #! Protects the runs and the closed flag
        Mutex runs_m();

        #! The runs that may be in progress, by ID, with their states
        hash<string, list<auto>> runs = {};

        #! The ID of the last run
        int run_id = 0;

        #! Set by close()
        bool closed = False;
    }

    #! Creates a ParallelToolDispatcher
    /** @param options dispatcher options:
            - \c max_concurrent (int): max parallel tools; default 5
            - \c tool_timeout_ms (int): per-tool timeout; default 30000
            - \c max_total_time_ms (int): total time budget; default 120000
            - \c start_thread (*code<int(code<nothing()>)>): optional callable
              that starts a new thread and returns the thread ID; without it,
              the \c start_thread capability of the code that creates the
              dispatcher is used, if a host set one (@ref
              Qore::Thread::ThreadCapabilityScope "ThreadCapabilityScope"), and
              otherwise the @ref background operator

        @throw PARALLEL-DISPATCH-ARG-ERROR if an option name is unknown
    */
    constructor(*hash<auto> options) {
        foreach string k in (keys options) {
            if (!inlist(k, Options)) {
                # a name that is not valid in its encoding cannot be written; this mirrors
                # DataProvider::AbstractDataProvider::getErrorName() (qore#9006)
                throw "PARALLEL-DISPATCH-ARG-ERROR",
                    sprintf("unknown option %s; known options: %y", k.isEncodingValid() ? sprintf("%y", k)
                        : "a name that is not valid in its encoding", Options);
            }
        }
        max_concurrent = options.max_concurrent ?? 5;
        tool_timeout_ms = options.tool_timeout_ms ?? 30000;
        max_total_time_ms = options.max_total_time_ms ?? 120000;
        # without the option, the capability of the code that the host runs, if any (qorus#867)
        start_thread = exists options.start_thread ? options.start_thread : get_thread_capability("start_thread");
        # the host's registration of producers, if any, as for the start_thread capability (qore#8815)
        close_ctl = new ProducerClose::ProducerCloseControl();
    }

    #! Dispatches multiple tool calls in parallel
    /** @param tool_calls list of {name, args} hashes to dispatch
        @param tool_dispatch the callable to invoke for each tool

        @return list of {name, args, *result, *error, duration_ms} hashes in input order (\c result is set on success
        and \c error on failure or timeout); returns an empty list immediately when \a tool_calls is empty (without
        opening a run or checking closed state).  When \a tool_calls has one element or \c max_concurrent <= 1, tools
        run sequentially on the calling thread without \c tool_timeout_ms or \c max_total_time_ms enforcement; in
        parallel mode, a tool that has not returned within \c tool_timeout_ms, or within the total time budget, has an
        \c AGENT-TIMEOUT \c error

        @throw AGENT-TIMEOUT if the total time budget is exceeded before a batch is started
        @throw PARALLEL-DISPATCH-CLOSED the dispatcher was closed (close()) or the host asked it to close
        @throw THREAD-ERROR the starter released the code of a tool worker without running it
        @throw LOCK-ERROR (for example; any exception of the host's registration) the host is closing and refuses the
        dispatch
    */
    list<hash<auto>> dispatchToolsParallel(list<hash<auto>> tool_calls,
            code tool_dispatch) {
        if (!tool_calls) {
            return ();
        }

        PtdRunState state();
        ProducerClose::ProducerCloseRun run = openRun(state);
        # the run starts no thread after this call; it completes when its tools in progress have returned
        on_exit run.finish();

        # If only one tool or max_concurrent is 1, dispatch sequentially
        if (tool_calls.size() == 1 || max_concurrent <= 1) {
            return dispatchSequential(tool_calls, tool_dispatch, run);
        }

        date start = now_us();
        list<hash<auto>> results = ();

        # Process in batches of max_concurrent
        int total = tool_calls.size();
        int offset = 0;
        while (offset < total) {
            # Check total time budget
            int elapsed_ms = (now_us() - start).durationMicroseconds() / 1000;
            if (elapsed_ms >= max_total_time_ms) {
                throw "AGENT-TIMEOUT",
                    sprintf("parallel tool dispatch total time budget exceeded: "
                        "%d ms >= %d ms", elapsed_ms, max_total_time_ms);
            }

            int batch_end = min(offset + max_concurrent, total);
            list<hash<auto>> batch = tool_calls[offset .. batch_end - 1];

            PtdBatchResults batch_results();
            for (int i = 0; i < batch.size(); ++i) {
                push batch_results.results, {};
            }

            for (int i = 0; i < batch.size(); ++i) {
                # each tool's thread is a thread of the run, counted before it is started
                if (!run.threadStarted()) {
                    ParallelToolDispatcher::throwClosed();
                }
                {
                    AutoLock al(state.m);
                    ++batch_results.pending;
                }
                code<nothing()> worker = ParallelToolDispatcher::makeWorker(run, state, batch_results, i, batch[i],
                    tool_dispatch);
                run.startCountedThread(start_thread, worker, ParallelToolDispatcher::threadDone(state, batch_results));
            }

            # wait for the batch: up to the per-tool timeout, within the total time budget; the close request ends
            # the wait
            int remaining_ms = max_total_time_ms
                - (now_us() - start).durationMicroseconds() / 1000;
            int wait_ms = max(1, min(tool_timeout_ms, remaining_ms));
            int end_us = clock_get_monotonic_us() + wait_ms * 1000;
            {
                AutoLock al(state.m);
                while (batch_results.pending && !state.closing) {
                    int left_ms = (end_us - clock_get_monotonic_us()) / 1000;
                    if (left_ms <= 0) {
                        break;
                    }
                    state.cond.wait(state.m, left_ms);
                }
                batch_results.collected = True;
                if (state.closing) {
                    ParallelToolDispatcher::throwClosed();
                }
                if (batch_results.dropped) {
                    throw "THREAD-ERROR", "a tool thread did not run";
                }
            }
            # the tools that have not returned keep running; their results are given up
            for (int i = 0; i < batch.size(); ++i) {
                if (!batch_results.results[i]) {
                    batch_results.results[i] = {
                        "name": batch[i].name,
                        "args": batch[i].args ?? {},
                        "error": sprintf("AGENT-TIMEOUT: the tool did not return within %d ms", wait_ms),
                        "duration_ms": wait_ms,
                    };
                }
            }

            results += batch_results.results;
            offset = batch_end;
        }

        return results;
    }

    #! Closes the dispatcher
    /** No tool is called after this call: a non-empty call of dispatchToolsParallel() in progress raises
        \c PARALLEL-DISPATCH-CLOSED, and later non-empty calls raise it at once; waits until the tools in progress have
        returned, also those whose results were given up after their timeout, except for the calls of
        dispatchToolsParallel() that the calling thread is in (a tool that closes its dispatcher)

        @since QoreAgentStrategies 1.0 (qore#8815)
    */
    close() {
        hash<string, list<auto>> rh;
        {
            AutoLock al(runs_m);
            closed = True;
            rh = runs;
        }
        foreach list<auto> l in (rh.iterator()) {
            ProducerClose::ProducerCloseRun run = l[0];
            run.requestClose(ParallelToolDispatcher::makeSignal(l[1]));
        }
        foreach list<auto> l in (rh.iterator()) {
            ProducerClose::ProducerCloseRun run = l[0];
            if (!run.inRun()) {
                run.waitClosed();
            }
        }
    }

    #! Returns True if the dispatcher has been closed with close()
    bool isClosed() {
        AutoLock al(runs_m);
        return closed;
    }

    #! Opens a run, registered with the host, if any (qore#8815)
    /** @throw PARALLEL-DISPATCH-CLOSED the dispatcher has been closed
    */
    private ProducerClose::ProducerCloseRun openRun(PtdRunState state) {
        {
            AutoLock al(runs_m);
            if (closed) {
                throw "PARALLEL-DISPATCH-CLOSED", "the parallel tool dispatcher was closed";
            }
            # the runs that have completed are forgotten
            foreach string k in (keys runs) {
                ProducerClose::ProducerCloseRun r = runs{k}[0];
                if (r.isClosed()) {
                    remove runs{k};
                }
            }
        }
        ProducerClose::ProducerCloseRun run = close_ctl.open(ParallelToolDispatcher::closeRequestFactory(state));
        {
            AutoLock al(runs_m);
            if (!closed) {
                runs{++run_id} = (run, state);
                return run;
            }
        }
        # closed meanwhile: the run starts nothing
        run.requestClose(ParallelToolDispatcher::makeSignal(state));
        run.finish();
        throw "PARALLEL-DISPATCH-CLOSED", "the parallel tool dispatcher was closed";
    }

    #! Returns the code that makes the close request of a run (qore#8815)
    /** The request is the dispatcher's code, which the host calls: it stops the run without waiting and refers to
        the run's state only, never to the dispatcher or to the caller's code
    */
    private static code<code<nothing()>(ProducerClose::ProducerCloseRun)> closeRequestFactory(PtdRunState state) {
        return code<nothing()> sub (ProducerClose::ProducerCloseRun run) {
            return sub () {
                run.requestClose(ParallelToolDispatcher::makeSignal(state));
            };
        };
    }

    #! Returns the close signal of a run
    private static code<nothing()> makeSignal(PtdRunState state) {
        return sub () {
            state.signal();
        };
    }

    #! Ends the wait for one worker, including a submission released without running it
    private static code<nothing(bool)> threadDone(PtdRunState state, PtdBatchResults batch_results) {
        return sub (bool ran) {
            AutoLock al(state.m);
            if (!ran) {
                batch_results.dropped = True;
            }
            --batch_results.pending;
            state.cond.broadcast();
        };
    }

    #! Returns the code of a tool's thread
    /** The thread is a thread of the run; the tool is a callback of the run, which is not called once the run is
        closing; the result is stored unless the caller has given it up
    */
    private static code<nothing()> makeWorker(ProducerClose::ProducerCloseRun run, PtdRunState state,
            PtdBatchResults batch_results, int idx, hash<auto> tc, code tool_dispatch) {
        return sub () {
            if (!run.enter()) {
                return;
            }
            on_exit run.leave();
            hash<auto> result = ParallelToolDispatcher::callTool(tc, tool_dispatch);
            {
                AutoLock al(state.m);
                if (!batch_results.collected) {
                    batch_results.results[idx] = result;
                }
            }
        };
    }

    #! Calls one tool and returns its result hash
    private static hash<auto> callTool(hash<auto> tc, code tool_dispatch) {
        date tool_start = now_us();
        try {
            auto result = tool_dispatch(tc.name, tc.args ?? {});
            int dur = (now_us() - tool_start).durationMicroseconds() / 1000;
            return {
                "name": tc.name,
                "args": tc.args ?? {},
                "result": result,
                "duration_ms": dur,
            };
        } catch (hash<ExceptionInfo> ex) {
            int dur = (now_us() - tool_start).durationMicroseconds() / 1000;
            return {
                "name": tc.name,
                "args": tc.args ?? {},
                "error": sprintf("%s: %s", ex.err, ex.desc),
                "duration_ms": dur,
            };
        }
    }

    #! Raises PARALLEL-DISPATCH-CLOSED
    private static throwClosed() {
        throw "PARALLEL-DISPATCH-CLOSED", "the parallel tool dispatcher was closed";
    }

    #! Dispatches tools sequentially (fallback for single tool or max_concurrent <= 1)
    /** Each tool is a callback of the run, called in the calling thread
    */
    private list<hash<auto>> dispatchSequential(list<hash<auto>> tool_calls,
            code tool_dispatch, ProducerClose::ProducerCloseRun run) {
        list<hash<auto>> results = ();
        foreach hash<auto> tc in (tool_calls) {
            if (!run.enter()) {
                ParallelToolDispatcher::throwClosed();
            }
            on_exit run.leave();
            push results, ParallelToolDispatcher::callTool(tc, tool_dispatch);
        }
        return results;
    }
}

} # namespace QoreAgentStrategies
