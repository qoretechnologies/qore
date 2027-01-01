# Plugin Types and Dense Data

**Status:** Implemented on `feature/5164_jit`.

This document records the implemented plugin-type and dense-data support in
Qore. It replaces the exploratory pending design note and is the checklist to
use when adapting external binary modules.

## Goals

The implementation makes typed columnar data a first-class runtime shape:

- `buffer<T>` stores primitive arrays without per-element boxing.
- `Qore::SQL::ColumnarResult` carries ordered typed SQL/data blocks.
- C++ modules can register plugin types and plugin operations with runtime,
  IR, JIT, AOT, QORD, reflection, diagnostics, and optional LLVM hooks.
- The `dataframe` module registers DataFrame and RowMask plugin operations for
  native subscript, comparison, and mask-composition syntax.
- DataProvider pipelines negotiate `RowRecords`, `HashOfLists`,
  `BufferColumns`, and `DataFrameBlock` shapes and keep data columnar through
  compatible processors.

The design is deliberately conservative: unsupported operations fall back to
row or hash/list semantics with the same result shape when possible instead of
weakening type safety.

## Implemented Runtime Features

### `buffer<T>`

`buffer<T>` is a built-in complex type for dense primitive data. The supported
storage element names are:

- `int8`, `int16`, `int32`, `int64`
- `float32`, `float64`
- `bool`
- `string`
- `decimal128`

Narrow integer and floating storage types are not general scalar local-variable
types. Reading an element widens to Qore `int`, `float`, `bool`, or `string`.
`buffer<T>` intentionally remains a dense primitive-vector type. Nested arrays,
structs, maps, and dictionary-like columns are represented by recursive
`ColumnarResult` schema metadata and list/hash values, with Arrow/Parquet
round-trips preserving the logical schema.

Implemented APIs include list construction, `sized()` and `filled()`
factories, typed indexing and assignment, slicing, zero-copy views, iteration,
numeric reductions, QORD serialization, numeric/bool/string comparisons, and
numeric elementwise arithmetic operators in AST, IR, and JIT execution paths.

### Plugin-Type ABI

The public plugin-type ABI is defined by `include/qore/QorePluginType.h`.
Modules register descriptors during module initialization with
`qore_register_plugin_types_v1()`, using the runtime-owned
`QoreModuleInitContext::plugin_module_handle`.

Implemented infrastructure includes:

- descriptor validation with structured diagnostics and section references
- staged all-or-nothing registration with rollback on module-init failure
- process-global plugin registry and Qore-side `Qore::Reflection::PluginRegistry`
- runtime helper dispatch for value/list helper ABIs
- dense-buffer helper dispatch for raw numeric buffer helpers
- reflected operation metadata for accepted LLVM codegen hooks and registered
  lowering callbacks, so descriptor linters can verify optimization coverage
- `PLUGIN_IMPORTS`, `PLUGIN_TYPE_REGISTRY`, and `PLUGIN_HELPER_REFS` QORD sections
- serialized plugin value instances through `VT_PLUGIN_INSTANCE`
- Program-local plugin fallback-site diagnostics
- `QORE_PLUGIN_REGISTER_TRACE`, `QORE_PLUGIN_DISPATCH_TRACE`,
  `QORE_PLUGIN_VERIFY`, `QORE_PLUGIN_VERIFY_TRACE`,
  `QORE_PLUGIN_CROSS_TYPE_TRACE`, and `QORE_PLUGIN_QORD_TRACE`
- `examples/plugins/sample-buffer/`
- `examples/plugins/qore-plugin-lint`
- `tools/plugin-type-verify.sh`

### IR, JIT, AOT, and LLVM Hooks

Plugin dispatch is represented by built-in plugin-dispatch IR opcodes carrying
registered operation descriptors, not by externally allocated opcode IDs. This
keeps the binary opcode range stable while allowing modules to participate in
typed lowering and execution.

Implemented execution-tier support includes:

- IR builder, printer, verifier, interpreter, and JIT plumbing
- canonical plugin operation signature hashes
- helper ABI verification and helper return-type verification
- `ReturnsLhs` / `ReturnsRhs` alias-contract verification
- plugin value type profiling and profiled plugin type guards
- optional `QorePluginLLVM.h` codegen extension callbacks
- plugin lowering callbacks invoked before built-in expression lowering
- conservative fast-math gating through both operation metadata and the
  Program-level `%fp-fast-math` parse option

