# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbTableDataProvider class definition

/* DbTableDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DbDataProvider module
public namespace DbDataProvider {
#! Defines a data provider based on a single SQL table
public class DbTableDataProvider inherits DbDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "DbTableDataProvider",
            "supports_read": True,
            "supports_create": True,
            "supports_update": True,
            "supports_upsert": True,
            "supports_delete": True,
            "supports_native_search": True,
            "supports_bulk_read": True,
            "supports_bulk_create": True,
            "supports_bulk_upsert": True,
            "bulk_read_shapes": (DataProviderShape::BufferColumns, DataProviderShape::HashOfLists),
            "bulk_create_shapes": (DataProviderShape::BufferColumns, DataProviderShape::HashOfLists),
            "bulk_upsert_shapes": (DataProviderShape::BufferColumns, DataProviderShape::HashOfLists),
            "supports_children": False,
            "supports_add_field": True,
            "supports_update_field": True,
            "supports_delete_field": True,
            "supports_search_expressions": True,
            "constructor_options": ConstructorOptions,
            "search_options": SearchOptions,
            "create_options": CreateOptions,
            "upsert_options": UpsertOptions,
            "expressions": (AbstractDataProvider::GenericExpressions - DP_SEARCH_OP_REGEX) + {
                OP_LIKE: <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "display_name": "like",
                    "name": OP_LIKE,
                    "symbol": "like",
                    "groups": "Comparison",
                    "short_desc": "The SQL 'like' operator",
                    "desc": "The SQL `like` operator",
                    "args": (DataProviderSignatureStringType, DataProviderSignatureStringValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
            },
            "transaction_management": True,
            "has_record": True,
            "mapper_keys": MapperKeyInfo,
        };

        #! Mapper runtime key info; see details below
        /** The DbTableDataProvider class supports the following create option:
            - \c sequence: names the DB sequence that will be used to populate the field
            - \c sequence_currval: names the DB sequence that will be used to populate the field; the current value of
              the sequence is used; will not increment the sequence
        */
        const MapperKeyInfo = Mapper::MapperKeyInfo + {
            "sequence": <MapperRuntimeKeyInfo>{
                "desc": "names the DB sequence that will be used to populate the field",
                "value_type": "string",
                "unique_roles": "*",
                "returns_type": "int",
            },
            "sequence_currval": <MapperRuntimeKeyInfo>{
                "desc": "names the DB sequence that will be used to populate the field; the current value of the "
                    "sequence is used; will not increment the sequence",
                "value_type": "string",
                "unique_roles": "*",
                "returns_type": "int",
            },
        };

        #! Constructor options
        const ConstructorOptions = {
            "datasource": <DataProviderOptionInfo>{
                "display_name": "Datasource",
                # a connection string holds the password of the database (qore#9297)
                "sensitive": True,
                "short_desc": "The datasource connection string to use (or an 'AbstractDatasource' object)",
                "type": (
                    AbstractDataProviderType::get(StringType),
                    AbstractDataProviderType::get(new Type("AbstractDatasource")),
                ),
                "desc": "The datasource connection string or an `AbstractDatasource` object; in case a "
                    "connection string is given, then the `table` option also needs to be given as a string",
            },
            "table": <DataProviderOptionInfo>{
                "display_name": "Table",
                "short_desc": "The name of the table to use (or an 'AbstractTable' object)",
                "type": (
                    AbstractDataProviderType::get(StringType),
                    AbstractDataProviderType::get(new Type("AbstractTable")),
                ),
                "required": True,
                "desc": "The table name or table object; if a table string is provided, then the "
                    "`datasource` option must also be provided",
            },
        };

        #! Create options; see details below
        /** The DbTableDataProvider class supports the following create option:
            - \c returning: a list having elements of one of the two following types:
              - @ref string_type "string": column names to return the value inserted
              - @ref hash_type "hash": a hash having the following keys:
                - \c "key": (required) the column name to return
                - \c "type": (optional) the data type for the output placeholder buffer (ex:
                  @ref Qore::Type::Number "Type::Number")
            - \c block_size: maximum rows per bulk insert operation
        */
        const CreateOptions = {
            "returning": <DataProviderOptionInfo>{
                "display_name": "Returning",
                "short_desc": "Indication of any output values to return",
                "type": AbstractDataProviderType::get(AbstractDataProviderType::anyType),
                "desc": "A string (giving the output name) or a hash describing the return parameters for an "
                    "insert. A hash has the following keys:\n"
                    "- `key` (required): the column name to return\n"
                    "- `type` (optional): the data type for the output placeholder buffer (e.g. `number`)",
            },
            "block_size": <DataProviderOptionInfo>{
                "display_name": "Block size",
                "short_desc": "Maximum rows per bulk insert operation",
                "type": AbstractDataProviderTypeMap."*int",
                "desc": "Maximum number of rows to submit in each bulk insert operation. Dense columnar input is "
                    "sliced by this value before compatibility conversion for DBI drivers that need hash-of-lists "
                    "bulk data.",
            },
        };

        #! Upsert options; see details below
        /** The DbTableDataProvider class supports the following upsert options:
            - \c upsert_strategy: an upsert strategy code; see:
              <a href="../../SqlUtil/html/group__upsert__options.html">SqlUtil upsert strategy codes</a> for more info
            - \c omit_update: allows for an asymmetrical upsert where a set of column values is inserted, but a
              smaller set is updated in case the unique key values are present in the target table; the value of this
              option should be set to the columns to omit in the update clause
            - \c block_size: maximum rows per bulk upsert operation
        */
        const UpsertOptions = {
            "upsert_strategy": <DataProviderOptionInfo>{
                "display_name": "Upsert strategy",
                "short_desc": "The upsert strategy to use",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Indicates the upsert strategy to use",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "UpsertInsertFirst",
                        "display_name": "Insert first",
                        "desc": "Try to insert first, if it fails, try updating",
                    },
                    <AllowedValueInfo>{
                        "value": "UpsertUpdateFirst",
                        "display_name": "Update first",
                        "desc": "Try to update first, if it fails, try inserting",
                    },
                    <AllowedValueInfo>{
                        "value": "UpsertSelectFirst",
                        "display_name": "Select first",
                        "desc": "Try to select first, if it fails, insert, if it succeeds, update if necessary",
                    },
                    <AllowedValueInfo>{
                        "value": "UpsertInsertOnly",
                        "display_name": "Insert only",
                        "desc": "Only insert, never update",
                    },
                     <AllowedValueInfo>{
                        "value": "UpsertUpdateOnly",
                        "display_name": "Update only",
                        "desc": "Only update, never insert",
                    },
                     <AllowedValueInfo>{
                        "value": "UpsertAuto",
                        "display_name": "Automatic",
                        "desc": "Use the most efficient upsert for the underlying DB",
                    },
                ),
                "default_value": "UpsertAuto",
            },
            "omit_update": <DataProviderOptionInfo>{
                "display_name": "Omit columns in update",
                "short_desc": "Ignore the given columns when updating",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "Allows for an asymmetrical upsert where the complete set of column values is inserted, but "
                    "a smaller set is updated in case the unique key values are present in the target table; the "
                    "value of this option should be set to the columns to omit in the update clause",
            },
            "block_size": <DataProviderOptionInfo>{
                "display_name": "Block size",
                "short_desc": "Maximum rows per bulk upsert operation",
                "type": AbstractDataProviderTypeMap."*int",
                "desc": "Maximum number of rows to submit in each bulk upsert operation. Dense columnar input is "
                    "sliced by this value before compatibility conversion for DBI drivers that need hash-of-lists "
                    "bulk data.",
            },
        };

        #! Search options; see details below
        /** The DbTableDataProvider class supports the following search options:
            - \c columns: column argument for the select expression; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_columns">SqlUtil select option columns</a>
              for more information on this argument
            - \c limit: the maximum number of records to return; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_limit">SqlUtil select option limit</a>
              for more information on this argument
            - \c offset: the offset number in records to return; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_offset">SqlUtil select option offset</a>
              for more information on this argument
            - \c groupby: group by argument for the select expression; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_groupby">SqlUtil select option groupby</a>
              for more information on this argument
            - \c having: having argument for the select expression; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_having">SqlUtil select option having</a>
              for more information on this argument
            - \c orderby: order by argument for the select expression; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_ordeby">SqlUtil select option orderby</a>
              for more information on this argument
            - \c forupdate: uses FOR UPDATE with the query to lock records selected; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_forupdate">SqlUtil select option forupdate</a>
              for more information on this argument
            - \c recursive: searches the rows of a recursive query: the search condition and the other search options
              apply to its rows, and the record type of the search has its columns; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_recursive">SqlUtil select option
              recursive</a> for more information on this argument
            - \c partition: restricts reads to one physical partition; see
              <a href="../../SqlUtil/html/sql_operations.html#select_option_partition">SqlUtil select option
              partition</a> for more information on this argument; the table's \c supportsPartitionRead() API must
              return @ref True

            An update or a delete changes all rows of the table that match the condition.  It refuses \c limit,
            \c offset, \c groupby, \c having, \c recursive and \c partition, which select rows in a search, before
            anything is changed; an offset of 0 and an empty \c groupby or \c having are accepted.

            updateRecords() and deleteRecords() carry out \c requires_result and \c max_records.  updateSingleRecord()
            changes at most one record in any case, and returns @ref False if no record matches, also with
            \c requires_result.

            An update or a delete accepts \c columns, \c orderby, \c forupdate and \c allow_client_side_filter, but
            they have no effect there: \c forupdate locks no rows before the change, and \c orderby gives the change
            no order.
        */
        const SearchOptions = GenericRecordSearchOptions{"requires_result", "max_records"} + {
            "columns": <DataProviderOptionInfo>{
                "display_name": "Columns",
                "short_desc": "Columns to include in the output of the query",
                "type": AbstractDataProviderType::get(AbstractDataProviderType::anyType),
                "desc": "Columns to include in the output of the query",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "The maximum number of records to return",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The maximum number of records to return",
            },
            "offset": <DataProviderOptionInfo>{
                "display_name": "Offset",
                "short_desc": "The offset in the record list for records to return",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The offset in the record list for records to return",
            },
            "groupby": <DataProviderOptionInfo>{
                "display_name": "Group by",
                "short_desc": "Field(s) to group results by",
                "type": new QoreListDataType(new Type("softlist<auto>")),
                "desc": "Field(s) to group results by in case there are aggregate expressions in the query; the "
                    "`GROUPBY` argument for the query expression",
            },
            "having": <DataProviderOptionInfo>{
                "display_name": "Having clause",
                "short_desc": "A 'having' clause for the select expression",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "A `having` clause for the select expression",
            },
            "orderby": <DataProviderOptionInfo>{
                "display_name": "Order by",
                "short_desc": "Fields to order the query result by",
                "type": new QoreListDataType(new Type("softlist<string>")),
                "desc": "Fields to order the query result by; the `ORDERBY` argument for the query expression",
            },
            "forupdate": <DataProviderOptionInfo>{
                "display_name": "For update",
                "short_desc": "Uses 'FOR UPDATE' with the query to lock records selected",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "Uses `FOR UPDATE` with the query to lock records selected",
            },
            "allow_client_side_filter": <DataProviderOptionInfo>{
                "display_name": "Allow client-side filter",
                "short_desc": "Allow non-pushdownable expression predicates to be evaluated on returned rows",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True`, expression predicates without a native implementation in the current database "
                    "are evaluated on the client after all pushdownable AND conditions run in SQL. This can scan "
                    "many rows; `limit`, `offset`, `columns`, `requires_result`, and `max_records` are applied after "
                    "the client filter. The default is `False`. Grouped queries, `having`, and computed column "
                    "expressions are rejected because their SQL evaluation order cannot be preserved after a "
                    "client-side filter.",
                "default_value": False,
            },
            "recursive": <DataProviderOptionInfo>{
                "display_name": "Recursive query",
                "short_desc": "Search the rows of a recursive query (a recursive common table expression)",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "The rows searched are those of a recursive query: the common table expression given by "
                    "this option, as the `recursive` SqlUtil select option gives it, with its `name`, `columns`, "
                    "`anchor`, `step`, `union`, `depth` and `max_depth` keys. The search condition and the "
                    "`columns`, `orderby`, `limit`, `offset`, `groupby` and `having` search options apply to the "
                    "rows of the common table expression, and the record type of the search has its columns. It "
                    "cannot be combined with `forupdate` or `partition`; the table's `supportsRecursiveQueries()` "
                    "API must return `True`.",
            },
            "partition": <DataProviderOptionInfo>{
                "display_name": "Partition",
                "short_desc": "Restrict reads to one physical table partition",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The canonical physical partition name to read. The underlying SqlUtil table must support "
                    "partition-qualified reads; check `supportsPartitionRead()` before using this option.",
                "example_value": "events_2026_06",
            },
        };

        #! Maps SqlUtil @ref upsert_results to @ref db_provider_upsert_results
        const DbUpsertMap = {
            AbstractTable::UR_Inserted: UpsertResultInserted,
            AbstractTable::UR_Verified: UpsertResultVerified,
            AbstractTable::UR_Updated: UpsertResultUpdated,
            AbstractTable::UR_Unchanged: UpsertResultUnchanged,
            AbstractTable::UR_Deleted: UpsertResultDeleted,
        };
    }

    private {
        #! lock for the database object of the table's connection
        Mutex db_lock();
    }

    private:internal {
        # the search options that an update or a delete accepts; every other one is refused, also one that is added
        # later: updateRecords() and deleteRecords() carry out "requires_result" and "max_records", and the others have
        # no influence on the rows that are changed
        const MutationOptions = {
            "requires_result": True,
            "max_records": True,
            "columns": True,
            "orderby": True,
            "forupdate": True,
            "allow_client_side_filter": True,
        };

        # the options whose empty value (0, no elements) selects nothing in a search either
        const EmptyOptions = {
            "offset": True,
            "groupby": True,
            "having": True,
        };

        # the table; private:internal, as a subclass that put a table that it was lent in place of a table of a class of
        # its own would have the library act on the lent table's connection with what the class of its own gives it,
        # such as the template that alignTable() gives getAlignSql() (qore#8977)
        AbstractTable table;

        # the database object of the table's connection (see getTableDatabase()); it is not kept in the member db of
        # DbDataProviderBase, which a subclass reads: a subclass that restricted code declares over a table that it
        # was lent would get a database object of the table's connection, which gives any table of it (qore#8977)
        *AbstractDatabase table_db;
    }

    #! Creates the object
    constructor(AbstractTable table, *LoggerInterface logger) : DbDataProviderBase(logger) {
        self.table = table;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.table instanceof AbstractTable) {
            if (copts.datasource instanceof AbstractDatasource && copts.datasource != copts.table.getDatasource()) {
                error("CONSTRUCTOR-ERROR", "option \"table\" is based on a different datasource than the one "
                    "supplied in the \"datasource\" option");
            }
            self.table = copts.table;
            return;
        }
        if (!copts.datasource) {
            error("CONSTRUCTOR-ERROR", "option \"datasource\" is required if no \"table\" option providing "
                "an AbstractTable object is provided");
        }
        table = DbDataProvider::getTable(copts.datasource, copts.table);
    }

    #! Returns the data provider name
    string getName() {
        return table.getName();
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Record-based data provider for db table `%s`; supports create, read/search, update, delete, "
            "upsert, and bulk operations", table.getSqlName());
    }

    #! Returns data provider info
    hash<DataProviderInfo> getInfo() {
        *hash<string, hash<DataProviderExpressionInfo>> expression_info = getTableExpressionInfo();

        hash<DataProviderInfo> rv = AbstractDataProvider::getInfo();
        rv.create_options = getCreateOptions();
        if (expression_info) {
            rv.expressions = expression_info;
        }
        return rv;
    }

    #! Returns expression metadata for the current database implementation
    /** @param options provider options; currently unused because expression support is determined by the table's
        active database implementation

        @return expression metadata annotated with native pushdown capability
    */
    *hash<string, hash<DataProviderExpressionInfo>> getExpressionsWithOptions(*hash<auto> options) {
        return getTableExpressionInfo();
    }

    #! Returns create options supported by the current database table
    /** The \c returning option is omitted for database implementations that do not support insert returning clauses.
    */
    *hash<string, hash<DataProviderOptionInfo>> getCreateOptions() {
        return table.hasReturning() ? CreateOptions : CreateOptions - "returning";
    }

    #! Begins a transaction in the datasource underlying the table
    /**
        @see:
        - commit()
        - rollback()

        @since DbDataProvider 1.0.1
    */
    beginTransaction() {
        table.beginTransaction();
    }

    #! Commits data written to the data provider
    /**
        @see:
        - beginTransaction()
        - rollback()
    */
    commit() {
        table.commit();
    }

    #! Rolls back data written to the data provider
    /**
        @see:
        - beginTransaction()
        - commit()
    */
    rollback() {
        table.rollback();
    }

    #! Returns a bulk insert operation object for the data provider
    /** @param block_size the block size for the bulk operation; if not given, the default block size of 1000 rows is
        used

        @return a bulk insert operation object for the data provider
    */
    AbstractDataProviderBulkOperation getBulkInserter(*int block_size) {
        return new DbTableBulkInserter(self, table, block_size);
    }

    #! Returns a bulk upsert operation object for the data provider
    /** @param block_size the block size for the bulk operation; if not given, the default block size of 1000 rows is
        used

        @return a bulk upsert operation object for the data provider
    */
    AbstractDataProviderBulkOperation getBulkUpserter(*int block_size) {
        return new DbTableBulkUpserter(self, table, block_size);
    }

    #! Returns custom data mapper runtime keys
    /** @return custom data mapper runtime keys
    */
    *hash<string, hash<MapperRuntimeKeyInfo>> getMapperRuntimeKeys() {
        # the sequence keys use the database object of the table's connection (see doSequenceKey())
        *hash<string, hash<MapperRuntimeKeyInfo>> rv = DbDataProviderBase::getMapperRuntimeKeys();
        rv.sequence.handler = \doSequenceKey();
        rv.sequence_currval.handler = \doSequenceCurrvalKey();
        return rv;
    }

    #! Processes the \c sequence runtime key in mappers as a mapper key handler
    /** The sequence is of the table's connection

        @since DbDataProvider 2.6 the database object of the table's connection is not kept in the member \c db
    */
    int doSequenceKey(string sequence_name, hash<auto> ctx, *reference<bool> missing_input) {
        on_error rethrow $1.err, sprintf("%s (mapper 'sequence' error; sequence: %y)", $1.desc, sequence_name);
        return getTableDatabase().getNextSequenceValue(sequence_name);
    }

    #! Processes the \c sequence_currval runtime key in mappers as a mapper key handler
    /** The sequence is of the table's connection

        @since DbDataProvider 2.6 the database object of the table's connection is not kept in the member \c db
    */
    int doSequenceCurrvalKey(string sequence_name, hash<auto> ctx, *reference<bool> missing_input) {
        on_error rethrow $1.err, sprintf("%s (mapper 'sequence_currval' error; sequence: %y)", $1.desc,
            sequence_name);
        return getTableDatabase().getCurrentSequenceValue(sequence_name);
    }

    # returns the database object of the table's connection, for the provider's own calls: it reaches no other code
    private:internal AbstractDatabase getTableDatabase() {
        if (!table_db) {
            db_lock.lock();
            on_exit db_lock.unlock();

            if (!table_db) {
                table_db = AbstractDatabase::getDatabase(table.getDatasource());
            }
        }
        return table_db;
    }

    #! Returns the search condition for a where hash, which may be a SqlUtil where clause
    /** A where hash with a SqlUtil operator (see @ref sql_op_funcs "SqlUtil operator functions", such as
        @ref SqlUtil::op_gt() "op_gt()", and @ref SqlUtil::wop_or() "wop_or()") is a SqlUtil where clause: it is
        evaluated by SqlUtil, with SqlUtil's semantics, such as @ref SqlUtil::op_ne() "op_ne()" matching null values
        too; only its plain values are converted to the types of their fields, also those in a
        @ref SqlUtil::wop_or() "wop_or()" operator inside another one.  Any other search condition is processed as by
        any data provider.

        @param where_cond the search condition
        @param search_options the search options

        @return the search condition to give to the table

        @throw INVALID-FIELD a key of a SqlUtil where clause names no field of the table
        @throw DATA-PROVIDER-EXPRESSION-ERROR the condition has more levels or places than an expression can have
        (@ref dpql_levels, @ref dpql_places) (since DbDataProvider 2.24)

        @since DbDataProvider 2.5
    */
    *hash<auto> getSearchExpression(*hash<auto> where_cond, *hash<auto> search_options) {
        if (DbTableReadHelper::isSqlUtilWhere(where_cond)) {
            DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", where_cond);
            return DbTableReadHelper::processSqlUtilWhere(getName(),
                DbTableReadHelper::getSearchRecordType(table, search_options), where_cond);
        }
        return AbstractDataProvider::getSearchExpression(where_cond, search_options);
    }

    #! Rejects empty or blank string values for non-text fields in the hash condition of an update or delete
    /** The conditions of @ref SqlUtil::wop_or() "wop_or()" operators in a SqlUtil where clause are checked too

        @param where_cond the condition of the update or delete, which is not a data provider expression
        @param search_options the search options after processing by validateSearchOptions()

        @throw FIELD-VALUE-ERROR an empty or blank string is given for a field that does not take text
        @throw DATA-PROVIDER-EXPRESSION-ERROR the condition has more levels or places than an expression can have
        (@ref dpql_levels, @ref dpql_places) (since DbDataProvider 2.24)
    */
    private checkMutationCondition(hash<auto> where_cond, *hash<auto> search_options) {
        if (DbTableReadHelper::isSqlUtilWhere(where_cond)) {
            DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", where_cond);
            DbTableReadHelper::checkSqlUtilMutationWhere(
                DbTableReadHelper::getSearchRecordType(table, search_options), where_cond, table);
            return;
        }
        AbstractDataProvider::checkMutationCondition(where_cond, search_options);
    }

    #! Rejects comparisons of non-text fields with empty or blank strings in the expression of an update or delete
    /** The where clauses of \c in_select operators are checked too

        @param exp the condition of the update or delete
        @param search_options the search options after processing by validateSearchOptions()

        @throw FIELD-VALUE-ERROR a field that does not take text is compared with an empty or blank string
    */
    private checkMutationExpression(hash<DataProviderExpression> exp, *hash<auto> search_options) {
        if (*hash<string, AbstractDataField> rec = getRecordTypeImpl(search_options)) {
            DbTableReadHelper::checkMutationExpression(rec, exp, table);
        }
    }

    #! Returns the description of the record type, if any
    /** A search with the \c "recursive" search option returns the rows of the common table expression of a recursive
        query (see @ref SearchOptions)
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return DbTableReadHelper::getSearchRecordType(table, search_options);
    }

    #! Returns the description of the record type, if any
    /** The record type of a search with the \c "recursive" search option has the columns of the common table
        expression of the recursive query (see @ref SearchOptions); without it, it is the record type of the table,
        and the search options are ignored unless \c recordRequiresSearchOptions() is @ref True

        @param search_options the search options; only the \c "recursive" search option changes the record type unless
        \c recordRequiresSearchOptions() is @ref True

        @return the record type of the records that a search with the given search options returns

        @since DbDataProvider 2.5 the record type of a search with the \c "recursive" search option
    */
    *hash<string, AbstractDataField> getRecordType(*hash<auto> search_options) {
        if (exists search_options.recursive || recordRequiresSearchOptions()) {
            return getRecordTypeImpl(validateSearchOptions(search_options));
        }
        return getRecordTypeImpl(NOTHING);
    }

    #! Returns the description of the record type in the context of the given options
    /** The record type of a search with the \c "recursive" search option has the columns of the common table
        expression of the recursive query (see @ref SearchOptions); without it, the search options are ignored unless
        \c recordRequiresSearchOptions() is @ref True

        @param options action options that may influence the record type
        @param search_options the search options; only the \c "recursive" search option changes the record type unless
        \c recordRequiresSearchOptions() is @ref True

        @return the record type of the records that a search with the given search options returns

        @since DbDataProvider 2.5 the record type of a search with the \c "recursive" search option
    */
    *hash<string, AbstractDataField> getRecordTypeWithOptions(*hash<auto> options, *hash<auto> search_options) {
        if (exists search_options.recursive || recordRequiresSearchOptions()) {
            return getRecordTypeWithOptionsImpl(options, validateSearchOptions(search_options));
        }
        return getRecordTypeWithOptionsImpl(options, NOTHING);
    }

    #! Returns the description of the record type in the context of the given options, if any
    private *hash<string, AbstractDataField> getRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> search_options) {
        return getRecordTypeImpl(search_options);
    }

    #! Returns the description of the record type for creating records, if any
    /** Overridden so that callers in a sandbox tenant reach getCreateRecordTypeImpl() without an intermediate
        \c DataProvider frame blocking @ref DataProvider::AbstractDataProviderType::runTenantTypeBuild()
        "runTenantTypeBuild()" (qore#9135).
    */
    *hash<string, AbstractDataField> getCreateRecordType(*hash<auto> create_options) {
        return getCreateRecordTypeImpl(validateCreateOptions(create_options));
    }

    #! Returns the description of the record type for creating records, if any
    private *hash<string, AbstractDataField> getCreateRecordTypeImpl(*hash<auto> create_options) {
        return getRecordTypeImpl(NOTHING);
    }

    #! Returns the description of the record type for creating records in the context of the given options, if any
    *hash<string, AbstractDataField> getCreateRecordTypeWithOptions(*hash<auto> options,
            *hash<auto> create_options) {
        return getCreateRecordTypeWithOptionsImpl(options, validateCreateOptions(create_options));
    }

    #! Returns the description of the record type for creating records in the context of the given options, if any
    private *hash<string, AbstractDataField> getCreateRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> create_options) {
        return getCreateRecordTypeImpl(create_options);
    }

    #! Returns the description of the record type for updating records, if any
    *hash<string, AbstractDataField> getUpdateRecordType(*hash<auto> search_options) {
        return getUpdateRecordTypeImpl(recordRequiresSearchOptions() ? validateSearchOptions(search_options) : NOTHING);
    }

    #! Returns the description of the record type for updating records, if any
    private *hash<string, AbstractDataField> getUpdateRecordTypeImpl(*hash<auto> search_options) {
        return getRecordTypeImpl(search_options);
    }

    #! Returns the description of the record type for updating records in the context of the given options, if any
    *hash<string, AbstractDataField> getUpdateRecordTypeWithOptions(*hash<auto> options,
            *hash<auto> search_options) {
        return getUpdateRecordTypeWithOptionsImpl(options,
            recordRequiresSearchOptions() ? validateSearchOptions(search_options) : NOTHING);
    }

    #! Returns the description of the record type for updating records in the context of the given options, if any
    private *hash<string, AbstractDataField> getUpdateRecordTypeWithOptionsImpl(*hash<auto> options,
            *hash<auto> search_options) {
        return getUpdateRecordTypeImpl(search_options);
    }

    #! Writes the given record to the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options (see @ref CreateOptions) after processing by validateCreateOptions()

        @return the data written to the data provider plus any output (returning) variables

        @note this API will commit the row to the database unless the datasource was already in a transaction before
        this call
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        DbOperationTransactionHelper trans(table);
        on_error {
            if (table.isDuplicateRowError($1)) {
                rethrow "DUPLICATE-RECORD", sprintf("%s: %s", $1.err, $1.desc), $1.arg;
            }
        }
        *hash<auto> returning = table.insert(rec, create_options);
        return rec + returning;
    }

    #! Creates the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are record names and values are either
        lists of record values or a single value that applies to all records
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format (keys are field names, values
        are lists of field values)
    */
    private *hash<auto> createRecordsBulkImpl(hash<auto> recs, *hash<auto> create_options) {
        DbOperationTransactionHelper db(table);
        hash<auto> rh;
        if (create_options.returning) {
            create_options.rowcode = sub (hash<auto> h) {
                map rh{$1.key} += ($1.value,), h.pairIterator();
            };
        }
        BulkInsertOperation bulk(table, create_options + {
            "info_log": sub (string fmt, ...) {
                logArgs(LoggerLevel::LevelInfo, fmt, argv);
            },
        });
        on_error {
            bulk.discard();
            # a duplicate row raises DUPLICATE-RECORD, as createRecordImpl() does
            if (table.isDuplicateRowError($1)) {
                rethrow "DUPLICATE-RECORD", sprintf("%s: %s", $1.err, $1.desc), $1.arg;
            }
        }
        bulk.queueData(recs);
        bulk.flush();
        return recs + rh;
    }

    #! Creates the given shaped records in the data provider
    /** @param recs the shaped input record block
        @param shape the shape of \a recs
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider for each record in bulk format
    */
    private *hash<auto> createRecordsShapeImpl(auto recs, DataProviderShape shape, *hash<auto> create_options) {
        DbOperationTransactionHelper db(table);
        hash<auto> rh;
        if (create_options.returning) {
            create_options.rowcode = sub (hash<auto> h) {
                map rh{$1.key} += ($1.value,), h.pairIterator();
            };
        }
        BulkInsertOperation bulk(table, create_options + {
            "info_log": sub (string fmt, ...) {
                logArgs(LoggerLevel::LevelInfo, fmt, argv);
            },
        });
        on_error {
            bulk.discard();
            # a duplicate row raises DUPLICATE-RECORD, as createRecordImpl() does
            if (table.isDuplicateRowError($1)) {
                rethrow "DUPLICATE-RECORD", sprintf("%s: %s", $1.err, $1.desc), $1.arg;
            }
        }
        bulk.queueData(recs);
        bulk.flush();
        return AbstractDataProcessor::convertShape(recs, shape, DataProviderShape::HashOfLists)[0] + rh;
    }

    #! Upserts the given record to the data provider
    /** @param rec a hash representing a single input record
        @param upsert_options the upsert options (see @ref UpsertOptions) after processing by validateUpsertOptions()

        @return see @ref db_provider_upsert_results for possible values

        @note this API will commit the row to the database unless the datasource was already in a transaction before
        this call
    */
    string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        DbOperationTransactionHelper trans(table);
        return upsertRecordNoTrans(rec, upsert_options);
    }

    #! Upserts a single record without opening its own transaction helper
    private string upsertRecordNoTrans(hash<auto> rec, *hash<auto> upsert_options) {
        return DbUpsertMap{table.upsert(rec,
            AbstractTable::UpsertStrategyDescriptionMap{remove upsert_options.upsert_strategy}
            ?? AbstractTable::UpsertAuto, upsert_options)};
    }

    #! Upserts the given records in the data provider
    /** @param recs a hash representing multiple input records, where the keys are record names and values are either
        lists of record values or a single value that applies to all records to be upserted
        @param upsert_options the upsert options; will be processed by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order; see @ref db_provider_upsert_results
        for possible values
    */
    private *list<string> upsertRecordsBulkImpl(hash<auto> recs, *hash<auto> upsert_options) {
        DbOperationTransactionHelper db(table);
        return upsertRecordsBulkNoTrans(recs, upsert_options);
    }

    #! Upserts neighbouring same-field-set groups atomically in a single transaction
    private *list<string> upsertRecordsGroupsImpl(list<auto> groups, *hash<auto> upsert_options) {
        DbOperationTransactionHelper db(table);
        list<string> rv = ();
        foreach auto group in (groups) {
            if (group.typeCode() == NT_LIST) {
                rv += map upsertRecordNoTrans($1, upsert_options), group;
            } else {
                rv += upsertRecordsBulkNoTrans(group, upsert_options);
            }
        }
        return rv;
    }

    #! Upserts a hash-of-lists block without opening its own transaction helper
    private *list<string> upsertRecordsBulkNoTrans(hash<auto> recs, *hash<auto> upsert_options) {
        # Map string upsert_strategy to integer constant (same as upsertRecordImpl)
        int strategy = AbstractTable::UpsertStrategyDescriptionMap{remove upsert_options.upsert_strategy}
            ?? AbstractTable::UpsertAuto;
        if (needsExactUpsertResults(strategy)) {
            return upsertRecordsExact(recs, strategy, upsert_options);
        }
        BulkUpsertOperation bulk(table, upsert_options + {
            "upsert_strategy": strategy,
            "info_log": sub (string fmt, ...) {
                logArgs(LoggerLevel::LevelInfo, fmt, argv);
            },
        });
        on_error bulk.discard();
        bulk.queueData(recs);
        bulk.flush();
        return map UpsertResultVerified, xrange(recs.firstValue().lsize());
    }

    #! Upserts the given shaped records in the data provider
    /** @param recs the shaped input record block
        @param shape the shape of \a recs
        @param upsert_options the upsert options after processing by validateUpsertOptions()

        @return an array of upsert results corresponding to each record in order
    */
    private *list<string> upsertRecordsShapeImpl(auto recs, DataProviderShape shape, *hash<auto> upsert_options) {
        DbOperationTransactionHelper db(table);
        # Map string upsert_strategy to integer constant (same as upsertRecordImpl)
        int strategy = AbstractTable::UpsertStrategyDescriptionMap{remove upsert_options.upsert_strategy}
            ?? AbstractTable::UpsertAuto;
        if (needsExactUpsertResults(strategy)) {
            hash<auto> rows = AbstractDataProcessor::convertShape(recs, shape,
                DataProviderShape::HashOfLists)[0];
            return upsertRecordsExact(rows, strategy, upsert_options);
        }
        BulkUpsertOperation bulk(table, upsert_options + {
            "upsert_strategy": strategy,
            "info_log": sub (string fmt, ...) {
                logArgs(LoggerLevel::LevelInfo, fmt, argv);
            },
        });
        on_error bulk.discard();
        bulk.queueData(recs);
        bulk.flush();
        return map UpsertResultVerified, xrange(AbstractDataProcessor::shapeRecordCount(recs, shape));
    }

    #! Returns True for strategies whose documented per-row result can be preserved by the row-wise implementation
    private bool needsExactUpsertResults(int strategy) {
        return inlist(strategy, (AbstractTable::UpsertSelectFirst, AbstractTable::UpsertInsertOnly,
            AbstractTable::UpsertUpdateOnly));
    }

    #! Upserts a bulk block row by row to preserve exact per-record result codes
    private list<string> upsertRecordsExact(hash<auto> recs, int strategy, *hash<auto> upsert_options) {
        hash<auto> example = map {
            $1.key: $1.value.typeCode() == NT_LIST ? $1.value[0] : $1.value
        }, recs.pairIterator();
        code<int(hash<auto>)> upsert = table.getUpsertClosure(example, strategy, upsert_options - "block_size");
        return map DbUpsertMap{upsert($1)}, recs.contextIterator();
    }

    #! Returns a single record matching the search options
    /** @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options (see @ref SearchOptions) after processing by validateSearchOptions()

        @throw MULTIPLE-RECORDS-ERROR multiple records found
    */
    private *hash<auto> searchSingleRecordImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        return DbTableReadHelper::searchSingleRecord(table, where_cond, search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param block_size the number of records in a read block; must be a positive number
        @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options (see @ref SearchOptions); will be processed by validateSearchOptions()

        @throw INVALID-BLOCK-SIZE the block size must be a positive number
        @throw INVALID-OPERATION the data provider does not support reading
    */
    private AbstractDataProviderBulkRecordInterface searchRecordsBulkImpl(int block_size = 1000,
            *hash<auto> where_cond, *hash<auto> search_options) {
        return DbTableReadHelper::getBulkReadInterface(table, block_size, where_cond, search_options);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options the search options (see @ref SearchOptions) after processing by validateSearchOptions()

        @note this method acquires a transaction lock if one is not already acquired; the iterator returned performs a
        rollback in the destructor if a new transaction lock was acquired by this call and
        @ref DbDataProvider::DbTableRecordIterator::keepTransactionLock() "DbTableRecordIterator::keepTransactionLock()" is
        not called
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return DbTableReadHelper::getReadIterator(table, where_cond, search_options);
    }

    #! Declares exact native query capabilities for this database table (qore#10458)
    /** Every capability starts @ref False and is enabled only when this query is proven to execute with exact
        @ref DataProvider::DataProviderQuery "DataProviderQuery" semantics on this driver. Values are always passed
        via SQL bind parameters; anything not proven exact runs locally (or is refused when @c allow_local is @ref False).

        @note \c numeric, \c decimal, and \c number columns on \c sqlite3 (float affinity) stay local. A \c NaN or
        infinity value stored in a PostgreSQL \c numeric or \c decimal column follows the database's comparison and
        ordering rules, as in every search today.

        @since DbDataProvider 2.27
    */
    private hash<DataProviderQueryCapabilities> getQueryCapabilitiesImpl(*hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts) {
        string drv = table.getDatasource().getDriverName();
        bool allow_text = boolean(query_opts && query_opts.source_text);
        # Standard SQL:2003 NULLS LAST is natively supported by these drivers
        bool nulls_last = (drv == "pgsql" || drv == "oracle" || drv == "sqlite3" || drv == "firebird");

        # Only push exact SQL 3VL operators supported by the table's expression map
        hash<auto> tmap = table.getExpressionMap();
        hash<string, bool> ops;
        foreach string op in ((
            DP_OP_AND, DP_OP_OR, DP_SEARCH_OP_NOT,
            DP_SEARCH_OP_EQ, DP_SEARCH_OP_NE,
            DP_SEARCH_OP_LT, DP_SEARCH_OP_LE, DP_SEARCH_OP_GT, DP_SEARCH_OP_GE,
            DP_SEARCH_OP_IN, DP_SEARCH_OP_BETWEEN,
        )) {
            if (tmap.hasKey(op)) {
                ops{op} = True;
            }
        }

        Columns cols = table.describe();
        bool has_pk = boolean(table.getPrimaryKey().size());

        # Default every capability to False; prove each one True for this specific query
        bool can_where = False;
        bool can_output = False;
        bool can_group = False;
        bool can_order = False;
        bool can_limit = False;
        bool can_offset = False;
        bool exact_text_ok = False;

        if (!query) {
            return <DataProviderQueryCapabilities>{
                "complete_results": True,
                "supported_operators": ops,
                "supported_aggregates": {
                    "count": True,
                    "count_values": True,
                    "min": True,
                    "max": True,
                },
                "max_in_list": drv == "oracle" ? 1000 : NOTHING,
            };
        }

        bool is_grouped = boolean(query.group_by);
        if (!is_grouped && query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (exists o.aggregate) {
                    is_grouped = True;
                    break;
                }
            }
        }

        # 1. WHERE: pushable only if every expression node is proven exact (or text when source_text=True)
        bool where_uses_text = False;
        if (!query.where_cond) {
            can_where = boolean(ops);
        } else if (ops && exprCanPush(query.where_cond, cols, drv, allow_text, \where_uses_text)) {
            can_where = True;
        }

        # 2. OUTPUT: pushable only if every non-aggregate item is a simple reference to an existing table column
        hash<string, hash<DataProviderQueryOutput>> out_map;
        if (!query.output) {
            can_output = True;
        } else {
            can_output = True;
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                out_map{o.name} = o;
                if (!exists o.aggregate) {
                    if (!(o.expression instanceof hash<DataProviderFieldReference>)) {
                        can_output = False;
                    } else {
                        *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(
                            cast<hash<DataProviderFieldReference>>(o.expression));
                        if (!cref || !cols.hasKey(cref.field)) {
                            can_output = False;
                        }
                    }
                }
            }
        }

        # 3. GROUP BY & AGGREGATES: pushable only if grouped, all group keys & aggregate columns are proven exact
        #    (or text when source_text=True)
        bool group_uses_text = False;
        if (is_grouped && can_output && query.output) {
            can_group = True;
            if (query.group_by) {
                foreach hash<DataProviderFieldReference> gf in (query.group_by) {
                    *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(gf);
                    if (!cref || !cols.hasKey(cref.field)) {
                        can_group = False;
                        break;
                    }
                    string cls = columnPushClass(cols{cref.field}, drv);
                    if (cls == "local" || (cls == "text" && !allow_text)) {
                        can_group = False;
                        break;
                    }
                    if (cls == "text") {
                        group_uses_text = True;
                    }
                }
            }
            if (can_group) {
                foreach hash<DataProviderQueryOutput> o in (query.output) {
                    if (!exists o.aggregate) {
                        continue;
                    }
                    if (o.aggregate == DataProviderAggregate::Count) {
                        continue;
                    }
                    if (o.aggregate != DataProviderAggregate::CountValues
                            && o.aggregate != DataProviderAggregate::Min
                            && o.aggregate != DataProviderAggregate::Max) {
                        can_group = False;
                        break;
                    }
                    if (!(o.expression instanceof hash<DataProviderFieldReference>)) {
                        can_group = False;
                        break;
                    }
                    *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(
                        cast<hash<DataProviderFieldReference>>(o.expression));
                    if (!cref || !cols.hasKey(cref.field)) {
                        can_group = False;
                        break;
                    }
                    string cls = columnPushClass(cols{cref.field}, drv);
                    if (o.aggregate == DataProviderAggregate::CountValues) {
                        # Oracle treats "" as NULL, altering CountValues on text/non-exact columns
                        if (drv == "oracle" && cls != "exact_num" && cls != "exact_date" && cls != "exact_time") {
                            can_group = False;
                            break;
                        }
                    } else {
                        # Min / Max require exact orderable column (or text when source_text=True)
                        if (cls == "local" || (cls == "text" && !allow_text)) {
                            can_group = False;
                            break;
                        }
                        if (cls == "text") {
                            group_uses_text = True;
                        }
                    }
                }
            }
        }

        # 4. ORDER BY: pushable only if nulls_last is supported, output/group is pushed, and every order key maps
        #    to a proven exact column/aggregate (or text when source_text=True)
        bool order_uses_text = False;
        if (nulls_last && query.order_by) {
            bool base_ok = is_grouped ? can_group : can_output;
            if (base_ok) {
                can_order = True;
                foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                    if (query.output) {
                        if (!out_map.hasKey(ord.name)) {
                            can_order = False;
                            break;
                        }
                        hash<DataProviderQueryOutput> o = out_map{ord.name};
                        if (exists o.aggregate) {
                            if (o.aggregate == DataProviderAggregate::Count
                                    || o.aggregate == DataProviderAggregate::CountValues) {
                                # Integer count result is always exact
                                continue;
                            }
                            if (o.aggregate != DataProviderAggregate::Min
                                    && o.aggregate != DataProviderAggregate::Max) {
                                can_order = False;
                                break;
                            }
                            if (!(o.expression instanceof hash<DataProviderFieldReference>)) {
                                can_order = False;
                                break;
                            }
                            *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(
                                cast<hash<DataProviderFieldReference>>(o.expression));
                            if (!cref || !cols.hasKey(cref.field)) {
                                can_order = False;
                                break;
                            }
                            string cls = columnPushClass(cols{cref.field}, drv);
                            if (cls == "local" || (cls == "text" && !allow_text)) {
                                can_order = False;
                                break;
                            }
                            if (cls == "text") {
                                order_uses_text = True;
                            }
                        } else if (o.expression instanceof hash<DataProviderFieldReference>) {
                            *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(
                                cast<hash<DataProviderFieldReference>>(o.expression));
                            if (!cref || !cols.hasKey(cref.field)) {
                                can_order = False;
                                break;
                            }
                            string cls = columnPushClass(cols{cref.field}, drv);
                            if (cls == "local" || (cls == "text" && !allow_text)) {
                                can_order = False;
                                break;
                            }
                            if (cls == "text") {
                                order_uses_text = True;
                            }
                        } else {
                            can_order = False;
                            break;
                        }
                    } else {
                        if (!cols.hasKey(ord.name)) {
                            can_order = False;
                            break;
                        }
                        string cls = columnPushClass(cols{ord.name}, drv);
                        if (cls == "local" || (cls == "text" && !allow_text)) {
                            can_order = False;
                            break;
                        }
                        if (cls == "text") {
                            order_uses_text = True;
                        }
                    }
                }
            }
        }

        # 5. LIMIT / OFFSET: pushed only with a pushed order, or ungrouped on a table with a primary key;
        #    offset requires limit > 0 and non-Sybase
        bool slice_order_ok = (query.order_by && can_order) || (!is_grouped && has_pk);
        if (!exists query.limit || query.limit == 0 || slice_order_ok) {
            can_limit = True;
        }
        if (!exists query.offset || query.offset == 0
                || (drv != "sybase" && exists query.limit && query.limit > 0 && slice_order_ok)) {
            can_offset = True;
        }

        # exact_text_ok is True ONLY when no text column/literal is involved in pushed clauses
        exact_text_ok = !(where_uses_text || group_uses_text || order_uses_text);

        return <DataProviderQueryCapabilities>{
            "complete_results": True,
            "supports_where": can_where,
            "supports_output": can_output,
            "supports_group_by": can_group,
            "supports_having": False,
            "supports_order_by": can_order,
            "supports_mixed_order_direction": can_order,
            "supports_nulls_last": can_order,
            "supports_limit": can_limit,
            "supports_offset": can_offset,
            "supports_exact_text": exact_text_ok,
            # Conservative: exact arbitrary-precision decimal sums run in the local decimal accumulator
            "supports_exact_decimal_sum": False,
            "supports_count_requests": False,
            "supported_operators": ops,
            "supported_aggregates": {
                "count": True,
                "count_values": True,
                "min": True,
                "max": True,
            },
            "max_in_list": drv == "oracle" ? 1000 : NOTHING,
        };
    }

    #! Executes pushed @ref DataProvider::DataProviderQuery "DataProviderQuery" clauses natively via SqlUtil
    /** All values are passed as bind parameters via SqlUtil; every output whose name is not exactly its own unmodified
        table column receives a generated lowercase alias (\c __dpq_N) that collides with neither table columns nor any
        user output name (compared case-insensitively), and is mapped back locally.

        @note When pushing \c order_by together with \c limit or \c offset on a driver that requires unique ordering,
        \c orderby_no_unique is passed so non-unique orders can execute natively; the relative order of equal rows
        (ties) is unspecified.

        @since DbDataProvider 2.27
    */
    private AbstractDataProviderRecordIterator searchQueryImpl(hash<DataProviderQueryPlan> plan) {
        hash<auto> spec = plan.execution_spec;
        hash<DataProviderQuery> query = spec.query;
        hash<auto> sql_opts = spec.search_options ?? {};
        hash<string, string> alias_map;
        hash<string, string> out_to_sql;
        # Pre-seed used_aliases (lowercased) with all table columns and all user output names so generated __dpq_N
        # aliases never collide with any column or caller-supplied name (compared without regard to case)
        Columns cols = table.describe();
        hash<string, bool> used_aliases;
        foreach string cname in (keys cols) {
            used_aliases{cname.lwr()} = True;
        }
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                used_aliases{o.name.lwr()} = True;
            }
        }
        int gen_idx = 0;
        bool is_sqlite = table.getDatasource().getDriverName() == "sqlite3";
        *hash<string, int> sqlite_conv;

        if (spec.push_group) {
            list<auto> sql_cols = ();
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (exists o.aggregate) {
                    string sql_alias = allocUniqueSqlAlias(\used_aliases, \gen_idx);
                    alias_map{sql_alias} = o.name;
                    out_to_sql{o.name} = sql_alias;
                    switch (o.aggregate) {
                        case DataProviderAggregate::Count:
                            push sql_cols, cop_as(cop_count(), sql_alias);
                            break;
                        case DataProviderAggregate::CountValues: {
                            string col = cast<hash<DataProviderFieldReference>>(o.expression).field;
                            push sql_cols, cop_as(cop_count(col), sql_alias);
                            break;
                        }
                        case DataProviderAggregate::Min: {
                            string col = cast<hash<DataProviderFieldReference>>(o.expression).field;
                            push sql_cols, cop_as(cop_min(col), sql_alias);
                            break;
                        }
                        case DataProviderAggregate::Max: {
                            string col = cast<hash<DataProviderFieldReference>>(o.expression).field;
                            push sql_cols, cop_as(cop_max(col), sql_alias);
                            break;
                        }
                        default:
                            throw "QUERY-INTERNAL-ERROR", sprintf("unexpected pushed aggregate %y", o.aggregate);
                    }
                } else {
                    string col = cast<hash<DataProviderFieldReference>>(o.expression).field;
                    if (o.name == col && !o.name.lwr().startsWith("__dpq_")) {
                        out_to_sql{o.name} = col;
                        push sql_cols, col;
                    } else {
                        string sql_alias = allocUniqueSqlAlias(\used_aliases, \gen_idx);
                        alias_map{sql_alias} = o.name;
                        out_to_sql{o.name} = sql_alias;
                        if (is_sqlite && cols.hasKey(col)) {
                            if (cols{col}.qore_type == Type::Date) {
                                sqlite_conv{sql_alias} = NT_DATE;
                            } else if (cols{col}.qore_type == Type::Boolean) {
                                sqlite_conv{sql_alias} = NT_BOOLEAN;
                            }
                        }
                        push sql_cols, cop_as(col, sql_alias);
                    }
                }
            }
            sql_opts.columns = sql_cols;
            if (query.group_by) {
                sql_opts.groupby = map $1.field, query.group_by;
            }
        } else if (spec.push_output && query.output) {
            list<auto> sql_cols = ();
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                string col = cast<hash<DataProviderFieldReference>>(o.expression).field;
                if (o.name == col && !o.name.lwr().startsWith("__dpq_")) {
                    out_to_sql{o.name} = col;
                    push sql_cols, col;
                } else {
                    string sql_alias = allocUniqueSqlAlias(\used_aliases, \gen_idx);
                    alias_map{sql_alias} = o.name;
                    out_to_sql{o.name} = sql_alias;
                    if (is_sqlite && cols.hasKey(col)) {
                        if (cols{col}.qore_type == Type::Date) {
                            sqlite_conv{sql_alias} = NT_DATE;
                        } else if (cols{col}.qore_type == Type::Boolean) {
                            sqlite_conv{sql_alias} = NT_BOOLEAN;
                        }
                    }
                    push sql_cols, cop_as(col, sql_alias);
                }
            }
            sql_opts.columns = sql_cols;
        }

        if (spec.push_order && query.order_by) {
            list<auto> ob = ();
            foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                string col = out_to_sql{ord.name} ?? ord.name;
                push ob, {
                    "column": col,
                    "desc": ord.desc,
                    "nulls": "last",
                };
            }
            sql_opts.orderby = ob;
            if ((spec.push_limit || spec.push_offset) && table.requireUniqueOrderByWithOffsetLimit()) {
                sql_opts.orderby_no_unique = True;
            }
        }

        if (spec.push_offset && exists query.offset) {
            sql_opts.offset = query.offset;
        }
        if (spec.push_limit && exists query.limit) {
            sql_opts.limit = query.limit;
        }

        AbstractDataProviderRecordIterator src = DbTableReadHelper::getReadIterator(table, spec.source_where, sql_opts);
        if (alias_map) {
            src = new DbQueryAliasRecordIterator(src, alias_map, sqlite_conv);
        }
        return new DataProviderQueryRecordIterator(src, spec);
    }

    #! Allowlist of non-text column types with exact database comparison/ordering (whole type name match)
    /** Matches ONLY exact integer, decimal/numeric, and (on drivers that store timestamps as instants, not text or
        binary rowversions) date/time types. Rejects prefixes like \c interval, \c int4range, \c int8multirange,
        \c daterange, \c integer[], \c date[], floats, text, unknown/empty types, SQLite date/time columns (stored
        as text with UTC offset), and SQL Server/Sybase \c timestamp (binary rowversion).
    */
    static bool isExactOrderableTypeName(string native_type, string drv) {
        string nt = trim(native_type.lwr());
        nt =~ s/\s+/ /g;
        if (!nt.val()) {
            return False;
        }
        # Exact integer types (whole type name match)
        if (nt =~ /^(tinyint|smallint|mediumint|int|integer|bigint|int2|int4|int8|serial|smallserial|bigserial)( ?\([^)]+\))?( unsigned)?$/) {
            return True;
        }
        # Exact decimal/numeric types: NOT exact on sqlite3 (SQLITE_FLOAT affinity)
        if (drv != "sqlite3"
                && nt =~ /^(numeric|decimal|number)( ?\([^)]+\))?( unsigned)?$/) {
            return True;
        }
        # Date/time types: NOT exact on sqlite3 (stored as text with UTC offset);
        # "timestamp" on mssql/freetds/sybase is a binary rowversion, not a time
        if (drv == "sqlite3") {
            return False;
        }
        if (nt =~ /^(date|time|timetz|datetime|datetime2|timestamp|timestamptz)( ?\([^)]+\))?( (with|without) time zone)?$/) {
            if ((drv == "mssql" || drv == "freetds" || drv == "sybase") && nt == "timestamp") {
                return False;
            }
            return True;
        }
        return False;
    }

    #! Allowlist of SQL text/character column types (pushable ONLY when source_text=True)
    static bool isTextTypeName(string native_type) {
        string nt = trim(native_type.lwr());
        nt =~ s/\s+/ /g;
        if (!nt.val()) {
            return False;
        }
        return nt =~ /^(char|nchar|varchar|nvarchar|varchar2|nvarchar2|character|character varying|text|tinytext|mediumtext|longtext|clob|nclob|string|citext)( ?\([^)]+\))?$/;
    }

    #! Classifies a native column type name as \c "exact_num", \c "exact_date", \c "exact_time", \c "text", or \c "local"
    #! (everything else is never pushed, even with source_text=True)
    static string columnTypePushClass(string native_type, string drv) {
        if (DbTableDataProvider::isExactOrderableTypeName(native_type, drv)) {
            string nt = trim(native_type.lwr());
            nt =~ s/\s+/ /g;
            if (nt =~ /^(time|timetz)\b/) {
                return "exact_time";
            }
            if (nt =~ /^(date|datetime|datetime2|timestamp|timestamptz)\b/) {
                return "exact_date";
            }
            return "exact_num";
        }
        if (DbTableDataProvider::isTextTypeName(native_type)) {
            return "text";
        }
        return "local";
    }

    #! Classifies a column as \c "exact_num", \c "exact_date", \c "exact_time", \c "text", or \c "local"
    #! (everything else is never pushed, even with source_text=True)
    private static string columnPushClass(AbstractColumn col, string drv) {
        return DbTableDataProvider::columnTypePushClass(col.native_type, drv);
    }

    #! Returns @ref True if every node in \a exp can be pushed with exact semantics (or text semantics when \a allow_text)
    static bool exprCanPush(hash<DataProviderExpression> exp, Columns cols, string drv, bool allow_text,
            reference<bool> uses_text) {
        string op = exp.exp;
        bool is_logical = (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT);
        bool has_num_col = False;
        bool has_date_col = False;
        bool has_time_col = False;
        bool has_text_col = False;
        bool has_num_lit = False;
        bool has_date_lit = False;
        bool has_str_lit = False;
        bool has_null_lit = False;
        foreach auto arg in (exp.args) {
            if (DataProviderQueryEvaluator::isNanValue(arg)) {
                return False;
            }
            int tc = arg.typeCode();
            if (tc == NT_NULL || tc == NT_NOTHING) {
                has_null_lit = True;
            } else if (tc == NT_INT) {
                has_num_lit = True;
            } else if (tc == NT_NUMBER) {
                # Infinite numbers and SQLite text-bound numbers stay local
                if (arg.infp() || drv == "sqlite3") {
                    return False;
                }
                has_num_lit = True;
            } else if (tc == NT_DATE) {
                has_date_lit = True;
            } else if (tc == NT_STRING) {
                has_str_lit = True;
                uses_text = True;
                if (!allow_text) {
                    return False;
                }
                if (drv == "oracle" && arg == "") {
                    return False;
                }
            } else if (tc == NT_LIST) {
                if (arg.empty()) {
                    # Empty IN list stays local to avoid driver-dependent SQL syntax errors
                    return False;
                }
                foreach auto elem in (arg) {
                    if (DataProviderQueryEvaluator::isNanValue(elem)) {
                        return False;
                    }
                    int etc = elem.typeCode();
                    if (etc == NT_NULL || etc == NT_NOTHING) {
                        has_null_lit = True;
                    } else if (etc == NT_INT) {
                        has_num_lit = True;
                    } else if (etc == NT_NUMBER) {
                        if (elem.infp() || drv == "sqlite3") {
                            return False;
                        }
                        has_num_lit = True;
                    } else if (etc == NT_DATE) {
                        has_date_lit = True;
                    } else if (etc == NT_STRING) {
                        has_str_lit = True;
                        uses_text = True;
                        if (!allow_text) {
                            return False;
                        }
                        if (drv == "oracle" && elem == "") {
                            return False;
                        }
                    } else {
                        # Floats, booleans, binary, nested containers, etc. stay local
                        return False;
                    }
                }
            } else if (arg instanceof hash<DataProviderFieldReference>) {
                *hash<DataProviderFieldReference> cref = DbTableDataProvider::getColumnReference(
                    cast<hash<DataProviderFieldReference>>(arg));
                if (!cref || !cols.hasKey(cref.field)) {
                    return False;
                }
                string cls = columnPushClass(cols{cref.field}, drv);
                if (cls == "local") {
                    return False;
                }
                if (cls == "text") {
                    has_text_col = True;
                    uses_text = True;
                    if (!allow_text) {
                        return False;
                    }
                } else if (cls == "exact_time") {
                    has_time_col = True;
                } else if (cls == "exact_date") {
                    has_date_col = True;
                } else {
                    has_num_col = True;
                }
            } else if (arg instanceof hash<DataProviderExpression>) {
                if (!exprCanPush(cast<hash<DataProviderExpression>>(arg), cols, drv, allow_text, \uses_text)) {
                    return False;
                }
            } else {
                # Floats, booleans, binary, arbitrary hashes/objects stay local
                return False;
            }
        }
        # Never push a comparison without any table column (e.g. literal == literal)
        int n_col_classes = int(has_num_col) + int(has_date_col) + int(has_time_col) + int(has_text_col);
        if (!is_logical && n_col_classes == 0) {
            return False;
        }
        # Never push mixed column classes (e.g. date vs time, or num vs text) or cross-class literals
        if (n_col_classes > 1) {
            return False;
        }
        if (has_str_lit && (has_num_col || has_date_col || has_time_col)) {
            return False;
        }
        if (has_num_lit && (has_text_col || has_date_col || has_time_col)) {
            return False;
        }
        if (has_date_lit && (has_text_col || has_num_col || has_time_col)) {
            return False;
        }
        # On Oracle, "" == NULL, so NULL comparisons on text columns stay local
        if (drv == "oracle" && has_text_col && has_null_lit && (op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE)) {
            return False;
        }
        return True;
    }

    #! Allocates a short, unique generated SQL alias that collides with neither table columns nor earlier aliases
    #! (compared without regard to case)
    private static string allocUniqueSqlAlias(reference<hash<string, bool>> used_aliases, reference<int> gen_idx) {
        while (True) {
            string cand = sprintf("__dpq_%d", gen_idx++);
            if (!used_aliases{cand.lwr()}) {
                used_aliases{cand.lwr()} = True;
                return cand;
            }
        }
    }

    #! Returns the field reference to the column of a field reference of an expression, or @ref nothing
    /** The field of a field reference is a field path
        (@ref DataProvider::AbstractDataProvider::getFieldPath() "AbstractDataProvider::getFieldPath()"): a path of one key is the column of that name, and SqlUtil quotes it if
        it is a reserved word.  A path of more than one key, and a key with a dot, which SqlUtil reads as an alias and
        a column, cannot be named as a column.

        @par Example:
        @code{.py}
# the field "order_id" is the column of that name: column is {"field": "order_id"}
*hash<DataProviderFieldReference> column = DbTableDataProvider::getColumnReference(
    <DataProviderFieldReference>{"field": "order_id"});
# the field "customer.region" is a path of two keys, which is not a column: column is NOTHING
column = DbTableDataProvider::getColumnReference(<DataProviderFieldReference>{"field": "customer.region"});
        @endcode

        @param ref the field reference

        @return the field reference to the column, or @ref nothing if the field cannot be named as a column

        @since DbDataProvider 2.5
    */
    static *hash<DataProviderFieldReference> getColumnReference(hash<DataProviderFieldReference> ref) {
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        if (path.size() != 1 || path[0].find(".") >= 0) {
            return;
        }
        return <DataProviderFieldReference>{"field": path[0]};
    }

    #! Returns a condition for an update or a delete with the field references of an expression given as columns
    /** A condition that is not an expression is a SqlUtil where hash and is returned as it is

        @par Example:
        @code{.py}
# the condition of a delete names its columns by field paths of one key
*hash<auto> cond = DbTableDataProvider::getColumnCondition(
    DataProvider::parseDpqlExpression('@status == "cancelled" && @"order\\.ref" == 1'));
# throws UNSUPPORTED-FIELD-REFERENCE: "order.ref" has a dot, which SqlUtil would read as an alias and a column
        @endcode

        @param where_cond the condition

        @return the condition with the field references of an expression as columns

        @throw UNSUPPORTED-FIELD-REFERENCE a field of the expression is a field path that cannot be named as a column

        @since DbDataProvider 2.5
    */
    static *hash<auto> getColumnCondition(*hash<auto> where_cond) {
        if (!(where_cond instanceof hash<DataProviderExpression>)) {
            return where_cond;
        }
        return AbstractDataProvider::translateFieldReferences(cast<hash<DataProviderExpression>>(where_cond),
            hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> ref) {
                *hash<DataProviderFieldReference> column = DbTableDataProvider::getColumnReference(ref);
                if (!column) {
                    # the path is given as it is written
                    throw "UNSUPPORTED-FIELD-REFERENCE", sprintf("the field \"%s\" is not a column of the table: a "
                        "field path of more than one key, or a key with a dot, cannot be used in a condition of an "
                        "update or a delete", ref.field);
                }
                return column;
            });
    }

    #! Returns the condition of an update or a delete to give to the table
    /** @throw FIELD-VALUE-ERROR a number that is compared with an integer column has a fraction that would be lost
        @throw UNSUPPORTED-FIELD-REFERENCE a field of the expression is a field path that cannot be named as a column
    */
    private *hash<auto> getMutationCondition(*hash<auto> where_cond) {
        return DbTableReadHelper::getNumberCondition(table, DbTableDataProvider::getColumnCondition(where_cond));
    }

    #! Returns expression info annotated with native pushdown capability
    private hash<string, hash<DataProviderExpressionInfo>> getTableExpressionInfo() {
        return DbTableReadHelper::getTableExpressionInfo(table);
    }

    #! Refuses each search option that an update or a delete does not carry out, before anything is changed
    /** An update or a delete changes all rows of the table that match the condition.  A search option is refused unless
        it is in @ref MutationOptions, so that an option that would select other rows is never left out silently.  An
        option without a value is not given; an offset of 0, and an empty \c groupby or \c having, select nothing
    */
    private:internal checkMutationOptions(string what, *hash<auto> search_options) {
        foreach hash<auto> i in (search_options.pairIterator()) {
            if (MutationOptions{i.key} || i.value === NOTHING || i.value === NULL
                    || (EmptyOptions{i.key} && !i.value)) {
                continue;
            }
            throw "SEARCH-OPTION-ERROR", sprintf("%s in table %y does not support the search option %y; it would "
                "change all matching records without regard to the option; use \"max_records\" to refuse a change of "
                "too many records", what, table.getName(), i.key);
        }
    }

    #! Returns the options that an update or a delete refuses
    private:internal list<string> getRefusedMutationOptions() {
        return keys (getSearchOptions() - keys MutationOptions);
    }

    #! Returns the options of an update action; the search options that an update refuses are not among them
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForUpdateWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return AbstractDataProvider::tryGetActionOptionsForUpdateWithOptionsImpl(action, options)
            - getRefusedMutationOptions();
    }

    #! Returns the options of a delete action; the search options that a delete refuses are not among them
    private *hash<string, hash<ActionOptionInfo>> tryGetActionOptionsForDeleteWithOptionsImpl(
            hash<DataProviderActionInfo> action, *hash<auto> options) {
        return AbstractDataProvider::tryGetActionOptionsForDeleteWithOptionsImpl(action, options)
            - getRefusedMutationOptions();
    }

    #! Updates a single record matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record to be update
        @param search_options the search options (see @ref SearchOptions) after processing by validateSearchOptions()

        @throw UPDATE-SINGLE-RECORD-ERROR if the update would update more than one record
        @throw SEARCH-OPTION-ERROR an option that selects records was given (see @ref SearchOptions); no record
        is changed

        @note this API will commit the row to the database unless the datasource was already in a transaction before
        this call
    */
    private bool updateSingleRecordImpl(hash<auto> set, hash<auto> where_cond, *hash<auto> search_options) {
        checkMutationOptions("an update", search_options);
        where_cond = getMutationCondition(where_cond);
        DbOperationTransactionHelper trans(table);
        AbstractSavepointHelper sp = table.getSavepointHelper();
        int rows;
        try {
            rows = table.update(set, where_cond);
        } catch (hash<ExceptionInfo> ex) {
            sp.rollback();
            trans.setUndone();
            rethrow;
        }
        if (rows > 1) {
            sp.rollback();
            trans.setUndone();
            throw "UPDATE-SINGLE-RECORD-ERROR", sprintf("%d records matched; the update has been rolled back; "
                "search args: %y (set: %y)", rows, search_options, set);
        }
        return rows.toBool();
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record(s) to be updated
        @param search_options the search options (see @ref SearchOptions) after processing by validateSearchOptions()

        @return the number of records updated

        @throw SEARCH-OPTION-ERROR an option that selects records was given (see @ref SearchOptions); no record
        is changed

        @note this API will commit the row to the database unless the datasource was already in a transaction before
        this call
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        checkMutationOptions("an update", search_options);
        where_cond = getMutationCondition(where_cond);
        *int max_records = search_options.max_records;
        if (max_records > 0) {
            DbOperationTransactionHelper trans(table);
            AbstractSavepointHelper sp = table.getSavepointHelper();
            int rows;
            try {
                rows = table.update(set, where_cond);
            } catch (hash<ExceptionInfo> ex) {
                sp.rollback();
                trans.setUndone();
                rethrow;
            }
            if (rows > max_records) {
                sp.rollback();
                trans.setUndone();
                throw "MAX-RECORDS-EXCEEDED", sprintf("The maximum number of records (max_records = %d) has been "
                    "exceeded by an update affecting %d records; the update has been rolled back", max_records, rows);
            }
            return rows;
        }
        DbOperationTransactionHelper trans(table);
        return table.update(set, where_cond);
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the search options (see @ref SearchOptions) after processing by validateSearchOptions()

        @return the number of records deleted

        @throw INVALID-OPERATION the data provider does not support record updating
        @throw SEARCH-OPTION-ERROR an option that selects records was given (see @ref SearchOptions); no record
        is changed

        @note this API will commit the row to the database unless the datasource was already in a transaction before
        this call
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        checkMutationOptions("a delete", search_options);
        where_cond = getMutationCondition(where_cond);
        *int max_records = search_options.max_records;
        if (max_records > 0) {
            DbOperationTransactionHelper trans(table);
            AbstractSavepointHelper sp = table.getSavepointHelper();
            int rows;
            try {
                rows = table.del(where_cond);
            } catch (hash<ExceptionInfo> ex) {
                sp.rollback();
                trans.setUndone();
                rethrow;
            }
            if (rows > max_records) {
                sp.rollback();
                trans.setUndone();
                throw "MAX-RECORDS-EXCEEDED", sprintf("The maximum number of records (max_records = %d) has been "
                    "exceeded by a delete affecting %d records; the delete has been rolled back", max_records, rows);
            }
            return rows;
        }
        DbOperationTransactionHelper trans(table);
        return table.del(where_cond);
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Creates a new field
    /**
        @param field the field to add
        @param field_add_options the options for adding the new field

        @since DataProvider 2.0
    */
    private addFieldImpl(AbstractDataField field, *hash<auto> field_add_options) {
        hash<auto> table_desc = table.getDescriptionHash();
        if (table_desc.columns{field.getName()}) {
            throw "ADD-FIELD-ERROR", sprintf("field %y already exists in %y", field.getName(), table.getName());
        }

        hash<GenericColumnInfo> col = DbDataProvider::getColumnDesc(getTableDatabase(), field, field_add_options);
        table_desc.columns{field.getName()} = col;

        alignTable(table_desc);
    }

    #! Updates an existing field
    /** @param name the name of the current field to update
        @param field the new definition of the field
        @param field_update_options the options for adding the new field

        @since DataProvider 2.0
    */
    private updateFieldImpl(string name, AbstractDataField field, *hash<auto> field_update_options) {
        hash<auto> table_desc = table.getDescriptionHash();
        if (!table_desc.columns{name}) {
            throw "UPDATE-FIELD-ERROR", sprintf("old field %y does not exist in %y; known fields: %y", name,
                table.getName(), keys table_desc.columns);
        }

        hash<GenericColumnInfo> col = DbDataProvider::getColumnDesc(getTableDatabase(), field,
            field_update_options);
        hash<auto> align_opts;
        if (name != field.getName()) {
            if (table_desc.columns{field.getName()}) {
                throw "UPDATE-FIELD-ERROR", sprintf("new field %y already exists in %y", field.getName(),
                    table.getName());
            }
            AbstractDataProviderType old_type = table.getRecordType(){name}.getType();
            AbstractDataProviderType new_type = field.getType();
            if (old_type.getBaseTypeCode() == new_type.getBaseTypeCode()
                    && old_type.isOrNothingType() == new_type.isOrNothingType()
                    && old_type.getOptions() == new_type.getOptions()) {
                # A logical rename must not implicitly remap an existing vendor-native type (for example SQLite
                # TEXT to VARCHAR). Preserve its physical definition while applying nullable/default/comment changes.
                col = cast<hash<GenericColumnInfo>>(table_desc.columns{name}
                    + col{"default_value", "notnull", "comment"});
            }
            remove table_desc.columns{name};
            align_opts.column_map{name} = field.getName();
        }
        table_desc.columns{field.getName()} = col;

        alignTable(table_desc, align_opts);
    }

    #! Deletes an existing field
    /** @param name the name of the field to delete
        @param field_delete_options the options for deleting the new field

        @since DataProvider 2.0
    */
    private deleteFieldImpl(string name, *hash<auto> field_delete_options) {
        hash<auto> table_desc = table.getDescriptionHash();
        if (!table_desc.columns{name}) {
            throw "DELETE-FIELD-ERROR", sprintf("field %y does not exist in %y; known fields: %y", name,
                table.getName(), keys table_desc.columns);
        }

        if (*list<auto> sqll = table.getDropColumnSql(name)) {
            execDdlSql(sqll);
        }
    }

    # aligns the table with the given description; private:internal, as it runs the SQL that the table gives on the
    # table's connection (qore#8977)
    private:internal alignTable(hash<auto> table_desc, *hash<auto> align_opts) {
        # the template belongs to the table's owner, as the tables that the library creates on the connection of
        # another object do, and it is made on the connection of the table that aligns it (qore#8977)
        AbstractTable t = table;
        AbstractTable new_table = AbstractTable::getTable(t.getDatasource(), t.getName(), {"datasource_of": t});
        new_table.setupTable(table_desc);

        if (*list<auto> sqll = t.getAlignSql(new_table, align_opts)) {
            execDdlSql(sqll);
        }
    }

    # executes the given DDL SQL string list on the table's connection; private:internal, as it runs any SQL that it
    # is given: a subclass that restricted code declares over a table that it was lent would run SQL of its own on the
    # lent table's connection (qore#8977)
    private:internal execDdlSql(list<auto> sqll) {
        AbstractDatasource ds = table.getDatasource();
        {
            DbOperationTransactionHelper trans(ds);
            # execute alignment
            string sql;
            on_error {
                LoggerWrapper::error("DbTableDataProvider %y DDL: %s: SQL: %s", table.getName(),
                    log_get_masked_exception_summary($1), sql);
            }
            map ds.execRaw(sql = $1), sqll;
            table.clear();
        }
        info("DbTableDataProvider %y DDL: %s", table.getName(), (foldl $1 + "\n" + $2, sqll));
    }

    #! Returns @ref True if the current thread is in a transaction
    /** @return @ref True if the current thread is in a transaction
    */
    private bool currentThreadInTransactionImpl() {
        return table.getDatasource().currentThreadInTransaction();
    }
}

#! Internal record iterator mapping safe generated SQL column aliases back to query output names (qore#10458)
class DbQueryAliasRecordIterator inherits AbstractDataProviderRecordIterator {
    private {
        AbstractDataProviderRecordIterator src;
        hash<string, string> alias_map;
        *hash<string, int> sqlite_conv;
    }

    constructor(AbstractDataProviderRecordIterator src, hash<string, string> alias_map,
            *hash<string, int> sqlite_conv) {
        self.src = src;
        self.alias_map = alias_map;
        self.sqlite_conv = sqlite_conv;
    }

    bool valid() {
        return src.valid();
    }

    hash<auto> getValue() {
        hash<auto> row = src.getValue();
        hash<auto> rv = {};
        foreach hash<auto> i in (row.pairIterator()) {
            string out_name = alias_map{i.key} ?? i.key;
            auto val = i.value;
            if (sqlite_conv && exists sqlite_conv{i.key}) {
                val = DbTableReadHelper::sqliteValue(sqlite_conv{i.key}, val);
            }
            rv{out_name} = val;
        }
        return rv;
    }

    *hash<string, AbstractDataField> getRecordType() {
        return NOTHING;
    }

    private bool nextImpl() {
        return src.next();
    }
}
}
