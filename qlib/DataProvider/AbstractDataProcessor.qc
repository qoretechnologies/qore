# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProcessor class definition

/** AbstractDataProcessor.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
/** @defgroup dp_processor_capability_codes Data Processor Capability Codes
    These codes form a bitfield; a processor may combine multiple capabilities

    @since %DataProvider 3.3
*/
#/@{
#! Processor can transform records: 1 input -> 1 output
public const int DPC_TRANSFORM = (1 << 0);
#! Processor can filter records: 1 input -> 0 or 1 output
public const int DPC_FILTER = (1 << 1);
#! Processor can expand records: 1 input -> N outputs
public const int DPC_EXPAND = (1 << 2);
#! Processor can aggregate records: N inputs -> M outputs; uses flush to emit pending
public const int DPC_AGGREGATE = (1 << 3);
#! Processor is a data sink: consumes records, writes to external target; may or may not pass through
public const int DPC_SINK = (1 << 4);
#! Processor computes streaming analytics: accumulates data in windows and emits analytics events
/** @since %DataProvider 3.3
*/
public const int DPC_ANALYTICS = (1 << 5);
#/@}

#! Map of DPC_* processor capability codes to descriptive names
/** @since %DataProvider 3.3
*/
public const hash<string, string> ProcessorCapabilityNameMap = {
    DPC_TRANSFORM: "TRANSFORM",
    DPC_FILTER: "FILTER",
    DPC_EXPAND: "EXPAND",
    DPC_AGGREGATE: "AGGREGATE",
    DPC_SINK: "SINK",
    DPC_ANALYTICS: "ANALYTICS",
};

#! Data shapes that can be negotiated between pipeline processor stages
/** @since %DataProvider 3.5
*/
public enum DataProviderShape {
    #! One record hash or value at a time
    RowRecords = 1,
    #! A hash whose values are lists, one list entry per row
    HashOfLists = 2,
    #! A dense column block; currently a Qore::SQL::ColumnarResult object or a hash whose values are typed buffers
    BufferColumns = 3,
    #! A DataFrame block object
    DataFrameBlock = 4
}

#! Decides if a pipeline processor may keep another value until its next flush
/** A processor that keeps data of the records that it gets until it is flushed, or a data provider that keeps the whole
    data that it reads or writes, asks an object of this class before it
    keeps a value, and tells it when it no longer keeps values.  With it, the code that runs a pipeline can count what
    all the processors of the pipeline keep, and refuse more; see
    @ref AbstractDataProcessor::setKeepLimit() "AbstractDataProcessor::setKeepLimit()".

    One object can serve several processors, also in different threads.

    The limit covers what the processors that ask it keep.  It is no bound for a processor class of sandboxed code,
    which can keep data in members of its own: that is what the memory limit of the sandbox is for.

    @note
    - the methods must not call the processor or its pipeline (whose lock can be held then), and the object must not
      hold a reference to them
    - the methods run with the restrictions of the code that submits the record or that flushes the processor; they
      should be short and should not use files or the network

    @since %DataProvider 3.72
*/
public class AbstractDataKeepLimit {
    #! Called before a processor or a data provider keeps a value
    /** @param what the kind of the object that asks; see
        @ref AbstractDataProcessor::setKeepLimit() "AbstractDataProcessor::setKeepLimit()" for all kinds
        @param value the value to be kept; it must not be changed or stored

        @return the size of the value in units of the object's choice, at least 0; the size is given back with
        release()

        @throw any an exception refuses the value: it is not kept, and the caller of the processor gets the exception
    */
    abstract int keep(string what, auto value);

    #! Called in place of keep() for a part of the data of a file or stream, before the part is kept
    /** The part counts as one value.  Its size is that of the text; the records parsed from it need several times
        as much memory: about 14 times for a JSON list of hashes with three short values, and about 7 times if
        there are longer texts; EDIFACT data need 11 to 14 times as much while they are split into segments.

        @param what the kind of the object that asks, as for keep()
        @param bytes the size of the part in bytes; if a file is unpacked while it is read, that of the unpacked data

        @return the size of the value, as for keep()

        @throw any an exception refuses the part: reading ends, and the parts before it are given back
    */
    abstract int keepSize(string what, int bytes);

    #! Called after a processor stopped keeping values: they were passed on, replaced or dropped
    /** @param what the kind of the processor, as for keep()
        @param count the number of values
        @param size the sum of the sizes that keep() and keepSize() returned for these values

        The method must not raise an exception, and must not wait for anything but a short lock.  It runs with the
        cancellation of the thread deferred, so that it can take a lock also in a thread that is cancelled; a time
        limit of a sandbox therefore takes effect only after its end.  An exception is ignored.  It can be called by
        the destructor of the processor.
    */
    abstract release(string what, int count, int size);
}

# checks the size that a limit returned
sub check_kept_size(AbstractDataKeepLimit limit, string method, int size, string keeper) {
    if (size < 0) {
        throw "PROCESSOR-ERROR", sprintf("%s::%s() returned the invalid size %d for a value of %s; expecting at least "
            "0", limit.className(), method, size, keeper);
    }
}

# gives values back to a limit; never raises an exception
sub release_kept_values(*AbstractDataKeepLimit limit, string what, int count, int size) {
    try {
        defer_thread_cancel(sub () {
            limit.release(what, count, size);
        });
    } catch (hash<ExceptionInfo> ex) {
        # the values are no longer kept, whatever the limit does
    }
}

# Counts data that belong to an object that can outlive the one that has the limit, such as the records of an iterator;
# the data are given back once, when the last reference to this object ends
class KeptData {
    private:internal {
        # the size of the parts that readAll() asks for
        const PartSize = 1024 * 1024;

        *AbstractDataKeepLimit limit;
        string what;
        string keeper;
        int count = 0;
        int size = 0;
    }

    constructor(*AbstractDataKeepLimit limit, string what, string keeper) {
        self.limit = limit;
        self.what = what;
        self.keeper = keeper;
    }

    copy(KeptData old) {
        # the destructor also runs for this object
        count = size = 0;
        throw "PROCESSOR-ERROR", "counted data cannot be copied";
    }

    destructor() {
        if (count) {
            release_kept_values(limit, what, count, size);
        }
    }

    # returns True if nothing was accepted yet
    bool empty() {
        return !count;
    }

    # asks for data of the given size, which count as one value
    add(int bytes) {
        if (!limit) {
            throw "PROCESSOR-ERROR", sprintf("the object that limits what %s keeps was deleted", keeper);
        }
        int rv = limit.keepSize(what, bytes);
        check_kept_size(limit, "keepSize", rv, keeper);
        ++count;
        size += rv;
    }

    # reads the stream to its end; asks for each MiB before it is added to the data before it, and for the rest,
    # however little the stream gives for each call
    binary readAll(Qore::InputStream is) {
        binary rv = binary();
        while (True) {
            *binary part = readPart(is);
            if (!part) {
                return rv;
            }
            add(part.size());
            rv += part;
        }
    }

    # returns the next MiB, less at the end of the stream, and then no value
    private:internal static *binary readPart(Qore::InputStream is) {
        *binary rv;
        while (rv.size() < PartSize) {
            int max_size = PartSize - rv.size();
            *binary block = is.read(max_size);
            if (!exists block) {
                break;
            }
            # the errors of the library for a stream written in Qore: the end of the data is no value
            if (!block.size()) {
                throw "INPUT-STREAM-ERROR", sprintf("%s::read() returned an empty binary; NOTHING should be used to "
                    "indicate the end of the stream", is.className());
            }
            if (block.size() > max_size) {
                throw "INPUT-STREAM-ERROR", sprintf("%s::read() returned %d bytes which is more than the specified "
                    "limit of %d", is.className(), block.size(), max_size);
            }
            if (rv) {
                rv += block;
            } else {
                rv = block;
            }
        }
        return rv;
    }
}

#! Defines an abstract class for accepting data and outputting optionally transformed or filtered data
public class AbstractDataProcessor inherits Qore::Serializable {
    private {
        #! Thread-local data to set before running the processor
        transient *hash<auto> thread_local_data;

        #! Recursion guard for bidirectional default dispatch between submitImpl and processRecordImpl
        transient bool in_dispatch = False;

        #! Recursion guard for bidirectional default dispatch between flushImpl and flushRecordsImpl
        transient bool in_flush_dispatch = False;

        #! True if a limit is set, also if its object was deleted: then every value is refused
        /** Set by setKeepLimit(); derived classes only read it, where a call of hasKeepLimit() for each record would
            cost too much

            @since %DataProvider 3.72
        */
        transient bool keep_limited = False;
    }