An operation is resolved at parse time, and lowered to a plugin-dispatch
opcode, only when the operand types match the operation's types for every
value.  When they can hold a value of the operation's types only for some of
their values (an or-nothing type, a union type that includes the plugin's
type, `auto`, or no type), `qore_plugin_operation_may_apply()` reports it, and
a comparison operator (`==`, `!=`, `<`, `<=`, `>`, `>=`) dispatches at runtime
as the AST operator does: its parse type is `auto` rather than `bool`, and
the lowering gives it a plugin comparison opcode (`EqPlugin` ... `GePlugin`)
instead of the dynamic comparison (`EqAny` ... `GeAny`).  The IR interpreter
evaluates it with `QoreIRInterpreter::evalPluginComparison()`; JIT and AOT code
compare ints and floats natively and call `qore_rt_plugin_comparison_op()`
otherwise; its result is never a native boolean, and the scalar
comparison specializations and fusions do not apply to it.  Plugin
comparisons are written to qmods as they are.  A switch case with an operator
compares without plugins, as the AST's `CaseNodeWithOperator` does.
Comparisons whose operands cannot hold a plugin value are lowered and compiled
as without plugins (qore#5911).

## DataFrame and DataProvider Integration

The dataframe module keeps the public DataFrame class/private-data ownership
model and registers the class as a plugin type. The module registers plugin
operations for:

- `df["column"]`
- `df[row]`
- `df[start..stop]`
- `df[row_mask]`
- `df.column("name")` comparison predicates
- RowMask `&`, `|`, `^`, and `~`

DataProvider shape negotiation is implemented in `qlib/DataProvider`:

- `RowRecords`: one record hash at a time
- `HashOfLists`: bulk record blocks in existing hash-of-lists form
- `BufferColumns`: `Qore::SQL::ColumnarResult` or hash-of-buffers blocks
- `DataFrameBlock`: dataframe module `DataFrame` objects

Implemented shape-aware processors include filter, group-by, select-fields,
remove-fields, record-limit, set-fields, search-replace, running analytics,
correlation, cross-correlation, and DataProviderML processors.
Analytics processors preserve `DataFrameBlock` and `BufferColumns` event
blocks for rectangular output, including flush-time output from partial
windows. DataProviderML processors use the same shape negotiation for bulk
outputs where the processor result is rectangular; processor-specific
multi-output or model/API responses can still choose row/hash compatibility
when that is the natural result shape.

`QoreFilterRecordsProcessor` compiles supported expressions directly to
DataFrame RowMask or dense `ColumnarResult` masks:

- scalar comparisons: `==`, `!=`, `<`, `<=`, `>`, `>=`
- computed scalar comparisons over top-level fields, including arithmetic
  expressions such as `@amount * 1.2 >= 100`, `lwr(@status) == "active"`, and
  `coalesce(@override, @value) > 0`
- scalar function calls over top-level fields, including numeric functions
  such as `round(@amount * 1.2)`, `floor(@score / 10)`, `ceil(@amount / 100)`,
  and `abs(@target - @amount)`, string functions such as `trim(@name)`,
  `concat(trim(@name), ":", lwr(@status))`, and `nullif(@status, "inactive")`,
  and date-part functions such as `get_year(@created)` and `get_month(@created)`
- row-independent scalar expressions on comparison sides, including date
  arithmetic such as `@created >= 2026-04-01T00:00:00Z - days(60)`
- expression-to-expression comparisons over top-level fields, including
  field-to-field predicates such as `@amount >= @target` and computed
  predicates such as `@amount + @tax >= @limit`
- bare truthy field expressions such as `@flag`
- `between`
- `inRange` with inclusive lower and exclusive upper bounds
- `in`
- `not in`
- null checks
- string predicates: `contains`, `starts-with`, `ends-with`, including legacy
  bool ignore-case handling and ICU-backed locale options such as
  `{"locale": "tr-TR"}` or `{"locale": "en-US", "strength": "primary"}`
- BufferColumns `like`, `=~`, and `!~` pattern predicates
- `&&`, `||`, and `!`

Unsupported expressions fall back to generic row evaluation and rebuild the
negotiated output shape where possible.

## DBI and Module Support Matrix

All drivers can use libqore's compatibility fallback for
`Datasource::selectColumnar()` and `SQLStatement::fetchColumnar()` when the
driver does not provide native methods. Native methods are still preferred:
they avoid per-row hash allocation and provide the fastest SQL-read path for
DataFrame/DataProvider workloads.

| Module | Native `selectColumnar()` | Native `fetchColumnar()` | Native dense buffers | Notes |
|--------|---------------------------|--------------------------|----------------------|-------|
| core DBI fallback | compatibility | compatibility | conversion only | Functional baseline for all drivers. |
| `module-pgsql` | yes | yes | yes for boolean, integer, floating-point, string-like, safe `NUMERIC(p,s)`, date/time, and interval columns | Native PostgreSQL columnar fetch builds packed bool, int16/int32/int64, float32/float64, string, decimal128, and microsecond temporal buffers where metadata is safe and is the primary benchmarked native path. |
| `module-mysql` | yes | yes | yes for integer, floating-point, safe `DECIMAL(p,s)` / `NUMERIC(p,s)`, and date/time columns | Native MySQL columnar fetch builds packed int64, float64, and decimal128 buffers where safe; list-backed date/time columns with safe metadata are normalized to microsecond temporal buffers by libqore; binary, text shapes not exposed as typed strings, and oversized numeric columns use the standard columnar conversion path. |
| `module-oracle` | yes | yes | yes for integer, floating-point, safe `NUMBER(precision,scale)`, and date/time columns | Native OCI columnar fetch builds packed buffers where safe, including decimal128 for fitting `NUMBER` metadata; list-backed date/time columns with safe metadata are normalized to microsecond temporal buffers by libqore; unconstrained numeric, string, binary, and object columns use the standard columnar conversion path. |
| `module-odbc` | yes | yes | yes for integer, floating-point, safe `SQL_NUMERIC` / `SQL_DECIMAL`, and date/time columns | Native ODBC columnar fetch builds packed int64, float64, and decimal128 buffers where driver metadata is safe; list-backed date/time columns with safe metadata are normalized to microsecond temporal buffers by libqore; text, binary, and unsupported driver-specific columns use the standard columnar conversion path. |
| `module-sqlite3` | yes | yes | yes for homogeneous runtime integer and floating-point columns | Native SQLite columnar fetch builds packed buffers for columns whose non-null row values keep a consistent numeric storage class; mixed-type, text, blob, and all-null columns use the standard columnar conversion path. |
| `module-sybase` / freetds | yes | yes | yes for integer, floating-point, safe `DECIMAL(p,s)` / `NUMERIC(p,s)`, and date/time columns | Native Sybase/FreeTDS columnar fetch builds packed int64, float64, and decimal128 buffers where safe; list-backed date/time columns with safe metadata are normalized to microsecond temporal buffers by libqore; string, binary, and unsupported numeric shapes use the standard columnar conversion path. |
| `module-jni` / JDBC | yes | yes | yes for JDBC fixed-width numeric, boolean, string, decimal128, and date/timestamp columns | JDBC date/timestamp columns keep logical schema metadata and use microsecond temporal buffers when linked with Qore dense temporal support. Builds remain compatible with qore develop through CMake feature probes. |

When applying this work to external modules, check:

1. CMake feature detection for the columnar DBI API.
2. Driver capability flags, especially `DBI_CAP_HAS_COLUMNAR_SELECT`.
3. Native `Datasource::selectColumnar()` support.
4. Native `SQLStatement::fetchColumnar()` support.
5. Null handling and column metadata preservation.
6. Direct dense buffer construction for numeric, boolean, and string columns where the
   driver API exposes typed storage.
7. Release notes and module docs describing native vs fallback behavior.
8. Tests for empty results, null columns, partial fetches, and fallback
   behavior.

## Deferred Dense Types

The following are intentionally deferred API work, not partially implemented
features:

| Feature | Status | Rationale |
|---------|--------|-----------|
| `buffer<string>` / `buffer<*string>` | implemented | Uses one storage in `QoreBufferNode`: a header, one entry (the position of the record) for each element, the records (length and UTF-8 bytes) and spare room, with an optional validity bitmap. An element is assigned by adding a record; when there is no room, or when more than half of the storage, without its spare room, is not used any more, the storage is built anew with room for as much again. |
| `buffer<decimal128>` | implemented | Uses fixed-width signed decimal128 storage with precision/scale metadata and overflow checks; Arrow IPC and Parquet import/export can reuse the fixed-width value buffer when precision and scale metadata match. |
| nested buffers / array columns | implemented through recursive column schemas | Nested Arrow/Parquet columns keep recursive schema metadata and reuse immutable Arrow chunked arrays for round trips; direct `buffer<list<...>>` syntax is intentionally outside the primitive `buffer<T>` contract. |
| GPU/device buffers | implemented as provider-owned external storage | `QoreBufferNode` exposes provider-neutral device descriptors, explicit copy-to-host callbacks, Qore storage-inspection methods, and detach-on-write semantics. |
| native JDBC packed buffers | implemented for host buffers | module-jni constructs packed Qore buffers for fixed-width numeric, boolean, string, and decimal128 columns and uses Java-side primitive-array batch extraction when built with the new qore feature probes; unsupported shapes fall back to typed getter conversion. |
| Parquet predicate read filters | implemented | `DataFrame::readParquet()` accepts ANDed `filters` option hashes. Primitive, decimal128, and logical timestamp/date equality/range/null predicates use Parquet row-group statistics where safe, projected reads decode filter-only columns as needed, and every filter is applied exactly after reading so unsupported pushdown forms remain correct. |

Short-term mappings remain:

- SQL string/text columns use `buffer<string>` or `buffer<*string>` when columnar metadata or inferred values identify
  a string column.
- SQL date/time and interval values use `buffer<int64>` or `buffer<*int64>`
  in `ColumnarResult` when columnar metadata or inferred values identify a
  temporal column. Schema metadata marks the logical kind as `date`,
  `timestamp`, or `duration`, stores microsecond time units, and row/list
  materialization restores Qore `date` values. Arrow IPC and Parquet can reuse
  the value buffer directly for microsecond timestamp and duration arrays, and
  the Arrow C Data bridge maps the same schemas to zero-copy `buffer<int64>`
  top-level columns when host memory is available.
- SQL `NUMERIC` / `DECIMAL` values use `buffer<decimal128>` when precision and
  scale fit the fixed-width decimal representation; otherwise they use
  `list<number>` with decimal schema metadata.

## Performance and Optimization Status

The implemented hot paths are:

- typed DataFrame construction
- direct `ColumnarResult` to/from DataFrame conversion
- dense boolean mask filtering
- RowMask predicate composition
- direct LLVM helper callbacks for DataFrame plugin operators used by column,
  row, row-mask subscript, ColumnRef comparisons, and RowMask mask composition
  in JIT/AOT-generated code
- horizontal concat
- DataProvider filter/group/projection/limit/set/search-replace shape
  preservation
- DPQL/DataProvider dense-mask lowering for top-level and computed value
  expressions, including scalar comparisons, expression-to-expression
  comparisons, structured strict equality/inequality, truthiness, null checks,
  scalar numeric, string, null-handling, date-part, and row-independent date
  arithmetic expressions, `between`, `inRange`, `in` / `notIn`, string
  predicates, LIKE, and regular expression predicates; the dense-mask path also covers `containsAny`,
  `listContains`, `listContainsAny`, list index/slice accessors, hash key
  accessors, and structured ternary expressions where the same generic
  expression semantics can be preserved without row materialization
- shaped DataProvider analytics outputs for the full
  `AbstractAnalyticsProcessor` family, including running statistics, moving
  average, trend, anomaly, percentile, histogram, rate-of-change, EWMA control
  chart, and seasonality processors
- selected-column DataProvider analytics, correlation, and cross-correlation
  processing for DataFrame and BufferColumns inputs, avoiding whole-block
  hash-of-lists materialization when configured fields are top-level columns
- native DataFrame group-by aggregates for simple `count`, `sum`, `avg`,
  `min`, and `max` specifications, with `avg(field)` lowered to DataFrame
  `mean` and deferred single-block aggregation that deopts safely when mixed or
  additional input arrives
- native columnar SQL reads for PostgreSQL, MySQL, Oracle, ODBC, SQLite,
  Sybase/FreeTDS, and JDBC
- SqlUtil/BulkSqlUtil-backed DataFrame SQL writes

The benchmark suite lives under `bench/`. On the measured local setup with a
native PostgreSQL columnar driver, Qore was faster than pandas for the included
typed column construction, filtering, aggregation, join, value-counting,
missing-data cleanup, reshape, Arrow/Parquet roundtrip, SQL read/write,
DataProvider pipeline, and ML analytics cases.

Further optimization work should require both a correctness test and a
benchmark showing that the added specialization pays for itself. Good future
targets are:

- more DPQL expression forms lowered to dense masks when they can preserve
  generic expression semantics without hidden row materialization; conditional,
  list/hash accessor, and list-membership forms are covered, so future work
  should focus on less common expression families with measured workloads
- additional type-specific DBI dense mappings, such as driver-native
  high-precision numeric representations where they can be exposed without
  lossy conversion
- more direct Arrow C Data consumers in binary modules that need libqore-level
  columnar interchange without linking against Arrow C++; module-grpc already
  uses this bridge when built against a qore runtime that exports it
- broader benchmark-driven native codegen callbacks for module-owned dense
  kernels whose work can be inlined or vectorized instead of delegated to a
  helper function

## Documentation and Verification Checklist

Before committing changes in this area:

1. Update `doxygen/lang/224_plugin_types.dox.tmpl` for language/API behavior.
2. Update `doxygen/lang/150_container_data_types.dox.tmpl` for
   `ColumnarResult` / dense container behavior.
3. Update `modules/dataframe/docs/mainpage.dox.tmpl` for DataFrame user API
   behavior.
4. Update `doxygen/lang/900_release_notes.dox.tmpl`.
5. Add or update tests in `modules/dataframe/test/dataframe.qtest`,
   `examples/test/qlib/DataProvider/`, or DBI module tests.
6. Run `cmake --build <build-dir> --target plugin-type-verify-dataframe` for
   the in-tree dataframe consumer. For other plugin consumers, run
   `tools/plugin-type-verify.sh --module <name> --qtest <consumer.qtest>`.
   Use `--strict-lint` for CI checks and `--require-llvm` only when every
   registered operation is expected to provide an accepted LLVM hook.
7. Run targeted docs builds with `docs-lang-final-fast` and affected module
   doc targets.
8. Run targeted qtests in AST/IR/JIT/tiered modes when parser, type, IR, or
   plugin dispatch behavior changes.
9. Run the dataframe benchmark suite when claiming performance improvements.

## Public Compatibility Rules

- Plugin descriptors are ABI contracts once external modules ship against them.
- Omitted semantic metadata means conservative behavior.
- Algebraic metadata such as purity, commutativity, associativity, alias
  contracts, and floating-point reassociation must not be used for rewrites
  unless the operation descriptor explicitly opts in.
- Plugin imports in QORD artifacts are hard requirements. A missing plugin
  import is not a soft optimization fallback.
- LLVM codegen extensions are opt-in and tied to the libqore LLVM major
  version. Runtime-helper fallback should remain available unless the module
  deliberately marks the LLVM extension as required.
- LLVM codegen extensions are used only by the JIT. Their code can name symbols
  of the plugin module, which the JIT resolves in the process but which AOT code
  (a qcc executable or `.qmod`) cannot link: the module is loaded at run time
  (qore#6130). AOT code calls the registered runtime helper of a unary, binary
  or subscript value operation that has an extension through a pointer that
  the call site resolves on its first call from the operation's module-local
  reference (`qore_rt_plugin_operation_helper_aot()`) and caches, and
  dispatches any other operation generically.
- Process-global plugin operation ids are assigned when plugin modules are
  loaded, so they depend on the load order and are never embedded in AOT code
  (qore#6136). AOT code names an operation by its module-local reference: the
  module name, the plugin-local operation id and the canonical signature hash
  it was compiled for. A generic dispatch site resolves the process-global id
  on its first call (`qore_rt_plugin_operation_id_aot()`) and caches it. A
  module that is not loaded, a missing operation or a changed signature raises
  an exception (`PLUGIN-REGISTRY-MODULE-NOT-LOADED`,
  `PLUGIN-REGISTRY-OPERATION-NOT-REGISTERED` or
  `QORD-PLUGIN-SIGNATURE-HASH-MISMATCH`) when the site is first called, and
  the operation returns NOTHING. A qcc executable or module refuses a missing
  plugin module already when it loads the modules that it depends on.
