# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file RestartableTransaction.qc Restart policy for recoverable database transactions

/* RestartableTransaction.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace SqlUtil {

#! PostgreSQL SQLSTATEs that require a complete transaction restart
/** \c 08007 (\c transaction_resolution_unknown) says that the outcome of the commit is unknown, so it allows a restart
    only of a transaction that can be executed again after it was committed (see @ref is_commit_outcome_unknown()).
*/
const PgsqlRestartTransactionCodes = {
    "08000": True,
    "08003": True,
    "08006": True,
    "08001": True,
    "08004": True,
    "08007": True,
    "08P01": True,
    "53300": True,  # too_many_connections
    "57P01": True,  # admin_shutdown
    "57P02": True,  # crash_shutdown
    "57P03": True,  # cannot_connect_now
};

#! PostgreSQL SQLSTATEs for transaction aborts that require a complete transaction restart
/** PostgreSQL rolls the entire transaction back for these and documents both as errors that the
    application should retry.  \c 40002 (\c transaction_integrity_constraint_violation) and
    \c 40003 (\c statement_completion_unknown) are deliberately excluded: the first reports a
    constraint violation that a replay would hit again, and the second leaves the outcome of the
    statement unknown, so neither may be replayed blindly.

    @since SqlUtil 3.2
*/
const PgsqlTransactionAbortCodes = {
    # serialization_failure
    "40001": True,
    # deadlock_detected
    "40P01": True,
};

#! MySQL error numbers for transaction aborts that require a complete transaction restart
/** @note InnoDB rolls the entire transaction back for \c ER_LOCK_DEADLOCK, but rolls back only the
    statement for \c ER_LOCK_WAIT_TIMEOUT; replaying the complete transaction body is correct for
    both only because the caller must roll the failed attempt back before asking for a restart
    decision.

    @since SqlUtil 3.2
*/
const MysqlTransactionAbortCodes = {
    # ER_LOCK_WAIT_TIMEOUT
    "1205": True,
    # ER_LOCK_DEADLOCK
    "1213": True,
};

#! MySQL error numbers for connection failures that require a complete transaction restart
/** @since SqlUtil 3.2
*/
const MysqlRestartTransactionCodes = {
    # CR_CONNECTION_ERROR
    "2002": True,
    # CR_CONN_HOST_ERROR
    "2003": True,
    # CR_SERVER_GONE_ERROR
    "2006": True,
    # CR_SERVER_LOST
    "2013": True,
};

#! Oracle error codes (the number of the \c ORA code) that require a complete transaction restart
/** The driver's \c DBI:ORACLE:TRANSACTION-ERROR, raised when the connection is lost in a transaction, also requires a
    restart.

    @since SqlUtil 3.11
*/
const OracleRestartTransactionCodes = {
    # your session has been killed (ex: during a RAC rolling patch)
    "00028": True,
    # deadlock detected while waiting for resource
    "00060": True,
    # not logged on
    "01012": True,
    # internal error. hostdef extension doesn't exist
    "01041": True,
    # immediate shutdown or close in progress
    "01089": True,
    # ORACLE instance terminated. Disconnection forced
    "01092": True,
    # exceeded maximum idle time
    "02396": True,
    # end-of-file on communication channel
    "03113": True,
    # not connected to ORACLE
    "03114": True,
    # connection lost contact
    "03135": True,
    # can't serialize access for this transaction
    "08177": True,
    # TNS:listener does not currently know of service requested in connect descriptor
    "12514": True,
    # TNS:listener does not currently know of instance requested in connect descriptor
    "12521": True,
    # TNS:listener: all appropriate instances are blocking new connections
    "12528": True,
    # TNS:connection closed
    "12537": True,
    # TNS:no listener
    "12541": True,
    # TNS:packet reader failure
    "12570": True,
    # TNS:packet writer failure
    "12571": True,
    # transparent application failover errors
    "25401": True,
    "25402": True,
    "25403": True,
    "25404": True,
    "25405": True,
    "25406": True,
    "25407": True,
    "25408": True,
    "25409": True,
};

