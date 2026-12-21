# 数据库客户端

简体中文 | [English](database.en.md)

数据库接口位于 `OI::Db`，MySQL 驱动位于 `OI::Mysql`。`Client::Call` 和 `Client::Transaction` 返回 `OI::Coro::TaskResult<int32_t>`；在协程中逐条 `co_await` 并检查返回码。底层同步 SDK 在分类阻塞池中执行，等待期间 poll 可继续处理事件。单表筛选、关联和分组见 [查询接口](#查询接口从-linq-到关联与分组)。时序见 [单线程](sequence-diagram/single-thread/database.md) 和 [多线程](sequence-diagram/multi-thread/database.md)。

## 构建与初始化

基础数据库库随框架构建，MySQL 驱动默认关闭，启用时设置 `-DOI_ENABLE_MYSQL=ON`。仓库为 Windows 和 Linux x64 预置 OpenSSL 与 MariaDB 客户端动态 SDK，项目自测默认使用这些 SDK，无需指定头文件和库路径；MySQL 服务端需另行提供。缺少依赖时配置失败。

使用自行提供的 SDK 时可关闭预置 SDK 并明确指定依赖。例如 Linux 下，以下路径应替换为本机实际文件；分号列表包含运行时需要随程序部署的库：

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

Windows 同样提供头文件路径、OpenSSL 和 MySQL 导入库路径，并在 `OI_SDK_RUNTIME_FILES` 中列出对应 DLL。运行库文件及其依赖须与目标平台和 SDK 匹配。

启用后包含 `oi_mysql.h`，通过 `OI::Mysql::MakeDriver(Config)` 创建驱动，再用驱动和连接数上限构造 `OI::Db::Client`。连接参数和凭据从应用的安全配置来源取得，不写入源码或日志；按部署需要配置 TLS CA，设置后驱动要求 TLS 并验证服务端身份。

MySQL 配置必须指定非空数据库名、1 至 65535 的有效端口，以及大于零的连接、读取和写入超时秒数；参数无效时 `MakeDriver` 抛出 `std::invalid_argument`。

客户端默认使用 `OI::Thread::BlockingType::Mysql`，必须在该类型首次启动前调用 `OI::Thread::ConfigureBlockingPool(type, threads, queueLimit)` 并检查返回码。使用其他非 Default 类别时，也要先配置对应类别；`Default` 自带默认配置。阻塞池线程数、排队上限和在途上限，与数据库客户端的连接数上限是各自独立的限制。在途上限默认 1024。阻塞池配置及关闭规则见 [协程：阻塞函数](coroutine.md#阻塞函数)。

每个客户端维护自己的连接池：请求借用空闲连接，必要时在上限内建立连接；用完且健康的连接在清理会话状态后复用，不能安全复用的连接被丢弃。连接池已满时返回 `OI_ERR_BUSY`，不会在工作线程内等待空闲连接。连接状态可能在并发请求之间变化，应用不能依赖前一次请求留下的会话状态。

停止框架或阻塞池之前，先等待该客户端所有调用真正结束，再 `co_await stClient.Close()` 并检查返回码。关闭失败时客户端仍处于关闭状态，应重试 `Close` 释放空闲连接；未成功关闭而析构时，连接清理可能退回到同步执行。

## 结构体单表操作

`oi_db_table.h` 提供 `Client` 的单表入口。标记 `db` 的协议结构生成 `constexpr DbTableName()`，默认将完整结构名转小写，不插入下划线，例如 `DbSample` 对应 `dbsample`；`rpcdata ServiceLease db(oi_service_instance)` 可指定物理表名。建表、单条和批量增删改查、按成员选列、带写结果的重载以及 `SelectAll` 均可省略表名，使用该默认值。显式表名重载保留，用于自定义表；表名只认字母、数字、下划线，最长 64，无效时返回 `OI_ERR_INVALID_ARGUMENT`。这些入口返回 `TaskResult<int32_t>`，逐条等待并检查状态码：

| 接口 | 操作 |
| --- | --- |
| `CreateTable<Row>(stError)` | 建表，`[nullable]` 列为 `NULL`，其余列为 `NOT NULL`，使用全部 `[dbkey]` 主键 |
| `Insert(stRow, stError)` | 整行插入，主键冲突由数据库报错 |
| `Upsert(stRow, stError)` | 整行写入，主键存在时更新非主键列 |
| `Select(stRow, stError, 成员...)` | 按行中主键查询，不传成员读整行 |
| `Set<Row>().Where(条件).ToList(vRows, stError)` | 按条件查询并解码为行数组；省略 `Where` 查询整表 |
| `SelectAll(vRows, stError)` | 兼容入口，通过同一查询路径读取整表 |
| `Update(stRow, stError, 成员...)` | 按主键更新，不传成员改全部非主键列 |
| `Delete(stRow, stError)` | 按主键删除 |

单对象 `Insert`、`Upsert`、`Update`、`Delete` 可在 `Error` 前额外传 `Result&`，成功后读取 `iAffected` 和 `iInsertId`；输出须活到任务真正结束。普通插入、合并写、按键更新、删除与查询支持行或行数组，版本条件更新只接受单行；数组写操作使用事务，空数组成功且不执行 SQL。数组查询按输入主键逐条读取，任一失败不覆盖输出。 批量 `Select` 读回失败时，`stError.iRowIndex` 是失败项在输入数组中的零基下标；未找到记录的阶段为 `lookup_row`，解码失败的阶段为 `decode_row`。`Select` 找不到返回 `OI_ERR_NOT_FOUND`，多行或解码失败返回 `OI_ERR_DECODE`；成功才写回。`SelectAll` 只接收输出数组，不要求主键；`CreateTable`、`Upsert`、按键的 `Select`、`Update` 和 `Delete` 要求 `[dbkey]`，更新不能指定主键列。读取和更新可通过成员指针指定部分列。

```cpp
OI::Db::Error stError;
const int32_t iStatus = co_await stMysql.Update(stRow, stError, &Row::sName, &Row::dScore);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

列类型按字段类型推导，`[dbtype]` 可以换字节和文本列的类型，见 [模块和协议](module.md)。表的默认字符集是 `utf8mb4`。目标模式有文本列时，迁移脚本检查表默认字符集和已有文本列，发现与 `utf8mb4` 不兼容则拒绝迁移，不自动修改；二进制列不受此检查影响。

本节接口无法表达的复杂查询和跨表写入使用 `Pick` 或下文的参数化 SQL；表名用 `QuoteName` 加反引号前先自己校验。协议导出的逐表 SQL 可处理新增列和索引；手工 SQL 的执行仍由调用方负责。

### 从手写 SQL 迁移

单表条件查询可以先筛选再投影，多列结果的元组类型按所选字段排列。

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

这里假设 ID 为 `int64_t`、名称为 `std::string`。无匹配行时成功并输出空数组，失败时保留原输出。按主键的 `Select` 无行返回 `OI_ERR_NOT_FOUND`。如果原来按租户和记录 ID 共同过滤，改写时仍须保留两个条件。多个即时调用分别执行。

需要把按键操作或插入与其他语句放进同一个事务时，可使用公开的语句构造函数生成 SQL 和绑定参数。以下示例先按主键更新，再插入另一行。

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

这些构造入口还包括 `BuildSelectByKey`、`BuildDeleteByKey` 和 `BuildUpsert`，均接收显式表名。构造失败时语句输出不变。业务要求恰好影响一行时用 `AddExpectAffected`。更新匹配到一行却未改变值时，MySQL 的实际影响行数可能为零。清理允许零到多行时用 `Add`。普通插入遇到重复键返回 `OI_ERR_EXIST`。事务成功后结果按语句顺序输出，语句失败或行数不符则停止并尝试回滚，保留原输出。提交失败时结果可能不确定，详见[事务](#事务)。

条件查询、投影和条件删除可导出 `BoundSql`，并整体加入 `Batch`，保留语句携带的影响行数预期。需要先读再决定写入时可使用下文显式事务；事先确定的命令可用 `Batch`。锁定读取、带资格校验的 `INSERT ... SELECT` 或多表删除可使用参数化 SQL。

<a id="条件查询从-linq-到单表查询"></a>

业务接口逐项说明及 EF Core 反向检索见 [EF Core 接口对照索引](database-efcore.md)。

## 查询接口：从 LINQ 到关联与分组

EF Core 用 LINQ 组合强类型查询，再由数据库提供程序转换并执行；`Where` 只构建查询，`ToListAsync` 执行查询。参见 [EF Core 查询数据](https://learn.microsoft.com/ef/core/querying/) 和 [异步查询](https://learn.microsoft.com/en-us/ef/core/miscellaneous/async)。本项目沿用这种组合思路，支持协议行筛选、关联和分组。

### 与 EF Core 的公开调用对照

公开数据库接口以 EF Core 为参照，尽量对齐操作名、组合顺序、执行时机、事务边界和结果语义。
目前 C# 的 `await query.ToListAsync()` 对应 C++ 的 `co_await stQuery.ToList(vRows, stError)`。C++ 用返回码和输出参数表达结果，先检查状态码再读取行、影响行数或插入 ID。

- **查询组合已支持。** `Set`、`Where`、`OrderBy`、`Skip`、`Take`、`Select` 可组合单表查询，`ToList`、`FirstOrDefault`、`Count` 等执行查询。行是普通 C++ 值对象，修改后显式写回。EF Core 另提供实体跟踪与 `SaveChanges`。[EF Core 实体跟踪](https://learn.microsoft.com/en-us/ef/core/querying/tracking)
- **显式事务。** `BeginTransaction` 后通过事务上下文读取和写入，最后 `Commit` 或 `Rollback`；`Batch` 适合事先确定的命令。
- **条件更新。** `UpdateSet::SetProperty` 支持固定值及基于旧列值的加减；数值固定值允许在目标类型范围内跨类型转换，但拒绝整数截断、越界、非有限值和非 0/1 的布尔值。可空数值列写固定值时先按列类型检查范围，空值保持 SQL NULL。校验失败时整条写入不执行。结果可检查影响行数。
- **关联结果组合。** 各来源上的过滤与分页发生在连接前。连接后可按左侧或右侧筛选，再排序、分页及投影；迁移时核对分页作用于父记录还是展开后的结果行。

例如查询 ID 不小于 1 且名字为 `a` 或 `b` 的行，EF Core 可以写为：

```csharp
var baseQuery = context.Set<Row>();
var rows = await baseQuery
    .Where(row => row.Id >= 1)
    .Where(row => row.Name == "a" || row.Name == "b")
    .ToListAsync();
```

本项目对应的写法：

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

`Set<Row>()` 默认使用协议行的表名，也可用 `Set<Row>("physical_table")` 指定物理表。同一数据库实例中的其他库可分别指定库名和表名，例如 `stMysql.Set<Row>("reporting", "records")`；两者分别校验和引用，均须为非空、最长 64 个字符的字母、数字或下划线标识符。单参数表名不能包含点号。关联双方仍须来自同一客户端或其副本，数据库账号须有对应权限；此入口不连接另一实例。

`Cond` 用数据库字段的成员指针和比较值构造条件。数值支持最多 64 位整数、`float` 和 `double`；按右侧值编码，保留其数值范围，不先窄化为字段类型。PB 和 JSON 等非数值字段使用该字段已有的编码规则。可空数值列的比较和 `IN` 也按参数原宽度编码。条件持有自己的参数值，业务值通过绑定传给数据库。

字符串字段还支持 `Contains(sText)` 和 `EndsWith(sSuffix)`，分别按字面子串和后缀匹配；与 `StartsWith` 一样，输入中的 SQL 通配符和转义字符按字面处理，空字符串匹配所有非 NULL 字符串。 例如 `stMysql.Set<Row>().Where(Cond(&Row::sName).Contains("abc"))` 和 `stMysql.Set<Row>().Where(Cond(&Row::sName).EndsWith("xyz"))`。

条件支持 `==`、`!=`、`<`、`<=`、`>`、`>=`，以及 `&&`、`||` 组合；组合比较时按示例加括号。多次 `Where` 的条件按 AND 连接。每次 `Where` 返回独立的新查询，因此可以保存基础查询并按需赋值追加筛选：

```cpp
auto stQuery = stMysql.Set<Row>();
if (bFilterName)
{
    stQuery = stQuery.Where(Cond(&Row::sName) == sName);
}
const int32_t iStatus = co_await stQuery.ToList(vRows, stError);
```

构造查询和调用 `Where` 不执行数据库操作。调用 `ToList` 时开始执行，`co_await` 取得状态码。没有匹配行时成功并得到空数组，失败时保留原输出。输出数组和 `Error` 必须存活到任务真正结束。

`SelectAll` 保持兼容并使用相同的查询路径。按主键读取仍用 `Select`，写入仍用上表的接口。

### 筛选、计数和分页

`Cond(&Row::iId).In(vIds)` 接收同类型值的数组或初始化列表，例如 `Cond(&Row::iId).In({1, 2})`；空集合不匹配任何行。字符串字段可用 `Cond(&Row::sName).StartsWith(sPrefix)` 按字面前缀筛选，前缀中的 SQL 通配符按普通字符处理。

`OrderBy` / `OrderByDescending` 按成员指针设置升序或降序，`ThenBy` / `ThenByDescending` 追加排序字段。`Skip(int32_t)` 跳过行，`Take(int32_t)` 限制行数。分页时应包含能确定稳定顺序的字段，例如主键。连续 `Skip` 和 `Take` 按调用顺序作用于当前结果；`Take` 的非正数得到空结果，`Skip` 的非正数不跳过行。分页之后追加的 `Where` 或排序作用于已分页结果。

列表页面可以先用相同筛选查询总数，再排序、分页并只取所需列：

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

示例中的 `Row::iId` 和 `Row::sName` 分别为 `int64_t` 和 `std::string`。单列 `Select(&Row::iId).ToList(vIds, stError)` 使用对应字段类型的数组；单个 `bool` 列输出 `std::vector<int32_t>`，值为 0 或 1。多列输出 `std::vector<std::tuple<字段类型...>>`，顺序与所选成员一致。单列投影也可输出 `std::vector<std::optional<字段类型>>`，SQL NULL 对应空值；普通非空输出遇 NULL 返回解码错误。总数和页面是两次独立查询，数据并发变化时可能不对应同一快照。

`Count(iTotal, stError)` 读取数量，`Any(bExists, stError)` 检查是否存在匹配行。`FirstOrDefault(stRow, stError)` 和 `SingleOrDefault(stRow, stError)` 输出 `std::optional<Row>`；无匹配行时成功并重置输出。`SingleOrDefault` 遇到多行返回 `OI_ERR_EXIST`，错误阶段为 `multiple_rows`，输出保持原值。执行入口均需 `co_await` 并先检查状态码，输出和 `Error` 须存活到任务真正结束。

### 导出 SQL 与参数

单表、投影及关联查询的 `ToSql()` 返回独立持有 SQL 和参数的 `BoundSql`；读取 `sSql` 和 `vParameters` 可用于核对；通过 `stBatch.Add(stSql)` 或 `stBatch.Add(std::move(stSql))` 整体加入 `Batch` 可保留影响行数预期。单表及关联查询（包括关联投影）的计数和存在性分别使用 `ToCountSql()`、`ToAnySql()`；分组使用 `ToCountSql()`、`ToSumSql(成员)`；条件写入使用 `ToUpdateSql(更新值或 UpdateSet)` 和 `ToDeleteSql()`。首条与唯一记录检查的 SQL 分别用 `Take(1).ToSql()`、`Take(2).ToSql()` 导出；后者只生成读取两行的 SQL，多行判定仍由调用方执行。无效查询计划导出的 `sSql` 为空，不应执行。

```cpp
const auto stSql = stMysql.Set<Row>().Where(OI::Db::Cond(&Row::iId) == iId).ToSql();
const auto& sSql = stSql.sSql;
const auto& vParameters = stSql.vParameters;
const auto sCheckScript = stSql.ToMySqlScript();
```

`stSql.ToMySqlScript()` 返回包含实际参数值的 MySQL 检查脚本，须在独立校验会话中一次执行完整脚本。脚本会执行语句，导出更新或删除后直接执行会真正修改数据库；应选用可丢弃的测试数据和环境。脚本含实值，不要记录到日志或共享材料。SQL 语句本身不是合法 UTF-8 时拒绝导出并返回空字符串；字符串参数含非法 UTF-8 时使用二进制字面量保留原始字节。其他无法生成脚本的情况也返回空字符串。

### 组合 SQL 表达式

`OI::Db::SqlSelect`（包含 `oi_db_select.h`）用于把关联、条件、投影和聚合组合成**一条 SQL**。`ToSql()` 返回 SQL 和按顺序绑定的参数；用 `Client::QueryRows` 配合 `RowMapping` 读取结果，见[执行与结果](#执行与结果)。普通查询必须显式 `Select` 并为每一项提供 `As("别名")`；`Exists()` 子查询可以不选列。表名、来源别名和输出别名均须是合法标识符，输出别名不区分大小写且不能重复；无效表达式或来源未绑定时 `ToSql().sSql` 为空。

同一个 SQL 作用域中，每个表别名只创建一次 `Source`，后续取列、关联和引用都复用该实例或其副本；只用相同字符串重新创建的来源并不等同。自连接要为每一侧创建不同别名。参数用 `Value` 绑定，不能把业务值拼进 SQL；带库名的 `Table<Row>(别名, 库名, 表名)` 与单表查询一样只访问当前连接所在实例。

以下先对账户排序取前两行，封装为派生表后再关联订单；`stPageId` 是派生表中显式选出的列。`Row` 和 `Order` 是标有 `db` 的协议结构：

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

左连接无匹配时右侧列可能为 NULL，应映射到 `std::optional`。`Take` 后直接追加 `Join`、`Where`、排序、分组或 `Distinct` 会使查询无效；需要先分页再关联或筛选时，用 `Select(...).AsTable(...)` 结束当前查询块。派生表只能通过实际已选出的 `Alias` 或其副本取列，重新构造同名同类型的 `Alias` 也不行。`MaxExecutionTime` 在调用它的 SELECT 块输出 MySQL `MAX_EXECUTION_TIME` 优化器提示，组合派生表时应放在**最外层**；它依赖数据库支持和执行情况，不能保证硬超时，也不能替代应用的超时与取消策略。

表达式支持比较、`&&` / `||`、`IsNull`、`CaseWhen`、`Coalesce`、`Concat`、`Length`、`Substr`、`UnixTimestamp`，以及 `JsonValid`、`JsonExtract`、`JsonUnquote`。例如先检查 JSON 合法和正文长度，再在 `CASE` 的真分支提取；JSON 路径也作为参数绑定：

```cpp
const auto stBody = stOrder.Col(&Order::sBody);
const auto stGuard = Q::JsonValid(stBody) && (Q::Length(stBody) <= Q::Value(uint64_t{4096}));
const auto stLabel = Q::CaseWhen(stGuard,
    Q::JsonUnquote(Q::JsonExtract(stBody, "$.label")), Q::Value("invalid"));
const auto stSafeSql = Q(stOrder).Select(stLabel.As("label")).ToSql();
```

这里长度判断保护提取操作，不能保证数据库不会先读取正文或限制传输字节；业务仍须控制正文大小。JSON 路径有效性及提取结果的类型、NULL 由数据库决定，映射时按实际结果选择可空字段。

同一关联结果上的多个聚合可放在同一 `Select`：`Q::Count()`、`Q::CountDistinct(stId)`、`Q::CountIf(stOrderId.IsNull())`、`Q::Sum(Q::CaseWhen(...))`；分组使用 `GroupBy(表达式)`。例如：

```cpp
const auto stStats = Q(stAccount).LeftJoin(stOrder, stId == stOrderId)
    .Select(Q::Count().As("rows"), Q::CountDistinct(stId).As("accounts"),
        Q::CountIf(stOrderId.IsNull()).As("missing"));
const auto stStatsSql = stStats.ToSql();
```

聚合遵循数据库的 NULL 与分组规则，映射类型应与实际结果相容；无匹配行的 `SUM` 可能为 NULL，可用 `Coalesce` 或可空输出处理。

相关 `WHERE EXISTS` 用子查询的 `Exists()` 作为外层 `Where` 条件，子查询引用外层的原 `Source`，不能重建同名来源：

```cpp
const auto stExists = Q(stOrder).Where(stOrderId == stId).Exists();
const auto stWithOrders = Q(stAccount).Where(stExists).Select(stId.As("id")).ToSql();
```

子查询只能引用其自身和实际包围它的来源；未绑定或同名但身份不同的引用会使 SQL 无效。当前接口不提供独立的 `WhereExists` 或 `NOT EXISTS` 入口。

### 事务内锁定读取

单表查询的 `ForUpdate()` 只能用于事务上下文，生成直接作用于基础表的 `SELECT ... FOR UPDATE`。例如在事务回调中依次等待锁定读取与后续写入：

```cpp
auto fnWork = [iId](OI::Db::Client stTx) -> OI::Coro::TaskResult<int32_t>
{
    OI::Db::Error stError;
    std::vector<int64_t> vIds;
    stError.ThrowIfFailed(co_await stTx.Set<Row>()
        .Where(OI::Db::Cond(&Row::iId) == iId)
        .ForUpdate().Select(&Row::iId).ToList(vIds, stError));
    // 根据读取结果，在同一 stTx 上依次执行并检查需要的写入。
    co_return OI_OK;
};
const int32_t iStatus = co_await stMysql.ExecuteTransaction(fnWork);
if (iStatus != OI_OK)
{
    co_return iStatus;
}
```

锁持续到事务提交或回滚，具体锁范围和等待由数据库的事务隔离级别、索引及执行计划决定。锁定读取可带直接的排序和 `Take`；分页后再筛选等会生成派生查询的组合被拒绝，避免只锁住派生结果而未锁住基础行。非事务上下文、计数、存在性、写入和关联等不适用此锁定查询；无效计划的 SQL 为空，执行返回 `OI_ERR_INVALID_ARGUMENT`。`SqlSelect` 本身不提供 `ForUpdate`。

### 按条件更新和删除

批量条件写入必须显式调用 `Where`。带排序或分页的查询执行写入时返回 `OI_ERR_INVALID_ARGUMENT`，错误阶段为 `build_statement`。空 `In` 集合匹配零行，不会扩大写入范围。`ExecuteUpdate` 从提供的行值中读取所列成员，`ExecuteDelete` 删除匹配行；两者通过 `iAffected` 返回影响行数。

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

也可以在数据库中根据旧值原子加减，条件和写入在同一条语句中执行：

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
// iAffected 为零时按业务规则处理余额不足或记录不存在。
```

同一字段不能重复设置；写入必须显式 `Where`，带排序或分页的写入不支持。同一条 SET 中的表达式不能引用此前已被改写的列；复杂表达式、跨表条件和数据库函数可使用参数化 SQL。

删除同样使用带条件的查询：`co_await stMysql.Set<Row>().Where(条件).ExecuteDelete(iAffected, stError)`。操作后检查返回码，再读取影响行数。

### 版本条件更新

`UpdateVersioned` 按主键和行中原版本匹配，更新指定成员并在数据库中将版本加一。版本字段须是非 `bool` 整数字段、不能是主键或显式更新成员，且原值不能为类型最大值；不指定成员时更新其他可更新字段。成功后调用方须重新读取或自行维护新版本。并发修改同一行的所有写入方都需要递增版本；普通更新和直接 SQL 可以绕过这项约定。旧版本或已删除的行匹配零行，返回 `OI_ERR_DB_AFFECTED_ROWS`，`Error` 阶段为 `affected_rows`；两者不能仅凭该错误区分。事务内发生此错误会走事务失败回滚路径，撤销事务内此前成功的写入。`BuildVersionedUpdate` 可仅构造带预期影响一行的 `BoundSql`，不执行；整体传给 `Batch::Add` 可保留该预期，冲突时同样触发回滚。

```cpp
// stRow 已按主键读取，iVersion 是读取时的版本。
stRow.sName = "new name";
int32_t iCode = co_await stMysql.UpdateVersioned(stRow, &Row::iVersion, stError, &Row::sName);
if (iCode == OI_ERR_DB_AFFECTED_ROWS)
{
    // 重新读取并由业务决定如何处理冲突。
}
```

### 关联与分组

`Join` 和 `LeftJoin` 按两个数据库字段的相等关系连接查询，连接键须同为数值类型或同为字符串。复合键可将两侧等长、非空的成员指针分别放入 `std::make_tuple(...)`，对应位置逐项相等并以 AND 连接；任一成员无效时整条查询失败。两侧查询须来自同一个 `Client` 或其副本；两侧各自的筛选和分页在连接前生效。先给两侧分页再连接，会限制参与连接的行；连接后的排序和分页作用于展开的关联结果行。以下假设 `Account::iId` 和 `Order::iAccountId` 为 `int64_t`，名称为 `std::string`：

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

关联查询及其投影均可调用 `Count(iCount, stError)` 和 `Any(bFound, stError)`，也可分别用 `ToCountSql()` 和 `ToAnySql()` 导出 SQL。计数和存在性作用于连接、过滤及分页后的展开结果行：一对多关系按多行计数，左连接未匹配的左行仍计一行。示例中的两次执行是独立查询，并发修改可能导致结果不同：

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

不调用 `Select` 时，内连接输出 `std::pair<左行, 右行>`，左连接输出 `std::pair<左行, std::optional<右行>>`，右侧没有匹配时为空。投影可像上例每侧各选一列，也可用 `Select(std::make_tuple(左侧成员...), std::make_tuple(右侧成员...))` 分别选择多列；每侧单列是字段值，多列是对应字段类型的 `std::tuple`。左连接的右侧投影仍是 `std::optional`。

关联后可继续排序、分页并只取需要的一侧。例如左连接后按账户及订单排序，取展开后的结果页，右侧不存在时使用 `std::nullopt`。假设 `Order::iId` 是唯一主键、类型为 `int64_t`，用它区分同一账户下的同名订单：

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

`SelectLeft`、`SelectRight` 分别只取一侧；也可用 `Select` 取两侧。单侧单列投影的顶层 `bool` 输出为 `std::vector<int32_t>`，值为 0 或 1；左连接右侧单列 `bool` 保持 `std::vector<std::optional<bool>>`，以区分未匹配与 false。双侧投影的 `std::pair` 内保留原字段类型，包括 `bool` 和左连接右侧的 `std::optional<bool>`。自连接同一行类型时，排序用 `OrderBy(成员, OI::Db::JoinSide::Left)` 或 `JoinSide::Right` 显式区分左右；后续排序同样可指定侧。分页后再排序只重排已选出的页面；需要稳定分页应指定足够的排序键。

`GroupBy` 按一个字段分组，`Count` 返回组键与 `uint64_t` 数量，`Sum` 返回组键与总和。例如按账户 ID 统计订单数：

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

`Sum(&Order::iAmount, vSums, stError)` 对数值字段求和：有符号整数结果为 `int64_t`，无符号整数和 `bool` 为 `uint64_t`，浮点数为 `double`。总和超出对应结果类型可解码范围时返回解码错误，原输出保持不变。空输入没有分组，成功返回空数组。关联与分组结果没有默认顺序；调用前的分页应使用稳定排序。执行后先检查返回码，失败保留原输出。

关联后可用 `WhereLeft` 和 `WhereRight` 筛选对应侧；条件作用于连接结果。右侧 `IsNull` 可筛选左连接缺失的行，`IsNotNull` 筛选非空值。可空列也可能来自存在的行，应选择适当的右侧键。条件使用 `Cond` 的比较及 `&&` / `||` 组合；自连接时用对应侧方法明确归属，过滤作用于此前连接和分页的结果。

```cpp
auto stMissing = stAccounts.LeftJoin(stOrders, &Account::iId, &Order::iAccountId)
    .WhereRight(OI::Db::Cond(&Order::iId).IsNull())
    .SelectLeft(&Account::iId);
```

分组后的 `HavingCount` 和 `HavingSum` 分别按 `COUNT(*)` 和数值字段的 `SUM` 过滤，连续调用以 AND 组合。`Comparison` 支持 `Equal`、`NotEqual`、`Less`、`LessOrEqual`、`Greater`、`GreaterOrEqual`。计数阈值须是最多 64 位的非 bool 整数；求和阈值还支持有限的 `float` / `double`。无效字段、比较符或非有限阈值使查询失效，执行返回 `OI_ERR_INVALID_ARGUMENT`。分组键为单个成员，不支持任意 HAVING 表达式。

```cpp
auto stGroups = stOrders.GroupBy(&Order::iAccountId)
    .HavingCount(OI::Db::Comparison::GreaterOrEqual, 2)
    .HavingSum(&Order::iAmount, OI::Db::Comparison::Greater, 100);
std::vector<std::pair<int64_t, uint64_t>> vCounts;
int32_t iCode = co_await stGroups.Count(vCounts, stError);
```

## 协议索引与逐表 SQL

标记 `db` 的协议结构可在表内声明 `index idx_name(iField, sOther);` 或 `uniqueindex uq_name(sField);`。索引成员按声明顺序映射为数据库列；联合主键的某一个成员也可另加唯一索引，例如按区服和角色组成联合主键，同时让角色 ID 跨区服唯一。协议语法和示例见 [模块和协议](module.md)。

`[dbkey, autoincrement]` 标记自增主键成员：每表最多一个，必须是整数，且是某个索引的首列。`Insert` 和 `Upsert` 的该字段为 0 时绑定原生 SQL NULL，由数据库分配；显式非零值原样绑定。单条 `Insert` 使用带 `Result` 的重载可从 `iInsertId` 获取生成值。MySQL 的 `Upsert` 遇任一 UNIQUE 键冲突会更新已有行；需要冲突时报错时使用 `Insert`。

协议导出将每张物理表的 SQL 写入 `module/mysql_script/<表名>.sql`，框架数据定义写入其中的 `framework/` 子目录。每个文件携带逐版历史，面向 MySQL 8（实测 8.0.42 和 8.0.46）；执行账号需要会话临时表权限，普通业务不需要例程权限。先选目标库，再在客户端导入；以下方式也适用于 Windows：

```text
mysql -u 用户名 -p 目标库
mysql> source module/mysql_script/dbsample.sql
```

新增非空 PB 或 JSON 复杂列时，脚本为已有行填入可解码的空值；新增 `[nullable]` 列时已有行使用 NULL。已有普通非空列可自动放宽为可空，脚本生成列修改；放宽前会拦截可能丢失的自定义比较规则、列注释和自定义默认值，并指出表、列和不兼容项；可空列改回非空会阻止导出。无变更时重复导出保留文件时间戳；生成器修复可在重新导出时刷新旧校验，不追加虚假版本，校验失败的手改脚本仍拒绝覆盖。新增列、索引或兼容的内嵌结构变化追加版本。内嵌 PB 按子类型和字段号检查，JSON 按子类型和实际持久化键检查，容器内的嵌套结构也检查。旧字段删除或类型变化会阻止导出，新增字段兼容；PB 成员只改名，或 JSON 成员改 C++ 名但保留原 JSON 别名，不影响兼容性。除非空列放宽为可空外，修改旧列、主键、已有索引或旧字段自增属性也会阻止导出；有意做不兼容变更时先备份数据，再由使用方手工删除该表 SQL 历史并重建数据库表。要保留旧值时，须先用旧版本解码，再迁移为新编码；单纯重建同型 SQL 列并回填原字节不能转换历史值。工具不执行 `DROP TABLE`。

已有历史若包含结构体却没有内嵌编码基线，先取上一次实际部署使用的协议文件，对对应 SQL 目录执行一次以下命令，再正常导出新协议。仓库自带的基线随代码提供，无需执行此步骤：

```text
python cbaselib/proto/proto_tool/main.py --baseline-mysql-nested <SQL目录> -- <该批次已部署的协议文件...>
```

静态注册的协议指定物理表 `oi_service_instance`，框架脚本导出为 `framework/oi_service_instance.sql`。外部项目若仍保留旧版自动生成的 `framework/servicelease.sql`，先备份并将旧产物移出导出目录，再导出；不要求删除数据库中的表。业务侧显式指定表名的接口保持可用。

## 执行与结果

传参数时按业务含义选类型。文本用 `std::string`，驱动以 `MYSQL_TYPE_STRING` 绑定。任意字节流用 `Parameter::Binary(std::string(pData, iSize))`（这里的 `pData` 是字符缓冲区）或直接传 `Blob`，驱动以 `MYSQL_TYPE_BLOB` 绑定。两条路径都显式传字节数，不用预先转义或转成十六进制。只有裸 `const char*` 文本重载会从 NUL 推断结尾，因此带内嵌零字节的缓冲区必须保留原始长度。[MySQL 绑定类型](https://dev.mysql.com/doc/c-api/8.0/en/c-api-prepared-statement-type-codes.html)

`Client::Call(sSql, vParameters, stResult, stError)` 执行一条 SQL。MySQL 驱动使用预处理语句和 `?` 占位符，参数数量及顺序必须匹配；业务值通过绑定传递，不拼入 SQL。`OI::Db::Parameter` 用 `ParameterType` 区分 NULL、bool、有符号整数、无符号整数、浮点、文本和二进制七类。整数与浮点按原生类型绑定；文本和二进制保存在带长度的 `sBytes` 中，二进制字符串用 `Parameter::Binary(sBytes)`，也可从 `Blob` 构造。SQL 标识符不能当作值参数绑定，应由应用使用固定 SQL 或严格控制可选标识符。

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

`Result::vRows` 是 `Row` 数组；重复列名拒绝。底层单元格是 `optional<string>`：空 optional 表示 SQL NULL，有值且长度为零表示空字节串。非 NULL 结果保留原始字节，包括内嵌 NUL；`iAffected` 和 `iInsertId` 分别提供受影响行数和插入 ID。MySQL 配置可限制结果总字节数及行数。

行来源由执行查询的驱动记录，同一结果共享。MySQL 已知列使用元数据中的原库和原表；缺列时报告能确定的来源表，纯表达式没有原表时显示 `<unknown>`。后续查询不会覆盖早前结果的来源。

读取原始结果时，用 `stRow.at("id").as_uint32()` 按列名取强类型值；`Cell` 还提供 `is_null()`、`as_string()`、`as_int8()`、`as_uint8()`、`as_int16()`、`as_uint16()`、`as_int32()`、`as_uint32()`、`as_int64()`、`as_uint64()`、`as_float()`、`as_double()` 和 `as_bool()`。缺列、NULL 或转换失败抛 `RowDecodeError`；`is_null()` 可先检查 NULL。MySQL 原生 `FLOAT` 列按 `MYSQL_TYPE_FLOAT` 读取，具名列和标量查询都保留其精度。字符串引用只在所属行存活且未修改时有效。

不希望异常时可先判断：`if (const auto stId = stRow.find("id"); stId && stId->is_uint32())` 再调用 `stId->as_uint32()`。缺列返回空 optional；各 `is_*` 按对应 `as_*` 的转换规则判断能否解码，不抛解码异常。0/1 可同时视为 bool 和数值，`is_string()` 对任何非 NULL 字节串为真。

可用 `stResult.DecodeRows(vOutput, stError, fnDecode)` 逐行返回业务对象；全部成功才替换输出。它只捕获 `RowDecodeError` 并返回解码错误，业务回调的其他异常继续传播，失败时保留旧输出。

`RowMapping<C>` 按 SQL 结果列别名映射到普通 DTO 或未标 `db` 的 rpcdata，供 `QueryRows` 读取；映射与协议字段和数据库表元数据独立。包含 `oi_db_row.h`，例如：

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

映射至少包含一列，别名不能为空或重复，成员指针不能为空；否则构造时抛 `std::invalid_argument`。结果缺少映射列、非可空字段遇 NULL 或值无法解码时返回 `OI_ERR_DECODE`，输出保持原值；额外结果列不参与映射。`QueryRows` 拒绝空 SQL 和带影响行数预期的语句。

单行单列可用 `co_await stClient.Scalar(sSql, vParameters, stValue, stError)`；结果必须恰好一行一列且可解码，否则返回 `OI_ERR_DECODE`，输出不变。输出为 `std::optional<T>` 时，SQL NULL 读为空值；普通 `T` 遇 NULL 返回解码错误。DTO 的 `std::optional<T>` 字段也按相同规则读取；`OI::Db::EncodeDbValue(stOptional)` 将空值编码为 SQL NULL，将有值部分按 `T` 编码。原有非空 `db` 协议字段及其读写语义不变。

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


`Call`、`Scalar` 和事务的输出及 `Error&` 都是借用，必须一直存活到后台工作真正结束。丢弃任务不取消工作，不能在等待超时或提前退出时释放这些对象；并发访问由调用方同步。成功时提交结果输出，失败时不要读取结果作为本次成功数据。公开 `Call` 和 `Transaction` 在提交前清空 `Error`；若阻塞池在进入驱动前拒绝，本次没有驱动错误详情。

## 事务

`Client::ExecuteTransaction` 接收按值传入的事务回调：

```cpp
using TransactionCallback = std::function<OI::Coro::TaskResult<int32_t>(Client)>;
[[nodiscard]] OI::Coro::TaskResult<int32_t> ExecuteTransaction(TransactionCallback fnWork) const;
```

回调使用框架传入的事务上下文，按顺序等待每次操作并检查错误。以下示例的具名闭包一直存活到事务调用结束：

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

回调返回 0 且事务仍开放时提交；返回非零时，若事务仍开放则尝试回滚并返回原码。驱动执行 SQL 失败会尝试回滚并关闭事务，即使回调忽略错误并返回 0，也不会提交，而是返回该语句的失败码；回调返回非零时保留回调的错误码。`SqlError` 保留其非零状态码，状态码为 0 的 `SqlError` 和其他异常返回 `OI_ERR_FAIL`。空回调返回 `OI_ERR_INVALID_ARGUMENT`。框架记录失败阶段和清理失败，不输出敏感值。提交失败时结果可能不确定，不自动重试；成功提交后外部无法回滚。回调必须使用传入的事务上下文，依次等待操作，不能让上下文或从它创建的查询逃逸，也不能嵌套事务。

以清理停用记录为例。记录不存在或当前仍启用时返回成功。删除时再次校验停用状态，其他事务在读取后启用记录也不会误删。示例在返回框架状态码的业务协程中运行，外层按项目约定处理数据库异常。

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

事务持有一条连接直到提交、回滚或析构清理；事务上下文及从它创建的查询不能用于下一次事务。各次操作依次等待完成，不要并发使用同一个事务；并发操作返回 `OI_ERR_BUSY`。驱动执行失败会尝试回滚并关闭事务，提交失败可能结果不确定，不自动重试。构造、解码、业务校验或异常失败时调用方应停止并回滚，不要忽略错误后提交；对象离开作用域后会安排回滚清理；若后台清理调度被拒绝或抛异常，则按连接池既有规则在当前线程同步兜底，可能阻塞。Begin 或 Commit 等操作已经发起后，不能靠销毁事务对象取消已经进入驱动的操作；应等待其完成后再销毁，避免提交结果不确定。`Close` 停止连接池接纳新连接并清理空闲连接，不等待已借出的事务连接；已经取得连接的事务仍须自行等待操作并提交或回滚，归还时连接不会再进入已关闭的池。输出和错误对象须存活到操作真正结束，不能跨操作并发共用。事务仅支持事务表上的 DML 和读取，不支持 DDL、存储过程或隐式提交语句。

用 `OI::Db::Batch stBatch`，逐条传入构造好的 `BoundSql`（`stBatch.Add(stSql)` 或 `stBatch.Add(std::move(stSql))`），原始 SQL 与参数也可用 `stBatch.Add(sSql, vParameters)`，再 `co_await stClient.Transaction(std::move(stBatch), vResults, stError)`。整组在同一条借用连接上按顺序执行，成功后结果按语句顺序返回；失败时尝试回滚，连接是否可复用取决于回滚和连接状态。事务仅支持事务表上的 DML 和读取；不要放入 DDL、事务控制、存储过程或会隐式提交的语句，不承诺 DDL 能回滚。提交失败可能存在结果不确定性，应用应按业务需要处理，不自动重试写入。

需要检查某条语句的影响行数时，用 `stBatch.AddExpectAffected(iExpected, sSql, vParameters)`。实际影响行数不等于预期时停止执行并尝试回滚，返回 `OI_ERR_DB_AFFECTED_ROWS`，结果输出保持原值；错误详情包含语句序号、预期和实际行数。行数使用 SQL 驱动返回的真实影响行数语义，更新匹配到但未改变的行不应假定为已影响。

## 错误与诊断

返回值是统一的 `int32_t` 状态码。驱动错误通过 `Error` 的 `sStage`、`iNativeCode`、`sSqlState` 和 `sMessage` 提供阶段及原生诊断；原生码和 SQLSTATE 可能因失败阶段不存在而为空或零。`stCleanup` 可记录连接清理失败或异常及其独立的诊断字段，调用成功时也应按需检查。MySQL 的文本使用简短安全描述，不直接输出 SDK 或服务端原始错误文本，避免泄露 SQL、参数、地址和凭据。记录诊断时只记录必要的阶段、状态码和安全文本，不记录完整请求或敏感值。

返回框架状态码的数据库协程可在边界使用 `OI_DB_TRY` / `OI_DB_CATCH`：状态码接口调用后用 `stError.ThrowIfFailed(iCode)` 转入统一处理。捕获宏对数据库异常只在边界记录一次 `LOG_ERROR` 并 `co_return` 原框架码；未知异常返回 `OI_ERR_FAIL`。需要恢复或重试时自行捕获处理。

MySQL 普通 SQL 错误返回 `OI_ERR_DB`（-18），重复键 1062 返回 `OI_ERR_EXIST`，锁等待超时返回 `OI_ERR_TIMEOUT`，死锁返回 `OI_ERR_BUSY`，连接失败或连接丢失返回 `OI_ERR_CONNECT`。原生错误号与 SQLSTATE 保留在 `Error` 中。

## 协议行

`rpcdata` 在名字后面标 `db` 才生成行映射，见 [模块和协议](module.md)。生成的方法：

- `DbFields()`：按列顺序排列的同类型字段数组，每项包含列信息和以整行为参数的编解码回调。字段操作遍历数组；成员指针查列由生成的 `DbFindField` 单独处理。
- `DbColumnList` 是反引号列名，`DbPlaceholders` 是等量的 `?`，`AppendDbParameters` 按这个顺序追加参数，用于整行写入。
- `ToDbMap()` 返回「列名 → 参数」，`FromDbMap(CellMap)` 按「列名 → 单元格」写回，只写 map 里有的列。查询结果的每行可通过 `Row::mCells` 取得 `CellMap`。
- 整份结果用 `OI::Db::FromRows(stResult, vRows)`，任一行失败返回 `OI_ERR_DECODE`，`vRows` 不变。

读回时不认识的列跳过；标有 `[nullable]` 的字段遇 SQL NULL 重置为空，未标字段遇 NULL 失败。重复列或某列解不开时整行返回 false，对象保持原值。

`[nullable]` 只能用于 `db` 结构的非主键字段，生成 `std::optional<T>`。整行插入、合并写和选中的更新字段按当前值写入：空值绑定 SQL NULL，有值按字段原类型编码；未选中的更新字段不写入。`[dbjson]` 可与之组合，空 optional 表示 SQL NULL，有值的空容器仍编码为 JSON 空容器。新增可空字段不改变未标记的旧字段；对已有字段加标记会改变 C++ 类型和 PB/JSON 缺值语义，读写端须协调升级，详见[模块和协议](module.md)。

按成员指针取列：`OI::Db::ColumnOf(&Row::iId)` 返回列名，`[nodb]` 字段返回 `nullptr`。`OI::Db::Pick(stRow, stPicked, &Row::sName, &Row::dScore)` 按传入顺序给出 `sColumns`、`sMarks`、`sAssignments`（`` `a`=?,`b`=? ``）、`sConditions`（`` `a`=? AND `b`=? ``）和对应参数，手写 SQL 时用；成员不是数据库字段或重复时返回 `OI_ERR_INVALID_ARGUMENT`，输出不变。

成员指针反射目前只给标了 `db` 的结构生成。

头一层的整数、浮点、`bool`、`string`、`Bytes` 分别绑定成 `int64_t`、`uint64_t`、`double`、`string` 或 `Blob`。`bool` 写成 0 或 1。`vector`、`map` 和嵌套 `rpcdata` 默认不拆列，调用 `ToDbBlob` 收成一个 blob，读的时候用 `FromDbBlob`。blob 里是这条值自己的 PB，序号为 0。容器 blob 恰好包含一条字段（包括空容器），空 blob、多条字段和尾随字节都拒绝。PB 格式的 `vector`、`map` 和嵌套 `rpcdata` 不允许显式指定 `BINARY(n)`：MySQL 补零会导致严格解码失败，应使用 `VARBINARY` 或 `BLOB` 类型；原始 `Bytes` 和 `string` 仍按原规则使用列类型。旧容器 blob 与新格式不兼容，需要先用旧版本读取并迁移，相关读写端同步升级。`vector` 和 `map` 各是一条字段，不是每个元素一条。裸流里的嵌套 rpcdata 带长度前缀；同一字段号出现第二次直接拒绝。RPC 混版本、Redis 里已有的值和裸流的读写两端都受这个格式约束，旧数据要用旧端读取或先迁移，不能把新端当成平滑兼容。字段写了 `[dbjson]` 才改成 `ToJsonText` / `FromJsonText` 的 JSON 文本。数据库不穿透，blob 里的结构不用标 `db`。 `[dbjson]` 编码拒绝无效 UTF-8 和非有限浮点数；直接调用 `EncodeDbJson` 时抛 `std::invalid_argument`。合法 UTF-8 和字符串内 NUL 可经 JSON 编解码往返。单表语句构建只编码所需字段：所需字段无法编码时返回 `OI_ERR_INVALID_ARGUMENT`，输出语句不变；按主键查询或只更新其他有效字段不受该值影响。


真 MySQL 回归覆盖 29 个持久字段及 1 个 `nodb` 字段：八种定宽整数、bool、float、double、string、Bytes、PB 和 JSON 各三种复杂类型、嵌套容器及十种可配置文本/二进制列型。单条和批量 CRUD 以相反数据回读，并从 `information_schema` 核对实际列类型；通过标记为 `mysql all field types batch bad=0`。

## 本轮范围

行映射只覆盖头一层的打包和解包。文档里 MySQL 驱动的行为约束仍以接口为准；回归只有真实 MySQL 的 `mysql` 用例，检查项见 [测试](testing.md)。
