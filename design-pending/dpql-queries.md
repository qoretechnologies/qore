# DPQL Queries with Output and Joins

Copyright (C) 2026 Qore Technologies, s.r.o.

**Status:** Draft of 2026-12-29, proposed for Qore 3.1; not built yet.

## 1. Summary

DPQL is today a language for **conditions**: it says which records are wanted. This proposal adds which fields come out,
grouping, order and limits, and later data from a second source. The work has four steps: (a) a typed query object in
`DataProvider`, a plan that says what runs where, and DPQL conditions for MongoDB collections; (b) DPQL text for such a
query on one provider; (c) joins inside one source, done by the source; (d) joins across providers, done by an executor
in `DataProvider`.

The first use is a report: suppliers must deliver by 06:00 on working days; which have the most late deliveries in a
month, and later: who are their contacts, from another application?

What a user writes (proposed; `searchQuery()` and the text form do not exist):

```qore
%requires DataProvider

# deliveries: any AbstractDataProvider with records, such as a database table
hash<DataProviderQuery> query = DataProvider::parseDpqlQuery('where @due >= 2026-12-01 && @due < 2027-01-01 && @status == "late"
    output @supplier_id as supplier, count() as late, max(@delay_minutes) as worst
    group by @supplier_id
    having @late > 2
    order by @late desc, @supplier
    limit 20');
AbstractDataProviderRecordIterator i = deliveries.searchQuery(query);
map printf("%s: %d late\n", $1.supplier, $1.late), i;
```

Dates without an offset are read in the time zone of the program, as in conditions today.

**DPQL describes, `DataProvider` executes.** All entry points for conditions stay as they are.

## 2. What exists

|!Area|!Today
|DPQL|conditions and expressions: `DpqlParser`, `DpqlSerializer`, `DpqlCompletionProvider`, `DpqlActionSession`, `DpqlWebSocket`; `design/dpql-syntax.md`, `design/dpql-integration.md`
|Search|`searchRecords()` and `searchRecordsBulk()` take a condition and an untyped hash of options
|Split of a condition|`AbstractDataProvider::splitPushdownableExpression()` separates the conjuncts that the source can evaluate from the rest
|Local part in databases|`allow_client_side_filter`, off by default; `limit`, `offset`, `columns` and the record counts are then applied after the local filter, and `groupby`, `having` and computed columns are refused (`DbTableReadHelper.qc`)
|Local work|the processors `select-fields`, `filter-records`, `group-by`, `record-limit`
|Joins|`SqlUtil` has a `join` select option; no data provider offers it. `DataFrame::join()` joins data in memory

### 2.1 Options of the providers

|!Provider|!Output|!Order|!Group, having|!Limit, offset
|`DbTableDataProvider`|`columns`: names or `SqlUtil` column operators|`orderby`: list of strings, `-name` is descending|`groupby`: list; `having`: hash|`limit`, `offset`
|`SalesforceRestObjectDataProvider`|`columns`: names, paths such as `Account.Name`, SOQL functions, operator hashes|`orderby`: list; `orderby_desc`: bool|`groupby`: list; `having`: hash|`limit`, `offset`
|`ServiceNowTableDataProvider`|`columns`: names and paths|`orderby` and `orderbydesc`: a list each|`groupby`: list|`limit`, `offset`
|`ODataEntityDataProvider` (Dataverse)|`columns`|`orderby`: list; `orderby_desc`: bool|`groupby`: list|`limit`
|`ODataEntityDataProvider` (Business Central)|as above|as above|none|`limit`
|`MongoDbCollectionDataProvider`|`projection`: hash of 1 and 0|`sort`: hash of 1 and -1|none; the child `aggregate` takes a pipeline|`limit`, `skip`
|`QdrantCollectionTableDataProvider`|`columns`, `with_payload`, `with_vector`|none (by score)|none|`limit`, `offset`
|`RestSchemaTableDataProvider`|`columns`|options of the collection, such as `sort_by`|none|`limit`, `offset`
|`CsvReadDataProvider` and others on `DefaultRecordIterator`|`columns`|none|none|`limit`, `offset`
|OpenSearch and Elasticsearch index tables|none|none|none; a separate aggregation action|none
|Many application lists|-|`sort`, `sort_by`, `orderby` or `order_by`: a string of the service|-|`limit`, `top` or `page_size`