#! Returns @ref True if the database may have committed the transaction although an exception was raised
/** If the connection is lost after a commit was sent and before its answer arrives, the outcome of the commit is
    unknown: the transaction can be committed or rolled back, and executing it again can write its data twice.

    @param ex the caught exception; all exceptions chained to it are checked, because a later exception (ex: of a
        rollback) can precede the one of the commit

    @return @ref True if an exception in the chain has the key \c commit_outcome_unknown set in its argument, with which
        a database driver marks this case, or is a PostgreSQL error with the SQLSTATE \c 08007
        (\c transaction_resolution_unknown); it never raises an exception, whatever the type of the arguments

    @note An exception of a driver that does not set the key cannot be recognized; see the documentation of the driver.

    @par Example
    @code{.py}
try {
    table.commit();
} catch (hash<ExceptionInfo> ex) {
    if (is_commit_outcome_unknown(ex)) {
        # find out if the data is in the database before the transaction is executed again
    }
    rethrow;
}
    @endcode

    @since SqlUtil 3.25
*/
public bool sub is_commit_outcome_unknown(hash<ExceptionInfo> ex) {
    while (True) {
        # the argument can have any type (qore#9047)
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        if (arg.commit_outcome_unknown.toBool()) {
            return True;
        }
        if (ex.err =~ /^DBI:PGSQL:/ && sqlutil_get_sql_state(ex) == "08007") {
            return True;
        }
        if (!(ex.next instanceof hash<ExceptionInfo>)) {
            return False;
        }
        ex = ex.next;
    }
}

