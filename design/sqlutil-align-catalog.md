# Catalog Reads of a Schema Alignment

`AbstractDatabase::getAlignSql()` compares every object of a schema description with the database.  With one query per
object and property, an up-to-date schema of 200 tables took about 3,400 statements, which on a connection with a
round trip of 50 ms is minutes.  A driver can read the catalog for all the objects at once instead (qore#9714).  PostgreSQL
does; the other drivers have no reader and read each object.

## Parts

- `AbstractAlignCatalog` (`qlib/SqlUtil/AbstractAlignCatalog.qc`): the reader of one `getAlignSql()` call.  The driver
  hook `AbstractDatabase::getAlignCatalogImpl()` creates it, and a `thread_local` variable of the module holds it for the
  call, so table and database objects need no new option and objects that outlive the call read the catalog themselves.
  `sqlutil_get_align_catalog(ds)` gives it only for the datasource of the alignment.
- `PgsqlAlignCatalog` (`qlib/PgsqlSqlUtilBase.qm`): the PostgreSQL reader.  Catalog queries of the alignment go through
  `pgsql_catalog_select()` and `pgsql_catalog_select_row()`, which name the kind of the object and what each `%v` is.

## The query for all objects

The query for one object is not rewritten: its `%v` are replaced with columns of a list of names, and it is joined
laterally to that list (at most 1000 names per statement).  So each object gets the rows of its own query in the order
of its own query, and the code that reads the rows is the same with and without the reader.

One object must not fail the statement for the others.  `%v::regclass` becomes `to_regclass()`, which gives NULL for a
table that does not exist.  Objects in a schema on which the role has no `USAGE` privilege are dropped from the list in
the statement, as `regclass` conversions raise an error for them.  `pg_get_functiondef()` is not called for aggregates.
A name that is not valid, or that the encoding of the database may not have, is left out of the list, and so is a table
whose schema is given without quotes and with upper-case letters: `regclass` reads such a schema in lower case, and the
other queries as it is.  An object that is not found that way, or is not in the list, or gives more than one row where
one is expected, is read alone, which gives the same result or raises the same error as before.  A part of the list in
which no object is found counts as read, so the statement is not repeated for each of them.  The list has only the
objects that are described, not the old names of the rename maps nor tables that only foreign constraints name: the
alignment reads less of those, so the statement could fail for something that the alignment does not read.

One statement does the work of up to 1000, so a `statement_timeout` applies to that work as a whole.

All reads call `select()` and `selectRow()` of the datasource, not `vselect()` and `vselectRow()`: a subclass of a
datasource can override the former alone.

A query that takes other arguments than the names of its object cannot use these functions.

## When the database changes

`sql_callback` and `error_callback` can run any SQL, so everything is dropped after each call, also when it raises an
exception.  The code of a callback, also of an `info_callback`, runs without the reader.  An `info_callback` drops
nothing, because it is called for each unchanged object too; that it must not change the schema is documented.

After a change, the first requests for a query are single reads.  Only when more requests follow without a change is it
run for all objects again, and the number of single reads before that doubles each time.  So a query for all objects
always takes the place of the single read of the request it is run for, and an alignment that changes n tables runs a
query for all objects at most about log2(n) times.  A few statements can be added to what single reads take: one for the
default schema, when the description has names without a schema and the request is for an object with one; one for the
encoding of the database, when a name is not in ASCII; and the single reads of the objects that cannot be read with the
others.
