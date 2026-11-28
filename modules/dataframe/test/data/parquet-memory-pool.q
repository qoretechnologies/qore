#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# child script of parquet-memory-pool.qtest: writes, reads and round-trips data through Parquet and Arrow IPC with
# all the code paths that allocate from an Arrow memory pool (column writers with compression, dictionaries and
# statistics, the stored Arrow schema; page reads with decompression, projections and row groups; IPC writers and
# readers) and prints the results, then the backend of Arrow's default memory pool and the allocations made from the
# pool of each backend that the Arrow library supports while it ran

%new-style
%strict-args
%require-types
%enable-all-warnings

%requires dataframe

# the counters of the pools before any Arrow use
hash<string, hash<DataFrame::ArrowMemoryPoolInfo>> before;
foreach string backend in (DataFrame::DataFrame::getArrowMemoryBackends()) {
    before{backend} = DataFrame::DataFrame::getArrowMemoryPoolInfo(backend);
}

string path = ARGV[0] + "/pool.parquet";

list<hash<auto>> rows;
for (int i = 0; i < 200; ++i) {
    rows += {"id": i, "name": sprintf("name-%d", i % 7), "score": i * 1.5, "flag": (i % 3) == 0};
}
DataFrame::DataFrame df(rows);
df.writeParquet(path, <DataFrame::ParquetWriteOptions>{
    "compression": "snappy",
    "use_dictionary": True,
    "write_statistics": True,
    "write_page_index": True,
    "row_group_size": 50,
});

DataFrame::DataFrame whole = DataFrame::DataFrame::readParquet(path);
printf("whole: %d rows, score sum %n\n", whole.numRows(), foldl $1 + $2, whole.getColumn("score"));

DataFrame::DataFrame part = DataFrame::DataFrame::readParquet(path, <DataFrame::ParquetReadOptions>{
    "columns": ("name", "id"),
    "row_groups": (3, 1),
    "use_threads": False,
});
printf("part: %d rows, first id %d, columns %y\n", part.numRows(), part.getColumn("id")[0], part.columnNames());

# store_schema: the Arrow schema is written in the file's key-value metadata
string schema_path = ARGV[0] + "/pool-schema.parquet";
df.writeParquet(schema_path, <DataFrame::ParquetWriteOptions>{"store_schema": True, "compression": "zstd"});
DataFrame::DataFrame with_schema = DataFrame::DataFrame::readParquet(schema_path);
printf("schema: %d rows, dtypes %y\n", with_schema.numRows(), with_schema.dtypes());

DataFrame::DataFrame ipc = DataFrame::DataFrame::fromArrowIpc(whole.toArrowIpc());
printf("ipc: %d rows, last name %s\n", ipc.numRows(), ipc.getColumn("name")[ipc.numRows() - 1]);

# the backends, the default pool, and the allocations from each pool while the script ran
printf("backends: %s\n", DataFrame::DataFrame::getArrowMemoryBackends().join(","));
printf("default: %s\n", DataFrame::DataFrame::getArrowMemoryPoolInfo().backend);
foreach string backend in (keys before) {
    hash<DataFrame::ArrowMemoryPoolInfo> after = DataFrame::DataFrame::getArrowMemoryPoolInfo(backend);
    printf("pool %s: %d allocations, %d bytes\n", backend, after.num_allocations - before{backend}.num_allocations,
        after.total_bytes_allocated - before{backend}.total_bytes_allocated);
}

hash<DataFrame::ArrowMemoryPoolInfo> system = DataFrame::DataFrame::getArrowMemoryPoolInfo("system");
printf("system pool: %s, 0 <= bytes in use <= bytes in total: %y\n", system.backend,
    system.bytes_allocated >= 0 && system.bytes_allocated <= system.total_bytes_allocated);
try {
    hash<DataFrame::ArrowMemoryPoolInfo> unsupported =
        DataFrame::DataFrame::getArrowMemoryPoolInfo("no-such-allocator");
    printf("unsupported backend: no exception, backend %y\n", unsupported.backend);
} catch (hash<ExceptionInfo> ex) {
    printf("unsupported backend: %s: %s\n", ex.err, ex.desc);
}