#! Returns a diagnostic for a driver error requiring transaction restart
/** @param driver database driver name
    @param ex one exception in a caught exception chain
    @param restart_unknown_commit if @ref True, an exception after which the database may have committed the transaction
        is handled as any other one; if @ref False (the default), there is no diagnostic for it (see
        @ref is_commit_outcome_unknown())
    @return a language-independent diagnostic when the complete transaction
        may be restarted, otherwise @ref NOTHING

    A PostgreSQL login can be retried after a connection limit (\c 53300), shutdown (\c 57P01, \c 57P02)
    or startup (\c 57P03). A disabled database (\c 55000), a missing database, and authentication and access
    failures require intervention. The driver must provide the server's SQLSTATE in \c alterr.

    With every driver, an exception with the key \c transaction_lost set in its argument allows a restart: the
    connection was lost in the transaction.  A driver can set it, and the @ref Qore::SQL::Datasource "Datasource" and
    @ref Qore::SQL::DatasourcePool "DatasourcePool" classes set it in the \c DATASOURCE-TRANSACTION-LOST exceptions
    with which they refuse to go on with such a transaction.  The transaction must be rolled back before it is
    executed again.

    @note An exception before \a ex in the chain is not seen here; call @ref is_commit_outcome_unknown() with the
        exception that was caught, as @ref RestartableTransaction does.

    @since
    - SqlUtil 3.2
    - SqlUtil 3.25 added the \a restart_unknown_commit parameter, and has no diagnostic for an unknown outcome of a
      commit without it
    - SqlUtil 3.43 added the diagnostic for a transaction that was lost with its connection
*/
public *string sub get_restart_transaction_reason(string driver,
        hash<ExceptionInfo> ex, bool restart_unknown_commit = False) {
    if (!restart_unknown_commit && is_commit_outcome_unknown(ex)) {
        return NOTHING;
    }
    # the argument can have any type (qore#9047)
    if (get_exception_arg_hash(ex.arg).transaction_lost.toBool()) {
        return sprintf("the connection was lost in the transaction; it must be restarted: %s: %s", ex.err, ex.desc);
    }
    switch (driver) {
        case "oracle": {
            # the driver raises this error when the connection is lost in a
            # transaction (ex: the session was killed, as in a RAC rolling
            # patch, or the instance failed over); the driver has connected
            # again, but the transaction is lost and must be restarted
            if (ex.err == "DBI:ORACLE:TRANSACTION-ERROR") {
                return sprintf("Oracle connection lost in a transaction; the "
                    "transaction must be restarted: %s: %s", ex.err, ex.desc);
            }
            # the ORA code is matched in the description rather than in the
            # exception argument, because the driver reports it as "OCI-nnnnn"
            # in "alterr" and because errors raised outside the DBI layer
            # carry no argument hash at all; a code is matched only as a whole
            # number, and every code in the description is checked, as an
            # error can report its cause after its own code
            foreach string code in (ex.desc =~ x/ORA-(\d{5})\b/g) {
                if (!OracleRestartTransactionCodes{code}) {
                    continue;
                }
                if (code == "00060") {
                    return sprintf("Oracle deadlock (ORA-00060); the "
                        "transaction was rolled back and must be restarted: "
                        "%s: %s", ex.err, ex.desc);
                }
                if (code == "08177") {
                    return sprintf("Oracle serialization failure (ORA-08177); "
                        "the transaction must be restarted: %s: %s", ex.err,
                        ex.desc);
                }
                return sprintf("recoverable Oracle transaction error "
                    "ORA-%s: %s: %s", code, ex.err, ex.desc);
            }
            return NOTHING;
        }
        case "pgsql": {
            # ex.arg is of any type; the helper never raises (qore#9047)
            string sqlstate = ex.err =~ /^DBI:PGSQL:/ ? (sqlutil_get_sql_state(ex) ?? "") : "";
            if (ex.err == "DBI:PGSQL:ERROR"
                    && PgsqlTransactionAbortCodes{sqlstate}) {
                return sprintf("PostgreSQL aborted the transaction (SQLSTATE "
                    "%s); it must be restarted: %s: %s",
                    sqlstate, ex.err, ex.desc);
            }
            if (ex.err == "DBI:PGSQL:CONNECTION-ERROR"
                    || (ex.err == "DBI:PGSQL:ERROR"
                        && (PgsqlRestartTransactionCodes{sqlstate}
                            || (!sqlstate.val() && ex.desc =~ /Connection refused/)
                            || ((!sqlstate.val() || sqlstate == "25006") && ex.desc =~ /in a read-only transaction/)))) {
                return sprintf("recoverable PostgreSQL transaction error "
                    "(SQLSTATE %s): %s: %s",
                    sqlstate.val() ? sqlstate : "not available", ex.err, ex.desc);
            }
            return NOTHING;
        }
        case "mysql": {
            # the driver reports the MySQL error number in "alterr_code";
            # the SQLSTATE alone cannot classify these, as MySQL reports
            # ER_LOCK_WAIT_TIMEOUT with the generic SQLSTATE "HY000"
            # ex.arg is of any type; the helper never raises (qore#9047)
            string code = (sqlutil_get_vendor_error_code(ex) ?? "").toString();
            if (MysqlTransactionAbortCodes{code}) {
                return sprintf("MySQL aborted the transaction (error %s); it "
                    "must be restarted: %s: %s", code, ex.err, ex.desc);
            }
            if (MysqlRestartTransactionCodes{code}) {
                return sprintf("recoverable MySQL connection error (error "
                    "%s): %s: %s", code, ex.err, ex.desc);
            }
            return NOTHING;
        }
    }
    return NOTHING;
}

#! Implements a bounded restart policy for recoverable database transactions
/** The caller owns the transaction body and retries it only when
    restartTransaction() returns a diagnostic string.  The policy recognizes
        generic driver failover errors through
        @ref get_restart_transaction_reason() and
    datasource-pool failover/timeout errors.  It never retries an unrelated
    exception and never retries more than the configured maximum.

    @par Commits With an Unknown Outcome
    If the connection is lost while the answer to a commit is outstanding, the database may have committed the
    transaction, and a restart would execute it a second time (ex: insert the same rows twice).  The policy does not
    restart such a transaction, and the caller gets the original exception (see @ref is_commit_outcome_unknown()).
    Create the policy with \a restart_unknown_commit = @ref True only if the transaction has the same result when it
    is executed again after it was committed (ex: it only upserts rows with fixed keys and values).

    @par Example
    A restartable ingestion batch owns its transaction boundary and retries
    only a complete idempotent batch:
    @code{.py}
# the upserts have the same result when they are executed again after a commit
RestartableTransaction policy(table.getDriverName(), 5, 2s, 1, NOTHING, True);
while (True) {
    try {
        {
            on_error table.rollback();
            on_success table.commit();
            table.beginTransaction();
            map table.upsert($1), rows;
        }
        # only after the commit: otherwise the number of restarts after failed commits has no limit
        policy.reset();
        break;
    } catch (hash<ExceptionInfo> ex) {
        if (!policy.restartTransaction(ex)) {
            rethrow;
        }
    }
}
    @endcode

    @since SqlUtil 3.2
*/
public class RestartableTransaction {
    private {
        string driver;
        int count = 0;
        int max_retries;
        date retry_delay;
        int immediate_retries;
        *code<nothing(string)> log_callback;
        bool restart_unknown_commit;
    }

