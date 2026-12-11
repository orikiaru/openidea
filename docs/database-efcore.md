# 数据库接口与 EF Core 对照

以 **EF Core 10 LTS 的关系型业务接口**为参照。下面从项目公开接口查到 EF，再从 EF 常用能力反查项目缺口。同一方法的默认表名重载与显式表名重载共用一行。SQL 翻译取决于数据库提供程序。项目回归使用真实 MySQL，并未运行 .NET 提供程序。参见 [Microsoft 版本说明](https://learn.microsoft.com/ef/core/what-is-new/ef-core-10.0/whatsnew) 与[项目数据库手册](database.md)。

## 相同操作在不同查询上的可用范围

| 当前查询 | 可以继续组合 | 直接执行的入口 |
| --- | --- | --- |
| 单表 | 筛选、排序、分页、选列、等值关联、单键分组 | 列表、首行或空、唯一行或空、计数、存在性、条件更新和删除 |
| 单表已选列 | 可以导出当前 SQL，后续筛选和分页需要在选列前表达 | 仅列表 |
| 双表关联（含关联投影） | 左右侧筛选、排序、分页和重新选列 | 仅列表，没有直接计数、存在性或继续接第三张表的入口 |
| 分组 | 按组内数量或总和筛选 | 每组计数或求和，不能在一次投影中同时返回两种统计 |

例如，同一份关联投影可先导出再执行。前两行都不访问 MySQL，第三行读取结果：

```cpp
const auto stFlags = stByOwner.Select(&DbSample::bActive);
const std::string sScript = stFlags.ToSql().ToMySqlScript();
const int32_t iCode = co_await stFlags.ToList(vFlags, stError);
```

## 客户端、批处理和事务

构造查询时不访问数据库。执行方法返回可等待的状态码，检查成功后再读取输出。下面用 `Async` 表示相应 EF 异步操作。实现见[客户端](../cbaselib/db/src/oi_db.cpp)、[单表读写](../cbaselib/db/inc/oi_db_table.h)与[标量解码](../cbaselib/db/inc/oi_db_row.h)。回归覆盖[按键读写与数组](../modules/ipcclient/src/test_db.cpp)、[事务](../modules/ipcclient/src/test_db_transaction.cpp)和[版本冲突](../modules/ipcclient/src/test_db_query_semantics.cpp)。EF 参照[保存数据](https://learn.microsoft.com/ef/core/saving/basic)、[按键查找](https://learn.microsoft.com/dotnet/api/microsoft.entityframeworkcore.dbset-1.find?view=efcore-10.0)、[事务](https://learn.microsoft.com/ef/core/saving/transactions)与[并发令牌](https://learn.microsoft.com/ef/core/saving/concurrency)。

| 项目接口 | EF 对照 | 调用和结果 |
| --- | --- | --- |
| `Client::Set` | `DbContext.Set<TEntity>()` | 构造指定表的查询，可覆盖协议默认表名。实体是普通值对象。 |
| `Client::CreateTable` | `EnsureCreatedAsync` 的部分用途 | 执行单表建表语句。已有表不会按新模型自动迁移。事务上下文拒绝此操作。 |
| `Client::Insert` | `Add/AddRange` 后 `SaveChangesAsync` | 调用即执行插入。重复键报错。带结果的单行重载可读影响行数和生成 ID；行数组在一个事务内执行。 |
| `Client::Upsert` | 无统一的同义方法 | 执行 MySQL 插入或更新。任一唯一键冲突均可能触发更新。支持单行结果和事务数组写。 |
| `Client::Update` | `Update` 或指定属性后 `SaveChangesAsync` | 执行按全部主键列匹配的更新。可指定成员，否则更新全部非键列。普通更新允许影响零行。支持单行结果及事务数组写。 |
| `Client::UpdateVersioned` | 带原值并发令牌的更新 | 单行，显式指定整数版本成员。主键和原版本共同匹配，同一语句递增版本。成功保持输入对象原样，零行返回 `OI_ERR_DB_AFFECTED_ROWS`。事务内冲突回滚此前写入。 |
| `Client::Delete` | `Remove/RemoveRange` 后 `SaveChangesAsync` | 直接按主键删除。可取单行操作结果，也可在一个事务内删除数组。没有版本检查重载。 |
| `Client::Select` | `FindAsync` 的按键查库路径 | 每次按键查库。缺行返回 `OI_ERR_NOT_FOUND`；EF 会先检查已跟踪实体，未找到返回 null。指定列只更新对应成员；数组按输入键执行，失败保留原数组。 |
| `Client::SelectAll` | `DbSet.ToListAsync` | 读取整表并解码至数组。没有隐含排序，空表返回空数组。 |
| `Client::Call` | `Database.ExecuteSqlAsync`、原始查询的部分用途 | 执行一条 SQL 和绑定参数，返回原始行、影响行数或插入 ID；不把 SQL 包装为可继续组合的实体查询。 |
| `Client::Scalar` | `Database.SqlQuery<T>` 加终结操作的部分用途 | 执行并要求恰好一行一列且值可解码。行列数不合返回 `scalar_shape`，NULL 或类型错误返回 `scalar_value`。 |
| `Client::BeginTransaction` | `BeginTransactionAsync` | 开启一个独占连接的显式事务。公开入口没有隔离级别参数。 |
| `Client::Transaction` | 显式事务中的多步命令 | 执行预先收集的批次，依次返回结果。事务上下文复用已有事务；单步失败进入回滚路径。 |
| `Client::Close` | 释放上下文或连接资源的部分用途 | 停止连接池接纳新请求并安排清理空闲连接。调用方需先等待在途工作；事务上下文不能关闭所属连接池。 |
| `Batch::Add` | 登记待执行事务步骤 | 原始 SQL 与参数允许影响零行；整体传入 `BoundSql` 时保留其影响行数预期。提交整批时才执行。 |
| `Batch::AddExpectAffected` | 带业务前置条件的事务步骤 | 登记期望行数，执行不符返回 `OI_ERR_DB_AFFECTED_ROWS` 并尝试回滚；检查 MySQL 实际变更行数。 |
| `Transaction::Context` | 在已有事务上操作 | 返回借用当前事务的客户端。复制客户端不会延长事务所有者寿命。 |
| `Transaction::Set` | 事务内的 `DbSet` 查询 | 构造绑定到该事务的表查询。事务结束后执行会报关闭。 |
| `Transaction::Commit` | `CommitAsync` | 提交并结束事务；提交阶段连接故障时业务结果可能不确定。 |
| `Transaction::Rollback` | `RollbackAsync` | 执行回滚并结束事务。已关闭的事务再次操作返回错误。 |

## 单表查询和投影

参见[查询公开接口](../cbaselib/db/inc/oi_db_query.h)、[分页与 SQL 渲染](../cbaselib/db/src/oi_db_query.cpp)、[查询边界回归](../modules/ipcclient/src/test_db_query.cpp)及[导出和写入回归](../modules/ipcclient/src/test_db_sql.cpp)。EF 参照[查询执行](https://learn.microsoft.com/ef/core/querying/)、[分页](https://learn.microsoft.com/ef/core/querying/pagination)和[条件更新及删除](https://learn.microsoft.com/ef/core/saving/execute-insert-update-delete)。

| `TableQuery` 接口 | EF 对照 | 调用和结果 |
| --- | --- | --- |
| `Where` | `Where` | 构造绑定参数的谓词。分页后的筛选作用于已切出的页，多次筛选以 AND 连接。 |
| `OrderBy` | `OrderBy` | 构造升序主排序，替换当前层排序。分页之后排序会建立外层查询。 |
| `OrderByDescending` | `OrderByDescending` | 构造降序主排序，替换当前层排序。 |
| `ThenBy` | `ThenBy` | 追加升序次键，无先行排序的查询无效。 |
| `ThenByDescending` | `ThenByDescending` | 追加降序次键，同样要求已有排序。 |
| `Skip` | `Skip` | 跳过指定行数，非正数跳过零行；若已有上限，跳过数受剩余页长限制。 |
| `Take` | `Take` | 限制页长，负数按零处理。反复限制取更小上限。稳定分页需要唯一的排序组合。 |
| `Select` | `Select` | 只构造投影。支持映射成员和成员元组，单个布尔列输出整数 0/1。返回的单表投影只提供导出和取列表。 |
| `Join` | `Join` | 构造两张表的等值内连接，支持成对复合键。两个来源须共享同一连接池或事务上下文。 |
| `LeftJoin` | `LeftJoin` | 构造左连接，保留未匹配左行；未匹配右侧以 optional 表达。来源的筛选及分页先执行。 |
| `GroupBy` | `GroupBy` | 按一个映射成员构造分组，分组输入保留先前筛选和分页。 |
| `ToSql` | `ToQueryString` 的调试用途 | 导出整行 SELECT 和有类型的参数，无数据库往返。无效查询返回空 SQL。 |
| `ToCountSql` | 查看计数 SQL | 构造对当前查询的计数，保留页边界，包含零长度页。 |
| `ToAnySql` | 查看存在性 SQL | 构造 EXISTS，保留筛选和页边界。 |
| `ToList` | `ToListAsync` | 执行整行查询，全部解码成功后替换数组。空结果成功返回空数组。 |
| `Count` | `CountAsync/LongCountAsync` | 执行计数并返回 `uint64_t`。EF 的两种返回值分别为有符号 int/long。 |
| `Any` | `AnyAsync` | 执行 EXISTS，空结果返回 false。带谓词的用法先调用 `Where`。 |
| `FirstOrDefault` | `FirstOrDefaultAsync` | 最多取一行，空结果清空 optional。需要业务顺序时显式排序。 |
| `SingleOrDefault` | `SingleOrDefaultAsync` | 最多取两行以判定唯一性。零行清空 optional，多行返回 `OI_ERR_EXIST`，保留原输出。 |
| `ToUpdateSql` | 查看集合更新 SQL | 可传实体和列清单，或传赋值表达式。无条件、含分页、含排序或非法赋值时不生成 SQL。 |
| `ExecuteUpdate` | `ExecuteUpdateAsync` | 执行上述更新，成功返回影响行数；零行正常。不会自动检查或递增版本。 |
| `ToDeleteSql` | 查看集合删除 SQL | 只构造带条件的删除，拒绝排序、分页或缺少条件的查询。 |
| `ExecuteDelete` | `ExecuteDeleteAsync` | 执行条件删除并返回影响行数；零行正常。 |
| `TableProjection::ToSql` | 投影查询的 `ToQueryString` | 导出投影 SELECT 和参数。可在物化之前取得。 |
| `TableProjection::ToList` | 投影后的 `ToListAsync` | 执行投影并解码标量或元组；不会读取未选择列的值。 |

## 关联结果和分组

实现见[关联及分组](../cbaselib/db/inc/oi_db_relation.h)。[关联回归](../modules/ipcclient/src/test_db_relations.cpp)覆盖自连接、复合键、行数展开、分页和右侧空值；[筛选回归](../modules/ipcclient/src/test_db_query_semantics.cpp)覆盖连接后 WHERE 与 HAVING 的位置和结果。EF 参照[复杂查询运算](https://learn.microsoft.com/ef/core/querying/complex-query-operators)及 [EF10 的左右连接](https://learn.microsoft.com/ef/core/what-is-new/ef-core-10.0/whatsnew)。

| 接口 | EF 对照 | 调用和结果 |
| --- | --- | --- |
| `JoinedQuery::Select` | 关联结果的 `Select` | 构造双侧标量或元组投影。两侧类型不同也可用单侧成员推断来源。 |
| `JoinedQuery::SelectLeft` | 只投影左实体或其成员 | 构造左侧投影，零个成员取整个左实体；单独一个布尔值物化为整数 0/1。 |
| `JoinedQuery::SelectRight` | 只投影右实体或其成员 | 构造右侧投影。左连接的右侧值包在 optional 中，缺行与空字符串、false 可区分。 |
| `JoinedQuery::WhereLeft` | `Where` 访问左侧 | 构造作用在关联结果上的条件。可以筛未投影的左列。 |
| `JoinedQuery::WhereRight` | `Where` 访问右侧 | 可对右键执行 `IS NULL` 选择未匹配左行。连续左右筛选以 AND 连接，当前不能在一条谓词中对两侧列作 OR。 |
| `JoinedQuery::OrderBy` | `OrderBy` | 构造关联结果的升序主排序。自连接须显式指定左右侧。 |
| `JoinedQuery::OrderByDescending` | `OrderByDescending` | 构造降序主排序；连接后排序的是展开行。 |
| `JoinedQuery::ThenBy` | `ThenBy` | 构造升序次键，可指定另一侧，须先有主排序。 |
| `JoinedQuery::ThenByDescending` | `ThenByDescending` | 在已有排序后追加降序次键。 |
| `JoinedQuery::Skip` | `Skip` | 按展开行跳过，左侧同一记录匹配多个右行会占多行。 |
| `JoinedQuery::Take` | `Take` | 按展开行截取；其后添加的筛选只在已截取页上生效。 |
| `JoinedQuery::ToSql` | 查看关联查询 SQL | 构造关联两侧、最终投影、附加条件及其绑定参数。 |
| `JoinedQuery::ToList` | `ToListAsync` | 执行关联查询，按所选一侧、两侧或整行解码。单侧布尔、可空右侧和双侧元组的输出类型不同。 |
| `GroupQuery::HavingCount` | `Where(g => g.Count() …)` | 构造 `HAVING COUNT(*)`，支持六种比较与最多 64 位的非布尔整数阈值。 |
| `GroupQuery::HavingSum` | `Where(g => g.Sum(…) …)` | 按数值成员求和后比较。支持整数和有限浮点阈值，多次调用以 AND 连接。可按总和筛组再返回计数。 |
| `GroupQuery::ToCountSql` | 查看分组计数 SQL | 构造每组一行的 SELECT，包括已登记的 HAVING。 |
| `GroupQuery::Count` | `Select(g => new { g.Key, Count = g.Count() })` | 执行并返回组键和 `uint64_t` 数量，空输入没有分组。与单表 Count 的标量结果不同。 |
| `GroupQuery::ToSumSql` | 查看分组求和 SQL | 使用映射的数值成员构造 SUM；无效成员返回空 SQL。 |
| `GroupQuery::Sum` | `Select(g => new { g.Key, Sum = g.Sum(…) })` | 执行并返回组键及总和。按成员类型输出 int64、uint64 或 double。整数和无法解码至目标类型时失败并保留原输出。 |

## 谓词、赋值和 SQL 导出

下列接口均只构造语句或表达式。比较值通过绑定参数传递。实现见[条件与赋值](../cbaselib/db/inc/oi_db_query.h)、[按键 SQL](../cbaselib/db/inc/oi_db_table.h)与[脚本渲染](../cbaselib/db/src/oi_db_query.cpp)。[导出测试](../modules/ipcclient/src/test_db_sql.cpp)、[真库脚本入口](../tools/run_mysql_regression.py)和[逐条结果比较](../tools/mysql_script_checks.py)分别验证固定 SQL 预期、执行回放与写后表数据。

| 接口 | EF 对照与项目语义 |
| --- | --- |
| `Cond::operator==` | 相等谓词，生成 `=?`。判断 SQL NULL 使用 `IsNull`。 |
| `Cond::operator!=` | 不等谓词，生成 `<>?`，遵循 SQL 的 NULL 逻辑。 |
| `Cond::operator<` | 小于，生成 `<?`。 |
| `Cond::operator<=` | 小于或等于，生成 `<=?`。 |
| `Cond::operator>` | 大于，生成 `>?`。 |
| `Cond::operator>=` | 大于或等于，生成 `>=?`。 |
| `Cond::In` | 对应集合 Contains；逐个绑定参数，合法字段上的空集合恒假。 |
| `Cond::StartsWith` | 对应字符串前缀匹配；对输入中的 %、下划线与转义字符 ! 作字面量处理。 |
| `Cond::IsNull` | SQL `IS NULL`。可用来检查左连接结果中未匹配行的右键。 |
| `Cond::IsNotNull` | SQL `IS NOT NULL`，空字符串属于非空值。 |
| `Cond::operator+` | 数值字段加绑定常量，产生赋值表达式；不执行更新。 |
| `Cond::operator-` | 数值字段减绑定常量，产生赋值表达式；不支持布尔运算数。 |
| `Predicate::operator&&` | AND 组合，用括号保留组合顺序。包含无效谓词时整条条件无效。 |
| `Predicate::operator\|\|` | OR 组合；同一行类型的谓词可嵌套，不把非法子条件丢弃。 |
| `UpdateSet::SetProperty` | 对应集合更新的 `SetProperty`。常量或字段加减表达式，拒绝主键、重复目标及读取本次 SET 已覆盖的列。 |
| `BuildCreateTable` | 构造指定单表 DDL、全部主键列及声明索引；不检查现有数据库模型差异。 |
| `BuildInsert` | 构造单行 INSERT；自增键值为零按 SQL NULL 绑定，让 MySQL 分配。 |
| `BuildUpsert` | 构造 MySQL `ON DUPLICATE KEY UPDATE`，冲突目标由数据库唯一键决定。 |
| `BuildSelectByKey` | 构造按主键取整行或指定成员的 SELECT。 |
| `BuildUpdateByKey` | 构造按键更新，省略成员时写所有非键列。 |
| `BuildVersionedUpdate` | 构造带旧版本比较和原子递增的 UPDATE，整体传给 `Batch::Add` 可保留预期影响一行的元数据。 |
| `BuildDeleteByKey` | 构造按全部主键列删除的一条语句。 |
| `BoundSql::ToMySqlScript` | EF 的 `ToQueryString` 提供诊断文本；这里输出含实值的可执行 MySQL PREPARE/EXECUTE 脚本。单独回放版本更新时可观察 0/1 行，C++ 冲突状态由执行层检查。 |

## 原始结果与驱动

这些公开接口服务于读写 SQL 结果。`is_*` 在参数上检查绑定类型，在结果单元上检查实际值能否按相应类型读取。定义见[参数、结果与错误](../cbaselib/db/inc/oi_db.h)、[转换及检查](../cbaselib/db/src/oi_db.cpp)和 [MySQL 配置](../cbaselib/db/inc/oi_mysql.h)。相关断言见[字段映射与错误测试](../modules/ipcclient/src/test_db.cpp)。

| 接口 | 语义 |
| --- | --- |
| `Parameter::Binary` | 从字节串构造二进制参数，保留内嵌零字节。 |
| `Parameter::is_null/is_bool/is_signed/is_unsigned/is_real/is_text/is_binary` | 分别查询七种绑定类型；正数的有符号与无符号绑定仍可区分。 |
| `Row::find` | 缺列返回空 optional。存在的 SQL NULL 列返回 Cell，继续调用 `is_null` 判断。 |
| `Row::at` | 缺列抛解码异常。返回值借用行，只允许从左值行调用。 |
| `Cell::is_null` | 检查该列 SQL NULL 状态。 |
| `Cell::is_string / as_string` | 非 NULL 时可读原始字节，返回借用行的字符串引用，字段为空串也能读取。 |
| `Cell::is_bool / as_bool` | 检查布尔值能否解码，或执行解码。失败的读取抛异常。 |
| `Cell::is_int8/as_int8、is_int16/as_int16、is_int32/as_int32、is_int64/as_int64` | 按目标有符号整数宽度检测和读取，转换或范围不合法时读取失败。 |
| `Cell::is_uint8/as_uint8、is_uint16/as_uint16、is_uint32/as_uint32、is_uint64/as_uint64` | 按目标无符号整数宽度检测和读取，包括 uint64 上界。 |
| `Cell::is_float/as_float、is_double/as_double` | 按目标浮点类型检测和读取。 |
| `Result::DecodeRows` | 应用自定义行解码回调，全部成功才替换输出；支持定位失败列。 |
| `Error::ThrowIfFailed` | 将失败状态转为带上下文的数据库异常；成功时返回。 |
| `QuerySource::Describe` | 生成用于诊断的来源描述，包括可用的数据库、表和列名。 |
| `OI::Mysql::MakeDriver` | 在启用 MySQL SDK 的构建中从连接、TLS、超时和结果限额配置构造驱动。 |

## 从 EF Core 反查剩余能力

这里的“缺少”指项目的强类型接口。可以手写 SQL 的项目单独说明，避免把数据库语法与框架已经实现的操作混在一起。

| EF 能力 | 当前覆盖与业务影响 |
| --- | --- |
| `Where / Select / OrderBy` 在投影后继续组合 | **部分**。单表 Select 后只剩导出与列表物化。过滤原字段可放在 Select 前，计算投影、投影结果上的新谓词需要手写 SQL。 |
| `Distinct / DistinctBy`、`Concat / Union / Intersect / Except` | **缺少**强类型去重和集合运算。应用侧去重若在分页之后执行可能改变结果。EF 自身的 SQL 翻译也取决于运算和提供程序。 |
| `All / ContainsAsync`、`First / Single / Last / ElementAt` 及相应终结变体 | **部分**。已有 Any、Count、FirstOrDefault、SingleOrDefault。集合 In 是列谓词，和“查询序列是否包含此对象”语义不同。 |
| `Sum / Min / Max / Average`、复合键 GroupBy、多聚合投影 | **部分**。当前单表只有标量 Count 与 Any，分组提供单键 Count、Sum 以及对应 HAVING。一次返回多个聚合、按聚合排序、复合分组仍须手写 SQL。 |
| 字符串 `Contains / EndsWith`、`EF.Functions.Like`、日期/数学转换、计算列投影 | **部分**。已有 StartsWith、In、比较和更新用字段加减。没有通用函数或计算投影接口。 |
| `RightJoin / GroupJoin / SelectMany`、三表连接、相关子查询 | **部分**。支持双源等值内连接和左连接及复合键。右连接、继续接第三张表、跨侧 OR、任意 ON 条件都没有直接入口。参见 [EF10 查询改进](https://learn.microsoft.com/ef/core/what-is-new/ef-core-10.0/whatsnew)。 |
| `Include / ThenInclude / Load / IsLoaded`、延迟加载 | **缺少**导航加载、装配实体图和导航状态。手写 Join 会按匹配数展开行，业务须自行组合成集合。[关联数据加载](https://learn.microsoft.com/ef/core/querying/related-data/) |
| `AsSplitQuery / AsSingleQuery` | **缺少**实体图的拆分查询策略。手动发多次读时要自行选择事务和一致性边界。[单查询与拆分查询](https://learn.microsoft.com/ef/core/querying/single-split-queries) |
| `HasQueryFilter / IgnoreQueryFilters` | **缺少**模型级默认过滤及命名过滤器。软删除或租户条件目前要在各读取入口显式添加。[全局查询过滤器](https://learn.microsoft.com/ef/core/querying/filters) |
| `AsAsyncEnumerable`、异步流、`CancellationToken` | **缺少**逐行异步消费及调用级取消。当前物化数组，驱动可限制最大行数、结果字节和连接读写超时。 |
| `AsTracking / AsNoTrackingWithIdentityResolution`、`Entry / Attach / ChangeTracker` | **缺少**实体状态、快照及身份解析。相同主键在多次读取中得到独立值。[EF 查询跟踪](https://learn.microsoft.com/ef/core/querying/tracking) |
| `SaveChanges / DetectChanges`、级联保存与关系修复 | **缺少**跟踪式工作单元。业务使用显式写入及事务安排多步更新。EF 集合写本身也不经过跟踪器。[EF 集合写入](https://learn.microsoft.com/ef/core/saving/execute-insert-update-delete) |
| 配置并发令牌、检查删除、自动回填生成值 | **部分**。按键更新可显式指定整数版本。删除尚无对应检查，普通写入也不会自动维护令牌；同一行所有竞争写入方都需要遵守版本约定。 |
| 一对一、一对多、多对多、外键、级联删除、外键索引约定 | **缺少**声明式关系元数据。生成器支持索引和复合键，查询 Join 不会替表建立外键。[EF 关系建模](https://learn.microsoft.com/ef/core/modeling/relationships) |
| 强类型可空列、SQL 三值逻辑、C# null 语义补偿 | **部分**。生成的表列为 NOT NULL，原始 Cell 和左连接能表达 SQL NULL。尚无一般可空属性映射，也没有 LINQ null 比较补偿。[EF 空值比较](https://learn.microsoft.com/ef/core/querying/null-comparisons) |
| 模型约定、Fluent API、默认值/计算列、影子属性、值转换器、继承映射 | **部分**。协议声明支持表名、字段映射、列类型、主键索引和自增；复杂值可用 PB/JSON 存入一列。没有通用模型构建器、继承策略或对 JSON 内字段的强类型查询。 |
| `DbContextFactory`、上下文池、依赖注入、共享状态管理 | **缺少**对应上下文服务。项目 Client 与其连接池有独立生命周期，复制客户端可共享连接池。 |
| 保存点、隔离级别、跨上下文共享/环境事务 | **缺少**相应管理入口。显式事务固定单连接串行。事务执行步骤失败会尝试整笔回滚，不能选择回到上一个保存点。[EF 事务与保存点](https://learn.microsoft.com/ef/core/saving/transactions) |
| 参数化原生 SQL 上继续 LINQ 组合、映射 SQL 视图或无键查询类型 | **部分**。Call 和 Scalar 可执行手写 SQL；结果不会自动成为新的强类型查询来源。[EF 原生 SQL 查询](https://learn.microsoft.com/ef/core/querying/sql-queries) |
| `Add-Migration / Update-Database / Script-Migration`，Down 迁移、部署包与反向工程 | **部分**。项目能生成逐表版本 SQL、识别新增列与索引、拒绝不兼容变更。保留旧数据的改名、类型变换、回退和从现有库生成模型仍需单独处理。见[生成器](../cbaselib/proto/proto_tool/mysql_script.py)、[迁移检查](../tools/mysql_migration_checks.py)与 [EF 迁移](https://learn.microsoft.com/ef/core/managing-schemas/migrations/)。 |
| `ToQueryString / TagWith / LogTo / IDbCommandInterceptor` | **部分**。可导出 SQL 与参数，失败带阶段和驱动原因。真库夹具在驱动边界记录和回放语句；应用层没有相同的 EF 命令拦截器和查询标签接口。[EF 诊断](https://learn.microsoft.com/ef/core/logging-events-diagnostics/) |
| `CompileQuery / CompileAsyncQuery`、执行策略和可配置重试 | **缺少**可复用的编译查询委托及 EF 式重试策略。不要把预处理语句的绑定与查询编译缓存视为同一个能力。 |
| 提供程序专用类型、SQL Server 时态表、空间/向量扩展等 | 数据库后端按 MySQL 核对。驱动抽象可替换；不同提供程序的类型、翻译和管理功能须逐项适配。 |

## 验证边界

### SQL 输入边界

查询值、赋值、旧版本和聚合阈值均走绑定参数。列来自映射成员，聚合比较符由枚举选择。强类型入口会校验动态表名。原始 SQL 的语句结构由调用方提供，业务值仍应传给参数数组。若由请求选择排序字段或表，先把允许的业务选项映射成固定成员或表名。

手写 SQL 引用一个标识符可用 `QuoteName`。它把名称中的反引号加倍，遇到 NUL 抛出 `std::invalid_argument`。库名与表名要分别引用。SQL 导出为独立的预处理语句和参数赋值，CLI 用默认转义和 `NO_BACKSLASH_ESCAPES` 两种模式核对带标点文本的原始字节。[标识符引用规则](https://dev.mysql.com/doc/refman/8.0/en/identifiers.html) · [数据库驱动](../cbaselib/db/src/oi_mysql.cpp) · [真库断言](../modules/ipcclient/src/test_db_sql.cpp)

### 结果核对

真库专项分别执行 C++ 参数绑定路径及实际导出脚本，按 SQL、参数类型和值配对，比较结果行、NULL、影响行数、插入 ID、写后全表和最终存留表。连接标识按身份关系比较，竞争场景按实际观察到的等待者校验。已确认的三项新增能力还有独立的预期 SQL 和业务断言，可区分两条路径共同生成错误 SQL 的情况。EF API 的对应关系来自实现与官方文档；表中没有把每个重载都标为已单独运行过 EF/MySQL 对照。见[断言](../modules/ipcclient/src/test_db_query_semantics.cpp)、[驱动边界记录](../modules/ipcclient/src/test_db_script.cpp)及[配对规则](../tools/mysql_script_checks.py)。
