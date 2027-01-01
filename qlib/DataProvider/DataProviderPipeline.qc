# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderPipeline class definition

/* DataProviderPipeline.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
/** @defgroup pipeline_status_codes Pipeline Status Codes
*/
#/@{
#! Pipeline status: ABORTED
public const string PS_ABORTED = "ABORTED";

#! Pipeline status: RUNNING
public const string PS_RUNNING = "RUNNING";

#! Pipeline status: IDLE
public const string PS_IDLE = "IDLE";
#/@}

#! Pipeline info
public hashdecl PipelineInfo {
    #! The name of the pipeline
    string name;

    #! Start of processing
    *date start_time;

    #! Stop time for processing
    *date stop_time;

    #! Pipeline status
    /** @see @ref pipeline_status_codes for possible values
    */
    string status;

    #! Number of input records submitted
    int record_count;

    #! Number of records whose processing ended because an interrupt or a limit of their submitter's sandbox stopped it
    /** Only records of a submitter whose sandbox does not own the pipeline are counted here: the pipeline goes on
        without them; see @ref dataprovider_pipeline_threads

        @since DataProvider 3.61
    */
    int stopped_record_count = 0;

    #! Number of pipeline queues
    int num_queues;

    #! Flag that indicates if the pipeline is capable of bulk record processing
    /** @see @ref dataprovider_pipeline_bulk_processing
    */
    bool bulk;

    #! Total time processing end to end
    date duration;

    #! Total time processing end to end as a floating-point value in durationSecondsFloat
    float duration_secs;

    #! Records processed per second end to end
    float recs_per_sec;
}

#! Metrics for a single pipeline element (processor, mapper, or queue)
/** @since DataProvider 3.3
*/
public hashdecl PipelineElementMetrics {
    #! Element identifier (format: "queue_id:element_index")
    string element_id;

    #! Element type: "processor", "mapper", "queue"
    string element_type;

    #! Class name for processor/mapper elements
    *string class_name;

    #! Records processed by this element
    int records_processed = 0;

    #! Records output by this element (may differ from input for filters)
    int records_output = 0;

    #! Logical payload bytes received, or @ref nothing when measurement is disabled
    *int bytes_processed;

    #! Logical payload bytes produced, or @ref nothing when measurement is disabled
    *int bytes_output;

    #! Total processing time in microseconds
    int processing_time_us = 0;

    #! Minimum processing time per record in microseconds
    *int min_processing_time_us;

    #! Maximum processing time per record in microseconds
    *int max_processing_time_us;

    #! Total queue wait time in microseconds (time spent waiting in queue before processing)
    int queue_wait_time_us = 0;

    #! Current queue depth (for queue elements only)
    *int current_queue_depth;

    #! Maximum queue depth observed
    *int max_queue_depth;

    #! Number of times queue was full (backpressure events)
    /** For a queue: the number of submissions to the queue that found it full and waited for it
    */
    int queue_full_count = 0;

    #! Timestamp of first record processed by this element
    *date first_record_time;

    #! Timestamp of last record processed by this element
    *date last_record_time;

    #! Number of errors encountered by this element
    /** The errors raised by the element when it processes a record or is flushed; the errors of a queue outside of
        its processors (such as an error of the
        @ref DataProvider::PipelineOptionInfo::output_callback "output callback") are counted for the queue's ID
    */
    int error_count = 0;
}

#! Per-element metrics delta for a single snapshot interval
/** @since DataProvider 3.3
*/
public hashdecl PipelineElementDelta {
    #! FSM state key (same as hash key in PipelineMetricsDelta.element_metrics)
    string element_id;

    #! Records that entered this element in this interval
    int records_processed = 0;

    #! Records that left this element in this interval
    int records_output = 0;

    #! Logical payload bytes received, or @ref nothing when measurement is disabled
    *int bytes_processed;

    #! Logical payload bytes produced, or @ref nothing when measurement is disabled
    *int bytes_output;

    #! Total processing time in this interval (microseconds)
    int processing_time_us = 0;

    #! Total queue-wait time in this interval (microseconds)
    int queue_wait_time_us = 0;

    #! Errors in this interval
    int error_count = 0;

    #! Backpressure events in this interval
    int queue_full_count = 0;

    #! processing_time_us / records_processed; 0.0 if no records processed in this interval
    float avg_processing_time_us = 0.0;

    #! records_processed / interval_secs for this interval; 0.0 if interval is zero or no records
    float throughput_rps = 0.0;
}

#! Metrics for the interval since the previous snapshot
/** @since DataProvider 3.3
*/
public hashdecl PipelineMetricsDelta {
    #! Milliseconds since the previous snapshot (time-since-start for the first snapshot)
    int interval_ms;

    #! Records submitted to the pipeline in this interval
    int records_submitted = 0;

    #! Records completed in this interval (records that exited the final pipeline element)
    int records_completed = 0;

    #! Records completed / interval_secs for this interval; 0.0 if interval_ms == 0
    float throughput_rps = 0.0;

    #! Per-element deltas keyed by FSM state key (same keys as cumulative element_metrics)
    hash<string, hash<PipelineElementDelta>> element_metrics;
}

#! Complete pipeline metrics snapshot
/** @since DataProvider 3.3
*/
public hashdecl PipelineMetricsSnapshot {
    #! Pipeline name
    string pipeline_name;

    #! Pipeline status
    /** @see @ref pipeline_status_codes for possible values
    */
    string status;

    #! Pipeline start time
    *date start_time;

    #! Timestamp when this snapshot was taken
    date snapshot_time;

    #! Total records submitted to the pipeline
    int total_records_submitted = 0;

    #! Total records that have completed processing
    /** Sum of output records from the last processor of each terminal queue (queues whose last
        element is a processor, not a fan-out list).  In fan-out topologies, each child queue
        contributes its own terminal output to this total.  Errors in child queues are tracked
        separately via \c total_errors and per-element \c error_count, not reflected in this
        counter.
    */
    int total_records_completed = 0;

    #! Overall throughput in records per second
    float throughput_rps = 0.0;

    #! Average end-to-end latency in microseconds
    float avg_latency_us = 0.0;

    #! Per-element metrics keyed by element ID
    hash<string, hash<PipelineElementMetrics>> element_metrics;

    #! Number of pipeline queues
    int num_queues;

    #! Whether the pipeline is operating in bulk mode
    bool bulk_mode;

    #! Total number of errors across all elements
    /** The sum of the \c error_count of the elements and of the queues; a submission that a queue refuses because the
        pipeline has aborted after an error is not an error of its own
    */
    int total_errors = 0;

    #! Optional context data passed through from pipeline options
    *hash<auto> user_context;

    #! Delta metrics since the previous snapshot (always populated by getSnapshotIntern())
    hash<PipelineMetricsDelta> delta;
}

#! Pipeline option info
public hashdecl PipelineOptionInfo {
    #! a closure or call reference for debug logging
    /** it must take a single format string and then optional arguments corresponding to the placeholders in the format string

        @note the arguments, such as the records that the pipeline processes, are masked before the callback is called
        (see @ref Logger::log_mask_value() "log_mask_value()"); as the pipeline has no log level to check, each record
        costs that masking whenever this option is set, so set it only when the debug messages are wanted
    */
    *code<nothing(string, ...)> debug_log;

    #! a closure or call reference for error logging
    /** it must take a single format string and then optional arguments corresponding to the placeholders in the format string
    */
    *code<nothing(string, ...)> error_log;

    #! a closure or call reference for info logging
    /** it must take a single format string and then optional arguments corresponding to the placeholders in the format string
    */
    *code<nothing(string, ...)> info_log;

    #! a closure or call reference for setting thread-local data in new pipeline queue threads
    /** it is called in each new pipeline queue thread with no arguments; the queue threads are started when the
        pipeline starts processing data, and end when the run ends (see
        @ref DataProvider::DataProviderPipeline "DataProviderPipeline")

        The threads run under the sandbox that governed the creation of the pipeline, if there was one, and not under
        the sandbox of the code that starts the run (see @ref dataprovider_pipeline_threads)

        An exception that it raises is raised by the call that starts the run (such as
        @ref DataProvider::DataProviderPipeline::submit() "DataProviderPipeline::submit()"), and the run does not
        start
    */
    *code<nothing()> thread_callback;

    #! the name of the pipeline for logging purposes; if this key is not included, a generic name will be generated
    *string name;

    #! Optional metrics collector for receiving periodic metrics updates
    /** The pipeline calls the collector's reportMetrics() method synchronously at intervals
        determined by the collector's getIntervalMs() and getRecordInterval() methods.
        The collector owns any async/export behavior.

        @since DataProvider 3.3
    */
    *AbstractPipelineMetricsCollector metrics_collector;

    #! Optional callback for each output record from terminal pipeline processors
    /** Called synchronously in the pipeline worker thread for each record
        output by the last processor in each terminal queue.  The pipeline
        blocks until the callback returns, throttling throughput.

        The callback is called without the pipeline's lock; in a pipeline with more than one terminal queue it can be
        called by the threads of different queues at the same time (see @ref dataprovider_pipeline_threads).

        If the callback throws, the pipeline aborts via reportError().

        @since DataProvider 3.4
    */
    *code<nothing(auto)> output_callback;

    #! Process eligible single-queue pipelines on the caller's thread
    /** When @ref True, a pipeline with one queue and only processor elements processes submitted
        data synchronously in DataProviderPipeline::submit() and flushes in DataProviderPipeline::waitDone().
        Pipelines with metrics collectors, thread callbacks, or fan-out queues continue using worker threads.

        @since DataProvider 3.4
    */
    *bool synchronous;

    #! Optional positive maximum number of string and binary value bytes in a block
    /** A single oversized row is processed alone. Separate submissions are never combined.
        See @ref dataprovider_payload_bytes.
    */
    *int max_block_bytes;

    #! Measure payload bytes in element metrics even without a byte limit
    bool measure_payload_bytes = False;
}

#! Pipeline element
#! The state of a pipeline that its queue threads use: its name, its logs and its error status
/** The queue threads hold their pipeline only by a weak reference, and cannot call it once its destructor runs in
    another thread (a method call on an object whose destructor runs in another thread is refused, qore#7509), while
    the destructor waits for them to process their records: while the pipeline is alive they call its methods (which
    a subclass can reimplement), and once such a call is refused they log, and report their errors, here; the pipeline
    reads its error status from here
*/
class PipelineSharedState {
    public {
        #! the name of the pipeline
        string name;

        #! the logs of the pipeline
        *code<nothing(string, ...)> info_log;
        *code<nothing(string, ...)> error_log;
        *code<nothing(string, ...)> debug_log;

        #! Whether to prepare debug arguments, including for a possible subclass override
        bool debug_enabled;
        *int max_block_bytes;
        bool measure_payload_bytes;

        #! the lock of the pipeline
        Mutex lck;

        #! the errors of the queue threads
        list<hash<ExceptionInfo>> error_list;

        #! The number of records that their submitter's sandbox stopped (PipelineInfo::stopped_record_count)
        int stopped_record_count = 0;

        #! True if the pipeline is aborting
        *bool abort_flag;

        #! the queues of the pipeline (weak references: the pipeline holds them)
        hash<string, auto> queues;

        #! True while the pipeline is processing data (DataProviderPipeline::isProcessing())
        bool processing = False;

        #! True if the pipeline uses the bulk API (PipelineInfo::bulk)
        bool bulk = True;
    }

    constructor(string name, *code<nothing(string, ...)> info_log, *code<nothing(string, ...)> error_log,
            *code<nothing(string, ...)> debug_log, Mutex lck, bool subclass) {
        self.name = name;
        self.info_log = info_log;
        self.error_log = error_log;
        self.debug_log = debug_log;
        debug_enabled = subclass || exists debug_log;
        self.lck = lck;
    }

    #! records a queue of the pipeline
    registerQueue(PipelineQueue queue) {
        queues{queue.id_str} := queue;
    }

    #! returns the number of queues of the pipeline (PipelineInfo::num_queues)
    int getNumQueues() {
        return queues.size();
    }

    #! Records a fatal error of a queue thread, and aborts the pipeline's queues
    recordError(hash<ExceptionInfo> ex) {
        bool lock = !lck.lockOwner();
        if (lock) {
            lck.lock();
        }
        on_exit if (lock) {
            lck.unlock();
        }

        error_list += ex;
        abort_flag = True;
        foreach string id in (keys queues) {
            *PipelineQueue q = queues{id};
            if (!q) {
                continue;
            }
            q.queue_abort = True;
            if (q.queue_waiting || q.data_waiting) {
                q.cond.broadcast();
            }
        }
    }

    #! Logs to the info log, if set
    logInfo(string fmt, ...) {
        if (info_log) {
            softlist<auto> args += ("PIPELINE " + name + " INFO: " + fmt);
            if (argv) {
                args += argv;
            }
            call_function_args(info_log, args);
        }
    }

    #! Logs to the error log, if set
    logError(string fmt, ...) {
        if (error_log) {
            softlist<auto> args += ("PIPELINE " + name + " ERROR: " + fmt);
            if (argv) {
                args += argv;
            }
            call_function_args(error_log, args);
        }
    }

    #! Logs to the debug log, if set
    /** The arguments, such as the records that the pipeline processes, are masked (see
        @ref Logger::log_mask_value() "log_mask_value()"), as they can carry credentials (qore#9272); the pipeline
        has no log level to check, so the masking is done for every message, and every record, whenever a debug log
        is set, also if the callback then discards the message
    */
    logDebug(string fmt, ...) {
        if (debug_log) {
            softlist<auto> args += ("PIPELINE " + name + " DEBUG: " + fmt);
            if (argv) {
                args += map log_mask_value($1), argv;
            }
            call_function_args(debug_log, args);
        }
    }
}

#! The data of a submission that a sandbox governs, in a queue whose thread does not run under this sandbox
/** See PipelineQueue::submit()
*/
class PipelineBoundData {
    public {
        #! The submitted data
        auto data;

        #! Runs a call for the submitter, under the sandbox that governed the submission
        code caller;
    }

    constructor(auto data, code caller) {
        self.data = data;
        self.caller = caller;
    }
}

#! The start of a queue thread, shared by the thread that starts it and the new thread
/** Each start has its own object: a new thread whose starter stopped waiting for it still has it when the queue starts
    the next one (see PipelineQueue::startThreadIfNeeded())
*/
class PipelineThreadStart {
    public {
        #! Released when the new thread has set the members below, or has failed
        WaitGroup cnt();

        #! The TID of the new thread
        int tid = 0;

        #! The exception that ended the start: raised by the pipeline's thread callback, or by the start itself
        *hash<ExceptionInfo> error;

        #! True if the starter does not wait any more: the thread then ends without processing data
        /** Set with the pipeline's lock held, and read by the new thread once it has the lock
        */
        bool abandoned = False;
    }

    constructor() {
        cnt.add();
    }
}

class PipelineQueue {
    public {
        #! Queue ID
        int id;

        #! Queue ID as string — pre-computed to avoid toString() per record
        string id_str;

        #! Parent lock
        Mutex lck;

        #! Parent WaitGroup
        WaitGroup cnt;

        #! Queue condition variable
        Condition cond();

        #! Flush condition variable
        Condition flush_cond();

        #! Number of threads waiting data to be removed from the queue
        int queue_waiting = 0;

        #! Number of threads waiting on data
        int data_waiting = 0;

        #! Number of threads waiting on the flush cond
        int flush_waiting = 0;

        #! Data queue
        #! When metrics are enabled, entries are hashes with "data" and "enqueue_mono_us" keys;
        #! otherwise entries are raw data values.
        list<auto> queue;

        #! Maximum queue size
        int size;

        #! TID of the background thread, or 0 if the queue has no thread
        /** The thread runs while the pipeline processes data (see DataProviderPipeline::stopThreadsIntern())
        */
        int tid;

        #! Signaled when the background thread ends its processing (see waitThreadExit())
        Condition thread_cond();

        #! Number of threads waiting on thread_cond
        int thread_waiting = 0;

        #! The number of threads that the queue has started; tells them apart, as a TID is used again
        int thread_gen = 0;

        #! The generation of the pipeline's run, incremented when a run ends (see endRun())
        /** A thread that waits for the queue (waitDone(), awaitFlush()) returns when the run that it waits for has
            ended, also when another thread has ended it, and the queue has no thread to process or flush its data
        */
        int run_gen = 0;

%ifdef QoreDebug
        #! Called by a queue thread after its flush, with the pipeline lock held (debug builds only)
        /** See DataProviderPipeline::setTestHooks()
        */
        static *code after_flush_test_hook;

        #! Called by a queue thread when it releases its reference to the pipeline, with the pipeline lock released
        #! (debug builds only)
        /** See DataProviderPipeline::setTestHooks()
        */
        static *code release_test_hook;

        #! Called by a thread that submits data to a full queue, with the pipeline lock held, before it waits and
        #! after it has been woken (debug builds only)
        /** See DataProviderPipeline::setTestHooks()
        */
        static *code submit_wait_test_hook;
%endif

        #! True while the pipeline's run ends: the queue accepts no data from the pipeline (see submit())
        /** Set only on queue 0, which the pipeline submits its data to; the data is submitted to the next run
        */
        bool submit_closed = False;

        #! Pipeline elements
        /** elements are either:
            - AbstractDataProcessor objects
            - list of PipelineQueue objects
        */
        list<auto> elems();

        #! Pre-computed element ID strings — avoids sprintf() per record per element
        list<string> elem_ids();

        #! Flush pipeline flag
        bool do_flush;

        #! Data flushed confirmation
        bool data_flushed;

        #! Flag indicating the processing thread is actively processing a record
        /** This is set to True when a record is dequeued and cleared when processing
            (including fan-out to child queues) is complete. Used by waitDone() to
            avoid returning prematurely while the processing thread is still submitting
            records to child queues.
        */
        bool processing = False;

        #! Local stop flag — set by the pipeline's stopInternUnlocked()
        /** Avoids evaluating the weak \c parent reference in the hot loop, which
            could trigger the pipeline destructor in this thread and deadlock on
            \c cnt.waitForZero().
        */
        bool queue_stop = False;

        #! Local abort flag — set by the pipeline's abort()/reportError()
        bool queue_abort = False;

        #! Cached flag: True when the pipeline has a metrics collector
        /** Avoids weak-ref deref per record; set by DataProviderPipeline.checkSubmitIntern()
        */
        bool has_metrics = False;

        #! Cached metrics collector reference — avoids getMetricsCollector() call per record
        /** Set alongside has_metrics by DataProviderPipeline.checkSubmitIntern()
        */
        *PipelineMetricsCollector mc_cache;
        # Only the queue worker updates these, with the same lifetime as the record accumulators.
        list<int> payload_in = ();
        list<int> payload_out = ();

        #! Local max queue depth since last batch flush — avoids per-record metrics_lock
        int local_max_queue_depth = 0;

        #! Local backpressure event count since last batch flush — avoids per-record metrics_lock
        int local_backpressure_count = 0;

        #! Cached flag: True when the pipeline uses bulk API
        /** Set by DataProviderPipeline.checkSubmitIntern(); enables fast record counting
            via lsize() instead of per-record type checks.
        */
        bool do_bulk = False;

        #! Optional output callback for terminal processor output records
        /** Set by DataProviderPipeline.checkSubmitIntern() on terminal queues only (queues whose
            last element is an AbstractDataProcessor, not a fan-out list).
            Called synchronously after each terminal processor output record.

            @since DataProvider 3.4
        */
        *code<nothing(auto)> output_callback;

        #! Parent object
        DataProviderPipeline parent;

        #! The state of the pipeline that the queue thread uses while the pipeline is destroyed (qore#7509)
        PipelineSharedState shared;
    }