    #! Creates a bounded restart policy
    /** @param driver database driver name
        @param max_retries maximum recoverable retries
        @param retry_delay delay after the immediate retry allowance
        @param immediate_retries number of retries with no delay
        @param log optional diagnostic callback
        @param restart_unknown_commit if @ref True, the transaction is also
            restarted when the database may have committed it; use this only
            for a transaction that can be executed again after it was
            committed (see @ref is_commit_outcome_unknown())

        @throw RESTARTABLE-TRANSACTION-ARG-ERROR if the driver is empty or
            retry bounds are invalid

        @since SqlUtil 3.25 added the \a restart_unknown_commit parameter
    */
    constructor(string driver, int max_retries = 10,
            date retry_delay = 10s, int immediate_retries = 2,
            *code<nothing(string)> log, bool restart_unknown_commit = False) {
        if (!driver.val()) {
            throw "RESTARTABLE-TRANSACTION-ARG-ERROR",
                "driver must not be empty";
        }
        if (max_retries < 0 || max_retries > 1000) {
            throw "RESTARTABLE-TRANSACTION-ARG-ERROR",
                "max_retries must be between 0 and 1000";
        }
        if (retry_delay < 0s) {
            throw "RESTARTABLE-TRANSACTION-ARG-ERROR",
                "retry_delay must not be negative";
        }
        if (immediate_retries < 0 || immediate_retries > max_retries) {
            throw "RESTARTABLE-TRANSACTION-ARG-ERROR",
                "immediate_retries must be between 0 and max_retries";
        }
        self.driver = driver;
        self.max_retries = max_retries;
        self.retry_delay = retry_delay;
        self.immediate_retries = immediate_retries;
        log_callback = log;
        self.restart_unknown_commit = restart_unknown_commit;
    }

    #! Returns a restart diagnostic for a recoverable transaction exception
    /** @param original original exception chain
        @return a diagnostic when the caller may restart the complete
            transaction body, otherwise @ref NOTHING; also @ref NOTHING if
            the database may have committed the transaction, unless the policy
            was created with \a restart_unknown_commit = @ref True

        @note The caller must roll back failed attempts before calling this
            method, and must pass the exception that it caught with all
            exceptions chained to it.
    */
    *string restartTransaction(hash<ExceptionInfo> original) {
        *string reason = recoverableReason(original);
        if (!reason || count >= max_retries) {
            return NOTHING;
        }
        ++count;
        date delay = count > immediate_retries ? retry_delay : 0s;
        string diagnostic = sprintf(
            "transaction restart %d of %d%s: %s", count, max_retries,
            delay ? sprintf(" after %y", delay) : "", reason);
        if (log_callback) {
            log_callback(diagnostic);
        }
        if (delay) {
            sleep(delay);
        }
        return diagnostic;
    }

    #! Returns the number of restart decisions made
    /** @return number of recoverable retry decisions since construction or
            the last @ref reset()

        @since SqlUtil 3.2
    */
    int getCount() {
        return count;
    }

    #! Resets the policy after a successful transaction
    /** @since SqlUtil 3.2
    */
    reset() {
        count = 0;
    }

