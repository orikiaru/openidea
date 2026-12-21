# Database client

[简体中文](database.md) | English

The database interfaces are in `OI::Db` and the MySQL driver is in `OI::Mysql`. `Client::Call` and `Client::Transaction` return `OI::Coro::TaskResult<int32_t>`. In a coroutine, `co_await` each operation and check its status. The synchronous SDK runs in a categorized blocking pool, allowing poll to process events while waiting. See [Query interfaces](#query-interfaces-from-linq-to-joins-and-grouping) for single-table filters, joins, and grouping. See the [single-threaded](sequence-diagram/single-thread/database.md) and [multithreaded](sequence-diagram/multi-thread/database.md) sequence diagrams.

## Build and initialization

The base database library is built with the framework. The MySQL driver is disabled by default; enable it with `-DOI_ENABLE_MYSQL=ON`. The repository bundles OpenSSL and MariaDB client dynamic SDKs for Windows and Linux x64. Project tests use these SDKs by default without explicit include or library paths. A MySQL server must be provided separately. Configuration fails if dependencies are missing.

To use your own SDK, disable the bundled SDK and specify the dependencies explicitly. In this Linux example, replace the paths with actual local files. The semicolon-separated list contains libraries that must be deployed with the program at runtime.

```sh
cmake -S . -B build-external \
  -DOI_USE_BUNDLED_SDK=OFF -DOI_ENABLE_MYSQL=ON \
  -DOPENSSL_INCLUDE_DIR=/opt/sdk/include \
  -DOPENSSL_SSL_LIBRARY=/opt/sdk/lib/libssl.so \
  -DOPENSSL_CRYPTO_LIBRARY=/opt/sdk/lib/libcrypto.so \
  -DOI_MYSQL_INCLUDE_DIR=/opt/mysql/include \
  -DOI_MYSQL_LIBRARY=/opt/mysql/lib/libmysqlclient.so \
  '-DOI_SDK_RUNTIME_FILES=/opt/sdk/lib/libssl.so.3;/opt/sdk/lib/libcrypto.so.3;/opt/mysql/lib/libmysqlclient.so.24'
cmake --build build-external
```

On Windows, likewise provide include paths and OpenSSL and MySQL import library paths, and list the corresponding DLLs in `OI_SDK_RUNTIME_FILES`. Runtime libraries and their dependencies must match the target platform and SDK.

Once enabled, include `oi_mysql.h`, create a driver with `OI::Mysql::MakeDriver(Config)`, and construct `OI::Db::Client` with the driver and connection limit. Obtain connection parameters and credentials from a secure application configuration source, not source code or logs. Configure a TLS CA as needed for deployment. When configured, the driver requires TLS and verifies the server identity.

MySQL configuration requires a nonempty database name, a port from 1 to 65535, and connection, read, and write timeouts greater than zero in seconds. `MakeDriver` throws `std::invalid_argument` for invalid parameters.

The client defaults to `OI::Thread::BlockingType::Mysql`. Call `OI::Thread::ConfigureBlockingPool(type, threads, queueLimit)` and check its return code before this type is first started. Configure any other non-Default category before use as well. `Default` has its own default configuration. The blocking pool thread count, queue limit, and in-flight limit are independent of the database client connection limit. The default in-flight limit is 1024. See [Coroutines: blocking functions](coroutine.en.md#blocking-functions) for configuration and shutdown rules.

Each client maintains its own connection pool. Requests borrow idle connections or create connections up to the limit when needed. Healthy connections are reused after session state is cleaned; connections that cannot safely be reused are discarded. A full pool returns `OI_ERR_BUSY` rather than waiting for an idle connection on a worker thread. Connection state may change between concurrent requests, so applications must not rely on session state left by a previous request.

Before stopping the framework or blocking pool, wait until all calls on the client have actually finished, then `co_await stClient.Close()` and check the status. If closing fails, the client remains closed. Retry `Close` to release idle connections. If the client is destroyed without a successful close, connection cleanup may fall back to synchronous execution.

## Single-table operations on structs

`oi_db_table.h` provides single-table `Client` entry points. Protocol structs marked `db` generate `constexpr DbTableName()`. By default it lowercases the complete struct name without inserting underscores, so `DbSample` maps to `dbsample`. A physical table name can be specified with `rpcdata ServiceLease db(oi_service_instance)`. Table creation, single and batch CRUD, member-based column selection, overloads with write results, and `SelectAll` can omit the table name and use this default. Explicit table-name overloads remain available for custom tables. Names allow only letters, digits, and underscores, with a maximum length of 64. Invalid names return `OI_ERR_INVALID_ARGUMENT`. These entry points return `TaskResult<int32_t>`. Await each one and check its status.

| Interface | Operation |
| --- | --- |
| `CreateTable<Row>(stError)` | Create a table with `NULL` for `[nullable]` columns and `NOT NULL` for the others, using all `[dbkey]` fields as the primary key |
| `Insert(stRow, stError)` | Insert the entire row. The database reports primary key conflicts |
| `Upsert(stRow, stError)` | Write the entire row, updating non-key columns if the primary key exists |
| `Select(stRow, stError, members...)` | Query by the primary key in the row. Omit members to read the entire row |
| `Set<Row>().Where(condition).ToList(vRows, stError)` | Query by condition and decode to a row array. Omit `Where` to query the whole table |
| `SelectAll(vRows, stError)` | Compatibility entry point that reads the entire table through the same query path |
| `Update(stRow, stError, members...)` | Update by primary key. Omit members to update all non-key columns |
| `Delete(stRow, stError)` | Delete by primary key |

Single-object `Insert`, `Upsert`, `Update`, and `Delete` accept an optional `Result&` before `Error` to read `iAffected` and `iInsertId` on success. Outputs must remain alive until the task actually finishes. Ordinary insert, upsert, update by key, delete, and select accept a row or an array of rows. Version-conditional updates accept only one row. Array writes use a transaction. An empty array succeeds without executing SQL. Array queries read each input primary key in order and leave the output unchanged if any read fails. On batch `Select` failure, `stError.iRowIndex` is the zero-based input index of the failed item. The stage is `lookup_row` for a missing record and `decode_row` for a decoding failure. `Select` returns `OI_ERR_NOT_FOUND` if no row is found and `OI_ERR_DECODE` for multiple rows or decoding failure. It writes back only on success. `SelectAll` accepts only an output array and does not require a primary key. `CreateTable`, `Upsert`, and key-based `Select`, `Update`, and `Delete` require `[dbkey]`. Updates cannot specify primary key columns. Member pointers can select a subset of columns for reads and updates.

```cpp
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Update(stRow, stError, &Row::sName, &Row::dScore);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

Column types are inferred from field types. `[dbtype]` can change byte and text column types. See [Modules and protocols](module.en.md). The default table character set is `utf8mb4`. When the target schema has text columns, the migration script checks the table default character set and existing text columns. It rejects incompatibility with `utf8mb4` without automatically modifying them. Binary columns are unaffected.

For complex queries and cross-table writes that these interfaces cannot express, use `Pick` or the parameterized SQL described below. Validate table names before quoting them with `QuoteName`. Per-table SQL exported from protocols handles new columns and indexes. The caller remains responsible for executing handwritten SQL.

### Migrating from handwritten SQL

A conditional single-table query can filter first and then project. The tuple type for multiple columns follows the selected field order.

```cpp
std::vector<std::tuple<int64_t, std::string>> vRows;
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Set<Row>()
    .Where(OI::Db::Cond(&Row::iId) >= 1)
    .Select(&Row::iId, &Row::sName)
    .ToList(vRows, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

This example assumes the ID is `int64_t` and the name is `std::string`. No matching rows succeeds with an empty array. Failure preserves the original output. A primary-key `Select` returns `OI_ERR_NOT_FOUND` when no row exists. If the original filtered by both tenant and record ID, retain both conditions when rewriting. Multiple immediate calls execute separately.

To combine a key operation or insert with other statements in one transaction, use the public statement builders to generate SQL and bound parameters. This example updates by primary key and then inserts another row.

```cpp
OI::Db::BoundSql stUpdate;
int32_t iStatus = OI::Db::BuildUpdateByKey(Row::DbTableName(), stRow, stUpdate, &Row::sName);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
OI::Db::BoundSql stInsert;
iStatus = OI::Db::BuildInsert(OtherRow::DbTableName(), stOtherRow, stInsert);
if (iStatus != OI_OK)
{
    co_return iStatus;
}

OI::Db::Batch stBatch;
stBatch.AddExpectAffected(1, std::move(stUpdate.sSql), std::move(stUpdate.vParameters));
stBatch.Add(std::move(stInsert));
std::vector<OI::Db::Result> vResults;
OI::Db::Error stError;
iStatus = co_await stMysql.Transaction(std::move(stBatch), vResults, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

The builders also include `BuildSelectByKey`, `BuildDeleteByKey`, and `BuildUpsert`, all accepting an explicit table name. On construction failure, the statement output is unchanged. Use `AddExpectAffected` when business logic requires exactly one affected row. MySQL may report zero affected rows when an update matches a row but does not change its values. Use `Add` for cleanup that permits zero or more rows. A normal insert returns `OI_ERR_EXIST` for a duplicate key. On transaction success, results are returned in statement order. A statement failure or affected-row mismatch stops execution and attempts rollback, preserving the original output. A failed commit may leave the outcome uncertain. See [Transactions](#transactions).

Conditional queries, projections, and conditional deletes can export `BoundSql` and be added whole to a `Batch`, preserving their affected-row expectations. Use an explicit transaction below when a read must determine a later write. `Batch` suits commands known in advance. Parameterized SQL can express locking reads, `INSERT ... SELECT` with eligibility checks, or multi-table deletes.

<a id="single-table-queries"></a>

See the [EF Core interface comparison index](database-efcore.md) for individual business interfaces and reverse lookup from EF Core.

## Query interfaces from LINQ to joins and grouping

EF Core composes strongly typed queries with LINQ, then a database provider translates and executes them. `Where` only builds the query, while `ToListAsync` executes it. See [Querying data with EF Core](https://learn.microsoft.com/ef/core/querying/) and [asynchronous querying](https://learn.microsoft.com/en-us/ef/core/miscellaneous/async). This project follows the same composition approach for filtering, joining, and grouping protocol rows.

### Public API comparison with EF Core

The public database API uses EF Core as a reference and aims to align operation names, composition order, execution timing, transaction boundaries, and result semantics.
Currently C# `await query.ToListAsync()` corresponds to C++ `co_await stQuery.ToList(vRows, stError)`. C++ expresses results through status codes and output parameters. Check the status before reading rows, affected counts, or insert IDs.

- **Query composition is supported.** `Set`, `Where`, `OrderBy`, `Skip`, `Take`, and `Select` compose single-table queries. `ToList`, `FirstOrDefault`, `Count`, and similar operations execute them. Rows are ordinary C++ value objects and must be explicitly written back after modification. EF Core also offers entity tracking and `SaveChanges`. [EF Core entity tracking](https://learn.microsoft.com/en-us/ef/core/querying/tracking)
- **Explicit transactions.** After `BeginTransaction`, read and write through the transaction context, then `Commit` or `Rollback`. `Batch` suits commands known in advance.
- **Conditional updates.** `UpdateSet::SetProperty` supports fixed values and addition or subtraction based on the old column value. Numeric fixed values allow conversions between types within the target range, but reject integer truncation, overflow, non-finite values, and boolean values other than 0 or 1. Fixed values for nullable numeric columns are range-checked against the column type, and empty values remain SQL NULL. Validation failure prevents the entire write. The result exposes the affected count.
- **Composing join results.** Filtering and pagination on each source occur before the join. After joining, filter on either side, then sort, paginate, and project. When migrating, check whether pagination applies to parent records or expanded result rows.

For example, EF Core can query rows whose ID is at least 1 and whose name is `a` or `b` as follows.

```csharp
var baseQuery = context.Set<Row>();
var rows = await baseQuery
    .Where(row => row.Id >= 1)
    .Where(row => row.Name == "a" || row.Name == "b")
    .ToListAsync();
```

The corresponding code in this project follows.

```cpp
#include "oi_db_table.h"

using OI::Db::Cond;
auto stBase = stMysql.Set<Row>();
std::vector<Row> vRows;
OI::Db::Error stError;
const int32_t iStatus = co_await stBase
    .Where(Cond(&Row::iId) >= 1)
    .Where((Cond(&Row::sName) == "a") || (Cond(&Row::sName) == "b"))
    .ToList(vRows, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

`Set<Row>()` uses the protocol row table name by default. Use `Set<Row>("physical_table")` to specify a physical table. For another database in the same database instance, specify the database and table separately, for example `stMysql.Set<Row>("reporting", "records")`. Each is validated and quoted separately and must be a nonempty identifier of at most 64 letters, digits, or underscores. A single-argument table name cannot contain a dot. Both sides of a join must come from the same client or a copy, and the database account needs the appropriate permissions. This entry point does not connect to another instance.

`Cond` constructs a condition from a database field member pointer and a comparison value. Numeric values support integers up to 64 bits, `float`, and `double`. The right-hand value is encoded at its original range without first narrowing to the field type. Non-numeric fields such as PB and JSON use the existing encoding rules for the field. Comparisons and `IN` on nullable numeric columns also encode parameters at their original width. Conditions own their parameter values, and business values are bound to the database.

String fields also support `Contains(sText)` and `EndsWith(sSuffix)` for literal substring and suffix matching. As with `StartsWith`, SQL wildcards and escape characters in the input are treated literally. An empty string matches all non-NULL strings. Examples include `stMysql.Set<Row>().Where(Cond(&Row::sName).Contains("abc"))` and `stMysql.Set<Row>().Where(Cond(&Row::sName).EndsWith("xyz"))`.

Conditions support `==`, `!=`, `<`, `<=`, `>`, and `>=`, with `&&` and `||` combinations. Parenthesize combined comparisons as in the example. Multiple `Where` conditions are joined with AND. Each `Where` returns an independent new query, so a base query can be saved and reassigned with additional filters as needed.

```cpp
auto stQuery = stMysql.Set<Row>();
if (bFilterName)
{
    stQuery = stQuery.Where(Cond(&Row::sName) == sName);
}
const int32_t iStatus = co_await stQuery.ToList(vRows, stError);
```

Constructing a query and calling `Where` do not execute database operations. Execution starts at `ToList`, and `co_await` obtains the status. No matching rows succeeds with an empty array. Failure preserves the original output. The output array and `Error` must remain alive until the task actually finishes.

`SelectAll` remains available for compatibility and uses the same query path. Use `Select` for primary-key reads and the interfaces in the table above for writes.

### Filtering, counting, and pagination

`Cond(&Row::iId).In(vIds)` accepts an array or initializer list of values of the same type, such as `Cond(&Row::iId).In({1, 2})`. An empty set matches no rows. String fields support literal prefix filtering with `Cond(&Row::sName).StartsWith(sPrefix)`, treating SQL wildcards in the prefix as ordinary characters.

`OrderBy` / `OrderByDescending` set ascending or descending order by member pointer. `ThenBy` / `ThenByDescending` append sort fields. `Skip(int32_t)` skips rows and `Take(int32_t)` limits the count. Include fields that establish a stable order, such as the primary key, when paginating. Successive `Skip` and `Take` calls apply to the current result in call order. A nonpositive `Take` yields an empty result and a nonpositive `Skip` skips nothing. A `Where` or sort appended after pagination applies to the paginated result.

A list page can first query the total with the same filter, then sort, paginate, and select only the required columns.

```cpp
using OI::Db::Cond;
auto stFiltered = stMysql.Set<Row>().Where(Cond(&Row::sName).StartsWith(sPrefix));
OI::Db::Error stError;
uint64_t iTotal = 0;
int32_t iStatus = co_await stFiltered.Count(iTotal, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}

std::vector<std::tuple<int64_t, std::string>> vPage;
iStatus = co_await stFiltered
    .OrderBy(&Row::sName)
    .ThenBy(&Row::iId)
    .Skip(iOffset)
    .Take(iPageSize)
    .Select(&Row::iId, &Row::sName)
    .ToList(vPage, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

In this example, `Row::iId` is `int64_t` and `Row::sName` is `std::string`. A single-column `Select(&Row::iId).ToList(vIds, stError)` uses an array of the field type. A single `bool` column outputs `std::vector<int32_t>` with values 0 or 1. Multiple columns output `std::vector<std::tuple<field types...>>` in selected member order. Single-column projections can also output `std::vector<std::optional<field type>>`, mapping SQL NULL to an empty value. A NULL in ordinary non-nullable output returns a decoding error. The total and page are separate queries and may not represent the same snapshot if data changes concurrently.

`Count(iTotal, stError)` reads the count, and `Any(bExists, stError)` checks whether matching rows exist. `FirstOrDefault(stRow, stError)` and `SingleOrDefault(stRow, stError)` output `std::optional<Row>`. No match succeeds and resets the output. `SingleOrDefault` returns `OI_ERR_EXIST` with stage `multiple_rows` on multiple rows and preserves the output. Await each execution entry point and check its status first. Outputs and `Error` must remain alive until the task actually finishes.

### Exporting SQL and parameters

`ToSql()` on single-table, projection, and join queries returns a `BoundSql` that independently owns its SQL and parameters. Inspect `sSql` and `vParameters` to verify them. Adding the whole object to `Batch` with `stBatch.Add(stSql)` or `stBatch.Add(std::move(stSql))` preserves affected-row expectations. Single-table and join queries, including join projections, use `ToCountSql()` and `ToAnySql()` for counts and existence checks. Grouping uses `ToCountSql()` and `ToSumSql(member)`. Conditional writes use `ToUpdateSql(update value or UpdateSet)` and `ToDeleteSql()`. Export first-row and single-row checks with `Take(1).ToSql()` and `Take(2).ToSql()` respectively. The latter only generates SQL to read two rows, leaving the multiple-row check to the caller. An invalid query plan exports an empty `sSql` and must not be executed.

```cpp
const auto stSql = stMysql.Set<Row>().Where(OI::Db::Cond(&Row::iId) == iId).ToSql();
const auto& sSql = stSql.sSql;
const auto& vParameters = stSql.vParameters;
const auto sCheckScript = stSql.ToMySqlScript();
```

`stSql.ToMySqlScript()` returns a MySQL inspection script containing actual parameter values. Execute the complete script in one go in a separate verification session. The script executes the statement. Directly running an exported update or delete changes the database, so use disposable test data and environments. The script contains actual values and must not be logged or shared. Invalid UTF-8 in the SQL statement rejects export and returns an empty string. Invalid UTF-8 in string parameters is preserved as binary literals. Other failures to generate the script also return an empty string.

### Composing SQL expressions

`OI::Db::SqlSelect` (include `oi_db_select.h`) combines joins, conditions, projections, and aggregates into **one SQL statement**. `ToSql()` returns SQL and parameters in binding order. Read results with `Client::QueryRows` and `RowMapping`, as described in [Execution and results](#execution-and-results). Ordinary queries must explicitly `Select` and provide `As("alias")` for each item. An `Exists()` subquery may select no columns. Table names, source aliases, and output aliases must be valid identifiers. Output aliases are case-insensitive and must be unique. An invalid expression or unbound source yields an empty `ToSql().sSql`.

Within one SQL scope, create each table alias as a `Source` only once and reuse that instance or a copy for columns, joins, and references. Recreating a source with the same string does not make it equivalent. Use distinct aliases for each side of a self-join. Bind parameters with `Value` rather than concatenating business values into SQL. Like single-table queries, `Table<Row>(alias, database, table)` accesses only the instance of the current connection.

The following sorts accounts, takes the first two rows, wraps them in a derived table, and joins orders. `stPageId` is a column explicitly selected in the derived table. `Row` and `Order` are protocol structs marked `db`.

```cpp
using Q = OI::Db::SqlSelect;
const auto stAccount = Q::Table<Row>("a");
const auto stOrder = Q::Table<Order>("o");
const auto stId = stAccount.Col(&Row::iId);
const auto stOrderId = stOrder.Col(&Order::iAccountId);
const auto stPageId = stId.As("account_id");
const auto stPage = Q(stAccount).OrderBy(stId, true).Take(2).Select(stPageId).AsTable("page");
const auto stSelectedId = stPage.Col(stPageId);
const auto stSql = Q(stPage).LeftJoin(stOrder, stSelectedId == stOrderId)
    .OrderBy(stSelectedId)
    .MaxExecutionTime(2500)
    .Select(stSelectedId.As("id"), stOrderId.As("order_account_id"))
    .ToSql();
```

Right-hand columns in a left join may be NULL when no row matches and should map to `std::optional`. Appending `Join`, `Where`, sorting, grouping, or `Distinct` directly after `Take` invalidates the query. To paginate before joining or filtering, end the current query block with `Select(...).AsTable(...)`. Derived table columns can only be accessed through an actually selected `Alias` or its copy. Reconstructing an alias with the same name and type is insufficient. `MaxExecutionTime` emits a MySQL `MAX_EXECUTION_TIME` optimizer hint in the SELECT block where called. Place it on the **outermost** block when composing derived tables. Its effect depends on database support and execution and does not guarantee a hard timeout or replace application timeout and cancellation policies.

Expressions support comparisons, `&&` / `||`, `IsNull`, `CaseWhen`, `Coalesce`, `Concat`, `Length`, `Substr`, `UnixTimestamp`, `JsonValid`, `JsonExtract`, and `JsonUnquote`. The following checks JSON validity and body length before extracting in the true branch of `CASE`. The JSON path is also bound as a parameter.

```cpp
const auto stBody = stOrder.Col(&Order::sBody);
const auto stGuard = Q::JsonValid(stBody) && (Q::Length(stBody) <= Q::Value(uint64_t{4096}));
const auto stLabel = Q::CaseWhen(stGuard,
    Q::JsonUnquote(Q::JsonExtract(stBody, "$.label")), Q::Value("invalid"));
const auto stSafeSql = Q(stOrder).Select(stLabel.As("label")).ToSql();
```

The length check guards extraction but does not guarantee that the database will not read the body first or limit bytes transferred. Applications must still control body size. The database determines JSON path validity and the type and NULL status of extracted results. Choose nullable fields for mapping as appropriate.

Multiple aggregates on the same join result can appear in one `Select`, including `Q::Count()`, `Q::CountDistinct(stId)`, `Q::CountIf(stOrderId.IsNull())`, and `Q::Sum(Q::CaseWhen(...))`. Use `GroupBy(expression)` for grouping.

```cpp
const auto stStats = Q(stAccount).LeftJoin(stOrder, stId == stOrderId)
    .Select(Q::Count().As("rows"), Q::CountDistinct(stId).As("accounts"),
        Q::CountIf(stOrderId.IsNull()).As("missing"));
const auto stStatsSql = stStats.ToSql();
```

Aggregates follow the database NULL and grouping rules. Mapping types must be compatible with actual results. `SUM` over no matching rows may be NULL, which can be handled with `Coalesce` or nullable output.

For correlated `WHERE EXISTS`, use the subquery’s `Exists()` as the outer `Where` condition. The subquery must reference the original outer `Source`, not a recreated source with the same name.

```cpp
const auto stExists = Q(stOrder).Where(stOrderId == stId).Exists();
const auto stWithOrders = Q(stAccount).Where(stExists).Select(stId.As("id")).ToSql();
```

A subquery can reference only its own sources and those that actually enclose it. Unbound references or references with the same name but different identity invalidate the SQL. The current API has no separate `WhereExists` or `NOT EXISTS` entry point.

### Locking reads in transactions

Single-table query `ForUpdate()` is available only in a transaction context and generates `SELECT ... FOR UPDATE` directly against the base table. The following transaction callback awaits a locking read and subsequent writes in order.

```cpp
auto fnWork = [iId](OI::Db::Client stTx) -> OI::Coro::TaskResult<int32_t>
{
    OI::Db::Error stError;
    std::vector<int64_t> vIds;
    stError.ThrowIfFailed(co_await stTx.Set<Row>()
        .Where(OI::Db::Cond(&Row::iId) == iId)
        .ForUpdate().Select(&Row::iId).ToList(vIds, stError));
    // Based on the result, execute and check required writes on the same stTx in order.
    co_return OI_OK;
};
const int32_t iStatus = co_await stMysql.ExecuteTransaction(fnWork);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

The lock lasts until transaction commit or rollback. Its exact scope and wait depend on database isolation level, indexes, and execution plan. Locking reads can include direct sorting and `Take`. Combinations that generate derived queries, such as filtering after pagination, are rejected to avoid locking only derived results instead of base rows. Locking queries do not apply outside a transaction or to counts, existence checks, writes, joins, and similar operations. An invalid plan produces empty SQL and execution returns `OI_ERR_INVALID_ARGUMENT`. `SqlSelect` itself does not provide `ForUpdate`.

### Conditional updates and deletes

Batch conditional writes require an explicit `Where`. Executing a write on a query with sorting or pagination returns `OI_ERR_INVALID_ARGUMENT` at stage `build_statement`. An empty `In` set matches zero rows and does not widen the write. `ExecuteUpdate` reads the listed members from the supplied row values, and `ExecuteDelete` deletes matching rows. Both return the affected count through `iAffected`.

```cpp
Row stValues{};
stValues.sName = sNewName;
uint64_t iAffected = 0;
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Set<Row>()
    .Where(Cond(&Row::iId).In(vIds))
    .ExecuteUpdate(stValues, iAffected, stError, &Row::sName);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

Addition and subtraction can also be performed atomically from the old database value. The condition and write execute in one statement.

```cpp
OI::Db::UpdateSet<Row> stDebit;
stDebit.SetProperty(&Row::iCount, OI::Db::Cond(&Row::iCount) - 2);
uint64_t iAffected = 0;
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Set<Row>()
    .Where(OI::Db::Cond(&Row::iId) == iId)
    .Where(OI::Db::Cond(&Row::iCount) >= 2)
    .ExecuteUpdate(stDebit, iAffected, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
// Apply business rules for insufficient balance or a missing record when iAffected is zero.
```

The same field cannot be set twice. Writes require an explicit `Where` and do not support sorting or pagination. Expressions in the same SET cannot reference a column already rewritten earlier in that SET. Use parameterized SQL for complex expressions, cross-table conditions, and database functions.

Deletes likewise use a conditional query, such as `co_await stMysql.Set<Row>().Where(condition).ExecuteDelete(iAffected, stError)`. Check the status before reading the affected count.

### Version-conditional updates

`UpdateVersioned` matches the primary key and original version in the row, updates selected members, and increments the version in the database. The version field must be a non-`bool` integer, cannot be a primary key or explicitly updated member, and cannot initially hold its type’s maximum value. If no members are specified, other updatable fields are updated. After success, the caller must reread or maintain the new version. Every writer concurrently modifying the row must increment the version. Ordinary updates and direct SQL can bypass this convention. An old version or deleted row matches zero rows and returns `OI_ERR_DB_AFFECTED_ROWS` with `Error` stage `affected_rows`. This error alone cannot distinguish the two. In a transaction, this error follows the transaction failure rollback path, undoing earlier successful writes. `BuildVersionedUpdate` constructs a `BoundSql` expecting one affected row without executing it. Adding it whole with `Batch::Add` preserves that expectation and likewise triggers rollback on conflict.

```cpp
// stRow was read by primary key and iVersion is the version read.
stRow.sName = "new name";
int32_t iCode = co_await stMysql.UpdateVersioned(stRow, &Row::iVersion, stError, &Row::sName);
if (iCode == OI_ERR_DB_AFFECTED_ROWS)
{
    // Reread and let business logic decide how to handle the conflict.
}
```

### Joins and grouping

`Join` and `LeftJoin` join queries on equality of two database fields. Join keys must both be numeric or both be strings. For composite keys, put equal-length nonempty member-pointer lists for each side into `std::make_tuple(...)`. Corresponding positions are compared for equality and joined with AND. An invalid member fails the whole query. Both queries must come from the same `Client` or a copy. Each side’s filters and pagination take effect before the join. Paginating both sides first limits the rows participating in the join. Sorting and pagination after joining apply to expanded result rows. The following assumes `Account::iId` and `Order::iAccountId` are `int64_t` and the name is `std::string`.

```cpp
auto stAccounts = stMysql.Set<Account>().Where(Cond(&Account::iId) >= 1);
auto stOrders = stMysql.Set<Order>().Where(Cond(&Order::iAccountId) >= 1);
std::vector<std::pair<std::string, std::optional<int64_t>>> vJoined;
OI::Db::Error stError;
const int32_t iStatus = co_await stAccounts
    .LeftJoin(stOrders, &Account::iId, &Order::iAccountId)
    .Select(&Account::sName, &Order::iAccountId)
    .ToList(vJoined, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

Join queries and their projections can call `Count(iCount, stError)` and `Any(bFound, stError)`, or export SQL using `ToCountSql()` and `ToAnySql()` respectively. Counts and existence apply to expanded result rows after joining, filtering, and pagination. A one-to-many relationship counts multiple rows, while an unmatched left row in a left join still counts as one. The two executions in this example are independent queries and concurrent changes may produce different results.

```cpp
auto stJoined = stAccounts.LeftJoin(stOrders, &Account::iId, &Order::iAccountId)
    .SelectLeft(&Account::iId);
uint64_t iCount = 0;
OI::Db::Error stError;
int32_t iStatus = co_await stJoined.Count(iCount, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
bool bFound = false;
iStatus = co_await stJoined.Any(bFound, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
auto stCountSql = stJoined.ToCountSql();
auto stAnySql = stJoined.ToAnySql();
```

Without `Select`, an inner join outputs `std::pair<left row, right row>` and a left join outputs `std::pair<left row, std::optional<right row>>`, empty when the right side has no match. A projection can select one column from each side as above, or use `Select(std::make_tuple(left members...), std::make_tuple(right members...))` to select multiple columns on each side. One column per side yields a field value, while multiple columns yield a `std::tuple` of their field types. The right projection of a left join remains `std::optional`.

After joining, sort, paginate, and select only the required side. For example, sort a left join by account and order, take a page of expanded results, and use `std::nullopt` for a missing right side. Assume `Order::iId` is a unique `int64_t` primary key used to distinguish orders with the same name under one account.

```cpp
std::vector<std::optional<std::string>> vNames;
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Set<Account>()
    .LeftJoin(stMysql.Set<Order>(), &Account::iId, &Order::iAccountId)
    .OrderBy(&Account::iId)
    .ThenBy(&Order::sName)
    .ThenBy(&Order::iId)
    .Skip(1).Take(10)
    .SelectRight(&Order::sName)
    .ToList(vNames, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

`SelectLeft` and `SelectRight` select only the respective side. `Select` can select both. A top-level single-sided, single-column `bool` projection outputs `std::vector<int32_t>` with 0 or 1. A single `bool` column on the right of a left join remains `std::vector<std::optional<bool>>` to distinguish no match from false. The `std::pair` in a two-sided projection preserves original field types, including `bool` and right-side `std::optional<bool>` in a left join. When self-joining the same row type, use `OrderBy(member, OI::Db::JoinSide::Left)` or `JoinSide::Right` to identify the side. Subsequent sort keys can also specify the side. Sorting after pagination only reorders the selected page. Specify enough sort keys for stable pagination.

`GroupBy` groups by one field. `Count` returns group keys and `uint64_t` counts, and `Sum` returns keys and sums. For example, count orders by account ID.

```cpp
std::vector<std::pair<int64_t, uint64_t>> vCounts;
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Set<Order>()
    .GroupBy(&Order::iAccountId)
    .Count(vCounts, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

`Sum(&Order::iAmount, vSums, stError)` sums numeric fields. Signed integers yield `int64_t`, unsigned integers and `bool` yield `uint64_t`, and floating-point values yield `double`. A sum outside the decodable range of its result type returns a decoding error and preserves output. Empty input has no groups and succeeds with an empty array. Join and grouping results have no default order. Pagination before execution should use stable sorting. Check the status after execution. Failure preserves output.

After a join, `WhereLeft` and `WhereRight` filter the corresponding side and apply to joined results. Right-side `IsNull` selects missing rows in a left join, and `IsNotNull` selects non-NULL values. Nullable columns may also belong to existing rows, so choose an appropriate right-side key. Conditions use `Cond` comparisons and `&&` / `||` combinations. In a self-join, use the corresponding side method to specify ownership. Filtering applies to the preceding join and pagination result.

```cpp
auto stMissing = stAccounts.LeftJoin(stOrders, &Account::iId, &Order::iAccountId)
    .WhereRight(OI::Db::Cond(&Order::iId).IsNull())
    .SelectLeft(&Account::iId);
```

After grouping, `HavingCount` and `HavingSum` filter by `COUNT(*)` and the `SUM` of a numeric field respectively. Consecutive calls combine with AND. `Comparison` supports `Equal`, `NotEqual`, `Less`, `LessOrEqual`, `Greater`, and `GreaterOrEqual`. A count threshold must be a non-bool integer of at most 64 bits. Sum thresholds also support finite `float` / `double` values. An invalid field, comparison, or non-finite threshold invalidates the query and execution returns `OI_ERR_INVALID_ARGUMENT`. The group key is a single member, and arbitrary HAVING expressions are unsupported.

```cpp
auto stGroups = stOrders.GroupBy(&Order::iAccountId)
    .HavingCount(OI::Db::Comparison::GreaterOrEqual, 2)
    .HavingSum(&Order::iAmount, OI::Db::Comparison::Greater, 100);
std::vector<std::pair<int64_t, uint64_t>> vCounts;
int32_t iCode = co_await stGroups.Count(vCounts, stError);
```

## Protocol indexes and per-table SQL

Protocol structs marked `db` can declare `index idx_name(iField, sOther);` or `uniqueindex uq_name(sField);` within the table. Index members map to database columns in declaration order. A member of a composite primary key may also have a separate unique index, for example to make a character ID unique across servers while using server and character as a composite primary key. See [Modules and protocols](module.en.md) for syntax and examples.

`[dbkey, autoincrement]` marks an auto-increment primary key member. There can be at most one per table, it must be an integer, and it must be the first column of an index. When this field is 0, `Insert` and `Upsert` bind native SQL NULL so the database assigns it. Explicit nonzero values are bound unchanged. For a single `Insert`, the overload with `Result` exposes the generated value in `iInsertId`. MySQL `Upsert` updates an existing row on conflict with any UNIQUE key. Use `Insert` when conflicts must be reported as errors.

Protocol export writes SQL for each physical table to `module/mysql_script/<table name>.sql` and framework data definitions to its `framework/` subdirectory. Each file contains version history and targets MySQL 8 (tested with 8.0.42 and 8.0.46). The executing account needs session temporary-table privileges. Ordinary application operations do not require routine privileges. Select the target database and import in the client. The following also works on Windows.

```text
mysql -u username -p target_database
mysql> source module/mysql_script/dbsample.sql
```

When a non-null PB or JSON complex column is added, the script fills existing rows with a decodable empty value. A new `[nullable]` column uses NULL for existing rows. Existing ordinary non-null columns can automatically be relaxed to nullable, with the script generating a column alteration. Before relaxing, it rejects custom collations, column comments, and custom defaults that could be lost, identifying the table, column, and incompatible item. Changing nullable back to non-null blocks export. Re-export without changes preserves file timestamps. Generator fixes can refresh old checks on re-export without appending a false version, while manually edited scripts failing validation are still not overwritten. New columns, indexes, or compatible nested-structure changes append a version. Nested PB is checked by subtype and field number, JSON by subtype and actual persisted key, including nested structures inside containers. Deleting an old field or changing its type blocks export. New fields are compatible. Renaming a PB member, or changing a JSON member’s C++ name while retaining its JSON alias, does not affect compatibility. Apart from relaxing non-null columns to nullable, changing old columns, primary keys, existing indexes, or old fields’ auto-increment attributes also blocks export. For intentional incompatible changes, back up data first, then manually remove the table SQL history and rebuild the table. To preserve old values, decode with the old version and migrate to the new encoding. Rebuilding an SQL column of the same type and copying original bytes back does not convert historical values. The tool does not execute `DROP TABLE`.

If existing history includes structs but lacks a nested encoding baseline, obtain the protocol files actually used in the last deployment and run the following once on the corresponding SQL directory before exporting new protocols normally. The repository supplies its own baseline with the code, so this step is unnecessary for it.

```text
python cbaselib/proto/proto_tool/main.py --baseline-mysql-nested <sql_directory> -- <deployed_protocol_files...>
```

The static registration protocol specifies physical table `oi_service_instance`, and the framework script exports to `framework/oi_service_instance.sql`. If an external project still has the old generated `framework/servicelease.sql`, back it up and move it out of the export directory before exporting. Deleting the database table is not required. Application interfaces that explicitly specify table names remain available.

## Execution and results

Choose parameter types according to their business meaning. Use `std::string` for text, bound as `MYSQL_TYPE_STRING`. For arbitrary bytes use `Parameter::Binary(std::string(pData, iSize))`, where `pData` is a character buffer, or pass `Blob` directly. The driver binds these as `MYSQL_TYPE_BLOB`. Both paths specify byte length explicitly and need no escaping or hexadecimal conversion. Only the raw `const char*` text overload infers the end from NUL, so buffers containing embedded zero bytes must retain their original length. [MySQL binding types](https://dev.mysql.com/doc/c-api/8.0/en/c-api-prepared-statement-type-codes.html)

`Client::Call(sSql, vParameters, stResult, stError)` executes one SQL statement. The MySQL driver uses prepared statements and `?` placeholders. Parameter count and order must match. Bind business values rather than concatenating them into SQL. `OI::Db::Parameter` uses `ParameterType` to distinguish NULL, bool, signed integer, unsigned integer, floating point, text, and binary. Integers and floating-point values are bound as native types. Text and binary are stored in length-bearing `sBytes`. Use `Parameter::Binary(sBytes)` for binary strings or construct from `Blob`. SQL identifiers cannot be bound as value parameters. Applications should use fixed SQL or strictly control selectable identifiers.

```cpp
OI::Db::Result stResult;
OI::Db::Error stError;
std::vector<OI::Db::Parameter> vParameters{int64_t{1}};
const int32_t iRet = co_await stClient.Call("SELECT payload FROM example WHERE id = ?", std::move(vParameters), stResult, stError);
if (iRet != OI_OK)
{
    co_return iRet;
}
```

`Result::vRows` is an array of `Row`. Duplicate column names are rejected. Each underlying cell is `optional<string>`. An empty optional represents SQL NULL, while a present zero-length value represents an empty byte string. Non-NULL results preserve raw bytes, including embedded NUL. `iAffected` and `iInsertId` provide affected row count and insert ID. MySQL configuration can limit total result bytes and row count.

The executing driver records row origin, shared by a result. For known MySQL columns, original database and table come from metadata. For missing columns, the determinable source table is reported. Pure expressions without a source table show `<unknown>`. Later queries do not overwrite earlier result origins.

For raw results, use `stRow.at("id").as_uint32()` to obtain a strongly typed value by column name. `Cell` also provides `is_null()`, `as_string()`, `as_int8()`, `as_uint8()`, `as_int16()`, `as_uint16()`, `as_int32()`, `as_uint32()`, `as_int64()`, `as_uint64()`, `as_float()`, `as_double()`, and `as_bool()`. A missing column, NULL, or conversion failure throws `RowDecodeError`. Check NULL first with `is_null()`. Native MySQL `FLOAT` columns are read as `MYSQL_TYPE_FLOAT`, preserving precision in both named-column and scalar queries. String references remain valid only while their row lives and remains unmodified.

To avoid exceptions, test first with `if (const auto stId = stRow.find("id"); stId && stId->is_uint32())` before calling `stId->as_uint32()`. Missing columns return an empty optional. Each `is_*` tests decodability using its corresponding `as_*` conversion rules without throwing decoding exceptions. 0 and 1 can both be viewed as bool and numeric values. `is_string()` is true for any non-NULL byte string.

`stResult.DecodeRows(vOutput, stError, fnDecode)` returns application objects row by row and replaces output only when all succeed. It catches only `RowDecodeError` and returns a decode error. Other exceptions from the application callback propagate, and failures preserve the old output.

`RowMapping<C>` maps SQL result column aliases to ordinary DTOs or rpcdata without `db` for `QueryRows`. This mapping is independent of protocol fields and database table metadata. Include `oi_db_row.h`.

```cpp
struct ReportRow
{
    int64_t iId{};
    std::optional<std::string> stName;
};
OI::Db::RowMapping<ReportRow> stMapping{{"id", &ReportRow::iId}, {"name", &ReportRow::stName}};
OI::Db::BoundSql stSql;
stSql.sSql = "SELECT id, name FROM example WHERE id = ?";
stSql.vParameters = {int64_t{1}};
std::vector<ReportRow> vRows;
OI::Db::Error stError;
const int32_t iStatus = co_await stClient.QueryRows(std::move(stSql), stMapping, vRows, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

A mapping must contain at least one column, aliases must be nonempty and unique, and member pointers must be non-null. Otherwise construction throws `std::invalid_argument`. Missing mapped columns, NULL in non-nullable fields, or undecodable values return `OI_ERR_DECODE` and preserve output. Extra result columns are ignored. `QueryRows` rejects empty SQL and statements with affected-row expectations.

For one row and one column, use `co_await stClient.Scalar(sSql, vParameters, stValue, stError)`. The result must contain exactly one decodable row and column, otherwise `OI_ERR_DECODE` is returned and output is unchanged. For `std::optional<T>` output, SQL NULL becomes an empty value. NULL into ordinary `T` is a decode error. DTO `std::optional<T>` fields use the same rules. `OI::Db::EncodeDbValue(stOptional)` encodes an empty value as SQL NULL and a present value as `T`. Existing non-null `db` protocol fields and their read/write semantics remain unchanged.

```cpp
std::vector<std::optional<std::string>> vNames;
OI::Db::Error stError;
int32_t iStatus = co_await stMysql.Set<Row>().Select(&Row::sName).ToList(vNames, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
std::optional<std::string> stName;
iStatus = co_await stMysql.Scalar("SELECT name FROM example WHERE id = ?", {int64_t{1}}, stName, stError);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
OI::Db::Parameter stParameter = OI::Db::EncodeDbValue(stName);
```


Outputs and `Error&` for `Call`, `Scalar`, and transactions are borrowed and must remain alive until background work actually ends. Discarding the task does not cancel work. Do not release these objects after a wait timeout or early exit. The caller synchronizes concurrent access. Results are committed on success. Do not read failure output as successful data for the current operation. Public `Call` and `Transaction` clear `Error` before submission. If the blocking pool rejects work before the driver is entered, no driver error details are available for that call.

## Transactions

`Client::ExecuteTransaction` accepts a transaction callback by value.

```cpp
using TransactionCallback = std::function<OI::Coro::TaskResult<int32_t>(Client)>;
[[nodiscard]] OI::Coro::TaskResult<int32_t> ExecuteTransaction(TransactionCallback fnWork) const;
```

The callback uses the transaction context supplied by the framework, awaiting each operation in order and checking errors. The named closure in this example remains alive until the transaction call ends.

```cpp
auto fnTransaction = [iId](OI::Db::Client stTx) -> OI::Coro::TaskResult<int32_t>
{
    OI::Db::Error stError;
    auto stRows = stTx.Set<Row>().Where(OI::Db::Cond(&Row::iId) == iId);
    std::optional<Row> stRecord;
    stError.ThrowIfFailed(co_await stRows.SingleOrDefault(stRecord, stError));
    if (!stRecord || stRecord->bActive)
    {
        co_return OI_OK;
    }
    uint64_t iAffected = 0;
    stError.ThrowIfFailed(co_await stRows.Where(OI::Db::Cond(&Row::bActive) == false)
        .ExecuteDelete(iAffected, stError));
    co_return OI_OK;
};
const int32_t iStatus = co_await stMysql.ExecuteTransaction(fnTransaction);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

If the callback returns 0 and the transaction is still open, it commits. A nonzero return attempts rollback if still open and returns the original code. A driver SQL failure attempts rollback and closes the transaction. Even if the callback ignores the error and returns 0, it will not commit and instead returns the statement failure code. A nonzero callback return preserves that callback code. `SqlError` preserves its nonzero status. A zero-status `SqlError` and other exceptions return `OI_ERR_FAIL`. An empty callback returns `OI_ERR_INVALID_ARGUMENT`. The framework logs failure stages and cleanup failures without sensitive values. A failed commit may have an uncertain outcome and is not retried automatically. An externally initiated rollback cannot undo a successful commit. The callback must use the provided transaction context and await operations sequentially. Neither the context nor queries created from it may escape, and transactions cannot be nested.

Consider cleaning up inactive records. A missing or currently active record succeeds. The delete checks inactivity again so a record enabled by another transaction after the read is not deleted incorrectly. This example runs in an application coroutine returning a framework status code, with database exceptions handled by the outer layer according to project conventions.

```cpp
OI::Db::Transaction stTx;
OI::Db::Error stError;
stError.ThrowIfFailed(co_await stMysql.BeginTransaction(stTx, stError));
auto stRows = stTx.Set<Row>().Where(OI::Db::Cond(&Row::iId) == iId);
std::optional<Row> stRecord;
stError.ThrowIfFailed(co_await stRows.SingleOrDefault(stRecord, stError));
if (!stRecord || stRecord->bActive)
{
    co_return co_await stTx.Rollback(stError);
}
uint64_t iAffected = 0;
stError.ThrowIfFailed(co_await stRows.Where(OI::Db::Cond(&Row::bActive) == false)
    .ExecuteDelete(iAffected, stError));
co_return co_await stTx.Commit(stError);
```

A transaction holds one connection until commit, rollback, or destructor cleanup. The transaction context and queries created from it cannot be used for a subsequent transaction. Await each operation sequentially and do not use one transaction concurrently. Concurrent operations return `OI_ERR_BUSY`. Driver execution failure attempts rollback and closes the transaction. Commit failure may leave the outcome uncertain and is not retried automatically. On construction, decoding, business validation, or exception failure, the caller should stop and roll back rather than ignore the error and commit. Leaving scope schedules rollback cleanup. If background cleanup scheduling is rejected or throws, existing pool rules fall back to synchronous cleanup on the current thread, which may block. Once an operation such as Begin or Commit has started, destroying the transaction cannot cancel work already in the driver. Wait for completion before destruction to avoid an uncertain commit outcome. `Close` stops the pool accepting new connections and cleans idle connections but does not wait for borrowed transaction connections. Transactions already holding connections must still wait for operations and commit or roll back. Returned connections do not reenter a closed pool. Outputs and error objects must live until operations actually end and cannot be shared concurrently across operations. Transactions support only DML and reads on transactional tables, not DDL, stored procedures, or implicit-commit statements.

Create `OI::Db::Batch stBatch` and add constructed `BoundSql` statements one by one with `stBatch.Add(stSql)` or `stBatch.Add(std::move(stSql))`. Raw SQL and parameters can also be added with `stBatch.Add(sSql, vParameters)`. Then `co_await stClient.Transaction(std::move(stBatch), vResults, stError)`. The batch executes sequentially on one borrowed connection and returns results in statement order on success. Failure attempts rollback, and reuse depends on rollback and connection state. Transactions support only DML and reads on transactional tables. Do not include DDL, transaction control, stored procedures, or implicit-commit statements. DDL rollback is not guaranteed. Commit failure may have an uncertain outcome. Applications must handle this as needed and writes are not retried automatically.

Use `stBatch.AddExpectAffected(iExpected, sSql, vParameters)` when a statement’s affected count must be checked. A mismatch stops execution and attempts rollback, returning `OI_ERR_DB_AFFECTED_ROWS` with unchanged output. Error details include statement index, expected count, and actual count. Counts follow the SQL driver’s actual affected-row semantics. Do not assume a matched but unchanged row was affected.

## Errors and diagnostics

The return value is a unified `int32_t` status code. Driver errors provide stage and native diagnostics in `Error` fields `sStage`, `iNativeCode`, `sSqlState`, and `sMessage`. Native code and SQLSTATE may be empty or zero when unavailable at the failure stage. `stCleanup` can record connection cleanup failures or exceptions with separate diagnostic fields and should be checked as needed even on success. MySQL text uses brief safe descriptions instead of raw SDK or server error text to avoid exposing SQL, parameters, addresses, or credentials. Log only necessary stages, status codes, and safe text, not complete requests or sensitive values.

Database coroutines returning framework status codes may use `OI_DB_TRY` / `OI_DB_CATCH` at the boundary. After a status-code API call, use `stError.ThrowIfFailed(iCode)` for unified handling. For database exceptions, the catch macro logs one `LOG_ERROR` at the boundary and `co_return`s the original framework code. Unknown exceptions return `OI_ERR_FAIL`. Catch errors yourself when recovery or retry is required.

Ordinary MySQL SQL errors return `OI_ERR_DB` (-18), duplicate key 1062 returns `OI_ERR_EXIST`, lock wait timeout returns `OI_ERR_TIMEOUT`, deadlock returns `OI_ERR_BUSY`, and connection failure or loss returns `OI_ERR_CONNECT`. Native error numbers and SQLSTATE remain in `Error`.

## Protocol rows

Row mappings are generated only for `rpcdata` marked `db` after the name. See [Modules and protocols](module.en.md). The generated methods and values follow.

- `DbFields()` is an array of fields of the same type in column order. Each entry contains column information and encoding/decoding callbacks taking the whole row. Field operations traverse the array. Generated `DbFindField` handles member-pointer lookup separately.
- `DbColumnList` contains backtick-quoted column names, `DbPlaceholders` contains the same number of `?` placeholders, and `AppendDbParameters` appends parameters in that order for whole-row writes.
- `ToDbMap()` returns column name to parameter. `FromDbMap(CellMap)` writes back column name to cell, touching only columns present in the map. Each query result row exposes its `CellMap` through `Row::mCells`.
- Use `OI::Db::FromRows(stResult, vRows)` for an entire result. Any row failure returns `OI_ERR_DECODE` and leaves `vRows` unchanged.

Unknown columns are skipped when reading. A `[nullable]` field is reset to empty on SQL NULL. NULL in an unmarked field fails. Duplicate columns or an undecodable column cause the whole row to return false and leave the object unchanged.

`[nullable]` applies only to non-key fields of `db` structs and generates `std::optional<T>`. Whole-row inserts, upserts, and selected update fields write current values. Empty values bind SQL NULL and present values encode as the original field type. Unselected update fields are not written. `[dbjson]` can be combined with it. An empty optional means SQL NULL, while a present empty container encodes as an empty JSON container. Adding a nullable field does not change existing unmarked fields. Marking an existing field changes its C++ type and PB/JSON missing-value semantics, so readers and writers must coordinate upgrades. See [Modules and protocols](module.en.md).

For member-pointer column lookup, `OI::Db::ColumnOf(&Row::iId)` returns the column name and returns `nullptr` for `[nodb]` fields. `OI::Db::Pick(stRow, stPicked, &Row::sName, &Row::dScore)` returns `sColumns`, `sMarks`, `sAssignments` (`` `a`=?,`b`=? ``), `sConditions` (`` `a`=? AND `b`=? ``), and corresponding parameters in input order for handwritten SQL. A non-database or repeated member returns `OI_ERR_INVALID_ARGUMENT` and preserves output.

Member-pointer reflection is currently generated only for structs marked `db`.

Top-level integers, floating-point values, `bool`, `string`, and `Bytes` bind as `int64_t`, `uint64_t`, `double`, `string`, or `Blob` as appropriate. `bool` is written as 0 or 1. By default `vector`, `map`, and nested `rpcdata` are not split into columns. `ToDbBlob` packs each into a blob and `FromDbBlob` reads it. The blob contains the value’s own PB with field number 0. A container blob contains exactly one field, including for an empty container. Empty blobs, multiple fields, and trailing bytes are rejected. PB-encoded `vector`, `map`, and nested `rpcdata` cannot explicitly use `BINARY(n)` because MySQL zero-padding causes strict decoding to fail. Use `VARBINARY` or `BLOB`. Raw `Bytes` and `string` retain their existing column type rules. Old container blobs are incompatible with the new format. Read and migrate them with the old version first and upgrade the relevant readers and writers together. Each `vector` or `map` is one field, not one field per element. Nested rpcdata in a raw stream has a length prefix. A second occurrence of the same field number is rejected. Mixed-version RPC, existing Redis values, and both ends of raw streams are subject to this format. Read old data with the old endpoint or migrate it first. The new endpoint is not transparently compatible. A field uses `ToJsonText` / `FromJsonText` JSON text only when marked `[dbjson]`. The database does not traverse blobs, so structs inside them need not be marked `db`. `[dbjson]` encoding rejects invalid UTF-8 and non-finite floats. Direct `EncodeDbJson` calls throw `std::invalid_argument`. Valid UTF-8 and embedded NUL in strings round-trip through JSON. Single-table statement construction encodes only required fields. If a required field cannot be encoded, it returns `OI_ERR_INVALID_ARGUMENT` and preserves the output statement. A primary-key query or update of other valid fields is unaffected by that value.


Real MySQL regression covers 29 persistent fields and one `nodb` field, including eight fixed-width integer types, bool, float, double, string, Bytes, three complex types each for PB and JSON, nested containers, and ten configurable text/binary column types. Single and batch CRUD read back opposite data and check actual column types in `information_schema`. The pass marker is `mysql all field types batch bad=0`.

## Scope

Row mapping covers packing and unpacking only at the top level. The documented MySQL driver behavior remains governed by its interfaces. Regression coverage consists of the real MySQL `mysql` case. See [Testing](testing.md) for checks.