### 2.2 An option is not yet a guarantee

|!Case|!What happens
|Direction|With `orderby: (a, b)` and `orderby_desc`, Salesforce and OData get `a,b desc`: only `b` descends
|ServiceNow pages|The iterator reads one response and asks for no page links. The service returns at most [10,000 records by default](https://www.servicenow.com/docs/r/xanadu/api-reference/rest-apis/c_TableAPI.html), so a larger result ends without a sign
|ServiceNow groups|`groupby` adds `GROUPBY` to a query of the Table API, whose documentation names only `ORDERBY` and `ORDERBYDESC`. Counts and sums are in the separate [Aggregate API](https://www.servicenow.com/docs/r/api-reference/rest-apis/c_AggregateAPI.html)
|OData groups|The provider sends `$groupby`. Dataverse documents [`$apply=groupby(...)`](https://learn.microsoft.com/en-us/power-apps/developer/data-platform/webapi/query/aggregate-data), for at most 50,000 records, without date and time keys and without order by an aggregate
|OpenSearch and Elasticsearch tables|One request without a size; OpenSearch then [returns 10 hits](https://docs.opensearch.org/latest/search-plugins/searching-data/paginate/)
|MongoDB conditions|The collection takes MongoDB filters only. A DPQL condition is refused with `INVALID-OPERATION`, as the provider does not declare search expressions

So a mapping by name would give wrong reports: each provider has to **declare** what it does exactly, with a test. These
cases need fixes of their own, also without this proposal.

## 3. The query object (step a)

Proposed in `DataProvider`:

```qore
public enum DataProviderAggregate : string {
    Count = "count", CountValues = "count_values", CountDistinct = "count_distinct",
    Sum = "sum", Avg = "avg", Min = "min", Max = "max",
}

public hashdecl DataProviderQueryOutput {
    string name;
    #! A field reference, an expression or a literal value; not given for Count
    auto expression;
    *enum<DataProviderAggregate> aggregate;
}

public hashdecl DataProviderQueryOrder {
    string name;
    bool desc = False;
}

public hashdecl DataProviderQuery {
    *hash<DataProviderExpression> where_cond;
    *list<hash<DataProviderQueryOutput>> output;
    *list<hash<DataProviderFieldReference>> group_by;
    *hash<DataProviderExpression> having;
    *list<hash<DataProviderQueryOrder>> order_by;
    *int limit;
    *int offset;
}
```

Provider options such as `forupdate` or `scope` are given beside it; `columns`, `limit` and the like are refused there.

### 3.1 Meaning

The clauses are evaluated in this order, wherever they run: condition, groups and aggregates with their names, `having`,
other output, order, offset, limit. A source that cannot give this meaning does not get the clause.

|!Part|!Meaning
|Names|Output names are unique; nothing is renamed silently. `having` and the order see output names only, and `having` only group keys and aggregates. Each output name is in each result; without a value it is null
|Groups|With an aggregate or `group_by`, each other output must be a field of `group_by`. Missing and null keys form one group, whose key is null in the result. Without `group_by`, an aggregate gives one record, also for no input
|Aggregates|`Count` counts records. The others leave out null and missing values; without any value, `Sum`, `Avg`, `Min` and `Max` give null, `CountValues` and `CountDistinct` give 0
|Numbers|`Sum` of `int` and `number` values is an exact `number`, so it does not overflow as `int` does; with a `float` it is a `float`, whose last digits depend on the order. `Avg` is `Sum` divided by `CountValues`, done in Qore with 20 significant digits, rounded half up; the source gives the two parts. A source whose sums are not exact does not get them
|Order|Null comes last, ascending and descending. An order that is not unique is not stable between two searches. The plan warns if there is an offset or a limit and no order, or no known unique key in it
|Null and missing|A comparison with either is *unknown*, as in SQL, also `@a == @b` when both are null. `&&`, `\|\|` and `!` use three values: `!unknown` is unknown, `false && unknown` is false, `true \|\| unknown` is true. `where` and `having` keep only true. `@a in (1, null)` is true for 1 and otherwise unknown. Only `== null` and `!= null` with the word `null` in the query test for null or missing; `exists` is true for a null that is present. **Today's evaluation of single conditions has other rules and keeps them**, so one condition can choose other records in a search than in a query (section 15)
|Types|numbers are compared by value, dates as instants. For other pairs of types the comparison is refused when the types are known, and otherwise unknown; today `1 == "1"` is true
|Text|exact, by code points, for equality, `in`, groups, distinct, smallest, largest and order. A source with other rules (collation, case) does not get these parts. With the execution option `source_text` (section 4), its rules hold for the whole query, and a plan with any local work on text is refused

### 3.2 Mapping to today's options

A new method of `AbstractDataProvider`, implemented per provider, returns what the source can do *with exactly the
meaning above*, for a given query: the clauses, the operators, the text rules, the largest list of values and of key
pairs, and whether it always reads the complete result. Then the provider turns the query into its own options:

|!Query|!Database table|!Salesforce|!ServiceNow|!Dataverse|!MongoDB
|output|`columns` with `cop_as()`|`columns`, aliases only for functions|`columns`; names locally|`columns`; names locally|`$project`
|aggregates|`cop_count()`, `cop_sum()`, ...|SOQL functions with alias|local, later the Aggregate API|local, later `$apply`|`$group`
|`having`|`having`|`having` on the function, not the alias|local|local|`$match` after `$group`
|order, one direction|`orderby`|`orderby`, `orderby_desc`|one field|`orderby`, `orderby_desc`|`$sort`
|order, mixed|`-name`|needs a new form of the option|not native|needs a new form of the option|`$sort`
|null last|needs the hash form of `SqlUtil`'s `orderby`, which the provider's option type does not take today|to be tested|to be tested|to be tested|an added sort key

Existing search options stay as they are. **What is not declared is not trusted**, also not the condition: it then runs
locally over a complete, authorized read of the source, if that is allowed, or the query is refused. A source that
cannot say that its result is complete is refused also as the left side and for counts, as one missing page makes them
wrong. A source may give *too many* records for a condition (not one inside `!`) when the executor tests it again.

## 4. The plan

`planQuery()` (proposed) reads no records, but may read metadata. It returns the steps and, with stable codes, the
reasons for a refusal. Values of the query are shown to its author, not written to general logs.

```qore
public hashdecl DataProviderQueryPlan {
    bool executable;
    list<hash<DataProviderQueryStep>> steps;
    *list<hash<DataProviderQueryProblem>> problems;
    *list<string> warnings;
}
```

For the query of section 1 on a source without native groups, it would say:

```
source  condition   @due >= 2026-12-01 && @due < 2027-01-01 && @status == "late"
local   group       by supplier_id: count(), max(delay_minutes)
local   having      @late > 2
local   order       late desc, supplier
local   limit       20
refused LOCAL-WORK-NOT-ALLOWED: the source cannot group; allow local work and give a limit for the records read
```

`searchQuery()` makes the same plan and runs it, so the two cannot differ. Costs that a source does not tell are
"unknown".

**Local work is off by default**, as `allow_client_side_filter` is today. Only naming and leaving out fields is always
allowed. The execution options (`DataProviderQueryOptions`, proposed) are:

|!Option|!Meaning
|`allow_local`|local condition, groups and order are allowed
|`source_text`|text is compared and ordered by the rules of the source. This changes the meaning, so it is no part of the query object or its text, and the plan names it
|`max_scan_records`|records read from the source for local work; required with `allow_local`
|`max_groups`, `max_bytes`|the state of groups, order and lookups
|`max_requests`, `max_time`|for the whole query; `max_requests` is refused if a source cannot count its requests

The host can set the same limits, and a caller can only lower them. If one is exceeded, the query ends with
`QUERY-LIMIT-EXCEEDED`. **A cut result never ends as if it were complete.** But `next()` may have given records before
the error, and a pipeline cannot take back what it delivered. So a report is published only after the iterator has ended
without an error; a consumer that needs all or nothing collects the records within a limit first, or uses a transaction.

### 4.1 What is left of a condition

If a part of the condition cannot run in the source (the residual filter):

1. The source gets the other conjuncts and all fields that later steps need. Fields not wanted are removed at the end.
2. The local filter runs **before** groups, aggregates, `having`, order, offset and limit.
3. So none of these can go to the source. In particular the source gets no `limit`; `limit` ends the reading locally as
   soon as there are enough records, if there is no local order or group.

A disjunction (`||`) with one part that cannot be pushed is local as a whole, as today.

### 4.2 Reuse of the processors

|!Processor|!Reused for|!Missing today
|`filter-records`|the residual condition and `having`|an option for three values and the other rules of section 3.1
|`select-fields`|names and paths, missing fields give no value|expressions; the executor computes these before it
|`group-by`|the accumulation, also of column blocks and data frames|see below
|`record-limit`|not used|it drops records but does not end the reading

`group-by` leaves out records with a missing key, converts every value to `float`, takes the smallest and largest of
numbers only, gives 0.0 as the average of nothing, and gives no record for no input. This stays the default. New options
`null_groups` and `exact` (proposed) give the meaning of section 3.1, plus `count_values` and `count_distinct`. The
accumulator moves into one shared class, where the limits of section 4 apply; today its state is not limited. The fast
paths for blocks must give the same results as records or not be used.

## 5. DPQL text for a query (step b)

```
query      = [ "where" condition ] "output" ( "*" | item { "," item } )
             [ "group" "by" field { "," field } ] [ "having" condition ]
             [ "order" "by" sort { "," sort } ] [ "limit" integer ] [ "offset" integer ]
item       = ( aggregate | expression ) [ "as" name ]
aggregate  = "count" "(" ")" | ( "count_values" | "count_distinct" | "sum" | "avg" | "min" | "max" ) "(" expression ")"
sort       = field [ "asc" | "desc" ]
name       = identifier | quoted text
```

`condition`, `expression` and `field` are those of DPQL today.

|!Topic|!Rule
|A text of its own|`parseDpqlQuery()` reads queries, `parseDpqlExpression()` conditions, with the same tokenizer and expression parser. The syntax of a condition is the same in both; its evaluation in a query follows section 3.1. A query given as a condition is an error as today
|`output`, not `select`|`select @orders, @amount > 100` is a DPQL operator today
|Clause words are not reserved|They count only where a clause can start, that is after a complete expression: `@status == order order by @id` works. The same words are free as field names, as these have `@`
|`count`|This is also an operator on lists (`count @items`). In an output item, `count()` counts records; `count(@items)` is refused with a text that offers `count_values(@items)` and `(count @items)`
|Prefix operators|`map`, `select` and others take commas, so in a list of items they need parentheses
|Items|An aggregate is a whole item, without arithmetic around it. A field with one key gets this key as its name (`@"a\.b"` gives `a.b`); a path with several keys and all other items need `as`. Quoted names are literal: `as "a.b"` is read as `@"a\.b"` in `having`
|Text and object|They are equivalent: `serializeDpqlQuery()` writes the clauses in the order above, and reading them back gives the same object. An object with `joins` is refused there, as they have no text form. `output *` is an object without `output`, not possible with groups or joins. `Count` has no `expression`; a literal null is `NULL`. `limit 0` gives nothing, without a request, as today. Refused: negative numbers, empty lists, `having` without groups or aggregates. The limits on levels apply to each expression

These parts change together, as an editor needs all of them:

|!Part|!Change
|`DataProvider`|`parseDpqlQuery()`, `parseDpqlQueryWithInfo()`, `serializeDpqlQuery()`, `validateDpqlQuery()`; completion, tokens and signature help take the kind of text
|Diagnostics|new codes from `DPQL-E060`: unknown output name, field not in `group by`, same name twice, clause twice or in the wrong order, aggregate inside a condition
|Completion|the clauses possible next; source fields in `where` and `output`, output names in `having` and `order by`
|`DpqlActionSession`|the argument `kind`, `"condition"` (default) or `"query"`, for `dpql-parse`, `-validate`, `-format`, `-serialize`, `-get-tokens`, `-get-completions`, `-get-signature-help`; a new action `dpql-plan`, which needs the same access to the provider as a search. `dpql-eval` stays for expressions
|`DpqlWebSocket`|the same `kind` in messages; `features: ["query"]` in the `session` message, so that a client never sends a query to an older server, which would read it as a condition; `DpqlApi.asyncapi.yaml`
|Commands and docs|the option `--dpql` of `qdp` stays for conditions; a new option for queries; the syntax and integration documents

## 6. Joins inside one source (step c)

Both kinds of join have one form, in which every source is a **provider object that the host gives**:

```qore
hash<string, AbstractDataProvider> sources = {"d": deliveries, "s": suppliers};
hash<DataProviderJoin> join = <DataProviderJoin>{
    "alias": "s",
    "kind": DataProviderJoinKind::Left,
    "keys": ({"left": "d.supplier_id", "right": "s.id"},),
};
```

(`DataProviderJoin`, `DataProviderJoinKind` and a `DataProviderQuery` member `joins` are proposed.) In a query with
joins, the first key of **every** path is an alias: `@d.supplier_id`, `@s.name`. An unknown alias is refused, so a query
cannot name a provider that is not in `sources`. In `having` and `order by`, `@name` is always an output name.

If all sources belong together (the same datasource object, REST client or database object, so also the same user), the
planner may give the join to the source. A result is flat, with one record per pair, as in SQL.

|!Source|!Native form|!Limits, from its documentation|!To test first
|SQL|`SqlUtil` `join`, `alias`|both tables in one datasource|types and names of columns of both sides; the restricted caller's access to *both* tables; null order per database
|Salesforce|SOQL relationship paths (`Account.Name`); subqueries for children|[relationship queries](https://developer.salesforce.com/docs/platform/salesforce-soql-sosl/guide/sforce-api-calls-soql-relationships.md) need a relationship; not any two fields; at most 55 child-to-parent relationships in a query|output of nested records (the iterator removes only the outer `attributes` and converts only the object's own dates); pages of a subquery
|Dataverse|`$expand` of a navigation property; [FetchXML](https://learn.microsoft.com/en-us/power-apps/developer/data-platform/fetchxml/join-tables) `link-entity`, inner and outer, on any two columns|[15 `$expand`](https://learn.microsoft.com/en-us/power-apps/developer/data-platform/webapi/query/join-tables); a collection returns up to 5,000 rows without pages, `$top` and `$orderby` not with nested ones; 15 `link-entity`|`$expand` to one record only in the first version; whether missing records and records without permission look the same
|ServiceNow|paths over reference fields, already used in conditions and `columns`|only along reference fields, to one record; no general join in the Table API is known to us|a path in the output, and its value when access is refused; pages (section 2.2)
|MongoDB|[`$lookup`](https://www.mongodb.com/docs/manual/reference/operator/aggregation/lookup/) and `$unwind`|same database; a missing key is null and **matches** null; an array key matches by its elements|with the existing child `aggregate`, before any API is written: none, one and many matches; null keys, also one of several, which must not match while the left document stays (a `$match` inside `$lookup`, and `$unwind` with `preserveNullAndEmptyArrays`); array, `ObjectId` and decimal keys; the byte limit of the result; cancellation

The child `aggregate` gives any pipeline to `MongoCollection::aggregate()`, so `$lookup` can be tried today; no test of
it exists in the repository. The planner uses the cursor of that method, as the child collects all documents in a list,
and generates only `$match`, `$lookup`, `$unwind`, `$group`, `$project`, `$sort`, `$skip` and `$limit`: never `$out` or
`$merge`, which write, nor `$where` or `$function`.

A join goes to the source only if inner or left, null keys and duplicates have the meaning of section 7. If not, the
plan gives the reason and offers the executor.

## 7. Joins across providers (step d)

Proposed in `DataProvider`: an iterator over the left side that looks up the right side for each block, also usable as a
pipeline stage. First version: two sources, equality of one or more keys, inner and left.

1. Read a block of the left side, by default 1000 records.
2. Collect the distinct keys that are not null. Look up those that the cache of this run does not have, in batches of
   the size that the right source declares: `key in (...)`. For several keys: a disjunction of pairs, which has its own,
   smaller limit, or `in` on the first key, and step 4 does the rest.
3. Read **all** pages of each lookup.
4. Compare the keys again locally, then give the pairs in the order of the left side.

|!Case|!Rule
|the same key in many left records|asked once per block, each record gets its matches
|many right records for a key|one result per pair, in the order in which the right source gives them; counted in the limits
|null or missing key|never matches, also if only one of several keys is null; dropped by inner, kept once by left. (`DataFrame::join()` and `$lookup` match null with null)
|types of keys|known types must be comparable, or the plan refuses it. `int` and `number` match by value, text only with text, and exactly. No conversion of `"0042"` to 42; the user writes an expression
|rules of the source|too many records are no problem, as step 4 removes them. A source that could find *fewer* than the exact rule is not asked by key: it is read completely, if allowed, or refused. A warning would not repair a wrong "no match"
|conditions|the join has equal keys and, if needed, `right_where` on fields of the right side, which goes there; other `on` conditions are not in the first version. In `where`, a part on the left side alone goes to the left source. A part with the right side is tested **after** a left join, also for records without a match
|no match in a left join|the left record stays once; all fields of the right alias are missing: `exists @s.id` is false, and in the output they are null
|the same names|the output has names given by the user

|!Topic|!Rule
|limits|each side has its own for records, requests and bytes. The left limit says nothing about the right side. A limit for pairs per key stops a wrong key (for example a country) from multiplying the result
|incomplete lookup|**never becomes "no match"**. If a lookup ends by a limit, an error or a source that cannot say that its result is complete, the query fails. A left join would otherwise report suppliers without contact that have one
|right sources|only those that declare complete results: databases, Salesforce and OData follow all pages today; ServiceNow, OpenSearch and Elasticsearch tables do not
|no search by key|the plan shows if a key condition would run locally, which reads everything for each batch. Then the right side is read once as a whole, only if this is allowed and it fits the limits; otherwise the query is refused
|final `limit`, `offset`|after the join. Without local order or groups, reading ends when enough records were given, at most one left block later
|pages, cursors|the iterator goes forward only. A cursor for another request would need the positions in both sources, the matches of the current record that were not given yet, and a fixed order; many sources offer none of these. An application that needs pages keeps the iterator or stores the result
|no common snapshot|the sides, and the pages of one side, are read at different times, and records can change in between. The plan always says so. A query that requires one snapshot (an option) is refused, unless one source does the join and offers it. The iterator records when each side was read
|end and errors|an error or cancellation on one side closes both iterators, as does the destructor, and no more records are given
|threads|work is done in the thread of the caller, one lookup at a time; blocking calls end as they do for the provider (`design/cooperative-cancellation.md`), and between batches the executor checks for cancellation and the time limit

## 8. DPQL conditions for MongoDB (in step a)

The collection translates DPQL conditions. A plain hash stays a MongoDB filter, as today.

|!DPQL|!MongoDB|!Care
|`==`, `!=`, `<`, ..., `in`, `between`|`$eq`, `$ne`, `$lt`, ..., `$in`, `$gte` with `$lte`|a comparison with an array field also tests its elements; `$ne` also finds null and missing values, so a test for null is added
|`&&`, `\|\|`, `!`|`$and`, `$or`, the opposite operator|`$nor` would make a missing value true
|`exists @a.b`|`$exists`|through arrays the path has another meaning
|`== null`|[`{a: null}`](https://www.mongodb.com/docs/manual/tutorial/query-for-null-fields/), which also finds documents without `a`|the rule of section 3.1
|`=~`, `like`|`$regex`|flags that both have, otherwise local
|a key with a dot, or that starts with `$`|not pushed|local
|`_id`|an `ObjectId` is an object in Qore|a text does not match it; an explicit conversion is needed

As a collection has no fixed record type, fields are checked only when the user gives one. The translation of an
operator is accepted when a differential test gives the same documents as the local executor, with missing, null, array
and mixed-type values. Other operators are the local part (section 4.1). Update and delete with a DPQL condition stay
refused until each has tests of its own, and never have a local part.

## 9. Other stores

What each would need. This is no promise, and nothing here is planned before a user needs it.

|!Store|!Today|!Needed
|OpenSearch, Elasticsearch|table with `match` on fields; separate actions for searches and aggregations|a size and pages, exact `term` queries from DPQL, the difference between text and keyword fields; group counts that can be approximate must be refused or named. [Joins](https://www.elastic.co/docs/reference/query-languages/query-dsl/joining-queries) only as nested or parent and child documents
|Qdrant|conditions translated to its filters, `limit`, `offset`|complete reading by scroll instead of a search by score; fields of `payload`
|Redis, Memcached|requests per key|no search; at most a right side with a "get many keys" operation
|Pinecone, Milvus, Weaviate, Chroma|actions with the filters of the service|a table provider and a translation of conditions first
|All vector stores|`AbstractVectorStore::search()` with a vector, a count and a filter|"the k nearest" is no condition: it is an input of its own, whose result is a bounded left side. The filter must be applied by the store, before k is counted

## 10. Security and sandboxing

|!Rule|!Meaning
|Handles, not names|The host creates and authorizes each provider. The planner, the text and the sessions open no connection. Provider checks run with the caller's restrictions, in planning and in reading; the executor never raises the caller's rights
|Both sides, all fields|Fields used only as key, in a condition or an order are checked like output fields; access and the transfer of keys are checked again when the plan runs
|Keys leave the first system|A lookup sends key values of one application to another. For a join across providers the host must allow this (`allow_key_disclosure`, proposed); the plan names the fields
|Nothing through errors|An error of the right side names the alias and the kind of error, not keys, records or the answer of the service; details go to the log of the host. If a source hides records that the user may not see, they are "no match". That "no match" can mean "not permitted" is documented. Run time can still tell something; this is not solved
|Cache|The cache of lookups belongs to one run and is deleted with it. Plans are not shared between users
|Values are data|Every translation uses the quoting or binding of the provider; output names never become query text without a check, and otherwise the source gets generated names

## 11. Failure cases

|!Case|!Result
|a clause cannot run and local work is not allowed|refused in the plan, no request
|a limit is reached|`QUERY-LIMIT-EXCEEDED` with the limit, the side and the count, from `next()`; records given before are not a complete result
|an error after the first records, also from a pushed clause|an exception from `next()`; never repeated locally in silence
|a source gives a page twice|the provider's error, as Salesforce and OData do today

## 12. Tests

|!Test|!Content
|Can disprove steps a and b|One reference in memory, written without the code under test, and the same random records and queries on SQLite, PostgreSQL, MongoDB and a REST fixture with pages of 7 records. Each plan also runs with the condition forced to be local. Null, also under `!` and in lists, text that differs only in case, duplicates, decimals with 30 digits, dates in several zones, an empty source, a residual condition with `limit`, groups over page borders. If the results can be made equal only by treating most clauses as local, a common query object is the wrong layer, and each provider should keep its own options
|Can disprove step d|10,000 deliveries with 2,000 suppliers behind an HTTP fixture that counts requests. Compared for speed and memory are the executor and "read both and use `DataFrame::join()`" (for correct results, the separate reference is used), for one supplier, 5% and all. If key batches do not save requests or memory for 5%, only the full read is worth keeping
|Joins|Duplicates on both sides, null keys, composite keys, a match on the last page, a failure on page 2 of a lookup, a `where` on the right side after a left join, with and without a match, a limit exactly at and one below the count, a failure after the first block was given, after which a report publishes nothing, cancellation in each phase, sources that change while they are read
|The plan equals the run|Fixtures compare the requests they get with its steps
|Permissions|A restricted caller with access to one side; a hidden key field; error texts searched for planted values
|Text|Round trip of generated queries, `serializeDpqlQuery()` refuses `joins`, all clause words as values and quoted names, `count()` beside `(count @items)`, commas inside items, positions of errors, old clients without `kind`, and all existing DPQL tests without a change

## 13. Steps

|!Step|!Needs|!Done when
|a1: query object, plan, local executor, shared accumulator|-|the reference test passes with a list in memory
|a2: database tables|a1|the same on SQLite and PostgreSQL
|a3: MongoDB conditions and native groups|a1|the same on MongoDB
|a4: Salesforce, OData, ServiceNow|a1; the fixes of section 2.2|the same on fixtures, and once on a live service each
|b: text, editor parts, WebSocket|a1|all parts of section 5 together
|c: native joins, first SQL and MongoDB|a2, a3 and the `$lookup` test|equal to the reference for joins
|d: executor|a1 and declared complete results|equal to the same reference, and the test of section 12

Steps b, c and d do not wait for each other. A text form for joins would be a separate proposal, if at all. For the
delivery report, a1, a2 and b are enough; the lines per supplier are then the input of a chart
(`design-pending/charts.md`). A share of late deliveries needs all *expected* deliveries as input: a query over received
events cannot see a delivery that never came.

**Out of scope:** changes of data; other kinds of joins, and joins of more than two sources; subqueries, set operators
and window functions; time windows over events, which are pipeline stages; stored results; a cost-based optimizer.

## 14. Alternatives

|!Alternative|!Why not
|Use the same option names in all providers|breaks callers, and equal names do not give equal results (section 2.2)
|SQL text for all providers|users would expect all of SQL; and it would be a second language beside DPQL conditions
|Load everything into a `DataFrame`|right for small local data; it does not know the pages, permissions and limits of the sources
|Always fall back to local work|a small query could read a whole application without anybody noticing

## 15. Questions

|!#|!Question|!Recommendation
|1|SQL's three values in queries, while single conditions keep today's rules? For a null `@a`: today `@a == 1` is false and `!(@a == 1)` **true**; `@a != 1` and `@a < 5` are true; a missing field is mostly an error. In a query all of these are unknown, so the record is left out: `!true` is false, `!false` is true, `!unknown` is unknown|yes. Databases work so, and a query must give the same result in the source and locally. To change single conditions would change programs that exist; the documentation shows both side by side. **Decided: yes**
|2|`output` as the word for the fields?|yes; `select` is an operator already
|3|Local work off by default?|yes, with a required limit for the records read
|4|Is exact text comparison the default, although many databases then cannot order text themselves?|yes, with `source_text` for users who want the order of the database
|5|Are the fixes of section 2.2 made before this?|yes, as fixes of their own; the missing pages of ServiceNow first
|6|Must a host allow the transfer of keys?|yes, for each pair of sources
|7|`$expand` or FetchXML for Dataverse?|`$expand` to one record first; FetchXML when a user needs a join without a relationship

## 16. Not checked

- No provider was run. Section 2 is from the code; what real services do with `$groupby` and `GROUPBY` is not tested.
- Only search results were seen for Salesforce's limit of 55 relationships and for ServiceNow's Aggregate API.
- That `DataFrame::join()` matches null with null is from a comment in `df_join.cpp`, not from a run.
- Which databases compare text by code points; the order of null, the comparison of text, and the answer for a related
  record that is not permitted, per service.