    private *string recoverableReason(hash<ExceptionInfo> original) {
        # checked in the whole chain first: another exception of the chain can allow a restart
        if (!restart_unknown_commit && is_commit_outcome_unknown(original)) {
            return NOTHING;
        }
        return sqlutil_restart_reason(driver, original);
    }
}

# The caller checks the whole chain for an unknown commit before looking for a retry reason.
*string sub sqlutil_restart_reason(string driver, hash<ExceptionInfo> original) {
    hash<ExceptionInfo> ex = original;
    while (True) {
        if (ex.err == "DATASOURCEPOOL-PROCESS-ERROR") {
            return "datasource pool server failover";
        }
        if (ex.err == "DATASOURCEPOOL-TIMEOUT") {
            return "datasource pool access timeout";
        }
        if (*string reason = get_restart_transaction_reason(driver, ex, True)) {
            return reason;
        }
        if (!(ex.next instanceof hash<ExceptionInfo>)) {
            return NOTHING;
        }
        ex = ex.next;
    }
}

#! Options for run_transaction()
public hashdecl TransactionRunOptions {
    #! Maximum restarts after the first attempt (0 through 1000), or NOTHING for no count limit
    *int max_retries = 10;
    #! Number of restarts with no delay
    int immediate_retries = 2;
    #! Delay in milliseconds after the immediate restarts
    int delay_ms = 10000;
    #! Stop starting attempts this many milliseconds after the first failure
    *int timeout_ms;
    #! Raise one alert after this many milliseconds of continuous failure
    *int alert_ms;
    #! Receives "alert" and then the terminal status, the restart count and elapsed milliseconds
    *code<nothing(string, int, int)> alert;
    #! Receives diagnostics for retries and the final outcome
    *code<nothing(string)> log;
    #! Omit descriptions from diagnostics. Arguments are never logged.
    bool code_only = False;
    #! Optional monotonic millisecond clock for deterministic tests, paired with wait_ms
    *code<int()> clock_ms;
    #! Optional wait that advances the test clock by the given milliseconds
    *code<nothing(int)> wait_ms;
}

#! Outcome of run_transaction()
public hashdecl TransactionOutcome {
    #! "success", "recovered", "given_up" or "unknown"
    string status;
    #! Value returned by the committed attempt
    auto value;
    #! Restarts actually begun
    int restarts = 0;
    #! Total time including the first attempt, in milliseconds
    int elapsed_ms = 0;
    #! Error codes of failed log or alert callbacks, in order
    list<string> hook_errors = ();
}

#! One invocation owns the retry budget and the alert, even when the options are shared
class TransactionRun {
    private {
        hash<TransactionRunOptions> opts;
        hash<TransactionOutcome> result = <TransactionOutcome>{"status": "success"};
        int started;
        *int failed;
        bool alerted = False;
    }

    constructor(hash<TransactionRunOptions> options) {
        opts = options;
        if ((exists opts.max_retries && (opts.max_retries < 0 || opts.max_retries > 1000))
                || opts.immediate_retries < 0 || opts.delay_ms < 0
                || (!exists opts.max_retries && !opts.delay_ms)
                || (exists opts.timeout_ms && opts.timeout_ms < 0)
                || (exists opts.alert_ms && opts.alert_ms < 0)
                || ((exists opts.clock_ms) != (exists opts.wait_ms))) {
            throw "SQLUTIL-TRANSACTION-OPTIONS", "invalid retry count, delay, timeout, alert or clock pair";
        }
        started = ticks();
    }

    private int ticks() {
        return opts.clock_ms ? opts.clock_ms() : clock_get_monotonic_us() / 1000;
    }

    private notify(code hook, list<auto> args) {
        try {
            call_function_args(hook, args);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            result.hook_errors += ex.err.toString();
        }
    }

    private report(string status, string phase, *hash<ExceptionInfo> ex) {
        result.elapsed_ms = ticks() - started;
        if (opts.log) {
            string msg = sprintf("transaction %s, phase %s, %d restarts, %d ms", status, phase,
                result.restarts, result.elapsed_ms);
            if (ex) {
                msg += ": " + ex.err.toString();
                if (!opts.code_only) {
                    msg += ": " + ex.desc.toString();
                }
            }
            notify(opts.log, (msg,));
        }
        if (alerted && status != "retry") {
            notify(opts.alert, (status, result.restarts, result.elapsed_ms));
        }
    }