    private:internal {
        # the limit for what the processor keeps
        transient *AbstractDataKeepLimit keep_limit;

        # the kind of the processor given to the limit
        transient string keep_what = "";

        # the number and the size of the values that the limit has accepted and that are kept
        transient int kept_count = 0;
        transient int kept_size = 0;

        # as above for the record in work, whose values are given back if the record is refused
        transient int record_count = 0;
        transient int record_size = 0;

        # the values that the record in work replaces; they are given back once the record is accepted
        transient int replaced_count = 0;
        transient int replaced_size = 0;
    }

    #! Copies the processor; the copy has no limit for what it keeps
    /** @throw PROCESSOR-ERROR the processor has a limit (see setKeepLimit()) and keeps values that it counts: the copy
        would keep the same values without being counted
    */
    copy(AbstractDataProcessor old) {
        # first of all: the destructor also runs for a copy that is refused, and must not give back what the original
        # keeps
        keep_limited = False;
        remove keep_limit;
        old.checkNothingCounted("copied");
    }

    #! Gives the values that the processor still keeps back to its limit
    destructor() {
        releaseAllKept();
    }

    #! Sets or removes the limit for what the processor keeps until it is flushed
    /** Only processors that keep values without another bound ask the limit:
        - @ref QoreGroupByProcessor (\c "group-by") asks once for each new group, with the hash of the group's values,
          and once for each value that a \c first or \c last aggregate keeps; \c sum, \c avg, \c min, \c max and
          \c count keep only numbers and are not asked for.  For a new \c last value it asks before it gives the
          replaced one back.  A DataFrame block that is kept as it is counts as one value, and is asked for with the
          DataFrame object; if its groups have to be formed later, it stays counted until all of them are accepted
        - @ref DataProviderML::QoreRerankerProcessor "QoreRerankerProcessor" (\c "reranker") asks once for each record
          that it keeps; a block that it can rank at once is not kept
        - the data provider factory \c "json-file-write" asks once for each record, \c "yaml-document-write" once for
          the text of each document.  Both keep them until the provider ends, also after they were written, as each
          commit writes all of them
        - \c "csv-write" asks once for each record if it was created without a path and a stream; it gives them back
          when finishCreate() returns the data
        - \c "json-file-read" asks with @ref AbstractDataKeepLimit::keepSize() "keepSize()" for each MiB that it has
          read and for the rest, and once for all inline data; they are given back when the iterator with the records
          ends, also if the provider ended before or has another limit then: such an iterator does not count as a kept
          value here
        - \c "edifact-read" asks for the text in the same way, as @ref EdifactUtil::EdifactReadDataProvider
          "EdifactReadDataProvider" keeps all segments until the iterator ends
        - \c "fixed-length-write" asks once for each record if it was created without a path and a stream; the text
          stays in memory until the provider ends

        A data provider raises the exception of the limit as it raises the others of the same call:
        @ref AbstractDataProvider::createRecord() "createRecord()" raises \c CREATE-RECORD-ERROR with the text of the
        limit.

        If the limit refuses a value, the record counts as not submitted, and the values asked for with it are given
        back; earlier records, also those of the same block, stay kept.  A block that is aggregated as a whole is
        accepted or refused group by group.  If a flush needs more values and the limit refuses them, the flush raises
        the exception, and the processor keeps what it had: only discardPending() or the end of the processor gives it
        back.  Otherwise a flush of a processor gives everything back before it passes the first result on.

        The limit and the counts are not serialized, and a copy of the processor has no limit; while a processor with
        a limit keeps values, it cannot be copied or serialized.

        If the limit's object is deleted, every further value is refused.

        @param limit the limit; no value removes it.  Values that the processor keeps already are not counted

        @throw PERMISSION-DENIED the caller is restricted code, or cannot be determined; only trusted code can set,
        replace or remove a limit
        @throw PROCESSOR-ERROR the processor keeps values that its present limit counts

        @note Set the limit before the first record; the method must not be called while a record is processed

        @since %DataProvider 3.72
    */
    final setKeepLimit(*AbstractDataKeepLimit limit) {
        if (!calledByTrustedCode()) {
            throw "PERMISSION-DENIED", "only trusted code can set the limit for what a processor keeps";
        }
        if (kept_count || record_count) {
            throw "PROCESSOR-ERROR", sprintf("the limit of %s cannot be changed while it keeps %d counted value%s; "
                "flush it or discard what it keeps first", self.className(), kept_count,
                kept_count == 1 ? "" : "s");
        }
        keep_limit = limit;
        keep_limited = exists limit;
    }

    #! Returns @ref True if the processor has a limit for what it keeps
    /** @since %DataProvider 3.72
    */
    private final bool hasKeepLimit() {
        return keep_limited;
    }

    #! Asks the limit for a value of the record in work; call this before the value is kept
    /** Finish the record with acceptKeptRecord(), or with cancelKeptRecord() after an error.

        @param what the kind of the processor
        @param value the value

        @return the size of the value for replaceKept(); 0 without a limit

        @since %DataProvider 3.72
    */
    private final int keepValue(string what, auto value) {
        if (!keep_limited) {
            return 0;
        }
        if (!keep_limit) {
            throw "PROCESSOR-ERROR", sprintf("the object that limits what %s keeps was deleted", self.className());
        }
        int size = keep_limit.keep(what, value);
        check_kept_size(keep_limit, "keep", size, self.className());
        keep_what = what;
        ++record_count;
        record_size += size;
        return size;
    }

    #! Returns an object that asks the limit for data that another object keeps, such as an iterator
    /** Call its method \c add() with the size in bytes of each part of the data before the part is kept; it raises the
        exception of the limit.  Its method \c readAll() returns all data of an input stream, and asks for each MiB and
        for the rest.  The data are given back when the last reference to the object ends, so the object that
        keeps the data must hold it; this processor can end before.

        @param what the kind of this object

        @return the object, or no value if there is no limit

        @since %DataProvider 3.72
    */
    private final *object countKeptData(string what) {
        return keep_limited ? new KeptData(keep_limit, what, self.className()) : NOTHING;
    }

    #! Notes that the record in work replaces a kept value, which is given back once the record is accepted
    /** @param size the size that keepValue() returned for the replaced value

        @since %DataProvider 3.72
    */
    private final replaceKept(int size) {
        # never more than what is counted, and nothing without a limit
        if (replaced_count < kept_count + record_count) {
            ++replaced_count;
            replaced_size = min(replaced_size + max(size, 0), kept_size + record_size);
        }
    }

    #! Accepts the values asked for since the last call, and gives the replaced ones back
    /** @since %DataProvider 3.72
    */
    private final acceptKeptRecord() {
        if (!replaced_count) {
            kept_count += record_count;
            kept_size += record_size;
            record_count = record_size = 0;
            return;
        }
        int count = replaced_count;
        int size = replaced_size;
        kept_count += record_count - count;
        kept_size += record_size - size;
        if (!kept_count) {
            # nothing is kept: a wrong size given to replaceKept() must not stay counted
            size += kept_size;
            kept_size = 0;
        }
        record_count = record_size = replaced_count = replaced_size = 0;
        callRelease(count, size);
    }

    #! Gives back the values asked for since the last call of acceptKeptRecord()
    /** @since %DataProvider 3.72
    */
    private final cancelKeptRecord() {
        int count = record_count;
        int size = record_size;
        record_count = record_size = replaced_count = replaced_size = 0;
        callRelease(count, size);
    }

    #! Gives back all the values, except the given ones; call this after the values were dropped
    /** @param count the number of the values that stay kept
        @param size their size

        @since %DataProvider 3.72
    */
    private final releaseAllKept(int count = 0, int size = 0) {
        int all_count = kept_count + record_count;
        int all_size = kept_size + record_size;
        kept_count = max(0, min(count, all_count));
        kept_size = kept_count ? max(0, min(size, all_size)) : 0;
        record_count = record_size = replaced_count = replaced_size = 0;
        callRelease(all_count - kept_count, all_size - kept_size);
    }

    # an exception of the limit is ignored; the counts are updated before the call.  What is counted is given back
    # whatever a derived class has set keep_limited to
    private:internal callRelease(int count, int size) {
        if (count) {
            release_kept_values(keep_limit, keep_what, count, size);
        }
    }

    private:internal checkNothingCounted(string what) {
        if (kept_count || record_count) {
            throw "PROCESSOR-ERROR", sprintf("%s cannot be %s while its limit counts %d kept value%s",
                self.className(), what, kept_count, kept_count == 1 ? "" : "s");
        }
    }