    private:internal {
        #! The number of record units after which the queue's thread reports its metrics, so that the collector
        #! reaches its record interval (see flushMetricsBatch())
        /** Used only by the queue's thread (see runIntern())
        */
        int record_flush_units = 0;

        #! The monotonic time in microseconds when the collector's time interval falls due, or 0 if it has none
        /** Read from the collector when the queue's thread reports its metrics, as the collector's report time does
            not change when a report of the queue does not make it report (see flushMetricsBatch()); used only by the
            queue's thread (see runIntern())
        */
        int report_due_us = 0;

        #! The queue thread's reference to the pipeline for its calls of the pipeline (see getPipeline())
        /** Released only when the queue thread does not hold the pipeline's lock (see releasePipeline()): a release
            that destroys the pipeline runs its destructor, which takes the lock and waits for the other queue threads,
            which need the lock to end (qore#7509)
        */
        *DataProviderPipeline thread_hold;

        #! Starts the queue's thread under the sandbox that governed the creation of the queue, if there was one
        /** The thread belongs to the creator of the pipeline and not to the caller whose submission starts it: it
            processes the data of every caller (qore#7002)
        */
        *code governed_start;

        #! Makes a call under the sandbox of the submission whose record the queue's thread processes, if there was one
        /** Used only by the queue's thread; not set for data that is flushed, nor when the thread has ended
        */
        *code record_caller;

        #! Capability that starts a queue thread that no sandbox governs, for a caller that a sandbox governs
        /** If a sandbox governed the creation of the queue, that thread starts the queue's thread with
            @ref governed_start.  @ref nothing if the module was loaded by code that cannot create it; the thread then
            runs also under the sandbox of the caller that starts it
        */
        static *code host_start = PipelineQueue::initHostStart();

        #! Protects the jobs of the threads that @ref host_start starts
        static Mutex host_lck();

        #! The queues whose threads @ref host_start starts, each with its start, in the order of the starts
        static list<hash<auto>> host_jobs = ();

        #! The process that the jobs belong to, as its fork generation
        static int host_fork_gen = get_fork_generation();
    }

    #! Creates the object
    /** The queue's thread is started when the pipeline starts processing data (see startThreadIfNeeded())
    */
    constructor(DataProviderPipeline parent, PipelineSharedState shared, Mutex lck, WaitGroup cnt, int id, int size) {
        self.size = size;
        self.parent := parent;
        self.shared = shared;
        self.lck = lck;
        self.cnt = cnt;

        self.id = id;
        self.id_str = id.toString();

        if (SandboxManager::isSandboxed()) {
            governed_start = SandboxManager::bindCall(\PipelineQueue::startThread());
        }
    }

