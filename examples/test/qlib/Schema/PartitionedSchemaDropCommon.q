# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o., all rights reserved
# The shared code of PartitionedSchemaDrop.qtest and PartitionedSchemaDropSchema.qtest, which are split so that each
# stays within the time limit of a test when the storage of the PostgreSQL server is slow: each commits a drop of
# thousands of partitions a partition per transaction, and every commit waits for a WAL flush (issue #8549)

#! A datasource that counts its commits, so a test sees how many transactions a drop used
class CountingDatasource inherits Datasource {
    public {
        #! the number of commits since the datasource was created
        int commits = 0;
    }

    constructor(string connstr) : Datasource(connstr) {
    }

    commit() {
        ++commits;
        Datasource::commit();
    }
}

#! The base class of the tests of dropping partitioned PostgreSQL tables
/** Dropping a partitioned table takes a lock on every partition and on each partition's indexes and TOAST relations
    in one transaction; a schema dropped in one transaction holds the locks of all its tables.  With more partitions
    than the lock table (max_locks_per_transaction times the number of connections) holds, the drop failed with
    "out of shared memory".  Where the server's lock table can be exceeded with at most MaxPartitions partitions
    (by a conservative count, the default PostgreSQL configuration needs about 3250), the partitions are sized from
    the server's own limits and a drop in one transaction is shown to fail; on a server with a larger lock table, the
    drops are checked with SmallPartitions partitions per table by the number of statements and transactions they
    use.
*/
class PartitionedDropTestBase inherits QUnit::Test {
    public {
        #! the locks a drop in one transaction is assumed to take for each partition of the test tables
        /** A deliberately low bound: a partition takes about 5.5 (its table and primary key index, and its row type,
            array type and constraint), so the partitions sized from it exceed the lock table by a wide margin
        */
        const RelationsPerPartition = 4;

        #! partitions created per transaction during setup, well within the lock table
        const CreateBatch = 100;

        #! the most partitions a case creates to exceed the lock table
        /** Above this, the lock table of the server is too large to exceed in the test's time; the default
            PostgreSQL configuration (64 locks per transaction for 100 connections and its background processes)
            needs about 2950 (PostgreSQL 17) to 3250 (PostgreSQL 18) partitions
        */
        const MaxPartitions = 3500;

        #! the partitions of a table when the lock table is too large to exceed
        const SmallPartitions = 20;
    }

    private:internal {
        #! the suite name of the run's PostgreSQL schema
        string suite;
    }

    #! Creates the test with the suite name of its run's PostgreSQL schema
    constructor(string name, string suite) : Test(name, "1.0", \ARGV) {
        self.suite = suite;
    }

    #! Returns a datasource of the run's PostgreSQL schema, or skips the test
    private CountingDatasource datasource() {
%ifdef NO_PGSQL
        testSkip("pgsql module unavailable");
%endif
        if (!ENV.QORE_DB_CONNSTR_PGSQL) {
            testSkip("QORE_DB_CONNSTR_PGSQL is not set");
        }
        PgsqlRunSchema::setup(ENV.QORE_DB_CONNSTR_PGSQL, suite);
        CountingDatasource ds(PgsqlRunSchema::getConnectionString(ENV.QORE_DB_CONNSTR_PGSQL));
        ds.open();
        return ds;
    }

    #! Returns the number of partitions that exceed the lock table in one transaction
    /** @return the number of partitions, or NOTHING if that is more than MaxPartitions
    */
    private static *int partitionsAboveBudget(AbstractDatasource ds) {
        int budget = lockBudget(ds);
        # a drop in one transaction locks RelationsPerPartition relations of every partition
        int partitions = budget / RelationsPerPartition + budget / 8;
        if (partitions > MaxPartitions) {
            printf("the lock table holds %d locks; %d partitions would exceed it, more than the %d the test creates: "
                "the drops are checked without exceeding it\n", budget, partitions, MaxPartitions);
            return;
        }
        return partitions;
    }

    #! Returns the number of locks the server's lock table holds for all connections
    /** The server sizes it as max_locks_per_transaction times its backends and prepared transactions: the
        connections, the autovacuum workers (their slots from PostgreSQL 18) and their launcher, the background
        workers and the WAL senders
    */
    private static int lockBudget(AbstractDatasource ds) {
        hash<auto> h = ds.selectRow("select current_setting('max_locks_per_transaction')::int * "
            "(current_setting('max_connections')::int "
            "+ coalesce(current_setting('autovacuum_worker_slots', true), "
            "current_setting('autovacuum_max_workers'))::int + 1 "
            "+ current_setting('max_worker_processes')::int + current_setting('max_wal_senders')::int "
            "+ current_setting('max_prepared_transactions')::int) as budget");
        return h.budget;
    }

    #! Creates a range-partitioned table with the given number of daily partitions, committing in batches
    private static createPartitionedTable(AbstractDatasource ds, string name, int partitions) {
        on_error ds.rollback();
        ds.execRaw(sprintf("create table %s (id int not null, d date not null, v varchar(100), "
            "primary key (id, d)) partition by range (d)", name));
        date start = 2020-01-01;
        for (int i = 0; i < partitions; ++i) {
            date from = start + days(i);
            ds.execRaw(sprintf("create table %s_p%d partition of %s for values from ('%s') to ('%s')", name, i, name,
                from.format("YYYY-MM-DD"), (from + days(1)).format("YYYY-MM-DD")));
            if (!((i + 1) % CreateBatch)) {
                ds.commit();
            }
        }
        ds.commit();
    }

    #! Drops the given tables if they exist, one statement per transaction, so that a failed case leaves nothing
    private static cleanup(AbstractDatasource ds, list<string> names) {
        foreach string name in (names) {
            try {
                ds.rollback();
                if (tableExists(ds, name)) {
                    (new Table(ds, name)).dropCommit({"cascade": True});
                }
            } catch (hash<ExceptionInfo> ex) {
                ds.rollback();
                printf("cleanup of %s: %s: %s\n", name, ex.err, ex.desc);
            }
        }
    }

    #! Returns True if the table exists in the run's schema
    private static bool tableExists(AbstractDatasource ds, string name) {
        return ds.selectRow("select pg_catalog.to_regclass(%v) is not null as found", name).found;
    }
}