    # a processor with a limit is not serialized while it keeps values
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        checkNothingCounted("serialized");
        return members;
    }

    # True if trusted code called the public method in work, directly or through library modules; a caller that is not
    # known is not trusted
    private:internal static bool calledByTrustedCode() {
        list<string> modules = ();
        while (True) {
            *hash<ImmediateCallerInfo> caller = modules
                ? SandboxManager::getImmediateCallerPast(modules)
                : SandboxManager::getImmediateCaller();
            # a trusted module that was loaded before the sandbox was set is not restricted itself, but can be called by
            # sandboxed code
            if (!caller || caller.restricted || SandboxManager::isCallingCodeSandboxed()) {
                return False;
            }
            if (!caller.library) {
                return True;
            }
            if (!exists caller."module" || inlist(caller."module", modules)) {
                return False;
            }
            modules += caller."module";
        }
    }

    #! Sets thread-local data to set before running the processor
    setThreadLocalData(*hash<auto> thread_local_data) {
        self.thread_local_data = thread_local_data;
    }

    #! Returns the expected type of data to be submitted, if available
    /** @return the expected type of data to be submitted, if available

        @note Calls getExpectedTypeImpl() to provide the return value
    */
    AbstractDataProviderType getExpectedType() {
        return getExpectedTypeImpl() ?? AbstractDataProviderType::anyDataType;
    }

    #! Returns the type of data that will be returned, if available
    /** @return the type of data that will be returned, if available

        @note Calls getReturnTypeImpl() to provide the return value
    */
    AbstractDataProviderType getReturnType() {
        return getReturnTypeImpl() ?? AbstractDataProviderType::anyDataType;
    }

    #! Returns @ref True if the data processor supports bulk operation
    /** @return @ref True if the data processor supports bulk operation

        @note Calls supportsBulkApiImpl() to return the answer
    */
    bool supportsBulkApi() {
        return supportsBulkApiImpl();
    }

    #! Returns the input data shapes supported by this processor
    /** @return a list of supported input shapes ordered from most-preferred to least-preferred

        @note Calls supportedInputShapesImpl() to provide the return value

        @since %DataProvider 3.5
    */
    list<DataProviderShape> getSupportedInputShapes() {
        return supportedInputShapesImpl();
    }

    #! Returns the output data shapes supported by this processor
    /** @return a list of supported output shapes ordered from most-preferred to least-preferred

        @note Calls supportedOutputShapesImpl() to provide the return value

        @since %DataProvider 3.5
    */
    list<DataProviderShape> getSupportedOutputShapes() {
        return supportedOutputShapesImpl();
    }

    #! Returns True if the processor supports the given input shape
    /** @param shape the shape to test

        @since %DataProvider 3.5
    */
    bool supportsInputShape(DataProviderShape shape) {
        return getSupportedInputShapes().contains(shape);
    }

    #! Returns True if the processor supports the given output shape
    /** @param shape the shape to test

        @since %DataProvider 3.5
    */
    bool supportsOutputShape(DataProviderShape shape) {
        return getSupportedOutputShapes().contains(shape);
    }

    #! Submits the data for processing
    /** @param enqueue a closure taking a single argument that enqueues the processed data for the next step in the
        pipeline; if no data should be processed onwards, do not call enqueue; if only one record should be processed
        onwards, then \a enqueue should be called only once; if multiple records are generated from the input data,
        then call it once for each generated record; prototype: @code{.py} code enqueue = sub (auto qdata) {} @endcode
        @param _data the data to process

        Sets thread-local data before running and clears on exit if any is set

        @note
        - Calls submitImpl() on the data to do the actual processing
        - Accept and return type information is not enforced in this method; it must be enforced in submitImpl()
    */
    submit(code enqueue, auto _data) {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return submitImpl(enqueue, _data);
    }

    #! This method is called for each pipeline element to permit flushing of any pending data at the end of processing
    /** @param enqueue a closure taking a single argument that enqueues the processed data for the next step in the
        pipeline; if no data should be processed onwards, do not call enqueue; if only one record should be processed
        onwards, then \a enqueue should be called only once; if multiple records are generated, then call it once for
        each generated record; prototype: @code{.py} code enqueue = sub (auto qdata) {} @endcode

        @note
        - Calls flushImpl() on the data to do the actual processing
        - Accept and return type information is not enforced in this method; it must be enforced in flushImpl()
    */
    flush(code enqueue) {
        flushImpl(enqueue);
    }

    #! Submits data for processing and returns all output records as a list
    /** @param _data the data to process

        @return a list of output records, or @ref nothing if no output was generated

        This method uses the closure-based submit() API internally but collects and returns results as a list.
        Each element in the returned list is one output record, preserving the exact semantics of the enqueue
        callback pattern.

        @note Unlike processRecord(), this method correctly handles both list-valued data and multi-output
        processors without ambiguity.

        @since %DataProvider 3.3
    */
    *list<auto> submitAndCollect(auto _data) {
        *list<auto> results;
        code enqueue = sub (auto new_qdata) {
            push results, new_qdata;
        };
        submit(enqueue, _data);
        return results;
    }

    #! Flushes any pending data and returns all output records as a list
    /** @return a list of flushed records, or @ref nothing if no data was flushed

        This method uses the closure-based flush() API internally but collects and returns results as a list.

        @since %DataProvider 3.3
    */
    *list<auto> flushAndCollect() {
        *list<auto> results;
        code enqueue = sub (auto new_qdata) {
            push results, new_qdata;
        };
        flush(enqueue);
        return results;
    }

    #! Processes a single record and returns the result
    /** @param record the input data to process

        @return the processed data, or @ref nothing if the record was filtered out

        Sets thread-local data before running and clears on exit if any is set

        @note Calls processRecordImpl() to do the actual processing

        @note List return values are interpreted as multiple output records; pipeline data should not be a list
        unless intended as multiple outputs.

        @since %DataProvider 3.3
    */
    *auto processRecord(auto record) {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return processRecordImpl(record);
    }

    #! Processes a list of records and returns the results
    /** @param records a list of input records to process

        @return a list of processed records, or @ref nothing if all records were filtered out

        Sets thread-local data before running and clears on exit if any is set

        @note Calls processRecordsImpl() to do the actual processing

        @since %DataProvider 3.3
    */
    *list<auto> processRecords(list<auto> records) {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return processRecordsImpl(records);
    }

    #! Processes records in bulk (hash-of-lists) format and returns the results
    /** @param records a hash-of-lists representing bulk records where each key is a field name and each value is a
        list of values for that field

        @return a hash-of-lists of processed records, or @ref nothing if all records were filtered out

        Sets thread-local data before running and clears on exit if any is set

        @note Calls processRecordsBulkImpl() to do the actual processing

        @since %DataProvider 3.3
    */
    *hash<auto> processRecordsBulk(hash<auto> records) {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return processRecordsBulkImpl(records);
    }

    #! Processes data in an explicitly negotiated shape
    /** @param records the input data in the shape described by \a shape
        @param shape the input data shape

        @return the processed data, or @ref nothing if no output was generated

        Sets thread-local data before running and clears on exit if any is set.

        @note Calls processRecordsShapeImpl() to do the actual processing

        @since %DataProvider 3.5
    */
    *auto processRecordsShape(auto records, DataProviderShape shape) {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return processRecordsShapeImpl(records, shape);
    }

    #! Flushes any pending data and returns the results
    /** @return a list of pending records, or @ref nothing if no pending data

        Sets thread-local data before running and clears on exit if any is set

        @note Calls flushRecordsImpl() to do the actual processing

        @since %DataProvider 3.3
    */
    *list<auto> flushRecords() {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        return flushRecordsImpl();
    }

    #! Discards any pending buffered data without emitting or writing it
    /** Called by @ref DataProviderPipeline when a pipeline aborts or fails, or is deleted before its run has
        ended, so processors with buffered output (such as bulk writers) can discard unwritten records instead of
        leaving them buffered.

        Sets thread-local data before running and clears on exit if any is set.

        @note Calls discardPendingImpl() to do the actual cleanup

        @since %DataProvider 3.62
    */
    discardPending() {
        *hash<auto> tld;
        *list<string> proc_keys;
        *hash<auto> proc_tld = thread_local_data;
        if (proc_tld) {
            proc_keys = keys proc_tld;
            tld = get_all_thread_data();
        }
        on_exit if (proc_keys) {
            delete_thread_data(proc_keys);
            if (tld) {
                save_thread_data(tld);
            }
        }
        if (proc_tld) {
            save_thread_data(proc_tld);
        }
        discardPendingImpl();
    }

    #! Returns the processor capability bitfield
    /** @return a bitfield of DPC_* constants describing the processor's capabilities

        @note Calls getProcessorCapabilitiesImpl() to provide the return value

        @since %DataProvider 3.3
    */
    int getProcessorCapabilities() {
        return getProcessorCapabilitiesImpl();
    }

    #! Converts a hash-of-lists to a list of record hashes
    /** @param hash_of_lists a hash where each key value is a list of values

        @return a list of hashes, where each hash has the same keys as the input and each value is taken from the
        corresponding list position

        @since %DataProvider 3.3
    */
    static list<auto> hashListToRecords(hash<auto> hash_of_lists) {
        list<auto> result;
        HashListIterator it(hash_of_lists);
        while (it.next()) {
            push result, it.getValue();
        }
        return result;
    }

    #! Converts a list of record hashes to a hash-of-lists
    /** @param records a list of hashes with the same keys

        @return a hash where each key value is a list of values taken from the corresponding records

        @since %DataProvider 3.3
    */
    static hash<auto> recordsToHashList(list<auto> records) {
        list<string> record_keys = AbstractDataProcessor::validateRecordList(records);
        if (!record_keys) {
            return {};
        }

        hash<auto> result = map {$1: ()}, record_keys;
        for (int row = 0; row < records.size(); ++row) {
            hash<auto> rec = records[row];
            foreach string key in (record_keys) {
                push result{key}, rec{key};
            }
        }
        return result;
    }

    #! Converts a list of record hashes that may have different fields to a hash-of-lists block
    /** Every field of any record is a column of the block, in the order in which the records first give them, and
        every column has one value for each record: a field that a record does not have is @ref nothing in that
        record's row.  Each value is one cell of its column, a list value as well.

        Use recordsToHashList() where records with different fields are an error.

        @param records the record hashes

        @return the hash-of-lists block of the records; an empty hash if there are no records or if no record has a
        field, as a hash of lists with no columns cannot give the number of its records: such records are kept as a
        list of empty hashes (see hasOnlyEmptyRecords() and @ref dataprovider_bulk_empty_records)

        @throw PROCESSOR-SHAPE-ERROR a value is not a hash

        @since %DataProvider 3.13
    */
    static hash<auto> alignedRecordsToHashList(list<auto> records) {
        hash<auto> result = {};
        for (int row = 0; row < records.size(); ++row) {
            if (records[row].typeCode() != NT_HASH) {
                throw "PROCESSOR-SHAPE-ERROR", sprintf("record %d/%d is type %y; expected a hash",
                    row + 1, records.size(), records[row].fullType());
            }
            hash<auto> rec = records[row];
            # a field the records before this one did not have has no value in their rows
            foreach string key in (keys rec) {
                if (!result.hasKey(key)) {
                    result{key} = AbstractDataProcessor::nothingColumn(row);
                }
            }
            # push, not +=: each value is one cell, and a field this record does not have has no value in its row
            foreach string key in (keys result) {
                push result{key}, rec{key};
            }
        }
        return result;
    }

    #! Returns True if \a a and \a b have the exact same set of field names (regardless of key order)
    /** @param a first hash
        @param b second hash

        @return True if \a a and \a b have the same field set

        @since %DataProvider 3.64
    */
    static bool sameFieldSet(hash<auto> a, hash<auto> b) {
        int sz = a.size();
        if (sz != b.size()) {
            return False;
        }
        if (!sz) {
            return True;
        }
        list<string> ak = keys a;
        if (ak == keys b) {
            return True;
        }
        foreach string k in (ak) {
            if (!b.hasKey(k)) {
                return False;
            }
        }
        return True;
    }

    #! Returns True if \a rec has the exact same set of field names as \a expected_keys (regardless of key order)
    /** @param expected_keys expected field names (must be distinct)
        @param rec hash to check

        @return True if \a rec has the same field set as \a expected_keys

        @since %DataProvider 3.64
    */
    static bool sameFieldSet(list<string> expected_keys, hash<auto> rec) {
        int sz = expected_keys.size();
        if (sz != rec.size()) {
            return False;
        }
        if (!sz) {
            return True;
        }
        if (expected_keys == keys rec) {
            return True;
        }
        foreach string k in (expected_keys) {
            if (!rec.hasKey(k)) {
                return False;
            }
        }
        return True;
    }

    #! Splits a list of record hashes into neighbouring groups with the same set of fields, in order
    /** Unlike alignedRecordsToHashList(), missing fields are never padded with @ref nothing: each group contains
        only the fields present on its records.  Each non-empty group is returned as a hash-of-lists block; each
        contiguous run of empty hashes (\c {}) is returned as a list of empty hashes.

        @param records a list of record hashes

        @return a list of groups in order: each element is either a hash-of-lists block (for non-empty records) or a
        list of empty hashes (for empty records); an empty list if \a records is empty

        @throw PROCESSOR-SHAPE-ERROR an element of \a records is not a hash

        @since %DataProvider 3.64
    */
    static list<auto> groupRecordsByFieldSet(list<auto> records) {
        int n = records.size();
        if (!n) {
            return ();
        }
        # Validate all elements up front so a non-hash never causes a partial write
        for (int i = 0; i < n; ++i) {
            if (records[i].typeCode() != NT_HASH) {
                throw "PROCESSOR-SHAPE-ERROR", sprintf("record %d/%d is type %y; expected a hash",
                    i + 1, n, records[i].fullType());
            }
        }

        hash<auto> first = records[0];
        list<string> cur_keys = keys first;
        int cur_sz = cur_keys.size();

        # Fast path: check if all records share the same field set
        bool single_group = True;
        for (int i = 1; i < n; ++i) {
            hash<auto> rec = records[i];
            if (rec.size() != cur_sz) {
                single_group = False;
                break;
            }
            if (cur_sz && keys rec != cur_keys) {
                foreach string k in (cur_keys) {
                    if (!rec.hasKey(k)) {
                        single_group = False;
                        break;
                    }
                }
                if (!single_group) {
                    break;
                }
            }
        }

        if (single_group) {
            if (!cur_sz) {
                return (records,);
            }
            hash<auto> block = map {$1: ()}, cur_keys;
            foreach hash<auto> rec in (records) {
                foreach string k in (cur_keys) {
                    push block{k}, rec{k};
                }
            }
            return (block,);
        }

        # Multi-group path: split into neighbouring groups with the same field set, in order
        list<auto> groups = ();
        int start = 0;
        while (start < n) {
            hash<auto> gfirst = records[start];
            list<string> gkeys = keys gfirst;
            int gsz = gkeys.size();
            int end = start + 1;
            while (end < n) {
                hash<auto> rec = records[end];
                if (rec.size() != gsz) {
                    break;
                }
                if (gsz && keys rec != gkeys) {
                    bool same = True;
                    foreach string k in (gkeys) {
                        if (!rec.hasKey(k)) {
                            same = False;
                            break;
                        }
                    }
                    if (!same) {
                        break;
                    }
                }
                ++end;
            }
            if (!gsz) {
                push groups, AbstractDataProcessor::repeatValue({}, end - start);
            } else {
                hash<auto> block = map {$1: ()}, gkeys;
                for (int i = start; i < end; ++i) {
                    hash<auto> rec = records[i];
                    foreach string k in (gkeys) {
                        push block{k}, rec{k};
                    }
                }
                push groups, block;
            }
            start = end;
        }
        return groups;
    }

    #! Returns True if the value is a list of records that all have no fields
    /** A hash of lists with no columns cannot give the number of its records, so a block of records that all have no
        fields is a @ref DataProviderShape::RowRecords "RowRecords" list of empty hashes, which keeps one value for
        each record; see @ref dataprovider_bulk_empty_records

        @param data the value to test

        @return True if \a data is a list of one or more hashes that have no fields

        @since %DataProvider 3.13
    */
    static bool hasOnlyEmptyRecords(auto data) {
        if (data.typeCode() != NT_LIST || !data) {
            return False;
        }
        foreach auto rec in (data) {
            if (rec.typeCode() != NT_HASH || rec) {
                return False;
            }
        }
        return True;
    }

    #! Appends a hash-of-lists block to another, giving the fields that only one of them has no value in the rows of the other
    /** Every column of the result has one value for each record of both blocks.  A scalar value of a block is the
        value of the field in each of its records, and a block with no list or buffer column is one record.

        @param target the block to append to
        @param block the block to append

        @return the records of \a target followed by the records of \a block; \a target if \a block has no records,
        and \a block if \a target has none

        @throw PROCESSOR-SHAPE-ERROR a block has columns of different lengths or is not a hash

        @since %DataProvider 3.13
    */
    static *hash<auto> appendHashListBlock(*hash<auto> target, *hash<auto> block) {
        if (!block) {
            return target;
        }
        if (!target) {
            return block;
        }
        int target_rows = AbstractDataProcessor::hashListBlockRows(target);
        int block_rows = AbstractDataProcessor::hashListBlockRows(block);
        hash<auto> result = {};
        foreach hash<auto> column in (target.pairIterator()) {
            result{column.key} = AbstractDataProcessor::blockColumn(column.value, target_rows);
        }
        foreach string key in (keys block) {
            if (!result.hasKey(key)) {
                result{key} = AbstractDataProcessor::nothingColumn(target_rows);
            }
        }
        foreach string key in (keys result) {
            list<auto> values = block.hasKey(key)
                ? AbstractDataProcessor::blockColumn(block{key}, block_rows)
                : AbstractDataProcessor::nothingColumn(block_rows);
            result{key} += values;
        }
        return result;
    }

    #! Returns a column of rows with no value
    private static list<auto> nothingColumn(int rows) {
        list<auto> column = ();
        for (int row = 0; row < rows; ++row) {
            push column, NOTHING;
        }
        return column;
    }

    #! Returns the record count of a hash-of-lists block; a block with no list or buffer column is one record
    private static int hashListBlockRows(hash<auto> block) {
        foreach auto value in (block.iterator()) {
            int type = value.typeCode();
            if (type == NT_LIST || type == NT_BUFFER) {
                return AbstractDataProcessor::validateColumnBlockRecordCount(block,
                    AbstractDataProcessor::shapeName(DataProviderShape::HashOfLists));
            }
        }
        return 1;
    }

    #! Returns the values of a column of a hash-of-lists block as a list with one value per row
    private static list<auto> blockColumn(auto value, int rows) {
        switch (value.typeCode()) {
            case NT_LIST: {
                list<auto> column = ();
                column += value;
                return column;
            }
            case NT_BUFFER: {
                list<auto> column = ();
                column += value.toList();
                return column;
            }
        }
        # a scalar value is the value of each record
        list<auto> column = ();
        for (int row = 0; row < rows; ++row) {
            push column, value;
        }
        return column;
    }

    #! Validates a shaped record block and returns its logical record count
    /** Columnar blocks must have equal-length list or buffer columns. Scalar values in a
        @ref DataProviderShape::HashOfLists "HashOfLists" block are broadcasts and do not determine the row count.
        A @ref DataProviderShape::RowRecords "RowRecords" list of record hashes is one record for each hash; the
        records may have different fields, as records given one at a time may.

        @param data the shaped record block
        @param shape the shape of \a data

        @return the number of logical records in the block

        @throw PROCESSOR-SHAPE-ERROR the block is malformed or has inconsistent column lengths

        @since %DataProvider 3.5
    */
    static int validateShapeRecordCount(auto data, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::DataFrameBlock:
                return data.numRows();
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(data)) {
                    return data.numRows();
                }
                return AbstractDataProcessor::validateColumnBlockRecordCount(data,
                    AbstractDataProcessor::shapeName(shape));
            case DataProviderShape::HashOfLists:
                return AbstractDataProcessor::validateColumnBlockRecordCount(data,
                    AbstractDataProcessor::shapeName(shape));
            case DataProviderShape::RowRecords:
                if (AbstractDataProcessor::isRecordList(data)) {
                    # a list of record hashes; the records may have different fields, as records given one at a
                    # time may (qore#7933)
                    return data.size();
                }
                return 1;
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("unknown data provider shape %y", shape);
    }

    #! Validates record hashes and returns their common ordered field list
    /** @param records the list of record hashes to validate

        @return the common field names in the order used by the first record

        @throw PROCESSOR-SHAPE-ERROR a value is not a hash or a record has a different field set

        @since %DataProvider 3.5
    */
    static list<string> validateRecordList(list<auto> records) {
        if (!records) {
            return ();
        }
        if (records[0].typeCode() != NT_HASH) {
            throw "PROCESSOR-SHAPE-ERROR", sprintf("record 1/%d is type %y; expected a hash",
                records.size(), records[0].fullType());
        }

        hash<auto> first = records[0];
        list<string> record_keys = keys first;
        hash<string, bool> expected = map {$1: True}, record_keys;
        for (int row = 1; row < records.size(); ++row) {
            if (records[row].typeCode() != NT_HASH) {
                throw "PROCESSOR-SHAPE-ERROR", sprintf("record %d/%d is type %y; expected a hash",
                    row + 1, records.size(), records[row].fullType());
            }
            hash<auto> rec = records[row];
            hash<string, bool> actual = map {$1: True}, keys rec;
            *hash<string, bool> missing = expected - keys actual;
            *hash<string, bool> extra = actual - record_keys;
            if (missing || extra) {
                throw "PROCESSOR-SHAPE-ERROR", sprintf("record %d/%d has a different field set; missing fields: %y; "
                    "extra fields: %y; expected fields: %y", row + 1, records.size(), keys missing, keys extra,
                    record_keys);
            }
        }
        return record_keys;
    }

    #! Validates a hash-of-lists or hash-of-buffers block and returns its record count
    private static int validateColumnBlockRecordCount(auto data, string shape_name) {
        if (data.typeCode() != NT_HASH) {
            throw "PROCESSOR-SHAPE-ERROR", sprintf("%s input is type %y; expected a hash of columns",
                shape_name, data.fullType());
        }
        if (!data) {
            return 0;
        }

        *int count;
        foreach hash<auto> column in (data.pairIterator()) {
            int type = column.value.typeCode();
            if (type != NT_LIST && type != NT_BUFFER) {
                continue;
            }
            int column_count = column.value.lsize();
            if (!exists count) {
                count = column_count;
            } else if (column_count != count) {
                throw "PROCESSOR-SHAPE-ERROR", sprintf("field %y has %d values but the %s block has %d records",
                    column.key, column_count, shape_name, count);
            }
        }
        if (!exists count) {
            throw "PROCESSOR-SHAPE-ERROR", sprintf("%s block has no list or buffer column to determine its record "
                "count; use RowRecords for a single record", shape_name);
        }
        return count;
    }

    #! Returns True if the value is a hash-of-lists block
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isHashOfLists(auto data) {
        return data.typeCode() == NT_HASH && data && data.firstValue().typeCode() == NT_LIST;
    }

    #! Returns True if the value is a DataFrame block
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isDataFrameBlock(auto data) {
        return data.typeCode() == NT_OBJECT && data.fullType() == "object<DataFrame>";
    }

    #! Returns True if the value is a dense ColumnarResult object
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isColumnarResult(auto data) {
        return data.typeCode() == NT_OBJECT && data.className() == "ColumnarResult";
    }

    #! Returns a ColumnarResult with the given columns, keeping the schema of the source columns they were taken from
    /** @param source the ColumnarResult that the columns were made from
        @param columns the columns of the result, keyed by column name
        @param sources maps the name of each column in \a columns that is a column of \a source taken unchanged to
        the name of the source column; such a column keeps the schema of the source column, and any other column
        gets the schema of its values

        @return a ColumnarResult with the columns in \a columns

        @since %DataProvider 3.12
    */
    static object columnarResultWithSchemas(object source, hash<auto> columns, hash<auto> sources) {
        hash<string, hash<auto>> schemas = map {$1.name: $1}, source.schemaV2();
        hash<auto> desc = {};
        foreach hash<auto> i in (sources.pairIterator()) {
            if (columns.hasKey(i.key) && schemas{i.value}) {
                desc{i.key} = {"schema": schemas{i.value} - "name"};
            }
        }
        return ColumnarResult::fromColumnHash(columns, desc);
    }

    #! Returns True if the value is a hash of dense typed buffers
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isHashOfBuffers(auto data) {
        return data.typeCode() == NT_HASH && data && data.firstValue().typeCode() == NT_BUFFER;
    }

    #! Returns True if the value is a dense column block
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isBufferColumns(auto data) {
        return AbstractDataProcessor::isColumnarResult(data) || AbstractDataProcessor::isHashOfBuffers(data);
    }

    #! Returns selected top-level columns from a DataFrame or BufferColumns block
    /** @param data the shaped value
        @param shape the detected or negotiated shape
        @param fields top-level field names to read

        @return a hash keyed by field name with column containers, or @ref NOTHING if any field uses dot-notation
            or \a shape is not a columnar shape

        @since %DataProvider 3.5
    */
    static *hash<auto> getTopLevelShapeColumns(auto data, DataProviderShape shape, list<string> fields) {
        foreach string field in (fields) {
            if (!AbstractDataProvider::isPlainFieldPath(field)) {
                return;
            }
        }

        hash<auto> columns;
        switch (shape) {
            case DataProviderShape::DataFrameBlock: {
                list<string> names = data.columnNames();
                foreach string field in (fields) {
                    if (names.contains(field)) {
                        columns{field} = data.getColumn(field);
                    }
                }
                return columns;
            }
            case DataProviderShape::BufferColumns: {
                if (AbstractDataProcessor::isColumnarResult(data)) {
                    list<string> names = data.columnNames();
                    foreach string field in (fields) {
                        if (names.contains(field)) {
                            columns{field} = data.getColumn(field);
                        }
                    }
                    return columns;
                }
                if (AbstractDataProcessor::isHashOfBuffers(data)) {
                    foreach string field in (fields) {
                        if (data.hasKey(field)) {
                            columns{field} = data{field};
                        }
                    }
                    return columns;
                }
                return;
            }
            case DataProviderShape::RowRecords:
            case DataProviderShape::HashOfLists:
                return;
        }
        return;
    }

    #! Returns the DataFrame class, loading the module into this program if needed
    /** Use it also to make a DataFrame like another one: the class is final, and the class that reflection returns for
        an object that the host lent to restricted code is that of the host's %Program, which code that works for the
        restricted code may not create objects with.

        @since %DataProvider 3.5
    */
    static auto getDataFrameClass() {
        load_module("dataframe");
        return Class::forName("DataFrame::DataFrame");
    }

    #! Builds a DataFrame from a ColumnarResult while preserving columnar schema metadata
    /** @param data a ColumnarResult-compatible object

        @since %DataProvider 3.5
    */
    static auto columnarResultToDataFrame(auto data) {
        return AbstractDataProcessor::getDataFrameClass().getStaticMethod("fromColumnarResult").call(data);
    }

    #! Converts a hash of dense typed buffers to a hash-of-lists block
    /** @param data a hash whose values are dense buffers

        @since %DataProvider 3.5
    */
    static hash<auto> bufferColumnsToHashList(hash<auto> data) {
        hash<auto> result;
        foreach hash<auto> i in (data.pairIterator()) {
            result{i.key} = i.value.typeCode() == NT_BUFFER ? i.value.toList() : i.value;
        }
        return result;
    }

    #! Returns a contiguous slice of a hash-of-lists or hash-of-buffers column block
    /** @param data the column block
        @param start the zero-based first row
        @param count the number of rows

        @since %DataProvider 3.5
    */
    static hash<auto> sliceColumnBlock(hash<auto> data, int start, int count) {
        if (start < 0 || count < 0) {
            throw "PROCESSOR-SHAPE-ERROR", sprintf("column block slice expects non-negative start and count; got %d, %d",
                start, count);
        }
        hash<auto> result;
        foreach hash<auto> i in (data.pairIterator()) {
            switch (i.value.typeCode()) {
                case NT_BUFFER:
                    result{i.key} = i.value.view(start, count);
                    break;
                case NT_LIST:
                    result{i.key} = count ? i.value[start..(start + count - 1)] : ();
                    break;
                default:
                    result{i.key} = i.value;
                    break;
            }
        }
        return result;
    }

    #! Returns top-level column names from a shaped block
    /** @param data the shaped value
        @param shape the detected or negotiated shape

        @since %DataProvider 3.5
    */
    static list<string> getShapeColumnNames(auto data, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::DataFrameBlock:
                return data.columnNames();
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(data)) {
                    return data.columnNames();
                }
                return keys data;
            case DataProviderShape::HashOfLists:
                return keys data;
            case DataProviderShape::RowRecords:
                if (data.typeCode() == NT_HASH) {
                    return keys data;
                }
                break;
        }
        return ();
    }

    #! Returns one top-level column container from a shaped block
    /** @param data the shaped value
        @param shape the detected or negotiated shape
        @param field a top-level field name

        @return the column container, or @ref NOTHING if the field is not available

        @since %DataProvider 3.5
    */
    static *auto getShapeColumn(auto data, DataProviderShape shape, string field) {
        if (!AbstractDataProvider::isPlainFieldPath(field)) {
            return;
        }

        switch (shape) {
            case DataProviderShape::DataFrameBlock:
                return data.columnNames().contains(field) ? data.getColumn(field) : NOTHING;
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(data)) {
                    return data.columnNames().contains(field) ? data.getColumn(field) : NOTHING;
                }
                return data.hasKey(field) ? data{field} : NOTHING;
            case DataProviderShape::HashOfLists:
                return data.hasKey(field) ? data{field} : NOTHING;
            case DataProviderShape::RowRecords:
                if (data.typeCode() == NT_HASH && data.hasKey(field)) {
                    return data{field};
                }
                break;
        }
    }

    #! Converts a shaped column container to a list with one entry per row
    /** Scalar values are repeated for \a count rows.  List and dense buffer columns
        must match \a count.

        @param column the column container or scalar value
        @param count the expected row count
        @param field the field name for diagnostics

        @since %DataProvider 3.5
    */
    static list<auto> columnValuesToList(auto column, int count, string field) {
        switch (column.typeCode()) {
            case NT_BUFFER: {
                if (column.lsize() != count) {
                    throw "PROCESSOR-SHAPE-ERROR",
                        sprintf("field %y has %d values but the shaped block has %d rows",
                            field, column.lsize(), count);
                }
                return column.toList();
            }
            case NT_LIST:
                if (column.lsize() != count) {
                    throw "PROCESSOR-SHAPE-ERROR",
                        sprintf("field %y has %d values but the shaped block has %d rows",
                            field, column.lsize(), count);
                }
                return column;
        }
        return AbstractDataProcessor::repeatValue(column, count);
    }

    #! Converts a shaped column container to a list of floats
    /** @param column the column container or scalar value
        @param count the expected row count
        @param field the field name for diagnostics

        @since %DataProvider 3.5
    */
    static list<float> columnValuesToFloatList(auto column, int count, string field) {
        list<float> result;
        foreach auto value in (AbstractDataProcessor::columnValuesToList(column, count, field)) {
            push result, value.toFloat();
        }
        return result;
    }

    #! Selects row values from a list, dense buffer, or scalar column
    /** @param column the column container or scalar value
        @param selected_indices zero-based row indices to retain

        @since %DataProvider 3.5
    */
    static list<auto> selectColumnValues(auto column, list<int> selected_indices) {
        list<auto> values = column.typeCode() == NT_BUFFER ? column.toList() : column;
        list<auto> result;
        if (values.typeCode() != NT_LIST) {
            return AbstractDataProcessor::repeatValue(column, selected_indices.lsize());
        }
        foreach int index in (selected_indices) {
            push result, values[index];
        }
        return result;
    }

    #! Selects rows from a hash-of-lists or hash-of-buffers column block
    /** @param data the column block
        @param selected_indices zero-based row indices to retain

        @since %DataProvider 3.5
    */
    static hash<auto> selectColumnBlockRows(hash<auto> data, list<int> selected_indices) {
        hash<auto> result;
        foreach string name in (keys data) {
            result{name} = AbstractDataProcessor::selectColumnValues(data{name}, selected_indices);
        }
        return result;
    }

    #! Selects rows from a shaped block while preserving a bulk shape
    /** @param records the shaped value
        @param shape the detected or negotiated shape
        @param selected_indices zero-based row indices to retain

        @since %DataProvider 3.5
    */
    static auto selectShapeRows(auto records, DataProviderShape shape, list<int> selected_indices) {
        switch (shape) {
            case DataProviderShape::DataFrameBlock:
                return records.takeRows(selected_indices);
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(records)) {
                    return records.take(selected_indices);
                }
                return ColumnarResult::fromColumnHash(
                    AbstractDataProcessor::selectColumnBlockRows(records, selected_indices));
            case DataProviderShape::HashOfLists:
                return AbstractDataProcessor::selectColumnBlockRows(records, selected_indices);
            case DataProviderShape::RowRecords:
                break;
        }
        return records;
    }

    #! Appends columns to a shaped block while preserving the negotiated shape
    /** @param records the shaped value
        @param shape the detected or negotiated shape
        @param new_columns columns to append

        @since %DataProvider 3.5
    */
    static auto appendShapeColumns(auto records, DataProviderShape shape, hash<auto> new_columns) {
        switch (shape) {
            case DataProviderShape::DataFrameBlock: {
                auto result = records;
                foreach hash<auto> i in (new_columns.pairIterator()) {
                    result = result.withColumn(i.key, i.value);
                }
                return result;
            }
            case DataProviderShape::BufferColumns: {
                hash<auto> columns = AbstractDataProcessor::isColumnarResult(records)
                    ? records.toColumnHash()
                    : records + {};
                columns += new_columns;
                return ColumnarResult::fromColumnHash(columns);
            }
            case DataProviderShape::HashOfLists: {
                hash<auto> columns = records + {};
                columns += new_columns;
                return columns;
            }
            case DataProviderShape::RowRecords:
                break;
        }
        return records;
    }

    #! Returns a list containing \a count copies of \a value
    /** @param value the value to repeat
        @param count the number of values

        @since %DataProvider 3.5
    */
    static list<auto> repeatValue(auto value, int count) {
        list<auto> result;
        for (int i = 0; i < count; ++i) {
            push result, value;
        }
        return result;
    }

    #! Returns True if the value is a list of row-record hashes
    /** @param data the value to test

        @since %DataProvider 3.5
    */
    static bool isRecordList(auto data) {
        if (data.typeCode() != NT_LIST || !data) {
            return False;
        }
        return all $1.typeCode() == NT_HASH, data;
    }

    #! Detects the pipeline shape for a runtime value
    /** @param data the value to inspect

        @return the detected shape

        @since %DataProvider 3.5
    */
    static DataProviderShape detectShape(auto data) {
        if (AbstractDataProcessor::isDataFrameBlock(data)) {
            return DataProviderShape::DataFrameBlock;
        }
        if (AbstractDataProcessor::isBufferColumns(data)) {
            return DataProviderShape::BufferColumns;
        }
        if (AbstractDataProcessor::isHashOfLists(data)) {
            return DataProviderShape::HashOfLists;
        }
        return DataProviderShape::RowRecords;
    }

    #! Returns a human-readable name for a data provider shape
    /** @param shape the shape

        @since %DataProvider 3.5
    */
    static string shapeName(DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::RowRecords:
                return "RowRecords";
            case DataProviderShape::HashOfLists:
                return "HashOfLists";
            case DataProviderShape::BufferColumns:
                return "BufferColumns";
            case DataProviderShape::DataFrameBlock:
                return "DataFrameBlock";
        }
        return sprintf("unknown(%y)", shape);
    }

    #! Returns the number of logical records in the given shaped value
    /** @param data the shaped value
        @param shape optional shape; if omitted, the shape is detected from \a data

        @since %DataProvider 3.5
    */
    static int shapeRecordCount(auto data, *DataProviderShape shape) {
        DataProviderShape s = shape ?? AbstractDataProcessor::detectShape(data);
        return AbstractDataProcessor::validateShapeRecordCount(data, s);
    }

    #! Converts a shaped value into one or more values in another shape
    /** @param data the input value
        @param from_shape the input shape
        @param to_shape the requested output shape

        @return a list of converted values; row-record output may contain multiple records

        @throw PROCESSOR-SHAPE-ERROR the conversion is not supported

        @since %DataProvider 3.5
    */
    static list<auto> convertShape(auto data, DataProviderShape from_shape, DataProviderShape to_shape) {
        if (from_shape == to_shape) {
            if (from_shape == DataProviderShape::RowRecords && AbstractDataProcessor::isRecordList(data)) {
                return data;
            }
            return (data,);
        }

        if (from_shape == DataProviderShape::DataFrameBlock && to_shape == DataProviderShape::HashOfLists) {
            return (data.toColumnHash(),);
        }
        if (from_shape == DataProviderShape::DataFrameBlock && to_shape == DataProviderShape::BufferColumns) {
            return (data.toColumnarResult(),);
        }
        if (from_shape == DataProviderShape::DataFrameBlock && to_shape == DataProviderShape::RowRecords) {
            return data.toRecords();
        }
        if (from_shape == DataProviderShape::HashOfLists && to_shape == DataProviderShape::RowRecords) {
            return AbstractDataProcessor::hashListToRecords(data);
        }
        if (from_shape == DataProviderShape::RowRecords && to_shape == DataProviderShape::HashOfLists) {
            list<auto> records = AbstractDataProcessor::isRecordList(data) ? data : (data,);
            # records may have different fields; every column has one value for each record (qore#7933)
            return (AbstractDataProcessor::alignedRecordsToHashList(records),);
        }
        if (from_shape == DataProviderShape::HashOfLists && to_shape == DataProviderShape::DataFrameBlock) {
            return (AbstractDataProcessor::getDataFrameClass().newObject(data),);
        }
        if (from_shape == DataProviderShape::HashOfLists && to_shape == DataProviderShape::BufferColumns) {
            return (AbstractDataProcessor::getDataFrameClass().newObject(data).toColumnarResult(),);
        }
        if (from_shape == DataProviderShape::RowRecords && to_shape == DataProviderShape::DataFrameBlock) {
            list<auto> records = AbstractDataProcessor::isRecordList(data) ? data : (data,);
            return (AbstractDataProcessor::getDataFrameClass().newObject(records),);
        }
        if (from_shape == DataProviderShape::RowRecords && to_shape == DataProviderShape::BufferColumns) {
            list<auto> records = AbstractDataProcessor::isRecordList(data) ? data : (data,);
            return (AbstractDataProcessor::getDataFrameClass().newObject(records).toColumnarResult(),);
        }
        if (from_shape == DataProviderShape::BufferColumns && to_shape == DataProviderShape::HashOfLists) {
            if (AbstractDataProcessor::isColumnarResult(data)) {
                # toMaterializedColumnHash() reconstructs temporal columns as
                # list<date> directly from the columnar schema (the only place
                # the temporal type kind is preserved); bufferColumnsToHashList()
                # below sees plain lists for those columns and is a no-op on
                # them.  Non-temporal buffer columns still go through toList()
                # in bufferColumnsToHashList() — there's no schema-driven
                # reconstruction needed for them.
                return (AbstractDataProcessor::bufferColumnsToHashList(
                    data.toMaterializedColumnHash()),);
            }
            if (AbstractDataProcessor::isHashOfBuffers(data)) {
                # Loose hash-of-buffers input: no schema available, so this
                # path cannot reconstruct temporal columns.  Callers that need
                # date-typed output must supply a ColumnarResult.
                return (AbstractDataProcessor::bufferColumnsToHashList(data),);
            }
            return (data,);
        }
        if (from_shape == DataProviderShape::BufferColumns && to_shape == DataProviderShape::DataFrameBlock) {
            if (AbstractDataProcessor::isColumnarResult(data)) {
                return (AbstractDataProcessor::columnarResultToDataFrame(data),);
            }
            return (AbstractDataProcessor::getDataFrameClass().newObject(data),);
        }
        if (from_shape == DataProviderShape::BufferColumns && to_shape == DataProviderShape::RowRecords) {
            if (AbstractDataProcessor::isColumnarResult(data)) {
                return data.toRows();
            }
            if (AbstractDataProcessor::isHashOfBuffers(data)) {
                return AbstractDataProcessor::hashListToRecords(AbstractDataProcessor::bufferColumnsToHashList(data));
            }
            return AbstractDataProcessor::hashListToRecords(data);
        }

        throw "PROCESSOR-SHAPE-ERROR", sprintf("cannot convert DataProvider pipeline data from %s to %s",
            AbstractDataProcessor::shapeName(from_shape), AbstractDataProcessor::shapeName(to_shape));
    }

    #! Converts an optional hash-of-lists processor result to the negotiated output shape
    /** @param data optional hash-of-lists result
        @param to_shape requested output shape

        @return the result converted to \a to_shape, or @ref NOTHING if \a data is @ref NOTHING

        @since %DataProvider 3.5
    */
    static *auto convertHashListResultShape(*hash<auto> data, DataProviderShape to_shape) {
        if (!data) {
            return;
        }
        list<auto> converted = AbstractDataProcessor::convertShape(data, DataProviderShape::HashOfLists, to_shape);
        return to_shape == DataProviderShape::RowRecords ? converted : converted[0];
    }

    #! Emits an optional hash-of-lists result in the requested pipeline shape
    /** @param data optional hash-of-lists result
        @param to_shape requested output shape
        @param enqueue output callback

        @since %DataProvider 3.5
    */
    static emitHashListResultShape(*hash<auto> data, DataProviderShape to_shape, code enqueue) {
        *auto converted = AbstractDataProcessor::convertHashListResultShape(data, to_shape);
        if (!exists converted) {
            return;
        }
        if (to_shape == DataProviderShape::RowRecords) {
            map enqueue($1), converted;
            return;
        }
        enqueue(converted);
    }

    #! Emits an optional list of record hashes in the requested pipeline shape
    /** @param records optional list of records
        @param to_shape requested output shape
        @param enqueue output callback

        @since %DataProvider 3.5
    */
    static emitRecordListShape(*list<auto> records, DataProviderShape to_shape, code enqueue) {
        if (!records) {
            return;
        }
        if (to_shape == DataProviderShape::RowRecords) {
            map enqueue($1), records;
            return;
        }
        # records may have different fields; every column has one value for each record (qore#7933)
        AbstractDataProcessor::emitHashListResultShape(AbstractDataProcessor::alignedRecordsToHashList(records),
            to_shape, enqueue);
    }

    #! Returns the expected type of data to be submitted, if available
    /** This base class method returns @ref nothing; reimplement in subclasses to provide a type
    */
    private *AbstractDataProviderType getExpectedTypeImpl() {
    }

    #! Returns the type of data that will be returned, if available
    /** This base class method returns @ref nothing; reimplement in subclasses to provide a type
    */
    private *AbstractDataProviderType getReturnTypeImpl() {
    }

    #! This method is called for each pipeline element to permit flushing of any pending data at the end of processing
    /** @param enqueue a closure taking a single argument that enqueues the processed data for the next step in the
        pipeline; if no data should be processed onwards, do not call enqueue; if only one record should be processed
        onwards, then \a enqueue should be called only once; if multiple records are generated, then call it once for
        each generated record; prototype: @code{.py} code enqueue = sub (auto qdata) {} @endcode

        @note
        - The default implementation bridges to flushRecordsImpl() and enqueues any results; to submit pending data
          for processing by subsequent elements in the pipeline when pipeline processing is finished, either override
          this method and call enqueue, or override flushRecordsImpl() and return the pending records
        - No data should be cached or pending after this call; if the object requires closing or purging of internal
          state to make it reusable, it should be performed in this method
    */
    private flushImpl(code enqueue) {
        if (in_flush_dispatch) {
            # neither flushImpl nor flushRecordsImpl has been overridden; nothing to do
            return;
        }
        in_flush_dispatch = True;
        on_exit {
            in_flush_dispatch = False;
        }
        *list<auto> results = flushRecordsImpl();
        if (results) {
            map enqueue($1), results;
        }
    }

    #! Discards any pending buffered data when a pipeline aborts, fails, or is deleted before its run has ended
    /** The default implementation does nothing; subclasses that buffer output (such as bulk output operations)
        override this method to discard unwritten data.

        Restore running state to the last completed flush, or to the initial state before the first flush.
        If a later processor fails, a processor that has already completed its own flush keeps the state saved by
        that flush. Drop pending records, partial training data of the failed run, window sums and the shape of
        buffered output.
        Keep configuration, thread-local settings and previously fitted models. A completed update to an existing
        model can stand.
        The pipeline holds its lock during this call. Do not call the pipeline, emit output or raise an exception.

        @since %DataProvider 3.62
    */
    private discardPendingImpl() {
    }

    #! Submits the data for processing using the closure-based API
    /** @param enqueue a closure taking a single argument that enqueues the processed data for the next step in the
        pipeline; if no data should be processed onwards, do not call enqueue; if only one record should be processed
        onwards, then \a enqueue should be called only once; if multiple records are generated from the input data,
        then call it once for each generated record; prototype: @code{.py} code enqueue = sub (auto qdata) {} @endcode
        @param _data the data to process

        The default implementation bridges to the return-based API by calling processRecordImpl() and enqueuing
        any results.

        @note Subclasses that override submitImpl() do not need to override processRecordImpl() and vice versa.
        However, at least one of the two must be overridden, or a \c PROCESSOR-ERROR exception will be thrown at
        runtime due to infinite recursion detection.
    */
    private submitImpl(code enqueue, auto _data) {
        if (in_dispatch) {
            throw "PROCESSOR-ERROR", sprintf("%s: neither submitImpl() nor processRecordImpl() has been "
                "overridden; at least one must be implemented", self.className());
        }
        in_dispatch = True;
        on_exit {
            in_dispatch = False;
        }
        *auto result = processRecordImpl(_data);
        if (exists result) {
            if (result.typeCode() == NT_LIST) {
                map enqueue($1), result;
            } else {
                enqueue(result);
            }
        }
    }

    #! Returns @ref True if the data processor supports bulk operation
    /** @return @ref True if the data processor supports bulk operation

        The default implementation returns @ref True.

        @see @ref dataprovider_pipeline_bulk_processing
    */
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the input shapes supported by this processor
    /** The default implementation preserves existing row and bulk behavior.

        @since %DataProvider 3.5
    */
    private list<DataProviderShape> supportedInputShapesImpl() {
        return supportsBulkApiImpl()
            ? (DataProviderShape::HashOfLists, DataProviderShape::RowRecords)
            : (DataProviderShape::RowRecords,);
    }

    #! Returns the output shapes supported by this processor
    /** The default implementation preserves existing row and bulk behavior.

        @since %DataProvider 3.5
    */
    private list<DataProviderShape> supportedOutputShapesImpl() {
        return supportedInputShapesImpl();
    }

    #! Processes data in an explicitly negotiated shape
    /** The default implementation bridges shape-aware calls to the existing
        row-record and hash-of-lists APIs.

        @since %DataProvider 3.5
    */
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::RowRecords:
                return processRecordImpl(records);
            case DataProviderShape::HashOfLists:
            case DataProviderShape::BufferColumns: {
                *list<auto> results = submitAndCollect(records);
                if (!results) {
                    return;
                }
                if (results.size() == 1) {
                    return results[0];
                }
                return results;
            }
            case DataProviderShape::DataFrameBlock: {
                *hash<auto> bulk = processRecordsBulkImpl(records.toColumnHash());
                if (!bulk) {
                    return;
                }
                return AbstractDataProcessor::getDataFrameClass().newObject(bulk);
            }
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s cannot process unsupported data shape %s",
            self.className(), AbstractDataProcessor::shapeName(shape));
    }

    #! Processes a single record and returns the result
    /** @param record the input data to process

        @return the processed data, or @ref nothing if the record was filtered out

        The default implementation bridges to the closure-based API by wrapping submitImpl() with a
        capturing closure.

        @note Subclasses that override processRecordImpl() do not need to override submitImpl() and vice versa.
        However, at least one of the two must be overridden, or a \c PROCESSOR-ERROR exception will be thrown at
        runtime due to infinite recursion detection.

        @since %DataProvider 3.3
    */
    private *auto processRecordImpl(auto record) {
        if (in_dispatch) {
            throw "PROCESSOR-ERROR", sprintf("%s: neither submitImpl() nor processRecordImpl() has been "
                "overridden; at least one must be implemented", self.className());
        }
        in_dispatch = True;
        on_exit {
            in_dispatch = False;
        }
        *list<auto> results;
        code enqueue = sub (auto new_qdata) {
            push results, new_qdata;
        };
        submitImpl(enqueue, record);
        if (!results) {
            return;
        }
        if (results.lsize() == 1) {
            return results[0];
        }
        return results;
    }

    #! Processes a list of records and returns the results
    /** @param records a list of input records to process

        @return a list of processed records, or @ref nothing if all records were filtered out

        The default implementation iterates over each record and calls processRecordImpl().

        @since %DataProvider 3.3
    */
    private *list<auto> processRecordsImpl(list<auto> records) {
        *list<auto> results;
        foreach auto record in (records) {
            *auto result = processRecordImpl(record);
            if (exists result) {
                if (result.typeCode() == NT_LIST) {
                    results += result;
                } else {
                    push results, result;
                }
            }
        }
        return results;
    }

    #! Processes records in bulk (hash-of-lists) format and returns the results
    /** @param records a hash-of-lists representing bulk records

        @return a hash-of-lists of processed records, or @ref nothing if all records were filtered out

        The default implementation passes the hash-of-lists through processRecordImpl() as a single unit, which
        maintains backwards compatibility with processors that handle hash-of-lists directly in submitImpl().

        @since %DataProvider 3.3
    */
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        *auto result = processRecordImpl(records);
        if (!exists result) {
            return;
        }
        if (result.typeCode() == NT_HASH) {
            return result;
        }
        # if the result is not a hash, wrap it in a hash-of-lists
        if (result.typeCode() == NT_LIST) {
            # records may have different fields; every column has one value for each record (qore#7933)
            return AbstractDataProcessor::alignedRecordsToHashList(result);
        }
        return {"value": (result,)};
    }

    #! Flushes any pending data and returns the results
    /** @return a list of pending records, or @ref nothing if no pending data

        The default implementation bridges to the closure-based flushImpl() with a capturing closure.

        @since %DataProvider 3.3
    */
    private *list<auto> flushRecordsImpl() {
        if (in_flush_dispatch) {
            # neither flushImpl nor flushRecordsImpl has been overridden; nothing to do
            return;
        }
        in_flush_dispatch = True;
        on_exit {
            in_flush_dispatch = False;
        }
        *list<auto> results;
        code enqueue = sub (auto new_qdata) {
            push results, new_qdata;
        };
        flushImpl(enqueue);
        return results;
    }

    #! Returns the processor capability bitfield
    /** @return a bitfield of DPC_* constants describing the processor's capabilities

        The default implementation returns 0 (no declared capabilities).

        @since %DataProvider 3.3
    */
    private int getProcessorCapabilitiesImpl() {
        return 0;
    }
}
}