    #! Creates the capability that starts queue threads that no sandbox governs; called when the module is loaded
    /** The method is called by name, so that the module can be loaded by any Program (see
        DataProviderActionCatalog::initLazyWorker())
    */
    private:internal static *code initHostStart() {
        try {
            return call_static_method("SandboxManager", "createSystemThreadCall", \PipelineQueue::hostThreadMain());
        } catch (hash<ExceptionInfo> ex) {
            # the module was loaded by code that cannot create it; any other error is raised
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Runs one queue in a thread that no sandbox governs, or starts its thread under the sandbox of its creator
    private:internal static hostThreadMain() {
        *hash<auto> job;
        {
            AutoLock al(host_lck);
            job = shift host_jobs;
        }
        # there is none if the start failed after the thread was created
        if (job) {
            PipelineQueue q = job.queue;
            if (q.governed_start) {
                q.startGovernedThread(job.thread_start);
            } else {
                q.run(job.thread_start);
            }
        }
    }

    #! Starts the queue's thread from a thread that no sandbox governs, so that only the creator's sandbox governs it
    /** An error, such as a thread limit of that sandbox, is raised by the thread that waits for the start
    */
    private:internal startGovernedThread(PipelineThreadStart thread_start) {
        try {
            code start = governed_start;
            start(self, thread_start);
        } catch (hash<ExceptionInfo> ex) {
            thread_start.error = ex;
            thread_start.cnt.done();
        }
    }

    #! Starts the thread of a queue for a caller that a sandbox governs which did not create the queue
    /** The job is listed and its thread started with the lock held, so that each job in the list has a thread, and a
        start that fails removes its own job, which is still the last one
    */
    private:internal static startHostThread(PipelineQueue q, PipelineThreadStart thread_start) {
        code start = host_start;
        AutoLock al(host_lck);
        int fork_gen = get_fork_generation();
        if (host_fork_gen != fork_gen) {
            # the jobs of the parent process have no threads here
            host_jobs = ();
            host_fork_gen = fork_gen;
        }
        push host_jobs, {"queue": q, "thread_start": thread_start};
        on_error pop host_jobs;
        start();
    }

    #! Starts the thread of a queue under the sandbox of the calling code
    private:internal static startThread(PipelineQueue q, PipelineThreadStart thread_start) {
        background q.run(thread_start);
    }

    #! Makes a call; bound to the sandbox of a submission (see submit())
    private:internal static auto runCall(code c, *softlist<auto> args) {
        return call_function_args(c, args);
    }

    #! Returns the data to put in the queue for a submission that a sandbox governs (see submit())
    private:internal auto bindSubmission(auto qdata) {
        return isOtherSubmitter()
            ? new PipelineBoundData(qdata, SandboxManager::bindCall(\PipelineQueue::runCall()))
            : qdata;
    }

    #! Returns the data of a submission, whose processing runs under its sandbox until @ref record_caller is removed
    private:internal auto takeSubmission(PipelineBoundData bound) {
        record_caller = bound.caller;
        return bound.data;
    }

    #! Makes a call that processes the current record under the sandbox of its submission
    /** The method that is called can be the one that calls this method: @ref record_caller is not set meanwhile
    */
    private:internal auto callForSubmitter(code c, list<auto> args) {
        code caller = remove record_caller;
        on_exit record_caller = caller;
        return caller(c, args);
    }

    #! Submits the results for a record to the child queues, under the sandbox of its submission if there was one
    private:internal submitToChildren(list<auto> children, softlist<auto> data_recs) {
        foreach auto data_elem in (data_recs) {
            if (record_caller) {
                foreach PipelineQueue child in (children) {
                    callForSubmitter(\child.submit(), (data_elem,));
                }
            } else {
                map $1.submit(data_elem), children;
            }
        }
    }

    #! Reports the error of a record that the queue's thread processed
    /** An interrupt or a limit of a submitter that does not own the pipeline ends only its own record
    */
    private:internal reportRecordError(auto qdata, hash<ExceptionInfo> ex) {
        if (record_caller && isSandboxStop(ex)) {
            reportStoppedRecord(qdata, ex);
        } else {
            reportErrorToPipeline(ex);
        }
    }

    #! Returns the starter for the queue's thread; see @ref governed_start
    private:internal code getThreadStart() {
        # a thread that a sandbox starts is also governed by that sandbox: the thread of another creator's queue is
        # started by a thread that no sandbox governs
        if (host_start && isOtherSubmitter()) {
            return \PipelineQueue::startHostThread();
        }
        return governed_start ?? \PipelineQueue::startThread();
    }

    #! Returns True if a sandbox governs the calling code that did not create the queue
    private:internal bool isOtherSubmitter() {
        return SandboxManager::isSandboxed()
            && !(governed_start && SandboxManager::isObjectOwnedByCaller(self));
    }

    #! Returns True if an interrupt or a limit of a sandbox raised the exception
    private:internal static bool isSandboxStop(hash<ExceptionInfo> ex) {
        switch (ex.err) {
            case "PROGRAM-INTERRUPTED":
            case "SANDBOX-TIMEOUT":
            case "SANDBOX-MEMORY-LIMIT":
                return True;
            case "STACK-LIMIT-EXCEEDED":
                # the limit of the thread itself has no argument
                return ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("max_stack_size");
            case "THREAD-CREATION-FAILURE":
                # also raised if the process or the system has no thread left
                return ex.desc =~ /sandbox/;
        }
        return False;
    }

    #! Counts and logs a record that an interrupt or a limit of its submitter's sandbox stopped
    /** The submitter does not own the pipeline, which goes on with the records of its owner and of other submitters
        (qore#7002)
    */
    private:internal reportStoppedRecord(auto qdata, hash<ExceptionInfo> ex) {
        int count = 1;
        try {
            count = countShapedRecords(qdata);
        } catch (hash<ExceptionInfo> ex1) {
            # the calling thread can be the submitter's (see processSynchronously()), whose calls end at once
        }
        shared.stopped_record_count += count;
        logErrorToPipeline(sprintf("queue %d: %d record%s not processed: the sandbox of the submitter stopped the "
            "processing: %s", id, count, count == 1 ? "" : "s", log_get_masked_exception_summary(ex)));
    }

    #! Starts the worker thread if it has not already been started
    /** @note Called with the pipeline lock held

        @throw any exception raised by the pipeline's thread callback in the new thread, which then ends without
        processing data; the error is raised here, as the thread cannot report it to the pipeline, whose lock this
        thread holds (qore#7777)
    */
    startThreadIfNeeded() {
        if (tid) {
            return;
        }
        PipelineThreadStart thread_start();
        # cnt is added/decremented inside run() so its scope coincides exactly with the
        # background thread's lifetime; the constructor only returns after run() has
        # done cnt.add() and called registerThread() under the safety of this strong
        # `parent` ref (see run() below).
        {
            # an interrupt or a limit of the sandbox of this thread can end the start or the wait when the new thread
            # runs already: that thread ends when it gets the lock, and the next run starts one of its own (qore#7002)
            on_error thread_start.abandoned = True;
            code start = getThreadStart();
            start(self, thread_start);
            # do not return until the background thread is running
            thread_start.cnt.wait();
        }
        if (*hash<ExceptionInfo> ex = thread_start.error) {
            # the thread has ended its work without taking the lock
            throw ex.err, ex.desc, ex.arg;
        }
        # the thread waits for the lock
        tid = thread_start.tid;
        ++thread_gen;
    }

    #! Ends the queue's part of the pipeline's run; called with the pipeline lock held
    /** The threads that wait for the run (waitDone(), awaitFlush()) return, and the flags of the run are reset for
        the next one
    */
    endRun() {
        ++run_gen;
        do_flush = False;
        remove data_flushed;
        if (queue_waiting) {
            cond.broadcast();
        }
        if (flush_waiting) {
            flush_cond.broadcast();
        }
    }

    #! Gives up what the queue holds of the pipeline's user; called by the pipeline's destructor
    /** The queue's thread has ended its work then, but it can hold the queue, and with it the last references to the
        processors, for a little longer; the caller releases them before the pipeline's destructor returns

        @param shared_state False if the destructor runs in a queue thread of the pipeline, which logs with the shared
        state when the destructor has returned

        @return what the queue held
    */
    list<auto> releaseAll(bool shared_state) {
        list<auto> rv();
        # a list as before, as the destructor of a processor can call the pipeline
        push rv, elems;
        elems = ();
        push rv, remove queue;
        push rv, remove output_callback;
        push rv, remove mc_cache;
        if (shared_state) {
            push rv, remove shared;
        }
        return rv;
    }

    #! Waits for the worker thread to end its processing once the queue has been stopped
    /** A thread does not wait for its own end: a queue thread that destroys the pipeline releases the processors, whose
        destructors can call the pipeline to end the run (see DataProviderPipeline::destructor())

        @note Called with the pipeline lock held
    */
    waitThreadExit() {
        # another thread can start the next run, with a new queue thread, before this one gets the lock again
        int gen = thread_gen;
        while (tid && tid != gettid() && gen == thread_gen) {
            ++thread_waiting;
            thread_cond.wait(lck);
            --thread_waiting;
        }
    }

    #! Returns the pipeline ID
    int getId() {
        return id;
    }

    #! Returns True when this queue can be processed synchronously
    bool canProcessSynchronously() {
        if (!elems || elems.last().typeCode() == NT_LIST) {
            return False;
        }
        return all $1 instanceof AbstractDataProcessor, elems;
    }

    #! Processes data on the caller's thread for synchronous single-queue pipelines
    processSynchronously(auto qdata) {
        if (queue_abort) {
            throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y has aborted", shared.name);
        }
        if (queue_stop) {
            throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y: cannot submit data; the pipeline is shutting "
                "down", shared.name);
        }

        processing = True;
        on_exit {
            processing = False;
            if (queue_waiting) {
                cond.broadcast();
            }
        }

        softlist<auto> data_recs;
        push data_recs, qdata;

        try {
            int elem_count = elems.size();
            if (shared.max_block_bytes) {
                int err = -1;
                bool fan = False;
                drainPayload(data_recs, 0, elem_count, False, \err, \fan);
                return;
            }
            int elem_index = 0;
            foreach auto elem in (elems) {
                AbstractDataProcessor processor = cast<AbstractDataProcessor>(elem);
                softlist<auto> new_recs;
                foreach auto data_elem in (data_recs) {
                    softlist<auto> new_elem_recs = processShapedData(processor, data_elem);
                    new_recs += new_elem_recs;
                    if (shared.debug_enabled) {
                        logDebugToPipeline("queue %d data processor %y output: %y", id, elem.className(), new_elem_recs);
                    } else if (DataProviderPipelinePriv::running_queue) {
                        getPipeline();
                    }
                }

                if (output_callback && elem_index == elem_count - 1) {
                    emitOutputRecords(new_recs);
                }
                data_recs = new_recs;
                ++elem_index;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (isSandboxStop(ex) && isOtherSubmitter()) {
                reportStoppedRecord(qdata, ex);
            } else {
                reportErrorToPipeline(ex);
            }
        }
    }

    #! Flushes synchronous single-queue pipelines on the caller's thread
    flushSynchronously() {
        processing = True;
        on_exit {
            processing = False;
            if (queue_waiting) {
                cond.broadcast();
            }
        }
        flushIntern();
    }

    #! Submits data for processing
    /** The queue's thread belongs to the creator of the pipeline (see @ref governed_start); if another sandbox governs
        the submission, the data is processed under it as well: also the data that the processors make of it, which
        the thread submits to the child queues under the same sandbox (qore#7002)

        @param qdata the data to process

        @return @ref True if the data was accepted, @ref False if the queue accepts no data because the pipeline's run
        is ending, or has ended while the submission waited for the full queue (see submit_closed)

        @throws PIPELINE-SUBMISSION-ABORTED cannot submit data; the pipeline is shutting down or has aborted
    */
    bool submit(auto qdata) {
        if (queue_abort) {
            throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y has aborted", shared.name);
        }

        if (shared.debug_enabled) {
            logDebugToPipeline("queue %d data submission: %y", id, qdata);
        } else if (DataProviderPipelinePriv::running_queue) {
            getPipeline();
        }
        bool lock = !lck.lockOwner();
        if (lock) {
            lck.lock();
        }
        on_exit if (lock) {
            lck.unlock();
        }

        # the run that the submission is made in: a submission that waits for the full queue can get the lock again
        # only once the run has ended, after submit_closed has been reset, and then the queue has no thread to
        # process its data (qore#8488)
        int gen = run_gen;
        bool waited = False;
        while (gen == run_gen && !queue_stop && !queue_abort && !submit_closed && queue.lsize() == size) {
            waited = True;
%ifdef QoreDebug
            callSubmitWaitTestHook(False);
%endif
            ++queue_waiting;
            cond.wait(lck);
            --queue_waiting;
%ifdef QoreDebug
            callSubmitWaitTestHook(True);
%endif
        }

        if (queue_abort) {
            throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y has aborted", shared.name);
        }

        # the run is ending, or has ended while the submission waited: the data is submitted to the next run; only
        # the pipeline submits to queue 0 while its run can end: the thread of a parent queue that submits to a child
        # queue is a thread of the run, whose end waits for it
        if (submit_closed || (!id && gen != run_gen)) {
            return False;
        }

        if (queue_stop) {
            throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y: cannot submit data; the pipeline is shutting "
                "down", shared.name);
        }

        # code without a sandbox is no other submitter: no method call for each of its records
        if (SandboxManager::isSandboxed()) {
            qdata = bindSubmission(qdata);
        }

        # Enqueue data; when metrics are enabled, wrap in a hash with the enqueue timestamp
        # so dequeue can compute queue wait time from the same entry (no parallel list to desync)
        if (has_metrics) {
            push queue, {"data": qdata, "enqueue_mono_us": clock_get_monotonic_us()};
            # Track queue depth and backpressure locally — flushed in flushMetricsBatch()
            # to avoid acquiring metrics_lock on every record
            int depth = queue.lsize();
            if (depth > local_max_queue_depth) {
                local_max_queue_depth = depth;
            }
            if (waited) {
                ++local_backpressure_count;
            }
        } else {
            # do not use the += operator in case the data is a list
            push queue, qdata;
        }

        if (data_waiting) {
            cond.broadcast();
        }
        return True;
    }

    #! Reports a fatal error to the pipeline (DataProviderPipeline::reportError()), or to the shared state if the
    #! pipeline is being destroyed
    /** A call of an object whose destructor runs in another thread is refused (qore#7509): the destructor waits for
        this thread, and reads the error from the shared state
    */
    private reportErrorToPipeline(hash<ExceptionInfo> ex) {
        # the error is recorded, and the pipeline aborted, first: logging it runs code that can raise an error, which
        # is logged here and does not end the error path
        shared.recordError(ex);
        logErrorToPipeline(sprintf("pipeline %d: %s", id, log_get_masked_exception_string(ex)));
    }

    #! Logs an error with the pipeline's DataProviderPipeline::logError(), or with the shared state if the pipeline is
    #! being destroyed (see reportErrorToPipeline()); raises no exception
    private logErrorToPipeline(string msg) {
        try {
            *DataProviderPipeline p = getPipeline();
            if (p) {
                try {
                    p.logError("%s", msg);
                    return;
                } catch (hash<ExceptionInfo> ex1) {
                    if (!PipelineQueue::refusedCall(ex1, "logError")) {
                        rethrow;
                    }
                }
            }
            shared.logError("%s", msg);
        } catch (hash<ExceptionInfo> ex1) {
            try {
                shared.logError("%s; the error could not be logged: %s", msg, log_get_masked_exception_string(ex1));
            } catch () {
                # the error has been recorded; the shared state's log raised an error as well
            }
        }
    }

    #! Returns True if the exception was raised by the call of the given method of a pipeline that is being destroyed
    #! in another thread, which refuses the call (qore#7509), and not by the method's code
    private static bool refusedCall(hash<ExceptionInfo> ex, string method) {
        if (ex.err != "OBJECT-ALREADY-DELETED") {
            return False;
        }
        # the refusal is raised at the call: the innermost frame is the method's, and the message is the refusal's for
        # the method; an error that the method's code raises has the frames of its code
        *hash<auto> frame = ex.callstack[0];
        return frame && regex(frame.function ?? "", "::" + method + "$")
            && regex(ex.desc ?? "", "^cannot call [^ ]*::" + method + "\\(\\) on an object that has already been "
                "deleted$");
    }

    #! Returns the pipeline for a call, or @ref nothing if it is gone
    /** In a queue thread of the pipeline, the reference is kept in the \c thread_hold of the queue that the thread
        runs (DataProviderPipelinePriv::running_queue), which can be another queue than this one (a parent queue's
        thread submits records to a child queue), until the thread no longer holds the pipeline's lock (see
        releasePipeline()). A queue thread also takes this reference when it skips a disabled debug log,
        so that the pipeline is released at the same point regardless of logging.
    */
    private *DataProviderPipeline getPipeline() {
        *DataProviderPipeline p = parent;
        if (p) {
            *PipelineQueue running = DataProviderPipelinePriv::running_queue;
            if (running && running.shared === shared && !running.thread_hold) {
                running.thread_hold = p;
            }
        }
        return p;
    }

    #! Releases the queue thread's reference to the pipeline (see getPipeline()); called with the pipeline's lock held
    /** The lock is released while the reference is: a release that destroys the pipeline runs its destructor in this
        thread, which takes the lock and waits for the other queue threads, which need the lock to end; an error of the
        destructor is logged here, as no caller gets it
    */
    private releasePipeline() {
        if (!thread_hold) {
            return;
        }
        lck.unlock();
        on_exit defer_thread_cancel(sub () { lck.lock(); });
%ifdef QoreDebug
        if (*code hook = PipelineQueue::release_test_hook) {
            try {
                # the hook can run code before and after the release; the reference is released below if it did not
                # release it
                hook(id, \releasePipelineUnlocked());
            } catch (hash<ExceptionInfo> ex) {
            }
        }
%endif
        releasePipelineUnlocked();
    }

%ifdef QoreDebug
    #! Calls the submission wait test hook, if set (debug builds only); called with the pipeline lock held
    /** @param woke False before the thread waits for the full queue, True after it has been woken

        See DataProviderPipeline::setTestHooks()
    */
    private callSubmitWaitTestHook(bool woke) {
        if (*code hook = PipelineQueue::submit_wait_test_hook) {
            try {
                # the hook can release the lock while it runs code only once the thread has been woken: before it
                # waits, a wake-up while the lock was released would be lost, as the thread is not waiting yet
                hook(id, woke, woke
                    ? sub (code c) {
                        lck.unlock();
                        on_exit defer_thread_cancel(sub () { lck.lock(); });
                        c();
                    }
                    : NOTHING);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }

%endif
    #! Releases the queue thread's reference to the pipeline without the pipeline's lock (see releasePipeline())
    private releasePipelineUnlocked() {
        try {
            remove thread_hold;
        } catch (hash<ExceptionInfo> ex) {
            try {
                shared.logError("error destroying the pipeline in queue %d: %s", id,
                    log_get_masked_exception_string(ex));
            } catch () {
            }
        }
    }

    #! Logs a debug message with the pipeline's DataProviderPipeline::logDebug(), or with the shared state if the
    #! pipeline is being destroyed (see reportErrorToPipeline())
    private logDebugToPipeline(string fmt, ...) {
        softlist<auto> args = fmt;
        if (argv) {
            args += argv;
        }
        *DataProviderPipeline p = getPipeline();
        if (p) {
            try {
                call_object_method_args(p, "logDebug", args);
                return;
            } catch (hash<ExceptionInfo> ex) {
                if (!PipelineQueue::refusedCall(ex, "logDebug")) {
                    rethrow;
                }
            }
        }
        call_object_method_args(shared, "logDebug", args);
    }

    #! Processing thread
    run(PipelineThreadStart thread_start) {
        # Add to cnt before any weak `parent` dereference so cnt's non-zero window
        # covers the entire lifetime of this thread.  Paired with on_exit cnt.done()
        # so it always fires (even if registerThread or runIntern throws), preventing
        # the pipeline destructor from blocking forever in cnt.wait().
        cnt.add();
        # the starting thread holds the lock and waits; the TID that it gets from the start can be that of another
        # queue's thread, as any new thread can take any of the jobs in host_jobs
        thread_start.tid = gettid();
        # the thread's count is released here, unless the pipeline's destructor runs in this thread: it releases it
        # itself, as it does not wait for this thread (see DataProviderPipeline::destructor())
        DataProviderPipelinePriv::running_queue_cnt = cnt;
        on_exit if (DataProviderPipelinePriv::running_queue_cnt === cnt) {
            remove DataProviderPipelinePriv::running_queue_cnt;
            cnt.done();
        }
        # the queue that this thread runs keeps the thread's reference to the pipeline (see getPipeline())
        DataProviderPipelinePriv::running_queue = self;
        on_exit remove DataProviderPipelinePriv::running_queue;

        # Call registerThread() while the starting thread still blocks on thread_start.cnt.wait(),
        # which guarantees that it holds a strong ref to the parent pipeline.  If the starter has stopped waiting,
        # the temp strong ref taken by the weak deref of `parent` can be the last one: its drop then fires the
        # pipeline destructor on this thread, which releases the thread's cnt entry (running_queue_cnt) instead of
        # waiting for it; a pipeline that is gone already raises an exception here
        {
            on_exit thread_start.cnt.done();
            # an error of the thread callback is raised by the thread that starts this one, which holds the pipeline's
            # lock while it waits for this thread, so this thread cannot report it to the pipeline (qore#7777)
            try {
                parent.registerThread(self);
            } catch (hash<ExceptionInfo> ex) {
                thread_start.error = ex;
                return;
            }
        }

        # also in a cancelled thread, which gets no lock: a thread that ends the run waits for this one
        defer_thread_cancel(sub () { lck.lock(); });
        on_exit lck.unlock();
        # the starter does not know this thread, as its wait ended early (see startThreadIfNeeded())
        if (thread_start.abandoned) {
            return;
        }
        # the thread ends its processing with the lock held (see waitThreadExit()), after it has released its
        # reference to the pipeline (the handlers run in the reverse order): the thread that ends the run and waits
        # for this one holds the pipeline, so the release does not destroy it
        on_exit {
            tid = 0;
            if (thread_waiting) {
                thread_cond.broadcast();
            }
        }
        # the thread's reference to the pipeline is released when the thread ends, without the lock
        on_exit releasePipeline();

        try {
            # an exception that ends the thread while it processes a record leaves the caller of the record set: the
            # queue's next thread must start without it (not in runIntern(): code there costs time for every record)
            on_exit remove record_caller;
            runIntern();
        } catch (hash<ExceptionInfo> ex) {
            # the thread has been cancelled; the run fails, as with an error of a processor
            defer_thread_cancel(\endThreadWithError(), ex);
        }
    }

    #! Ends the queue's part of the run after its thread has been cancelled; called with the pipeline lock held
    /** The queue has no thread for the data that is left: the pipeline is aborted with the error, and the threads that
        wait for the queue return
    */
    private endThreadWithError(hash<ExceptionInfo> ex) {
        reportErrorToPipeline(ex);
        processing = False;
        remove queue;
        do_flush = False;
        # reset when the run has ended (see DataProviderPipeline::stopThreadsIntern())
        queue_stop = True;
        cond.broadcast();
        flush_cond.broadcast();
    }

    #! Wait for the queue to be empty and idle, then wait for all terminating pipelines to be empty
    /** @note Called in the pipeline lock

        Waits until both the queue is empty AND the processing thread is not actively processing
        a record. This prevents returning prematurely when the processing thread has dequeued
        the last record but is still submitting it to child queues during fan-out.
    */
    waitDone() {
        # the run that this thread waits for; it returns when the run has ended (see endRun())
        int gen = run_gen;
        while (gen == run_gen && !queue_stop && (queue || processing)) {
            ++queue_waiting;
            cond.wait(lck);
            --queue_waiting;
        }
        if (gen != run_gen) {
            return;
        }

        if (elems.last().typeCode() == NT_LIST) {
            map $1.waitDone(), elems.last();
            if (gen != run_gen) {
                return;
            }
        }

        if (!id && !queue_stop && !queue_abort && !shared.abort_flag) {
            do_flush = True;
        }
        while (!id && gen == run_gen && !queue_stop && !queue_abort && !shared.abort_flag && do_flush) {
            if (data_waiting) {
                cond.broadcast();
            }
            ++flush_waiting;
            flush_cond.wait(lck);
            --flush_waiting;
        }
        if (gen != run_gen) {
            return;
        }

        if (data_flushed) {
            if (elems.last().typeCode() == NT_LIST) {
                map $1.waitDone(), elems.last();
            }
            remove data_flushed;
        }
    }

    #! Signals this queue's worker thread to flush its elements
    /** Called by the parent queue's \c flushIntern() to propagate flush to child queues.
        The worker thread will process any queued data first, then call \c flushIntern()
        in its own thread context, ensuring thread-affine resources are accessed from the
        correct thread.

        @note Called with the pipeline lock held

        @since DataProvider 3.4
    */
    requestFlush() {
        do_flush = True;
        if (data_waiting) {
            cond.broadcast();
        }
    }

    #! Waits for this queue's worker thread to complete its flush
    /** Blocks until the worker thread has finished executing \c flushIntern() and cleared
        the \c do_flush flag.

        @note Called with the pipeline lock held

        @since DataProvider 3.4
    */
    awaitFlush() {
        int gen = run_gen;
        while (gen == run_gen && !queue_stop && do_flush) {
            ++flush_waiting;
            flush_cond.wait(lck);
            --flush_waiting;
        }
        if (gen != run_gen) {
            return;
        }
        # If the child's flush produced data for grandchildren, wait for them to finish
        if (data_flushed) {
            if (elems.last().typeCode() == NT_LIST) {
                map $1.waitDone(), elems.last();
            }
            remove data_flushed;
        }
    }

    #! Chooses the input shape to use for a processor and input value
    private DataProviderShape chooseProcessorShape(AbstractDataProcessor processor, DataProviderShape current_shape) {
        list<DataProviderShape> supported = processor.getSupportedInputShapes();
        if (supported.contains(current_shape)) {
            return cast<enum<DataProviderShape>>(current_shape);
        }

        foreach DataProviderShape preferred in ((DataProviderShape::DataFrameBlock,
                DataProviderShape::BufferColumns, DataProviderShape::HashOfLists, DataProviderShape::RowRecords)) {
            if (supported.contains(preferred)) {
                return cast<enum<DataProviderShape>>(preferred);
            }
        }

        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s does not advertise any supported input shape",
            processor.className());
    }

    #! Appends a shaped processor result to the queue's internal work list
    private appendShapedResult(reference<softlist<auto>> results, auto result) {
        if (AbstractDataProcessor::detectShape(result) == DataProviderShape::RowRecords
                && result.typeCode() == NT_LIST) {
            results += result;
        } else {
            push results, result;
        }
    }

    #! Processes one shaped input value through a processor
    private softlist<auto> processShapedData(AbstractDataProcessor processor, auto data) {
        if (record_caller) {
            return callForSubmitter(\processShapedData(), (processor, data));
        }
        softlist<auto> results;
        DataProviderShape current_shape = AbstractDataProcessor::detectShape(data);
        DataProviderShape processor_shape = chooseProcessorShape(processor, current_shape);
        list<auto> inputs = AbstractDataProcessor::convertShape(data, current_shape, processor_shape);

        foreach auto input in (inputs) {
            if (processor_shape == DataProviderShape::RowRecords) {
                *list<auto> row_results = processor.submitAndCollect(input);
                if (row_results) {
                    results += row_results;
                }
            } else {
                *auto result = processor.processRecordsShape(input, processor_shape);
                if (exists result) {
                    appendShapedResult(\results, result);
                }
            }
        }
        return results;
    }

    #! Sends each slice through the remaining stages before cutting another one
    /** The caller holds the lock for synchronous work. A worker runs without it, taking it only for fan-out.
        A processor can itself return a whole block. Keep one cursor on that block rather than collecting slices.
    */
    private drainPayload(softlist<auto> values, int stage, int processors, bool worker,
            reference<int> error_elem, reference<bool> fan_out, *code account) {
        foreach auto value in (values) {
            PayloadBlock block = record_caller
                ? callForSubmitter(\payloadBlock(), (value,)) : payloadBlock(value);
            while (block.more() && !flushAborted()) {
                auto part = record_caller
                    ? callForSubmitter(\block.take(), (shared.max_block_bytes,)) : block.take(shared.max_block_bytes);
                if (stage == processors) {
                    if (processors < elems.size()) {
                        if (worker) {
                            lck.lock();
                        }
                        on_exit if (worker) {
                            lck.unlock();
                        }
                        if (!queue_stop && !flushAborted()) {
                            fan_out = True;
                            submitToChildren(elems[processors], (part,));
                            fan_out = False;
                        }
                    } else if (output_callback) {
                        emitOutputRecords((part,));
                    }
                    continue;
                }

                error_elem = stage;
                AbstractDataProcessor processor = cast<AbstractDataProcessor>(elems[stage]);
                int start = account ? clock_get_monotonic_us() : 0;
                softlist<auto> results = processShapedData(processor, part);
                if (shared.debug_enabled) {
                    logDebugToPipeline("queue %d data processor %y output: %y", id, processor.className(), results);
                } else if (worker) {
                    getPipeline();
                }
                if (account) {
                    account(stage, clock_get_monotonic_us() - start, AbstractDataProcessor::shapeRecordCount(part),
                        countShapedRecords(results), countPayload((part,)), countPayload(results));
                }
                error_elem = -1;
                drainPayload(results, stage + 1, processors, worker, \error_elem, \fan_out, account);
            }
        }
    }

    private PayloadBlock payloadBlock(auto value) {
        DataProviderShape shape = AbstractDataProcessor::detectShape(value);
        return new PayloadBlock(value, shape, AbstractDataProcessor::shapeRecordCount(value, shape));
    }

    private int countPayload(softlist<auto> values) {
        if (record_caller) {
            return callForSubmitter(\countPayload(), (values,));
        }
        int total = 0;
        foreach auto value in (values) {
            DataProviderShape shape = AbstractDataProcessor::detectShape(value);
            PayloadBlock block(value, shape, AbstractDataProcessor::shapeRecordCount(value, shape));
            total += block.totalBytes();
        }
        return total;
    }

    #! Counts logical records in a list of shaped values
    private int countShapedRecords(softlist<auto> values) {
        int count = 0;
        foreach auto value in (values) {
            count += AbstractDataProcessor::shapeRecordCount(value);
        }
        return count;
    }

    #! Emits terminal output callback records from any supported pipeline shape
    private emitOutputValue(auto value) {
        DataProviderShape shape = AbstractDataProcessor::detectShape(value);
        switch (shape) {
            case DataProviderShape::BufferColumns: {
                if (AbstractDataProcessor::isColumnarResult(value)) {
                    map output_callback($1), value.toRows();
                    return;
                }
                HashListIterator hli(AbstractDataProcessor::isHashOfBuffers(value)
                    ? AbstractDataProcessor::bufferColumnsToHashList(value) : value);
                map output_callback($1), hli;
                return;
            }
            case DataProviderShape::HashOfLists: {
                HashListIterator hli(value);
                map output_callback($1), hli;
                return;
            }
            case DataProviderShape::DataFrameBlock:
                map output_callback($1), value.toRecords();
                return;
            case DataProviderShape::RowRecords:
                output_callback(value);
                return;
        }
        output_callback(value);
    }

    #! Emits terminal output callback records from a list of shaped values
    private emitOutputRecords(softlist<auto> values) {
        if (record_caller) {
            callForSubmitter(\emitOutputRecords(), (values,));
            return;
        }
        foreach auto value in (values) {
            emitOutputValue(value);
        }
    }

    #! Processes the records of the queue until it is stopped
    /** @note Called with the pipeline lock held; the lock is released while the queue's processors process a record
        or are flushed, so that the queues of the pipeline process their records at the same time (qore#9476), and
        while the thread waits
    */
    private runIntern() {
        # cnt.add()/cnt.done() is managed in run() (the caller); see run() for
        # the rationale on why cnt's scope must coincide with the entire thread.

        # Metrics batch state — flushed when the queue goes idle and while it is busy: every 100 queue items, and at
        # the collector's record and time intervals, as a queue that is kept busy (by blocks, which are one item each,
        # by back-pressure from a child queue, or by a slow source) may not go idle until the end of the run
        # (qore#9484)
        int batch_count = 0;
        int metrics_batch_size = 100;
        int metrics_record_interval = mc_cache ? mc_cache.getRecordInterval() : 0;
        record_flush_units = metrics_record_interval;
        report_due_us = mc_cache ? mc_cache.getReportDueMonoUs() : 0;
        # Per-element accumulators (initialized on first record when metrics enabled)
        list<int> acc_in();
        list<int> acc_out();
        list<int> acc_completed();
        list<int> acc_processing_us();
        list<int> acc_queue_wait_us();
        bool acc_initialized = False;
        if (has_metrics && shared.measure_payload_bytes) {
            payload_in = map 0, elems;
            payload_out = map 0, elems;
        }

        #! wait for an event
        while (!queue_stop) {
            if (!queue) {
                # Flush any pending metrics before going idle
                if (batch_count > 0) {
                    flushMetricsBatch(\batch_count, \acc_in, \acc_out,
                        \acc_completed, \acc_processing_us, \acc_queue_wait_us);
                }

                if (do_flush) {
                    if (!flushAborted()) {
                        flushIntern(True);
                    }
                    do_flush = False;
                    if (flush_waiting) {
                        flush_cond.broadcast();
                    }
%ifdef QoreDebug
                    if (*code hook = PipelineQueue::after_flush_test_hook) {
                        try {
                            # the hook can release the lock while it runs code
                            hook(id, sub (code c) {
                                lck.unlock();
                                on_exit defer_thread_cancel(sub () { lck.lock(); });
                                c();
                            });
                        } catch (hash<ExceptionInfo> ex) {
                        }
                    }
%endif
                    # the flush can release the lock (a child queue's awaitFlush() or a submission to a full child
                    # queue waits), so the queue's state is checked again before the thread waits: the end of the run
                    # can have stopped the queue meanwhile
                    continue;
                }

                # the thread does not hold the pipeline while it waits (see releasePipeline()); the release can
                # destroy it, which stops the queue
                if (thread_hold) {
                    releasePipeline();
                    continue;
                }
                ++data_waiting;
                cond.wait(lck);
                --data_waiting;
                continue;
            }

            auto qentry = shift queue;
            int record_queue_wait_us = 0;
            auto qdata;
            processing = True;
            if (has_metrics) {
                # Unwrap the {data, enqueue_mono_us} envelope
                qdata = qentry.data;
                record_queue_wait_us = clock_get_monotonic_us() - qentry.enqueue_mono_us;
            } else {
                qdata = qentry;
            }
            if (queue_waiting) {
                cond.broadcast();
            }

            if (queue_abort) {
                # discard data
                processing = False;
                if (queue_waiting) {
                    cond.broadcast();
                }
                continue;
            }

            # the calls below that process the data run under the sandbox of its submission; the code for it is in methods
            # of its own, as code in this loop costs time for every record, also where it does not run
            if (qdata instanceof PipelineBoundData) {
                qdata = takeSubmission(qdata);
            }

            softlist<auto> data_recs;
            push data_recs, qdata;

            int elem_count = elems.size();
            # the processor elements precede the list of child queues, which can only be the last element
            int proc_count = (elem_count && elems.last().typeCode() == NT_LIST) ? elem_count - 1 : elem_count;
            # the index of the element that processes the record, whose error is recorded in its metrics; -1 outside
            # of a processor (the output callback, the submissions to the child queues), whose errors are recorded in
            # the metrics of the queue (qore#9477)
            int error_elem = -1;
            # True while the record is submitted to the child queues
            bool fan_out = False;

            try {
                # Initialize per-element accumulators on first record
                if (has_metrics && !acc_initialized) {
                    for (int i = 0; i < elem_count; ++i) {
                        push acc_in, 0;
                        push acc_out, 0;
                        push acc_completed, 0;
                        push acc_processing_us, 0;
                        push acc_queue_wait_us, 0;
                    }
                    acc_initialized = True;
                }

                if (proc_count && shared.max_block_bytes) {
                    lck.unlock();
                    on_exit defer_thread_cancel(sub () { lck.lock(); });
                    *code account;
                    if (has_metrics) {
                        account = sub (int i, int us, int nr, int emitted, int received_bytes, int sent_bytes) {
                            acc_processing_us[i] += us;
                            acc_in[i] += nr;
                            acc_out[i] += emitted;
                            payload_in[i] += received_bytes;
                            payload_out[i] += sent_bytes;
                            if (i == elem_count - 1) {
                                acc_completed[i] += emitted;
                            }
                        };
                    }
                    drainPayload(data_recs, 0, proc_count, True, \error_elem, \fan_out, account);
                } else if (proc_count) {
                    # the processors run without the pipeline lock, so that the queues of the pipeline process their
                    # records at the same time (qore#9476); they use only the state of this thread: the elements of
                    # the queue, which do not change while the pipeline processes data, and local variables; the
                    # queue's shared state is changed only with the lock held, and the record is still marked as being
                    # processed (processing), so that the end of the run waits for it
                    lck.unlock();
                    on_exit defer_thread_cancel(sub () { lck.lock(); });

                    for (int elem_index = 0; elem_index < proc_count; ++elem_index) {
                        AbstractDataProcessor processor = cast<AbstractDataProcessor>(elems[elem_index]);
                        error_elem = elem_index;
                        softlist<auto> new_recs;
                        # Measure per-element processing time
                        int elem_start_us;
                        if (has_metrics) {
                            elem_start_us = clock_get_monotonic_us();
                        }

                        foreach auto data_elem in (data_recs) {
                            softlist<auto> new_elem_recs = processShapedData(processor, data_elem);
                            new_recs += new_elem_recs;
                            if (shared.debug_enabled) {
                                logDebugToPipeline("queue %d data processor %y output: %y", id,
                                    processor.className(), new_elem_recs);
                            } else if (DataProviderPipelinePriv::running_queue) {
                                getPipeline();
                            }
                        }

                        # Per-element accounting
                        if (has_metrics) {
                            # Accumulate actual per-element processing time
                            acc_processing_us[elem_index] +=
                                clock_get_monotonic_us() - elem_start_us;

                            int elem_in_count = countShapedRecords(data_recs);
                            int elem_out_count = countShapedRecords(new_recs);
                            acc_in[elem_index] += elem_in_count;
                            acc_out[elem_index] += elem_out_count;
                            if (shared.measure_payload_bytes) {
                                payload_in[elem_index] += countPayload(data_recs);
                                payload_out[elem_index] += countPayload(new_recs);
                            }
                            if (elem_index == elem_count - 1) {
                                acc_completed[elem_index] += elem_out_count;
                            }
                        }

                        error_elem = -1;

                        # Invoke output callback for terminal processor output records
                        if (output_callback && elem_index == elem_count - 1) {
                            emitOutputRecords(new_recs);
                        }
                        data_recs = new_recs;
                    }
                }

                if (proc_count < elem_count && (!proc_count || !shared.max_block_bytes)) {
                    # Fan-out to child queues, with the lock held
                    # Queue 0 tracks acc_in so flushMetricsBatch can compute submitted
                    if (has_metrics && !id) {
                        acc_in[proc_count] += countShapedRecords(data_recs);
                        if (shared.measure_payload_bytes) {
                            payload_in[proc_count] += countPayload(data_recs);
                        }
                    }
                    # the pipeline can have been stopped or aborted while the processors ran without the lock; the
                    # records are then dropped, as the records in the queues are
                    if (!queue_stop && !queue_abort) {
                        list<auto> children = elems[proc_count];
                        fan_out = True;
                        submitToChildren(children, data_recs);
                        fan_out = False;
                    }
                }

                # Increment batch counter; flush at threshold
                if (has_metrics) {
                    # Attribute queue wait time to the first processing element
                    acc_queue_wait_us[0] += record_queue_wait_us;
                    # the records that the batch counts toward the collector's record interval: the collector counts a
                    # record once for each element that it enters (see PipelineMetricsCollector::recordBatchFlush())
                    int batch_units = 0;
                    if (metrics_record_interval > 0) {
                        map batch_units += $1, acc_in;
                    }
                    if (++batch_count >= metrics_batch_size
                        || (metrics_record_interval > 0 && batch_units >= record_flush_units)
                        || (report_due_us > 0 && clock_get_monotonic_us() >= report_due_us)) {
                        flushMetricsBatch(\batch_count, \acc_in, \acc_out,
                            \acc_completed, \acc_processing_us, \acc_queue_wait_us);
                    }
                }
            } catch (hash<ExceptionInfo> ex) {
                # a cancelled thread ends (see run())
                if (thread_cancelled()) {
                    rethrow;
                }
                # Flush pending metrics batch on error
                if (batch_count > 0) {
                    flushMetricsBatch(\batch_count, \acc_in, \acc_out,
                        \acc_completed, \acc_processing_us, \acc_queue_wait_us);
                }
                if (abortedFanOut(fan_out, ex)) {
                    remove record_caller;
                    processing = False;
                    if (queue_waiting) {
                        cond.broadcast();
                    }
                    continue;
                }
                if (mc_cache) {
                    mc_cache.recordError(error_elem >= 0 ? elem_ids[error_elem] : id_str);
                }
                reportRecordError(qdata, ex);
            }

            if (record_caller) {
                remove record_caller;
            }

            # Mark processing complete and wake waitDone() if waiting
            processing = False;
            if (queue_waiting) {
                cond.broadcast();
            }
        }

        # the queue has been stopped: the metrics of the records that it processed since its last flush are reported
        # (the pipeline can be stopped while the processors run without the lock, qore#9476)
        if (batch_count > 0) {
            flushMetricsBatch(\batch_count, \acc_in, \acc_out,
                \acc_completed, \acc_processing_us, \acc_queue_wait_us);
        }
    }

    #! Flushes accumulated metrics batch to the collector
    /** Reports per-element processing metrics for all accumulated records and resets
        the batch counter and accumulators.  Called at batch threshold, at the collector's record and time
        intervals, on idle, on error, and when the queue is stopped; called with the pipeline lock held.

        @param batch_count reference to batch counter (reset to 0)
        @param acc_in per-element input record accumulators (reset to 0)
        @param acc_out per-element output record accumulators (reset to 0)
        @param acc_completed per-element completed record accumulators (reset to 0)
        @param acc_processing_us per-element processing time accumulators in microseconds (reset to 0)
        @param acc_queue_wait_us per-element queue wait time accumulators in microseconds (reset to 0)
    */
    private flushMetricsBatch(reference<int> batch_count,
            reference<list<int>> acc_in, reference<list<int>> acc_out,
            reference<list<int>> acc_completed,
            reference<list<int>> acc_processing_us,
            reference<list<int>> acc_queue_wait_us) {
        if (mc_cache) {
            date now = now_us();
            int n = acc_in.size();

            # Determine submitted count: only the primary queue (id 0) reports submissions.
            # Uses acc_in[0] (first element's input count) which equals actual record count
            # for both bulk (type-inspected) and non-bulk (lsize) modes.
            int submitted = (!id && acc_in && acc_in[0] > 0) ? acc_in[0] : 0;

            # Atomically update all metrics and trigger at most one snapshot
            int since_report = mc_cache.recordBatchFlush(submitted, elem_ids, acc_processing_us, acc_queue_wait_us,
                acc_in, acc_out, acc_completed, now, payload_in, payload_out);
            # the next report is due when the collector reaches its record interval, which the other queues' reports
            # count toward too, so that a report covers about the record interval and not up to twice it
            int ri = mc_cache.getRecordInterval();
            record_flush_units = ri > since_report ? ri - since_report : 1;
            # the next report is due when the collector's time interval has passed since its last report, which a
            # report of the queue that did not make the collector report does not change
            report_due_us = mc_cache.getReportDueMonoUs();

            # Flush local queue metrics (depth + backpressure) in batch
            if (local_max_queue_depth || local_backpressure_count) {
                mc_cache.recordQueueBatch(id_str, queue.lsize(), local_max_queue_depth,
                    local_backpressure_count);
                local_max_queue_depth = 0;
                local_backpressure_count = 0;
            }

            # Reset accumulators
            for (int i = 0; i < n; ++i) {
                acc_in[i] = 0;
                acc_out[i] = 0;
                if (shared.measure_payload_bytes) {
                    payload_in[i] = 0;
                    payload_out[i] = 0;
                }
                acc_completed[i] = 0;
                acc_processing_us[i] = 0;
                acc_queue_wait_us[i] = 0;
            }
        }
        batch_count = 0;
    }

    #! A different queue can fail while a processor runs without the pipeline lock
    private bool flushAborted() {
        return queue_abort || shared.abort_flag;
    }

    #! A child refusing a submission after abort does not add another error (qore#9477)
    private bool abortedFanOut(bool fan_out, hash<ExceptionInfo> ex) {
        # abort() can set the pipeline flag before this queue's flag. Only suppress a refusal from
        # a child submission, never the same error raised by a processor or callback.
        return fan_out && ex.err == "PIPELINE-SUBMISSION-ABORTED" && flushAborted();
    }

    #! Flushes the elements of the queue
    /** @param unlocked @ref True if the processors are flushed without the pipeline lock (in the queue's thread, so
        that the queues flush at the same time, qore#9476), @ref False if the lock is kept (a synchronous pipeline
        flushes on the caller's thread)

        @note Called with the pipeline lock held
    */
    private flushIntern(bool unlocked = False) {
        # Use cached collector reference (avoids weak-ref deref per call)
        *PipelineMetricsCollector mc = mc_cache;

        int elem_count = elems.size();
        # the processor elements precede the list of child queues, which can only be the last element
        int proc_count = (elem_count && elems.last().typeCode() == NT_LIST) ? elem_count - 1 : elem_count;
        # the index of the element that is flushed or processes the flushed records, whose error is recorded in its
        # metrics; -1 outside of a processor, whose errors are recorded in the metrics of the queue (qore#9477)
        int error_elem = -1;
        bool fan_out = False;
        # the metrics of the flush, recorded once the lock is held again, so that the metrics collector is called with
        # the lock held, as the queue threads report their metrics (see flushMetricsBatch()); also when the flush fails
        list<list<auto>> elem_metrics();

        try {
            for (int elem_index = 0; elem_index < proc_count; ++elem_index) {
                # The previous processor has returned and the queue holds the lock again.
                if (flushAborted()) {
                    break;
                }
                # the flushed records, after the processors that follow the flushed element
                softlist<auto> data_recs;
                {
                    if (unlocked) {
                        lck.unlock();
                    }
                    on_exit if (unlocked) {
                        # also in a cancelled thread, which gets no lock
                        defer_thread_cancel(sub () { lck.lock(); });
                    }

                    AbstractDataProcessor elem = cast<AbstractDataProcessor>(elems[elem_index]);
                    # Measure flush processing time (conditional)
                    int start_us;
                    if (mc) {
                        start_us = clock_get_monotonic_us();
                    }
                    error_elem = elem_index;
                    *list<auto> flush_results = elem.flushAndCollect();
                    error_elem = -1;
                    int processing_us = 0;
                    *date end_time;
                    if (mc) {
                        processing_us = clock_get_monotonic_us() - start_us;
                        end_time = now_us();
                    }

                    if (!flush_results) {
                        continue;
                    }

                    # Record flush metrics for the element that produced records
                    if (mc) {
                        int records_out = countShapedRecords(flush_results);
                        # Flush produces records without input, so records_in = 0.
                        push elem_metrics, (elem_ids[elem_index], processing_us, 0, records_out,
                            elem_index == elem_count - 1 ? records_out : 0, end_time, 0,
                            shared.measure_payload_bytes ? countPayload(flush_results) : NOTHING);
                    }

                    data_recs = flush_results;
                    if (shared.debug_enabled) {
                        logDebugToPipeline("queue %d data processor %y flush output: %y", id, elem.className(),
                            flush_results);
                    } else if (DataProviderPipelinePriv::running_queue) {
                        getPipeline();
                    }
                    if (shared.max_block_bytes) {
                        *code account;
                        if (mc) {
                            account = sub (int i, int us, int nr, int emitted, int received_bytes, int sent_bytes) {
                                push elem_metrics, (elem_ids[i], us, nr, emitted, i == elem_count - 1 ? emitted : 0,
                                    now_us(), received_bytes, sent_bytes);
                            };
                        }
                        drainPayload(data_recs, elem_index + 1, proc_count, unlocked, \error_elem, \fan_out, account);
                        data_recs = ();
                    }
                    # iterate subsequent processor elements in the queue
                    for (int i = elem_index + 1; i < proc_count && !shared.max_block_bytes; ++i) {
                        # Check once per downstream processor, outside the per-record loop.
                        if (flushAborted()) {
                            break;
                        }
                        softlist<auto> new_recs;
                        AbstractDataProcessor elem2 = cast<AbstractDataProcessor>(elems[i]);
                        error_elem = i;
                        # iterate each data element in the current data set and submit it to processors
                        foreach auto data_elem in (data_recs) {
                            # Measure processing time (conditional)
                            if (mc) {
                                start_us = clock_get_monotonic_us();
                            }
                            softlist<auto> new_elem_recs = processShapedData(elem2, data_elem);
                            processing_us = 0;
                            if (mc) {
                                processing_us = clock_get_monotonic_us() - start_us;
                                end_time = now_us();
                            }

                            new_recs += new_elem_recs;
                            if (shared.debug_enabled) {
                                logDebugToPipeline("queue %d data processor %y processing flushed output: %y", id,
                                    elem2.className(), new_elem_recs);
                            } else if (DataProviderPipelinePriv::running_queue) {
                                getPipeline();
                            }

                            # Record metrics for processing flushed data
                            if (mc) {
                                int records_out = countShapedRecords(new_elem_recs);
                                push elem_metrics, (elem_ids[i], processing_us,
                                    AbstractDataProcessor::shapeRecordCount(data_elem), records_out,
                                    i == elem_count - 1 ? records_out : 0, end_time,
                                    shared.measure_payload_bytes ? countPayload((data_elem,)) : NOTHING,
                                    shared.measure_payload_bytes ? countPayload(new_elem_recs) : NOTHING);
                            }
                        }
                        data_recs = new_recs;
                    }
                    error_elem = -1;

                    # Invoke output callback for terminal flushed output records
                    if (output_callback && proc_count == elem_count && data_recs && !flushAborted()) {
                        emitOutputRecords(data_recs);
                    }
                }

                # the flag is read by the threads that wait for the flush, with the lock held
                if (!data_flushed) {
                    data_flushed = True;
                }
                map mc.recordElementProcessing($1[0], $1[1], $1[2], $1[3], 0, $1[4], $1[5], $1[6], $1[7]),
                    elem_metrics;
                elem_metrics = ();

                # submit the flushed records to the child queues; the pipeline can have been stopped while the
                # processors ran without the lock, and the records are then dropped, as the records in the queues are
                if (proc_count < elem_count && data_recs && !queue_stop && !flushAborted()) {
                    list<auto> children = elems[proc_count];
                    fan_out = True;
                    foreach auto data_elem in (data_recs) {
                        map $1.submit(data_elem), children;
                    }
                    fan_out = False;
                }
            }

            if (proc_count < elem_count && !flushAborted()) {
                # the last element is the list of child queues: propagate the flush to them
                # Signal each child queue to flush in its own worker thread, ensuring
                # thread-affine resources (e.g. OutputStreamWrapper) are accessed from the
                # same thread that executed submit/processRecord
                list<auto> children = elems[proc_count];
                map $1.requestFlush(), children;
                map $1.awaitFlush(), children;
            }
        } catch (hash<ExceptionInfo> ex) {
            # a cancelled queue thread ends (see run())
            if (unlocked && thread_cancelled()) {
                rethrow;
            }
            # Record error for flush operations
            if (mc) {
                map mc.recordElementProcessing($1[0], $1[1], $1[2], $1[3], 0, $1[4], $1[5], $1[6], $1[7]),
                    elem_metrics;
            }
            if (abortedFanOut(fan_out, ex)) {
                return;
            }
            if (mc) {
                mc.recordError(error_elem >= 0 ? elem_ids[error_elem] : id_str);
            }
            reportErrorToPipeline(ex);
        }
    }
}

#! Internal class for collecting pipeline metrics
/** This class provides thread-safe metrics collection for pipeline processing.
    Metrics are collected at key points during pipeline execution and reported
    via a callback at configurable intervals.

    @since DataProvider 3.3
*/
public class PipelineMetricsCollector {
    private {
        #! Metrics lock for thread-safe updates
        Mutex metrics_lock();

        #! Per-element metrics storage (keyed by internal auto-generated "queue_id:elem_index" IDs)
        hash<string, hash<PipelineElementMetrics>> element_metrics;

        #! Optional alias mapping: internal auto-ID → display ID (e.g. FSM state key)
        hash<string, string> element_id_alias;

        #! Total records submitted
        int total_submitted = 0;

        #! Total records completed
        int total_completed = 0;

        #! Wall-clock collection start (CLOCK_REALTIME, exposed as snapshot.start_time)
        date collection_start;

        #! Monotonic collection start in microseconds — used for all elapsed-time arithmetic
        /** Required because the realtime clock can step backward (NTP slewing, VM time
            synchronization), producing negative @c duration_secs / @c interval_ms when
            two @ref Qore::now_us() captures straddle the step.  The monotonic clock is
            guaranteed non-decreasing so elapsed values are always >= 0.
        */
        int collection_start_mono_us;

        #! Last callback invocation time
        *int last_callback_mono_us;

        #! Records processed since last callback
        int records_since_callback = 0;

        #! Previous snapshot time (NOTHING until first getSnapshotIntern() call)
        *date prev_snapshot_time;

        #! Previous snapshot's monotonic timestamp in microseconds (0 until first getSnapshotIntern())
        int prev_snapshot_mono_us = 0;

        #! Previous total submitted count
        int prev_submitted = 0;

        #! Previous total completed count
        int prev_completed = 0;

        #! Previous element metrics snapshot (internal key → field values)
        hash<string, hash<auto>> prev_element_snap;

        #! Optional source element ID; when set, recordBatchFlush() also updates source element metrics
        *string source_element_id;

        #! Abstract metrics collector
        AbstractPipelineMetricsCollector collector;

        #! Cached record interval threshold — avoids virtual method call per record
        int cached_record_interval;

        #! Cached time interval threshold in ms — avoids virtual method call per record
        int cached_interval_ms;

        #! Flag to ensure shutdown is only called once
        bool shut_down = False;

        #! Parent pipeline reference (weak to avoid circular reference)
        DataProviderPipeline parent;

        #! The state that the pipeline shares with its queue threads, read instead of the pipeline (qore#7509)
        /** The snapshots are taken, and the errors logged, also in the queue threads while the pipeline's destructor
            waits for them, when the pipeline cannot be called (a method call on an object whose destructor runs in
            another thread is refused); taken from the pipeline when the collector is created
        */
        *object shared;
    }

    #! logs an error of the collector to the pipeline's error log, through the state that the pipeline shares
    private logError(string fmt, ...) {
        if (shared) {
            call_object_method_args(shared, "logError", (fmt,) + argv);
        } else {
            call_object_method_args(parent, "logError", (fmt,) + argv);
        }
    }

    #! Creates the metrics collector
    /** @param parent the parent pipeline
        @param collector the abstract metrics collector implementation
    */
    constructor(DataProviderPipeline parent, AbstractPipelineMetricsCollector collector) {
        self.parent := parent;
        # the pipeline's shared state, if it has one already
        shared = parent.getSharedStateIntern();
        self.collector = collector;
        collection_start = now_us();
        collection_start_mono_us = clock_get_monotonic_us();
        # Cache collector thresholds to avoid virtual method calls per record
        try {
            cached_record_interval = collector.getRecordInterval();
            cached_interval_ms = collector.getIntervalMs();
        } catch (hash<ExceptionInfo> ex) {
            parent.logError("metrics collector error reading thresholds: %s", log_get_masked_exception_summary(ex));
            cached_record_interval = 0;
            cached_interval_ms = 0;
        }
    }

    #! Initializes an element for metrics collection
    /** @param element_id the unique element identifier (format: "queue_id:element_index")
        @param element_type the element type: "processor", "mapper", or "queue"
        @param class_name optional class name for processor/mapper elements
        @param display_id optional display identifier; when set to a non-empty string (any one, including
               \c "0"), getSnapshot() uses this key instead of element_id in the output (e.g. an FSM state key)
    */
    initElement(string element_id, string element_type, *string class_name, *string display_id) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        if (!element_metrics{element_id}) {
            element_metrics{element_id} = <PipelineElementMetrics>{
                "element_id": element_id,
                "element_type": element_type,
                "class_name": class_name,
                "bytes_processed": shared.measure_payload_bytes ? 0 : NOTHING,
                "bytes_output": shared.measure_payload_bytes ? 0 : NOTHING,
            };
        }
        # a presence check: an ID such as "0" is a valid display ID, although it converts to boolean False
        if (exists display_id && display_id != "") {
            element_id_alias{element_id} = display_id;
        }
    }

    #! Sets the source element ID so that pipeline submissions also update source element metrics
    /** @param element_id the element identifier for the source element (must already be initialized
               via initElement())

        When set, each pipeline submission will increment the source element's
        records_processed and records_output so that source element metrics appear in
        periodic delta snapshots — not only in the final COMPLETE snapshot.
    */
    setSourceElement(string element_id) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        if (!element_metrics.hasKey(element_id)) {
            throw "PIPELINE-ERROR", sprintf("element %y not initialized; call initElement() first", element_id);
        }
        source_element_id = element_id;
    }