    private checkAlert(int current) {
        if (!alerted && opts.alert && exists opts.alert_ms && current - failed >= opts.alert_ms) {
            alerted = True;
            notify(opts.alert, ("alert", result.restarts, current - started));
        }
    }

    private bool waitForRestart(string phase, hash<ExceptionInfo> ex) {
        int current = ticks();
        failed = failed ?? current;
        checkAlert(current);
        if (exists opts.max_retries && result.restarts >= opts.max_retries) {
            return False;
        }
        int ready = current + (result.restarts < opts.immediate_retries ? 0 : opts.delay_ms);
        report("retry", phase, ex);
        while (True) {
            current = ticks();
            checkAlert(current);
            current = ticks();
            int delay = ready - current;
            if (exists opts.timeout_ms) {
                int left = opts.timeout_ms - (current - failed);
                if (left <= 0) {
                    return False;
                }
                delay = min(delay, left);
            }
            if (delay <= 0) {
                return True;
            }
            if (!alerted && opts.alert && exists opts.alert_ms) {
                delay = min(delay, opts.alert_ms - (current - failed));
            }
            if (delay > 0) {
                if (opts.wait_ms) {
                    opts.wait_ms(delay);
                } else {
                    usleep(delay * 1000);
                }
            }
        }
    }

    hash<TransactionOutcome> run(AbstractDatasource ds, code body, *reference<*hash<TransactionOutcome>> outcome) {
        string driver = ds.getDriverName();
        while (True) {
            if (ds.currentThreadInTransaction() || (ds instanceof Datasource && cast<Datasource>(ds).getAutoCommit())) {
                throw "SQLUTIL-TRANSACTION-STATE", "run_transaction requires an idle connection without autocommit";
            }
            string phase = "begin";
            bool clean = False;
            auto value;
            try {
                on_error defer_thread_cancel(sub () {
                    if (ds.currentThreadInTransaction()) {
                        ds.rollback();
                    }
                    clean = !ds.currentThreadInTransaction();
                });
                ds.beginTransaction();
                phase = "body";
                value = body(ds);
                if (!ds.currentThreadInTransaction()) {
                    throw "SQLUTIL-TRANSACTION-STATE", "the body ended its transaction";
                }
                phase = "commit";
                ds.commit();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                    rethrow;
                }
                # A driver need not mark a lost commit reply. Only an explicit abort proves it safe to retry.
                bool aborted = driver == "pgsql" && ex.err == "DBI:PGSQL:ERROR"
                    && PgsqlTransactionAbortCodes{sqlutil_get_sql_state(ex) ?? ""};
                bool unknown = is_commit_outcome_unknown(ex) || (phase == "commit" && !aborted);
                if (clean && !unknown && ex.err != "SQLUTIL-TRANSACTION-STATE"
                        && sqlutil_restart_reason(driver, ex) && waitForRestart(phase, ex)) {
                    ++result.restarts;
                    continue;
                }
                result.status = unknown ? "unknown" : "given_up";
                if (clean) {
                    if (exists failed) {
                        checkAlert(ticks());
                    }
                    report(result.status, phase, ex);
                } else {
                    result.elapsed_ms = ticks() - started;
                }
                outcome = result;
                rethrow;
            }
            if (exists failed) {
                checkAlert(ticks());
                result.status = "recovered";
            }
            result.value = value;
            report(result.status, phase, NOTHING);
            outcome = result;
            return result;
        }
    }
}

#! Runs body(ds) as a transaction and returns the committed result
public hash<TransactionOutcome> sub run_transaction(AbstractDatasource ds, code body,
        hash<TransactionRunOptions> options = <TransactionRunOptions>{}, *reference<*hash<TransactionOutcome>> outcome) {
    TransactionRun run(options);
    return run.run(ds, body, \outcome);
}

} # namespace SqlUtil