    #! Records records being submitted to an element for processing
    /** @param element_id the element identifier
        @param count number of records (default: 1)
    */
    recordElementInput(string element_id, int count = 1) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        if (!element_metrics{element_id}.first_record_time) {
            element_metrics{element_id}.first_record_time = now_us();
        }
        element_metrics{element_id}.records_processed += count;
        element_metrics{element_id}.last_record_time = now_us();
    }

    #! Records records output from an element
    /** @param element_id the element identifier
        @param count number of records output (default: 1)
    */
    recordElementOutput(string element_id, int count = 1) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        element_metrics{element_id}.records_output += count;
    }

    #! Records processing time for an element
    /** @param element_id the element identifier
        @param processing_us total processing time in microseconds for this batch
        @param records_in number of input records processed in this batch (default: 1)
        @param records_out number of output records produced in this batch (default: same as records_in)
        @param queue_wait_us queue wait time in microseconds (time spent waiting before processing)
        @param records_completed number of records that completed the pipeline in this batch (default: 0);
               when > 0, total_completed is incremented atomically before maybeGetSnapshot() so that
               completion and snapshot are consistent
        @param timestamp optional timestamp from the caller (avoids redundant now_us() inside the lock)
        @param bytes_in input bytes processed in this batch, counted when \a bytes_out is supplied
        @param bytes_out output bytes produced in this batch

        @note For accurate per-record min/max tracking, the processing_us is divided by records_in
              to compute per-record averages. For bulk operations, this provides approximate
              per-record timing.
    */
    recordElementProcessing(string element_id, int processing_us, int records_in = 1,
            *int records_out, int queue_wait_us = 0, int records_completed = 0,
            *date timestamp, *int bytes_in, *int bytes_out) {
        # Default records_out to records_in if not specified
        if (!exists records_out) {
            records_out = records_in;
        }

        # Use cached thresholds (set in constructor) — avoids virtual method calls per record
        int ri = cached_record_interval;
        int ims = cached_interval_ms;

        *hash<PipelineMetricsSnapshot> snapshot;
        {
            metrics_lock.lock();
            on_exit metrics_lock.unlock();

            # Increment completion count atomically before snapshot (Phase 2 accounting fix)
            if (records_completed > 0) {
                total_completed += records_completed;
            }

            # Use a reference to the element metrics entry to avoid repeated hash lookups
            reference<hash<PipelineElementMetrics>> em = \element_metrics{element_id};

            # Update timestamps — use caller's timestamp if available
            date ts = timestamp ?? now_us();
            if (!em.first_record_time) {
                em.first_record_time = ts;
            }
            em.last_record_time = ts;

            # Update record counts
            em.records_processed += records_in;
            em.records_output += records_out;
            if (exists bytes_out) {
                em.bytes_processed += bytes_in ?? 0;
                em.bytes_output += bytes_out;
            }

            # Update timing
            em.processing_time_us += processing_us;
            em.queue_wait_time_us += queue_wait_us;

            # Calculate per-record processing time for min/max tracking
            int per_record_us = records_in > 0 ? (processing_us / records_in) : processing_us;
            if (!em.min_processing_time_us || per_record_us < em.min_processing_time_us) {
                em.min_processing_time_us = per_record_us;
            }
            if (!em.max_processing_time_us || per_record_us > em.max_processing_time_us) {
                em.max_processing_time_us = per_record_us;
            }

            records_since_callback += records_in;
            snapshot = maybeGetSnapshot(ri, ims);
        }

        # Call collector outside the lock
        if (snapshot) {
            try {
                collector.reportMetrics(snapshot);
            } catch (hash<ExceptionInfo> ex) {
                logError("metrics collector error: %s", log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Atomically records a complete batch flush: pipeline submission, source element, and all
    #! per-element metrics under a single lock acquisition, then triggers at most one snapshot.
    /** This ensures that the snapshot captured by maybeGetSnapshot() reflects a consistent state
        where all element metrics for the batch have been recorded, preventing partial snapshots
        that show only the source element (or only some processing elements) as updated.

        @param submitted_count number of records submitted to the pipeline (0 for non-primary queues)
        @param element_ids list of element IDs in the queue (parallel to records_in/out/completed)
        @param processing_us per-element processing time accumulators in microseconds
        @param queue_wait_us per-element queue wait time accumulators in microseconds
        @param records_in per-element input record counts
        @param records_out per-element output record counts
        @param records_completed per-element completed record counts (only last element normally > 0)
        @param timestamp caller-provided timestamp to avoid redundant now_us() calls
        @param bytes_in input byte counts in the order of \a element_ids
        @param bytes_out output byte counts in the same order, used when \a bytes_in is supplied

        @return the number of records counted toward the collector's record interval since its last report, after
        this batch (0 if this batch triggered a report)
    */
    int recordBatchFlush(int submitted_count, list<string> element_ids, list<int> processing_us,
            list<int> queue_wait_us,
            list<int> records_in, list<int> records_out, list<int> records_completed,
            date timestamp, *list<int> bytes_in, *list<int> bytes_out) {
        int ri = cached_record_interval;
        int ims = cached_interval_ms;
        int since_report;

        *hash<PipelineMetricsSnapshot> snapshot;
        {
            metrics_lock.lock();
            on_exit metrics_lock.unlock();

            # Update total_submitted and source element metrics
            if (submitted_count > 0) {
                total_submitted += submitted_count;
                if (exists source_element_id) {
                    reference<hash<PipelineElementMetrics>> sem = \element_metrics{source_element_id};
                    if (!sem.first_record_time) {
                        sem.first_record_time = timestamp;
                    }
                    sem.last_record_time = timestamp;
                    sem.records_processed += submitted_count;
                    sem.records_output += submitted_count;
                    if (bytes_in) {
                        sem.bytes_processed += bytes_in[0];
                        sem.bytes_output += bytes_in[0];
                    }
                    records_since_callback += submitted_count;
                }
            }

            # Update per-element metrics
            int n = element_ids.size();
            for (int i = 0; i < n; ++i) {
                if (records_in[i] > 0) {
                    # Update total_completed atomically with element metrics
                    if (records_completed[i] > 0) {
                        total_completed += records_completed[i];
                    }

                    reference<hash<PipelineElementMetrics>> em = \element_metrics{element_ids[i]};

                    # Skip record count updates for the source element — its records_processed
                    # and records_output were already updated from submitted_count above.
                    # Processing time and other metrics still need updating here.
                    bool is_source = (exists source_element_id && element_ids[i] == source_element_id);

                    # Update timestamps
                    if (!em.first_record_time) {
                        em.first_record_time = timestamp;
                    }
                    em.last_record_time = timestamp;

                    if (!is_source) {
                        # Update record counts (source element already updated above)
                        em.records_processed += records_in[i];
                        em.records_output += records_out[i];
                        if (bytes_in) {
                            em.bytes_processed += bytes_in[i];
                            em.bytes_output += bytes_out[i];
                        }
                        records_since_callback += records_in[i];
                    }

                    # Update processing time from actual per-element measurement
                    int elem_us = processing_us[i];
                    em.processing_time_us += elem_us;

                    # Update queue wait time
                    em.queue_wait_time_us += queue_wait_us[i];

                    # Calculate per-record processing time for min/max tracking
                    int per_record_us = records_in[i] > 0
                        ? (elem_us / records_in[i]) : elem_us;
                    if (!em.min_processing_time_us || per_record_us < em.min_processing_time_us) {
                        em.min_processing_time_us = per_record_us;
                    }
                    if (!em.max_processing_time_us || per_record_us > em.max_processing_time_us) {
                        em.max_processing_time_us = per_record_us;
                    }
                }
            }

            # Trigger at most one snapshot after all updates are applied
            snapshot = maybeGetSnapshot(ri, ims);
            since_report = records_since_callback;
        }

        # Call collector outside the lock
        if (snapshot) {
            try {
                collector.reportMetrics(snapshot);
            } catch (hash<ExceptionInfo> ex) {
                logError("metrics collector error: %s", log_get_masked_exception_summary(ex));
            }
        }
        return since_report;
    }

    #! Records records entering the pipeline (internal use only)
    /** @param count number of records submitted (default: 1)

        Updates total_submitted and, when a source element is set, the source element's
        records_processed/records_output counters.

        @note Submission tracking is handled by recordBatchFlush() called from the pipeline's
        queue workers. This method exists for internal use only.
    */
    private:internal recordPipelineSubmit(int count = 1) {
        # lock must be held by caller
        total_submitted += count;

        if (exists source_element_id) {
            reference<hash<PipelineElementMetrics>> em = \element_metrics{source_element_id};
            date ts = now_us();
            if (!em.first_record_time) {
                em.first_record_time = ts;
            }
            em.last_record_time = ts;
            em.records_processed += count;
            em.records_output += count;
        }
    }

    #! Returns the total number of records submitted to the pipeline without advancing the delta window
    /** Unlike getSnapshot(), this method does not call getSnapshotIntern() and therefore has no
        side effects on delta computation.

        @return total records submitted so far
    */
    int getTotalSubmitted() {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        return total_submitted;
    }

    #! Records records completing the pipeline
    /** @param count number of records completed (default: 1)
    */
    recordPipelineComplete(int count = 1) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        total_completed += count;
    }

    #! Records queue depth for a queue element
    /** @param queue_id the queue identifier
        @param depth current queue depth
    */
    recordQueueDepth(string queue_id, int depth) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        # Initialize element if not already tracked
        if (!element_metrics{queue_id}) {
            element_metrics{queue_id} = <PipelineElementMetrics>{
                "element_id": queue_id,
                "element_type": "queue",
            };
        }
        element_metrics{queue_id}.current_queue_depth = depth;
        if (!element_metrics{queue_id}.max_queue_depth
                || depth > element_metrics{queue_id}.max_queue_depth) {
            element_metrics{queue_id}.max_queue_depth = depth;
        }
    }

    #! Records a backpressure event (queue full)
    /** @param queue_id the queue identifier
    */
    recordBackpressure(string queue_id) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        # Initialize element if not already tracked
        if (!element_metrics{queue_id}) {
            element_metrics{queue_id} = <PipelineElementMetrics>{
                "element_id": queue_id,
                "element_type": "queue",
            };
        }
        ++element_metrics{queue_id}.queue_full_count;
    }

    #! Records batched queue metrics (depth + backpressure) in a single lock acquisition
    /** Called by PipelineQueue.flushMetricsBatch() to avoid per-record metrics_lock overhead.

        @param queue_id the queue identifier
        @param current_depth current queue depth at flush time
        @param max_depth maximum queue depth observed since last flush
        @param backpressure_count number of backpressure events since last flush
    */
    recordQueueBatch(string queue_id, int current_depth, int max_depth, int backpressure_count) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        # Initialize element if not already tracked
        if (!element_metrics{queue_id}) {
            element_metrics{queue_id} = <PipelineElementMetrics>{
                "element_id": queue_id,
                "element_type": "queue",
            };
        }
        element_metrics{queue_id}.current_queue_depth = current_depth;
        if (!element_metrics{queue_id}.max_queue_depth
                || max_depth > element_metrics{queue_id}.max_queue_depth) {
            element_metrics{queue_id}.max_queue_depth = max_depth;
        }
        element_metrics{queue_id}.queue_full_count += backpressure_count;
    }

    #! Returns the collector's record interval, read when the metrics collector was created
    /** @return the number of records after which the collector reports its metrics, or 0 if it reports them by time
        only

        The queues of the pipeline report the metrics of the records that they process at least at this interval

        @since DataProvider 3.21
    */
    int getRecordInterval() {
        return cached_record_interval;
    }

    #! Returns the collector's time interval in milliseconds, read when the metrics collector was created
    /** @return the interval in milliseconds after which the collector reports its metrics, or 0 if it reports them by
        record count only

        The queues of the pipeline report the metrics of the records that they process at least at this interval while
        they are processing records

        @since DataProvider 3.21
    */
    int getIntervalMs() {
        return cached_interval_ms;
    }

    #! Returns the monotonic time when the collector's time interval falls due
    /** @return the monotonic time in microseconds (see @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()")
        when the collector's time interval has passed since its last report (or since the start of the collection),
        after which the next metrics that the pipeline's queues report make it report, or 0 if the collector reports
        by record count only

        @since DataProvider 3.21
    */
    int getReportDueMonoUs() {
        if (cached_interval_ms <= 0) {
            return 0;
        }
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        return (last_callback_mono_us ?? collection_start_mono_us) + cached_interval_ms * 1000;
    }

    #! Records an error for an element
    /** @param element_id the element identifier
    */
    recordError(string element_id) {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        # Initialize element if not already tracked
        if (!element_metrics{element_id}) {
            element_metrics{element_id} = <PipelineElementMetrics>{
                "element_id": element_id,
                "element_type": "unknown",
            };
        }
        ++element_metrics{element_id}.error_count;
    }

    #! Checks if a metrics report is needed and returns the snapshot if so
    /** @return the snapshot to report, or @ref nothing if no report is needed

        @note Called with lock held; returns with lock held. The caller must invoke
        collector.reportMetrics() outside the lock with the returned snapshot.
    */
    private *hash<PipelineMetricsSnapshot> maybeGetSnapshot(int ri, int ims) {
        *int now_mono_us;
        if (!(ri > 0 && records_since_callback >= ri)) {
            if (ims <= 0) {
                return NOTHING;
            }
            now_mono_us = clock_get_monotonic_us();
            if ((now_mono_us - (last_callback_mono_us ?? collection_start_mono_us)) / 1000 < ims) {
                return NOTHING;
            }
        }
        last_callback_mono_us = now_mono_us ?? clock_get_monotonic_us();
        records_since_callback = 0;
        return getSnapshotIntern();
    }

    #! Forces a metrics report with the current metrics
    /** Does nothing if the collector has already been shut down.
    */
    forceCallback() {
        hash<PipelineMetricsSnapshot> snapshot;
        {
            metrics_lock.lock();
            on_exit metrics_lock.unlock();
            if (shut_down) {
                return;
            }
            snapshot = getSnapshotIntern();
            last_callback_mono_us = clock_get_monotonic_us();
            records_since_callback = 0;
        }
        try {
            collector.reportMetrics(snapshot);
        } catch (hash<ExceptionInfo> ex) {
            logError("metrics collector error: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Returns True if the collector has been shut down
    bool isShutDown() {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        return shut_down;
    }

    #! Shuts down the collector; safe to call multiple times
    shutdown() {
        metrics_lock.lock();
        if (shut_down) {
            metrics_lock.unlock();
            return;
        }
        shut_down = True;
        metrics_lock.unlock();
        try {
            collector.shutdown();
        } catch (hash<ExceptionInfo> ex) {
            logError("metrics collector shutdown error: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Resets the metrics collector for pipeline reuse
    /** Clears all cumulative counters, delta tracking state, and the shut_down flag.
        Element structure (IDs, types, aliases) and source_element_id are preserved
        since the pipeline topology does not change across runs.

        Also calls collector.reset() on the abstract collector, allowing implementations
        to re-initialize resources closed during shutdown().

        @note Must NOT be called while the pipeline is actively processing.
    */
    reset() {
        {
            metrics_lock.lock();
            on_exit metrics_lock.unlock();

            # Clear shutdown flag so callbacks work again
            shut_down = False;

            # Reset pipeline-level counters
            total_submitted = 0;
            total_completed = 0;

            # Reset delta tracking state
            prev_submitted = 0;
            prev_completed = 0;
            remove prev_snapshot_time;
            prev_snapshot_mono_us = 0;
            prev_element_snap = {};

            # Reset callback tracking
            records_since_callback = 0;
            remove last_callback_mono_us;

            # Reset collection start time (both wall-clock and monotonic baselines)
            collection_start = now_us();
            collection_start_mono_us = clock_get_monotonic_us();

            # Reset per-element counters (preserve structure: element_id, element_type, class_name)
            foreach string elem_id in (keys element_metrics) {
                reference<hash<PipelineElementMetrics>> em = \element_metrics{elem_id};
                em.records_processed = 0;
                em.records_output = 0;
                if (exists em.bytes_processed) {
                    em.bytes_processed = em.bytes_output = 0;
                }
                em.processing_time_us = 0;
                em.queue_wait_time_us = 0;
                em.queue_full_count = 0;
                em.error_count = 0;
                remove em.min_processing_time_us;
                remove em.max_processing_time_us;
                remove em.current_queue_depth;
                remove em.max_queue_depth;
                remove em.first_record_time;
                remove em.last_record_time;
            }
        }

        # Notify abstract collector outside the lock
        try {
            collector.reset();
        } catch (hash<ExceptionInfo> ex) {
            logError("metrics collector reset error: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Returns a current metrics snapshot (public API)
    hash<PipelineMetricsSnapshot> getSnapshot() {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();
        return getSnapshotIntern();
    }

    #! Returns queue-type element metrics (filtered from snapshots but useful for monitoring)
    /** @return hash of queue element metrics keyed by queue ID, or an empty hash if none exist

        Queue-type elements track infrastructure metrics like queue depth and backpressure
        that are filtered from the main snapshot output. This method provides direct access
        to those internal metrics.

        @since DataProvider 3.3
    */
    hash<string, hash<PipelineElementMetrics>> getQueueMetrics() {
        metrics_lock.lock();
        on_exit metrics_lock.unlock();

        hash<string, hash<PipelineElementMetrics>> rv();
        foreach string k in (keys element_metrics) {
            if (element_metrics{k}.element_type == "queue") {
                rv{k} = element_metrics{k};
            }
        }
        return rv;
    }

    #! Returns a current metrics snapshot (internal, must be called with lock held)
    /** @note Side effect: advances the delta window — updates \c prev_snapshot_time, \c prev_submitted,
        \c prev_completed, and \c prev_element_snap so that the next call computes the delta since
        this call.  Two rapid consecutive calls will therefore produce an empty second delta
        (zero records, zero throughput).
    */
    private hash<PipelineMetricsSnapshot> getSnapshotIntern() {
        date now = now_us();
        # Use the monotonic clock for elapsed-time arithmetic so a realtime clock step
        # (NTP slewing, VM time sync) can never produce a negative duration.
        int now_mono_us = clock_get_monotonic_us();
        float duration_secs = (now_mono_us - collection_start_mono_us) / 1000000.0;
        # Use total_submitted (input rate) for throughput, not total_completed.
        # In fan-out pipelines, total_completed sums completions from ALL branches
        # (e.g. 2 branches × 100 records = 200 completed), which inflates the throughput
        # relative to the actual data generation/submission rate (100 records).
        float throughput = duration_secs > 0 ? (total_submitted / duration_secs) : 0.0;

        # Build output element metrics: remap aliases and filter out queue and mapper elements.
        # Internal element_metrics keys are auto-generated "queue_id:elem_index" IDs.
        # When element_id_alias contains an entry for a key, the output uses the alias (e.g. FSM state key).
        # Queue elements (element_type == "queue") and mapper elements (element_type == "mapper") are
        # always filtered out — they are infrastructure, not meaningful FSM states.
        hash<string, hash<PipelineElementMetrics>> out_metrics();
        foreach string k in (keys element_metrics) {
            hash<PipelineElementMetrics> em = element_metrics{k};
            if (em.element_type == "queue" || em.element_type == "mapper") {
                continue;
            }
            *string display_id = element_id_alias{k};
            if (exists display_id) {
                # Copy the metrics and update just the element_id field to the display alias.
                # (Using hashdecl merge via + would reset un-specified numeric fields to 0.)
                hash<PipelineElementMetrics> remapped = em;
                remapped.element_id = display_id;
                out_metrics{display_id} = remapped;
            } else {
                out_metrics{k} = em;
            }
        }

        # Calculate average latency across reported (non-queue) elements.
        # Note: total_errors is computed from ALL element_metrics (including queues): the error of a processor is
        # recorded for the processor's element, and an error outside of a processor (the output callback, a
        # submission to a child queue) for the queue's ID, whose entry may have element_type "queue" if
        # recordQueueDepth() created the entry first.
        float total_latency = 0.0;
        int latency_samples = 0;
        foreach hash<auto> em in (out_metrics.pairIterator()) {
            if (em.value.records_processed > 0 && em.value.processing_time_us > 0) {
                total_latency += em.value.processing_time_us + em.value.queue_wait_time_us;
                latency_samples += em.value.records_processed;
            }
        }
        float avg_latency = latency_samples > 0 ? (total_latency / latency_samples) : 0.0;

        int total_errors = 0;
        foreach hash<PipelineElementMetrics> em in (element_metrics.values()) {
            total_errors += em.error_count;
        }

        # Compute delta metrics for the interval since the previous snapshot.  Use the
        # monotonic clock baseline so a realtime clock step between the previous and
        # current snapshot can never produce a negative interval.
        int effective_prev_mono_us = prev_snapshot_mono_us
            ? prev_snapshot_mono_us
            : collection_start_mono_us;
        int interval_ms = (now_mono_us - effective_prev_mono_us) / 1000;
        int delta_submitted = total_submitted - prev_submitted;
        int delta_completed = total_completed - prev_completed;
        float delta_secs = interval_ms / 1000.0;
        # Use delta_submitted for consistency with pipeline-level throughput (input rate)
        float delta_throughput = (delta_secs > 0.0) ? (delta_submitted / delta_secs) : 0.0;

        hash<string, hash<PipelineElementDelta>> delta_elements();
        foreach string k in (keys element_metrics) {
            hash<PipelineElementMetrics> em = element_metrics{k};
            if (em.element_type == "queue" || em.element_type == "mapper") {
                continue;
            }
            *hash<auto> prev_em = prev_element_snap{k};
            int d_rp  = em.records_processed  - (prev_em.records_processed  ?? 0);
            int d_ro  = em.records_output     - (prev_em.records_output     ?? 0);
            int d_pt  = em.processing_time_us - (prev_em.processing_time_us ?? 0);
            int d_qw  = em.queue_wait_time_us - (prev_em.queue_wait_time_us ?? 0);
            int d_ec  = em.error_count        - (prev_em.error_count        ?? 0);
            int d_qfc = em.queue_full_count   - (prev_em.queue_full_count   ?? 0);
            # Skip elements with no activity in this interval to avoid zero-value noise
            # in fan-out pipelines where queue workers trigger interleaved snapshots
            if (d_rp == 0 && d_ro == 0 && d_ec == 0 && d_qfc == 0) {
                continue;
            }
            string out_key = element_id_alias{k} ?? k;
            delta_elements{out_key} = <PipelineElementDelta>{
                "element_id"            : out_key,
                "records_processed"     : d_rp,
                "records_output"        : d_ro,
                "bytes_processed"       : exists em.bytes_processed
                    ? em.bytes_processed - (prev_em.bytes_processed ?? 0) : NOTHING,
                "bytes_output"          : exists em.bytes_output
                    ? em.bytes_output - (prev_em.bytes_output ?? 0) : NOTHING,
                "processing_time_us"    : d_pt,
                "queue_wait_time_us"    : d_qw,
                "error_count"           : d_ec,
                "queue_full_count"      : d_qfc,
                "avg_processing_time_us": d_rp > 0 ? (d_pt.toFloat() / d_rp) : 0.0,
                "throughput_rps"        : (delta_secs > 0.0 && d_rp > 0) ? (d_rp / delta_secs) : 0.0,
            };
        }
        hash<PipelineMetricsDelta> snapshot_delta = <PipelineMetricsDelta>{
            "interval_ms"      : interval_ms,
            "records_submitted": delta_submitted,
            "records_completed": delta_completed,
            "throughput_rps"   : delta_throughput,
            "element_metrics"  : delta_elements,
        };

        # Update prev_* state (still inside the lock — safe)
        prev_snapshot_time = now;
        prev_snapshot_mono_us = now_mono_us;
        prev_submitted = total_submitted;
        prev_completed = total_completed;
        # Only snapshot elements that appear in delta output (non-queue, non-mapper)
        hash<string, hash<auto>> new_prev();
        foreach string k in (keys element_metrics) {
            hash<PipelineElementMetrics> em = element_metrics{k};
            if (em.element_type == "queue" || em.element_type == "mapper") {
                continue;
            }
            new_prev{k} = {
                "records_processed"  : em.records_processed,
                "records_output"     : em.records_output,
                "bytes_processed"    : em.bytes_processed,
                "bytes_output"       : em.bytes_output,
                "processing_time_us" : em.processing_time_us,
                "queue_wait_time_us" : em.queue_wait_time_us,
                "error_count"        : em.error_count,
                "queue_full_count"   : em.queue_full_count,
            };
        }
        prev_element_snap = new_prev;

        return <PipelineMetricsSnapshot>{
            "pipeline_name": shared ? shared.name : parent.getName(),
            "status": (shared ? shared.abort_flag : parent.aborting())
                ? PS_ABORTED
                : ((shared ? shared.processing : parent.isProcessing()) ? PS_RUNNING : PS_IDLE),
            "start_time": collection_start,
            "snapshot_time": now,
            "total_records_submitted": total_submitted,
            "total_records_completed": total_completed,
            "throughput_rps": throughput,
            "avg_latency_us": avg_latency,
            "element_metrics": out_metrics,
            "num_queues": shared ? shared.getNumQueues() : parent.getInfo().num_queues,
            "bulk_mode": shared ? shared.bulk : parent.getInfo().bulk,
            "total_errors": total_errors,
            "delta": snapshot_delta,
        };
    }
}

#! Defines a class for passing data through record processors
/** Record processing pipelines run in background threads.  Each queue has an integer queue ID; a queue with
    ID 0 is created by default as the initial queue.

    Each queue processes its records in a thread of its own, and the processors of different queues run at the same
    time (see @ref dataprovider_pipeline_threads).

    The queue threads run only while the pipeline processes data: they are started when data is first submitted, and
    end when waitDone() or abort() ends the run, so that a pipeline that is not processing data, also one in a global
    variable, does not keep the program from ending, which waits for its threads before it releases its global
    variables.  A run that is not ended keeps its threads until the pipeline is destroyed.

    A processor cannot end the run that it works for: waitDone() and abort() wait until the processors have returned,
    so a processor that calls them waits for itself.  Data that a processor submits to its own pipeline once the run is
    ending or has ended is refused with \c PIPELINE-SUBMISSION-ABORTED.

    On success, waitDone() flushes each processor. After a processing error or abort(), the pipeline stops starting
    new flushes and calls @ref AbstractDataProcessor::discardPending() "discardPending()" on each processor once
    the workers have stopped. A flush already in progress can finish. Processors that buffer output must implement
    @ref AbstractDataProcessor::discardPendingImpl() "discardPendingImpl()" to clear it before the next run.

    The pipeline cannot take back blocks a writer has already sent. Those writes stand unless the transaction
    containing them is rolled back. For example, if a writer sends blocks of 1,000 records and processing fails on
    record 2,501, the writer discards the 500 pending records. The first 2,000 have already been sent.

    @note Pipeline data can be of any type
*/
public class DataProviderPipeline {
    public {}

    private {
        #! A descriptive name for logging purposes
        string name;

        #! Hash of queues keyed by queue ID
        hash<string, PipelineQueue> pmap;

        #! Bulk flag
        /** @see @ref dataprovider_pipeline_bulk_processing
        */
        bool do_bulk = True;

        #! Locked flag
        bool locked = False;

        #! Pipeline ID sequence generator
        Sequence seq(1);

        #! the state that the queue threads use, with the pipeline's error status (qore#7509)
        PipelineSharedState shared;

        #! run start time
        date start_time;

        #! run stop time (set in waitDone())
        date stop_time;

        # Monotonic readings for elapsed time.
        *int start_mono_us;
        *int stop_mono_us;

        #! Record count
        int record_count = 0;

        #! A subclass can override logInfo() and logDebug() without configuring either callback
        bool subclass;
        bool info_enabled;

        #! Info log closure; takes a single format string and then arguments for format placeholders
        *code<nothing(string, ...)> info_log;

        #! Error log closure; takes a single format string and then arguments for format placeholders
        *code<nothing(string, ...)> error_log;

        #! Debug log closure; takes a single format string and then arguments for format placeholders
        *code<nothing(string, ...)> debug_log;

        #! a closure or call reference for setting thread-local data in new pipeline queue threads
        /* it is called in the new pipeline queue thread with no arguments
        */
        *code<nothing()> thread_callback;

        #! Atomic lock
        Mutex lck();

        #! Stop flag
        bool stop_flag;


        #! Thread WaitGroup
        WaitGroup cnt();

        #! Metrics collector for real-time metrics reporting
        /** @since DataProvider 3.3
        */
        *PipelineMetricsCollector metrics_collector;

        #! Optional output callback for terminal processor output records
        /** @since DataProvider 3.4
        */
        *code<nothing(auto)> output_callback;

        #! True if eligible pipelines should run on the caller's thread
        bool synchronous = False;

        #! True when the current run has used synchronous processing and needs synchronous flush
        bool synchronous_processing = False;

        #! True while a run is ending (see beginRunEndIntern())
        bool run_ending = False;

        #! Signaled when a run has ended
        Condition run_end_cond();

        #! The number of threads waiting on run_end_cond
        int run_end_waiting = 0;
    }

%ifdef QoreDebug
    private:internal {
        #! Called when the end of a run has stopped the queues, before it waits for their threads (debug builds only)
        /** See setTestHooks()
        */
        static *code stop_test_hook;
    }
%endif

    #! Creates the object with the given options
    /** @param opts any options for the pipeline; see @ref PipelineOptionInfo for more information

        @note The object is created with an initial queue with ID 0
    */
    constructor(*hash<PipelineOptionInfo> opts) {
        # Use the qualified type so that a subclass with the same name also gets the calls.
        # Never invoke a subclass's fullType() during construction.
        subclass = call_pseudo(self, "fullType", True) != "object<::DataProvider::DataProviderPipeline>";
        info_log = opts.info_log;
        info_enabled = subclass || exists info_log;
        error_log = opts.error_log;
        debug_log = opts.debug_log;
        thread_callback = opts.thread_callback;
        output_callback = opts.output_callback;
        synchronous = opts.synchronous ?? False;
        name = opts.name ?? sprintf("unnamed pipeline %y", self.uniqueHash());

        shared = new PipelineSharedState(name, info_log, error_log, debug_log, lck, subclass);

        PayloadBlock::checkLimit(opts.max_block_bytes);
        shared.max_block_bytes = opts.max_block_bytes;
        shared.measure_payload_bytes = exists opts.max_block_bytes || opts.measure_payload_bytes;

        # Initialize metrics collector if provided
        if (opts.metrics_collector) {
            metrics_collector = new PipelineMetricsCollector(self, opts.metrics_collector);
        }

        lck.lock();
        on_exit lck.unlock();

        pmap."0" = new PipelineQueue(self, shared, lck, cnt, 0, 1);
        shared.registerQueue(pmap."0");
    }

    #! Copy constructor; creates an empty pipeline with the same configuration as the original
    /**
    */
    copy() {
        # create new synchronization objects
        lck = new Mutex();
        seq = new Sequence();
        cnt = new WaitGroup();
        # the copy's state, with its own errors and queues
        PipelineSharedState original = shared;
        shared = new PipelineSharedState(shared.name, info_log, error_log, debug_log, lck, subclass);
        shared.bulk = do_bulk;
        shared.max_block_bytes = original.max_block_bytes;
        shared.measure_payload_bytes = original.measure_payload_bytes;

        # ensure the copy is reset
        resetIntern();

        # create new pipeline queues
        pmap = map {$1.key: copyPipeline($1.value)}, (remove pmap).pairIterator();

        # rename to label as copy
        name = sprintf("copy of %s", name);
        shared.name = name;
    }

    #! Destroys the object
    /** To ensure that the destructor does not throw a \c PIPELINE-FAILED exception, call run() or runAsync() and
        waitDone()

        @throws PIPELINE-FAILED thrown if there are any errors in pipeline processing, in which case the exception
        argument will have a list of exception arguments thrown by pipeline queue threads
    */
    destructor() {
        stopIntern();
        # a queue thread's call of the pipeline (through its weak reference) that held the last reference to it
        # destroys it in the queue thread, which ends only once the destructor has returned: the destructor does not
        # wait for it (qore#7509)
        bool in_queue_thread = DataProviderPipelinePriv::running_queue_cnt === cnt;
        if (in_queue_thread) {
            remove DataProviderPipelinePriv::running_queue_cnt;
            cnt.done();
        }
        cnt.wait();
        # the queue threads have ended their work, but each can still hold its queue: the processors and the other
        # objects of the pipeline's user are released when this method returns, not later in such a thread, when the
        # user's Program can have been deleted (issue #10454); if this thread is cancelled while it waits, the queue
        # threads still work with the processors, and the last one releases them
        list<auto> held;
        on_exit held = map $1.releaseAll(!in_queue_thread), pmap.iterator();
        if (locked) {
            discardProcessorsIntern();
        }
        if (metrics_collector && !metrics_collector.isShutDown()) {
            metrics_collector.forceCallback();
            metrics_collector.shutdown();
        }
        throwPipelineException();
    }

    #! Returns the pipeline name
    string getName() {
        return name;
    }

    #! Returns True if the given queue exists, False if not
    bool hasQueue(int id) {
        return exists pmap{id};
    }

    #! @cond nodoc
    # only called by the pipeline's metrics collector (PipelineMetricsCollector): the state that the pipeline shares
    # with its queue threads (qore#7509)
    *object getSharedStateIntern() {
        return shared;
    }
    #! @endcond

    #! Returns True if the object is stopping
    bool stopping() {
        return stop_flag ?? False;
    }

    #! Returns True if the object is aborting
    bool aborting() {
        return shared.abort_flag ?? False;
    }

    #! Registers a new thread
    /** Called in a new pipeline queue thread; calls the thread callback, if any

        @throw any exception raised by the thread callback, which the pipeline raises in the call that starts the
        thread (see @ref PipelineOptionInfo::thread_callback)
    */
    registerThread(PipelineQueue queue) {
        if (thread_callback) {
            thread_callback();
        }
    }

    #! Appends a data processor to the default queue
    /**
        @note The initial queue is queue 0

        @see appendQueue()
    */
    append(AbstractDataProcessor processor) {
        append(0, processor);
    }

    #! Appends a data processor to a queue
    /** @param id the queue ID as returned from appendQueue()
        @param processor the data processor to append to the pipeline queue
        @param custom_element_id optional custom element ID for metrics; when provided as a non-empty string (any
               one, including \c "0") this ID is used
               instead of the auto-generated "queue_id:element_index" format, allowing callers to
               associate pipeline elements with meaningful external identifiers (e.g. FSM state keys)
        @param element_type element type for metrics; elements with type "mapper" or "queue" are
               excluded from metrics output snapshots (default: "processor")

        @throws PIPELINE-ERROR invalid queue ID or the queue already terminates in additional queues; the pipeline is
        locked

        @note The initial queue is queue 0

        @see appendQueue()
    */
    append(int id, AbstractDataProcessor processor, *string custom_element_id,
            string element_type = "processor") {
        lck.lock();
        on_exit lck.unlock();

        checkUpdatePipelineIntern(id);

        if (pmap{id}.elems.last() instanceof list<PipelineQueue>) {
            throw "PIPELINE-ERROR", sprintf("queue %d already terminated in additional queues; no more elements can "
                "be added after a queue terminates in additional queues", id);
        }

        pmap{id}.elems += processor;

        # Pre-compute element ID string for this element
        string auto_id = sprintf("%d:%d", id, pmap{id}.elems.size() - 1);
        push pmap{id}.elem_ids, auto_id;

        logDebug("added data processor %y to queue %d (%d element%s)", processor.className(), id,
            pmap{id}.elems.size(), pmap{id}.elems.size() == 1 ? "" : "s");

        # Initialize element metrics if collector is enabled.
        # Always use the auto-generated "queue_id:elem_index" ID internally so that the
        # PipelineQueue recording calls (which also compute this format) align correctly.
        # When custom_element_id is provided (e.g. an FSM state key), it is stored as a
        # display alias and applied during getSnapshot() output remapping.
        # Elements with element_type "mapper" are filtered from getSnapshot() output.
        if (metrics_collector) {
            metrics_collector.initElement(auto_id, element_type, processor.className(), custom_element_id);
        }

        if (do_bulk && !processor.supportsBulkApi()) {
            do_bulk = False;
            shared.bulk = False;
        }
    }

    #! Appends a new queue to an existing pipeline and returns the new queue ID
    /** @param id the queue to which the new queue will be appended

        @return the new queue ID

        @throws PIPELINE-ERROR the pipeline is locked, or the given queue does not exist

        @note The initial queue is queue 0

        @see append(int, AbstractDataProcessor)
    */
    int appendQueue(int id) {
        lck.lock();
        on_exit lck.unlock();

        checkUpdatePipelineIntern(id);

        int new_id = seq.next();
        PipelineQueue queue(self, shared, lck, cnt, new_id, 1);
        pmap{new_id} = queue;
        shared.registerQueue(queue);

        if (!pmap{id}.elems || (pmap{id}.elems.last() instanceof AbstractDataProcessor)) {
            list<PipelineQueue> pipeline_list();
            push pmap{id}.elems, pipeline_list;
        }

        # add pipeline to the final element list
        pmap{id}.elems[pmap{id}.elems.size() - 1] += queue;
        logDebug("added pipeline %d to pipeline %d (%d element%s)", new_id, id,
            pmap{id}.elems.size(), pmap{id}.elems.size() == 1 ? "" : "s");
        return new_id;
    }

    #! Returns True if the pipeline is processing data
    bool isProcessing() {
        return locked;
    }

    #! Submits data for processing
    submit(auto _data) {
        if (info_enabled) {
            logInfo("submit data called (%s)", _data.fullType());
        }

        lck.lock();
        on_exit lck.unlock();

        # data submitted while a run ends is processed in the next run
        waitRunEndIntern(True);
        checkSubmitIntern();

        DataProviderShape shape = AbstractDataProcessor::detectShape(_data);
        *PayloadBlock block;
        if (shared.max_block_bytes) {
            int rows = AbstractDataProcessor::shapeRecordCount(_data, shape);
            if (rows > 1) {
                block = new PayloadBlock(_data, shape, rows);
            }
        }
        # The ordinary path dispatches the original value once. A capped block retains the input shape
        # across cuts, including one-row slices of a column block with constants.
        do {
            if (block) {
                _data = block.take(shared.max_block_bytes);
            }
            if (canProcessSynchronouslyIntern()) {
                submitSynchronousIntern(_data, shape);
                continue;
            }
            int rec_cnt = AbstractDataProcessor::shapeRecordCount(_data, shape);
            if (info_enabled) {
                if (shape == DataProviderShape::DataFrameBlock) {
                    logInfo("pipeline %y: DataFrame input records: %d", name, rec_cnt);
                } else if (do_bulk && rec_cnt > 1
                        && (shape == DataProviderShape::HashOfLists || shape == DataProviderShape::BufferColumns)) {
                    logInfo("pipeline %y: %s input records: %d", name, AbstractDataProcessor::shapeName(shape), rec_cnt);
                }
            }
            submitQueueIntern(_data);
            record_count += rec_cnt;
        } while (block && block.more());
    }

    #! Submits data for processing
    submitData(AbstractIterator i) {
        lck.lock();
        on_exit lck.unlock();

        # data submitted while a run ends is processed in the next run
        waitRunEndIntern(True);
        checkSubmitIntern();

        map submitDataIntern($1), i;
    }

    #! Submits data for processing
    submit(AbstractDataProviderRecordIterator i) {
        logInfo("submit AbstractDataProviderRecordIterator called");

        lck.lock();
        on_exit lck.unlock();

        # data submitted while a run ends is processed in the next run
        waitRunEndIntern(True);
        checkSubmitIntern();

        if (do_bulk && i.supportsBulkApi()) {
            submitBulkIntern(i.getBulkApi());
        } else {
            map submitDataIntern($1), i;
        }
    }

    #! Submits data for processing
    /** @param i the source of the data

        An exception that the source raises is passed on to the caller and is not an error of the pipeline: what was
        submitted before it is processed and flushed when @ref waitDone() ends the run; call @ref abort() to discard it
    */
    submit(AbstractDataProviderBulkRecordInterface i) {
        logInfo("submit AbstractDataProviderBulkRecordInterface called");

        lck.lock();
        on_exit lck.unlock();

        # data submitted while a run ends is processed in the next run
        waitRunEndIntern(True);
        checkSubmitIntern();

        if (do_bulk) {
            submitBulkIntern(i);
        } else {
            map submitDataIntern($1), i.getRecordIterator();
        }
    }

    #! Resets the pipeline
    /** @throws PIPELINE-ERROR this method cannot be called while the pipeline is processing data; call abort() or
        waitDone() before resetting if the pipeline is processing data
    */
    reset() {
        lck.lock();
        on_exit lck.unlock();

        checkLockedIntern();

        resetIntern();
    }

    #! Waits for all queues to have processed remaining data
    /** Ends the run.  If another thread is ending the run (with waitDone() or abort()), this method returns when it
        has ended, and the other thread reports its result.  Data submitted while the run ends is processed in the
        next run, which its submission starts once this run has ended.

        @throws PIPELINE-FAILED thrown if there are any errors in pipeline processing, in which case the exception
        argument will have a list of exception arguments thrown by pipeline queue threads
    */
    waitDone() {
        lck.lock();
        on_exit lck.unlock();

        waitRunEndIntern();
        if (!locked) {
            return;
        }
        # this thread ends the run; the queue threads end with it, and the pipeline is unlocked
        beginRunEndIntern();
        on_exit endRunIntern();

        # wait for primary queue to complete processing; a run that would process its data on the caller's thread has no
        # queue thread to wait for, also when no data was submitted: the reader had none or raised an exception
        if (synchronous_processing || canProcessSynchronouslyIntern()) {
            if (!shared.abort_flag) {
                pmap."0".flushSynchronously();
            }
            synchronous_processing = False;
        } else {
            pmap."0".waitDone();
        }

        # set the stop time
        stop_time = now_us();
        stop_mono_us = clock_get_monotonic_us();

        # Send final metrics and shut down collector
        if (metrics_collector) {
            metrics_collector.forceCallback();
            metrics_collector.shutdown();
        }

        logInfo("completed processing %d pipeline%s; status %y errors: %d processing time: %y records processed: %d",
            pmap.size(), pmap.size() == 1 ? "" : "s", shared.error_list ? "ERROR" : "COMPLETE", shared.error_list.size(),
            microseconds(stop_mono_us - start_mono_us), record_count);

        # throw any exceptions
        throwPipelineException();
    }

    #! Aborts execution of a pipeline in progress
    /** @param ignore_exceptions if True then any processing exceptions are ignored

        @throws PIPELINE-FAILED thrown if ignore_exceptions is not True and there are any errors in pipeline
        processing, in which case the exception argument will have a list of exception arguments thrown by pipeline
        threads

        @note The pipeline must be reset once aborted to be used again
    */
    abort(*bool ignore_exceptions) {
        # do not grab the lock first to interrupt iterators adding data to the pipeline
        shared.abort_flag = True;
        foreach PipelineQueue q in (pmap.iterator()) {
            q.queue_abort = True;
        }

        lck.lock();
        on_exit lck.unlock();

        foreach PipelineQueue q in (pmap.iterator()) {
            if (q.queue_waiting || q.data_waiting) {
                q.cond.broadcast();
            }
        }

        # a run that another thread is ending has ended when it returns
        waitRunEndIntern();

        logInfo("pipeline %y: abort(<%s exceptions>) called with %sactive pipeline", name,
            ignore_exceptions ? "throw" : "ignore", locked ? "" : "in");

        if (!locked) {
            return;
        }
        # this thread ends the run; the queue threads end with it, and the pipeline is unlocked
        beginRunEndIntern();
        on_exit endRunIntern();

        pmap."0".waitDone();

        stop_time = now_us();
        stop_mono_us = clock_get_monotonic_us();

        # Send final metrics and shut down collector
        if (metrics_collector) {
            metrics_collector.forceCallback();
            metrics_collector.shutdown();
        }

        if (ignore_exceptions) {
            remove shared.error_list;
        } else {
            throwPipelineException();
        }
    }

    #! Returns pipeline info
    /** @return pipeline info; see @ref PipelineInfo for more information

        The duration and throughput use elapsed time measured by the monotonic clock.

        @note record count and performance information are only valid after the pipeline has completed processing
    */
    hash<PipelineInfo> getInfo() {
        string status;
        if (shared.abort_flag) {
            status = PS_ABORTED;
        } else if (locked) {
            status = PS_RUNNING;
        } else {
            status = PS_IDLE;
        }

        *int start_us = start_mono_us;
        date duration = microseconds(exists start_us ? (stop_mono_us ?? clock_get_monotonic_us()) - start_us : 0);
        float duration_secs = duration.durationSecondsFloat();
        float recs_per_sec = duration_secs ? (record_count / duration_secs) : 0.0;

        return <PipelineInfo>{
            "name": name,
            "start_time": start_time,
            "stop_time": stop_time,
            "status": status,
            "record_count": record_count,
            "stopped_record_count": shared.stopped_record_count,
            "num_queues": pmap.size(),
            "bulk": do_bulk,
            "duration": duration,
            "duration_secs": duration_secs,
            "recs_per_sec": recs_per_sec,
        };
    }

    #! Returns the current metrics snapshot, if metrics collection is enabled
    /** @return a metrics snapshot or @ref nothing if metrics collection is not enabled

        @since DataProvider 3.3
    */
    *hash<PipelineMetricsSnapshot> getMetrics() {
        if (metrics_collector) {
            return metrics_collector.getSnapshot();
        }
    }

    #! Returns the metrics collector, if metrics collection is enabled
    /** @return the metrics collector or @ref nothing if metrics collection is not enabled

        @since DataProvider 3.3

        @note This is primarily for internal use by PipelineQueue
    */
    *PipelineMetricsCollector getMetricsCollector() {
        return metrics_collector;
    }

    #! Sets the source element for metrics collection
    /** When set, pipeline submissions will also update the source element's metrics incrementally,
        so that source element metrics appear in periodic delta snapshots — not only in the final
        COMPLETE snapshot.

        @param element_id the element identifier for the source element

        @note This is a no-op if metrics collection is not enabled (i.e. no metrics_collector was
        configured in PipelineOptionInfo).

        @since DataProvider 3.3
    */
    setSourceElement(string element_id) {
        if (metrics_collector) {
            metrics_collector.setSourceElement(element_id);
        }
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hooks of the pipelines (debug builds only)
    /** For tests: they are called in every pipeline of the process

        @param after_flush called by a queue thread after it has flushed its queue, with the pipeline lock held, with
        the queue ID and a closure that runs the code that it is given with the lock released
        (<tt>sub (int id, code unlocked)</tt>)
        @param after_stop called when the end of a run has stopped the queues, with the pipeline lock held, before it
        waits for their threads to end
        @param release called by a queue thread when it releases its reference to the pipeline (see
        PipelineQueue::getPipeline()), without the pipeline lock, with the queue ID and a closure that releases the
        reference, which can destroy the pipeline in the thread (<tt>sub (int id, code release)</tt>); the reference is
        released after the hook if it has not released it
        @param submit_wait called by a thread that submits data to a full queue, with the pipeline lock held, before it
        waits for the queue (\a woke is @ref False) and each time after it has been woken (\a woke is @ref True), with
        the queue ID and, after it has been woken, a closure that runs the code that it is given with the lock released
        (<tt>sub (int id, bool woke, *code unlocked)</tt>); before it waits, \a unlocked is @ref nothing, as a wake-up
        while the lock was released would be lost

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static setTestHooks(*code after_flush, *code after_stop, *code release, *code submit_wait) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the test hooks of DataProviderPipeline",
            (after_flush, after_stop, release, submit_wait));
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set a pipeline test hook from a context with restricted process "
                "control";
        }
        # test hooks are for trusted test code only: code that a sandbox governs is refused also with values that the
        # check above accepts (qore#6948)
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the pipeline's test hooks";
        }
        PipelineQueue::after_flush_test_hook = after_flush;
        PipelineQueue::release_test_hook = release;
        PipelineQueue::submit_wait_test_hook = submit_wait;
        stop_test_hook = after_stop;
    }
    #! @endcond
%endif
    #! Called from a pipeline queue object to report a fatal error durring processing
    reportError(PipelineQueue queue, hash<ExceptionInfo> ex) {
        # the error is recorded, and the pipeline aborted, before it is logged, whose code can raise an error
        shared.recordError(ex);
        string exstr = log_get_masked_exception_string(ex);
        string msg = sprintf("pipeline %d: %s", queue.getId(), exstr);
        try {
            logError("pipeline %d: %s", queue.getId(), exstr);
        } catch (hash<ExceptionInfo> ex1) {
            try {
                shared.logError("%s; the error could not be logged: %s", msg, log_get_masked_exception_string(ex1));
            } catch () {
            }
        }
    }

    #! Logs to the info log, if set
    logInfo(string fmt, ...) {
        if (info_log) {
            softlist<auto> args += ("PIPELINE " + name + " INFO: " + fmt);
            if (argv) {
                args += argv;
            }
            call_function_args(info_log, args);
        }
    }

    #! Logs to the error log, if set
    logError(string fmt, ...) {
        if (error_log) {
            softlist<auto> args += ("PIPELINE " + name + " ERROR: " + fmt);
            if (argv) {
                args += argv;
            }
            call_function_args(error_log, args);
        }
    }

    #! Logs to the debug log, if set
    /** The arguments, such as the records that the pipeline processes, are masked (see
        @ref Logger::log_mask_value() "log_mask_value()"), as they can carry credentials (qore#9272); the pipeline
        has no log level to check, so the masking is done for every message, and every record, whenever a debug log
        is set, also if the callback then discards the message
    */
    logDebug(string fmt, ...) {
        if (debug_log) {
            softlist<auto> args += ("PIPELINE " + name + " DEBUG: " + fmt);
            if (argv) {
                args += map log_mask_value($1), argv;
            }
            call_function_args(debug_log, args);
        }
    }

    #! Called by the copy constructor to copy the queues
    private:internal PipelineQueue copyPipeline(PipelineQueue old_queue) {
        *PipelineQueue queue = pmap{old_queue.id};
        if (!queue) {
            queue = new PipelineQueue(self, shared, lck, cnt, old_queue.id, old_queue.size);
            pmap{old_queue.id} = queue;
            shared.registerQueue(queue);
        }

        queue.elems = old_queue.elems;
        auto last = queue.elems.last();
        if (last.typeCode() == NT_LIST) {
            queue.elems[queue.elems.size() - 1] = map copyPipeline($1), last;
        }
        return queue;
    }

    #! Submits a single record for processing
    /** Must be called with the lock held
    */
    private:internal submitDataIntern(auto _data) {
        # a synchronous pipeline processes the records of an iterator on the caller's thread, as it has no queue
        # threads (qore#7793)
        if (canProcessSynchronouslyIntern()) {
            submitSynchronousIntern(_data, AbstractDataProcessor::detectShape(_data));
            return;
        }
        int rec_cnt = AbstractDataProcessor::shapeRecordCount(_data);
        submitQueueIntern(_data);
        # only records that the queue accepted are counted
        record_count += rec_cnt;
    }

    #! Processes data on the caller's thread in a synchronous pipeline; the lock must be held
    private:internal submitSynchronousIntern(auto _data, DataProviderShape shape) {
        int rec_cnt = AbstractDataProcessor::shapeRecordCount(_data, shape);
        if (info_enabled) {
            if (shape == DataProviderShape::DataFrameBlock) {
                logInfo("pipeline %y: DataFrame input records: %d", name, rec_cnt);
            } else if (shape == DataProviderShape::HashOfLists && rec_cnt > 1) {
                logInfo("pipeline %y: bulk input records: %d", name, rec_cnt);
            }
        }
        synchronous_processing = True;
        pmap."0".processSynchronously(_data);
        # only records that the queue accepted are counted
        record_count += rec_cnt;
    }

    #! Submits data to queue 0; the lock must be held
    /** Data submitted while the run ends (another thread released the lock while it waited for a full queue) is
        submitted to the next run, which is started once the run has ended
    */
    private:internal submitQueueIntern(auto _data) {
        while (!pmap."0".submit(_data)) {
            waitRunEndIntern(True);
            checkSubmitIntern();
        }
    }

    #! Submits bulk data for processing
    /** Must be called with the lock held

        @see @ref dataprovider_pipeline_bulk_processing
    */
    private:internal submitBulkIntern(AbstractDataProviderBulkRecordInterface i) {
        *int previous = i.getMaxBlockBytes();
        bool tighten = shared.max_block_bytes && (!previous || shared.max_block_bytes < previous);
        if (tighten) {
            i.setMaxBlockBytes(shared.max_block_bytes);
        }
        on_exit if (tighten) {
            i.setMaxBlockBytes(previous);
        }
        while (*auto recs = i.getShapedValue()) {
            DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
            # a synchronous pipeline processes the blocks on the caller's thread (qore#7793)
            if (canProcessSynchronouslyIntern()) {
                submitSynchronousIntern(recs, shape);
                continue;
            }
            int rec_cnt = AbstractDataProcessor::shapeRecordCount(recs, shape);
            if (info_enabled) {
                logInfo("pipeline %y: %s input records: %d", name, AbstractDataProcessor::shapeName(shape), rec_cnt);
            }
            submitQueueIntern(recs);
            record_count += rec_cnt;
        }
    }

    #! Resets the pipeline
    /** Must be called with the lock held
    */
    private:internal resetIntern() {
        if (record_count) {
            record_count = 0;
        }
        shared.stopped_record_count = 0;

        if (start_time) {
            remove start_time;
            remove start_mono_us;
        }

        if (stop_time) {
            remove stop_time;
            remove stop_mono_us;
        }

        if (stop_flag) {
            delete stop_flag;
            foreach PipelineQueue q in (pmap.iterator()) {
                q.queue_stop = False;
            }
        }

        if (shared.abort_flag) {
            delete shared.abort_flag;
            foreach PipelineQueue q in (pmap.iterator()) {
                q.queue_abort = False;
            }
        }

        if (synchronous_processing) {
            synchronous_processing = False;
        }

        # Reset metrics collector for reuse (clears counters and shut_down flag)
        if (metrics_collector) {
            metrics_collector.reset();
        }
    }

    #! Returns True when the current pipeline run can avoid worker-thread dispatch
    private:internal bool canProcessSynchronouslyIntern() {
        return synchronous && !metrics_collector && !thread_callback && pmap.size() == 1
            && pmap."0".canProcessSynchronously();
    }

    #! Throws an exception if the pipeline cannot be used; locks the pipeline for changes otherwise
    /** Must be called with the lock held
    */
    private:internal checkSubmitIntern() {
        # tested here first, as the method does nothing then: this runs for each record
        if (!locked) {
            finishRunEndIntern();
        }
        if (!locked) {
            if (!pmap."0".elems) {
                throw "PIPELINE-ERROR", sprintf("pipeline %y has no elements", name);
            }

            if (shared.error_list || shared.abort_flag) {
                throw "PIPELINE-ERROR", sprintf("pipeline %y has an error status; call %s::reset() or %s::abort() before "
                    "submitting new data", name, self.className(), self.className());
            }

            remove stop_time;
            remove stop_mono_us;
            locked = True;
            shared.processing = True;

            # Set cached flags on all queues to avoid per-record overhead
            if (metrics_collector) {
                foreach PipelineQueue q in (pmap.iterator()) {
                    q.has_metrics = True;
                    q.mc_cache = metrics_collector;
                    q.do_bulk = do_bulk;
                }
            }

            # Propagate output callback to terminal queues only (queues whose last element
            # is a processor, not a fan-out list)
            if (output_callback) {
                foreach PipelineQueue q in (pmap.iterator()) {
                    if (q.elems && q.elems.last() instanceof AbstractDataProcessor) {
                        q.output_callback = output_callback;
                    }
                }
            }

            if (!canProcessSynchronouslyIntern()) {
                try {
                    foreach PipelineQueue q in (pmap.iterator()) {
                        q.startThreadIfNeeded();
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # a thread callback raised an error: the run does not start, and the error is raised to the
                    # caller (qore#7777); the run is ended before the error is logged, as the log can raise an error;
                    # also in an interrupted thread: the threads that run have no data, and end at once (qore#7002)
                    defer_thread_cancel(\endRunIntern());
                    logError("pipeline %y: cannot start a queue thread: %s", name, log_get_masked_exception_string(ex));
                    rethrow;
                }
            }

            if (!start_time) {
                logInfo("started processing %d queue%s", pmap.size(), pmap.size() == 1 ? "" : "s");
                start_time = now_us();
                start_mono_us = clock_get_monotonic_us();
            }
        }
    }

    #! Throws an exception if the pipeline is locked
    /** Must be called with the lock held
    */
    private:internal checkLockedIntern() {
        if (locked) {
            throw "PIPELINE-ERROR", sprintf("pipeline %y is running and cannot be changed or reset; call waitDone() "
                "or abort() before making changes to a running pipeline", name);
        }
    }

    #! Throws an exception if errors occured in background pipeline processing
    /** Must be called with the lock held
    */
    private:internal throwPipelineException() {
        # throw exceptions
        if (*list<hash<ExceptionInfo>> errs = remove shared.error_list) {
            throw "PIPELINE-FAILED", sprintf("pipeline %y: %d pipeline%s threw exceptions in processing", name,
                errs.size(), errs.size() == 1 ? "" :"s"), errs;
        }
    }

    #! Check if the given queue exists
    private:internal checkUpdatePipelineIntern(int id) {
        checkLockedIntern();
        if (!pmap{id}) {
            throw "PIPELINE-ERROR", sprintf("pileine %y: queue ID %d does not exist; known pipelines: %y", name, id,
                (map $1.toInt(), keys pmap));
        }
    }

    #! Ends the queue threads at the end of a run; the lock must be held
    /** The queue threads run only while the pipeline processes data, so that a pipeline that does not process data
        does not keep the program from ending, which waits for its threads before it releases its global variables
        (qore#7771); they are started again when data is submitted (see checkSubmitIntern())
    */
    private:internal stopThreadsIntern() {
        # also in an interrupted thread; only the wait for the threads below can end early (see finishRunEndIntern())
        bool stop = defer_thread_cancel(\stopQueuesIntern());
%ifdef QoreDebug
        if (stop && (*code hook = stop_test_hook)) {
            try {
                hook();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
%endif
        if (stop) {
            # the lock is released while each thread ends
            map $1.waitThreadExit(), pmap.iterator();
        }
        # once every thread has ended, without releasing the lock: the flags of the run are reset for the next run
        foreach PipelineQueue q in (pmap.iterator()) {
            if (!stop_flag) {
                q.queue_stop = False;
            }
            q.do_flush = False;
            remove q.data_flushed;
        }
    }

    #! Stops the queues at the end of a run; returns True if at least one has a thread; the lock must be held
    private:internal bool stopQueuesIntern() {
        bool stop = False;
        foreach PipelineQueue q in (pmap.iterator()) {
            # the threads that wait for the run return (see PipelineQueue::waitDone())
            q.endRun();
            if (q.tid) {
                q.queue_stop = True;
                q.cond.broadcast();
                stop = True;
            }
        }
        return stop;
    }

    #! Starts ending the current run; the lock must be held
    /** From now on until the run has ended (endRunIntern()), the other threads that end the run (waitDone(), abort())
        wait until it has ended, and data submitted is processed in the next run (see submitQueueIntern()), as the
        thread that ends the run releases the lock while it waits for the queues
    */
    private:internal beginRunEndIntern() {
        run_ending = True;
        PipelineQueue q0 = pmap."0";
        q0.submit_closed = True;
        if (q0.queue_waiting) {
            q0.cond.broadcast();
        }
    }

    #! Discards any pending buffered output on all pipeline processors after an abort or error
    private:internal discardProcessorsIntern() {
        foreach PipelineQueue q in (pmap.iterator()) {
            foreach auto elem in (q.elems) {
                if (elem instanceof AbstractDataProcessor) {
                    try {
                        elem.discardPending();
                    } catch (hash<ExceptionInfo> ex) {
                        logError("error discarding pending data on processor %y: %s", elem.className(),
                            log_get_masked_exception_summary(ex));
                    }
                }
            }
        }
    }

    #! Ends the current run; the lock must be held
    /** The queue threads are ended (the lock is released while they end), and the pipeline is unlocked; the threads
        that wait until the run has ended (waitRunEndIntern()) then continue
    */
    private:internal endRunIntern() {
        run_ending = True;
        on_exit {
            locked = False;
            shared.processing = False;
            pmap."0".submit_closed = False;
            run_ending = False;
            if (run_end_waiting) {
                run_end_cond.broadcast();
            }
        }
        stopThreadsIntern();
        if (shared.abort_flag) {
            discardProcessorsIntern();
        }
    }

    #! Completes the end of a run whose thread was stopped while it waited for the queue threads; the lock must be held
    /** An interrupt or a limit of the sandbox of the thread that ends a run can end its wait for the queue threads
        (see stopThreadsIntern()); the queues would then refuse the data of every following run.  The lock is released
        while the queue threads end, and another thread can start the next run meanwhile
    */
    private:internal finishRunEndIntern() {
        while (!locked && !stop_flag) {
            *PipelineQueue stopped;
            foreach PipelineQueue q in (pmap.iterator()) {
                if (q.queue_stop) {
                    stopped = q;
                    break;
                }
            }
            if (!stopped) {
                break;
            }
            if (stopped.tid) {
                checkQueueThreadIntern();
                stopped.waitThreadExit();
                continue;
            }
            stopped.queue_stop = False;
            stopped.do_flush = False;
            remove stopped.data_flushed;
        }
    }

    #! Refuses data that a queue thread submits when it would wait for the end of its run; the lock must be held
    /** The end of the run waits for all queue threads, and so for the processor that submits the data; with several
        queues each thread would wait for the others

        @throws PIPELINE-SUBMISSION-ABORTED the calling thread is a queue thread of the pipeline
    */
    private:internal checkQueueThreadIntern() {
        int tid = gettid();
        foreach PipelineQueue q in (pmap.iterator()) {
            if (q.tid == tid) {
                throw "PIPELINE-SUBMISSION-ABORTED", sprintf("pipeline %y: a processor of queue %d cannot submit "
                    "data to its own pipeline, as the run that it works for is ending or has ended", name, q.getId());
            }
        }
    }

    #! Waits until a run that another thread is ending has ended; the lock must be held
    /** @param submit True if the caller submits data: a queue thread of the pipeline is refused then

        @throws PIPELINE-SUBMISSION-ABORTED a queue thread of the pipeline submits data
    */
    private:internal waitRunEndIntern(bool submit = False) {
        if (submit && run_ending) {
            checkQueueThreadIntern();
        }
        while (run_ending) {
            ++run_end_waiting;
            run_end_cond.wait(lck);
            --run_end_waiting;
        }
    }

    #! Stops all background pipeline queues
    private:internal stopIntern() {
        lck.lock();
        on_exit lck.unlock();

        stopInternUnlocked();
    }

    #! Stops all background pipeline queues; lock must be held
    private:internal stopInternUnlocked() {
        if (!stop_flag) {
            stop_flag = True;
            logDebug("pipeline %y stopping %d queue thread%s", name, pmap.size(), pmap.size() == 1 ? "" : "s");
            foreach PipelineQueue q in (pmap.iterator()) {
                q.queue_stop = True;
                q.cond.broadcast();
            }
        }
    }
}
}

#! @cond nodoc
namespace DataProviderPipelinePriv {
#! the count of the queue thread of a pipeline that the current thread runs, until it is released (see
#! PipelineQueue::run())
thread_local *WaitGroup running_queue_cnt;
#! the queue that the current thread runs (see PipelineQueue::getPipeline())
thread_local *PipelineQueue running_queue;
}
#! @endcond

*list sub get_stack() {
    if (!HAVE_RUNTIME_THREAD_STACK_TRACE)
        return;
    *list stack = get_thread_call_stack();
    if (!stack)
        return;
    splice stack, 0, 2;
    return map $1.type != "new-thread" ? sprintf("%s %s()", get_ex_pos($1), $1.function) : "new-thread", stack;
}
