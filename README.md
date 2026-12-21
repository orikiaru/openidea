# CoroStack

简体中文 | [English](README.en.md)

**CoroStack 是面向 Windows 和 Linux 的 C++20 协程服务端框架。** 同一套业务代码可以编译成单线程或多线程服务。

[快速开始](#start) · [一次 RPC](#rpc) · [MySQL](#mysql) · [Redis](#redis) · [HTTP 与 WebSocket](#web) · [更多示例](#examples) · [文档](#guides)

| 业务代码怎么写 | 框架负责什么 |
| --- | --- |
| 在协议中定义消息和数据行 | 生成 RPC 注册代码、二进制与 JSON 编解码器、MySQL 行映射和建表脚本 |
| 用 `co_await` 按服务名调用 | 选实例、建立连接、按调用号匹配回包，统一处理超时和断线 |
| 用 C++ 成员指针筛选、关联、分组 | 生成参数化 SQL，支持导出带实值的 MySQL 脚本做回放验证 |
| 在同一个协程里调用 HTTP、Redis 和数据库 | 等待期间把线程留给其他请求，同步数据库驱动在阻塞池执行 |

下面这次调用让服务端等 50 毫秒，再把标记 `42` 原样返回。

<details>
<summary>C++ 示例所需的头文件</summary>

```cpp
#include "oi_db_table.h"
#include "oi_http.h"
#include "oi_http_server.h"
#include "oi_log.h"
#include "oi_redis_cmd.h"
#include "oi_redis_lock.h"
#include "oi_rpc_session_manager.h"
#include "oi_rpcdata_dbsample.h"
#include "oi_rpcdata_holdreq.h"
#include "oi_rpcdata_holdres.h"
#include "oi_rpcdata_peernotereq.h"
#include "oi_rpcdata_udpechoreq.h"
#include "oi_rpcdata_udpechores.h"
#include "oi_singleton.h"
#include "rpc_ids.h"
```

</details>

```cpp
OI::Rpc::RpcTask CheckMarker()
{
    OI::RpcData::HoldReq stRequest;
    stRequest.iDelayMilliseconds = 50;
    stRequest.iMark = 42;
    OI::RpcData::HoldRes stReply;

    auto& stRoute = OI::Rpc::RouteManager::GetInstance();
    const int32_t iCode = co_await stRoute.Call(
        "ipcserver", stRequest, stReply, OI::Timer::Seconds(3));
    if (iCode != OI_OK)
    {
        co_return iCode;
    }
    if (stReply.iMark != 42)
    {
        co_return OI_ERR_FAIL;
    }
    co_return OI_OK;
}
```

三秒包括选路、建连和等待回包。返回码为零才能读回复，正数表示业务错误，负数表示框架错误。请求超时后框架不会自动重放。

<a id="start"></a>
## 快速开始

准备 Git、Python 3 和 CMake。在 Windows x64 上安装 Visual Studio 2022 的 C++ 桌面开发工具。在 Linux x64 上安装 `gcc-13`、`g++-13` 和 Make。以下命令从仓库根目录运行。

```sh
git clone https://github.com/orikiaru/CoroStack.git
cd CoroStack
```

**Linux**

```sh
python3 tools/build.py --mode mt --jobs 4
python3 tools/run_regressions.py --case echo
```

**Windows · PowerShell**

```powershell
python tools/build.py --mode mt --jobs 4
python tools/run_regressions.py --case echo --bin-dir deploy/bin/Release
```

看到 `echo PASS` 即完成首次收发。脚本使用临时配置，启动日志服、服务端和客户端，核对成功数、内容和失败数，再清理进程。这个用例走固定连接的 `AllEcho`，无需另起 Redis 或 MySQL。把构建命令的 `mt` 换成 `st` 可让示例客户端和服务端以单线程模式运行。两种模式分开构建。Linux 的程序在 `deploy/bin`，Windows 的程序在 `deploy/bin/Release`。

### 在一条请求里串起 HTTP、RPC 和 Redis

想看协程等待时还能不能处理别的请求，可以跑下面这个例子。先将本机的 `redis-server` 放进 `PATH`，脚本会为测试另起一个临时实例。

```sh
# Linux
python3 tools/run_regressions.py --case web-coro
```

```powershell
# Windows
python tools/run_regressions.py --case web-coro --bin-dir deploy/bin/Release
```

[这个用例](tools/regression/web_coro.py)给 `/query?text=slow` 配置了一个延迟 1.2 秒的 RPC。等待回包时，另一个连接的 `/health` 必须先返回 `200 ok`。随后原请求核对 RPC 回包、向 Redis 发 `PING` 并返回 JSON。通过时会看到 `web-coro PASS`。

<a id="rpc"></a>
## 从协议到一次 RPC

上面的 `CheckMarker` 使用仓库已有的 `Hold`。下面按文件拆开它的实现。头文件集中列在开头，各段链接可查看实际工程。已有声明无需再次添加。

### 1. 定义数据和调用

[协议源文件](modules/protoconfig/rpc.proto)中的字段号用于二进制编解码，`[json ...]` 指定对外的 JSON 键。这里用的是 CoroStack 的协议语法。

```text
rpcdata HoldReq json {
    0 [json delay_ms] int32_t iDelayMilliseconds;
    1 [json mark] int32_t iMark;
}

rpcdata HoldRes json {
    0 [json mark] int32_t iMark;
}

rpc Hold { id 3002; request HoldReq; response HoldRes; timeout 25; }
```

### 2. 声明接收方

[组件清单](modules/protoconfig/module.proto)列出每个管理器接收的 RPC 和通知。下面只摘出两项。配置 CMake 时会生成类型、协议号和注册代码。普通 RPC 写 `rpc 名称;` 即可。这里的 `bind` 让示例服务可以在回归时切换处理函数。

```text
component IpcServer Server {
    rpc Hold bind BindHold;
    notify PeerNote;
}
```

### 3. 在服务端挂起和返回

[服务端](modules/ipcserver/src/ipcserver.cpp)的 `BindHold` 默认注册下面这个处理协程。负延迟会返回业务码 `1001`，没有响应体。正延迟让出协程，线程仍能收发。

```cpp
static OI::Rpc::RpcTask HandleHold(const OI::Rpc::RpcContext&,
                                  const OI::RpcData::HoldReq& stRequest,
                                  OI::RpcData::HoldRes& stResponse)
{
    if (stRequest.iDelayMilliseconds < 0)
    {
        co_return 1001;
    }
    if (stRequest.iDelayMilliseconds > 0)
    {
        co_await OI::Coro::yield(stRequest.iDelayMilliseconds);
    }
    stResponse.iMark = stRequest.iMark;
    co_return OI_OK;
}
```

### 4. 按服务名调用

本地开发时，调用方可将原来的 `[Registry]` 段替换成下面的本地名单，省去独立注册进程。条目依次为服务名、实例号、IP 和端口，对应[示例服务端配置](deploy/config/ipcserver.toml)。服务端也要有可用的注册配置。纯本机演示可在两端都用这份名单，在业务协程里执行 `const int32_t iCode = co_await CheckMarker();` 并检查返回码。

```toml
[Registry]
instances = ["ipcserver 1 127.0.0.1 17981"]
```

多实例部署可用 [Redis 动态注册或 MySQL 静态名单](docs/registry.md)。示例使用 `oi:{CoroStack.dev}:`。升级已有环境时，保留原来的 `project` 和 `env` 才能读到原有注册数据。

<a id="mysql"></a>
## MySQL · 从查询到可回放的 SQL

构建时加 `--define OI_ENABLE_MYSQL=ON`。按[数据库初始化](docs/database.md#构建与初始化)配置阻塞池和连接池，再使用生成的 [DbSample](modules/protoconfig/db.proto)。下面从给定 ID 往后取 20 条活跃记录，只返回名字。

```cpp
auto ActiveNames(OI::Db::Client& stDb, int64_t iAfterId)
{
    using Row = OI::RpcData::DbSample;
    using OI::Db::Cond;
    return stDb.Set<Row>()
        .Where(Cond(&Row::bActive) == true)
        .Where(Cond(&Row::iId) > iAfterId)
        .OrderBy(&Row::iId)
        .Take(20)
        .Select(&Row::sName);
}

OI::Coro::TaskResult<int32_t> ReadNames(OI::Db::Client& stDb, int64_t iAfterId,
                                        std::vector<std::string>& vNames, OI::Db::Error& stError)
{
    auto stQuery = ActiveNames(stDb, iAfterId);
    co_return co_await stQuery.ToList(vNames, stError);
}
```

`Where`、`OrderBy` 和 `Select` 只构造查询。`ToList` 执行，返回 `OI_OK` 后才能读 `vNames`。要检查同一条查询生成的 SQL，可在测试中单独导出。

```cpp
std::string InspectNames(OI::Db::Client& stDb, int64_t iAfterId)
{
    const auto stSql = ActiveNames(stDb, iAfterId).ToSql();
    return stSql.ToMySqlScript();
}
```

`ToSql()` 分开保存 SQL 和绑定参数。`ToMySqlScript()` 生成含实际参数的脚本，导出失败返回空串。只在隔离测试库回放，写入脚本会真实修改数据。不要把脚本写进日志。参见[脚本回放用例](modules/ipcclient/src/test_db_script.cpp)。

<details>
<summary>分组统计、左连接和并发写入</summary>

按编码分组，只取至少有三条记录的编码及其数量。

```cpp
OI::Coro::TaskResult<int32_t> CountCodes(OI::Db::Client& stDb,
    std::vector<std::pair<std::string, uint64_t>>& vCounts, OI::Db::Error& stError)
{
    using Row = OI::RpcData::DbSample;
    co_return co_await stDb.Set<Row>()
        .GroupBy(&Row::sCode)
        .HavingCount(OI::Db::Comparison::GreaterOrEqual, 3)
        .Count(vCounts, stError);
}
```

- [找出没有订单的账户](docs/database.md#关联与分组)时，在 `LeftJoin` 之后用 `WhereRight` 检查右表非空主键是否为 NULL。
- [防止旧版本覆盖新值](docs/database.md#版本条件更新)时，用 `UpdateVersioned` 同时匹配主键和版本。零行匹配也可能代表数据已删除。
- [事务](docs/database.md#事务)中需要保留预期影响行数时，将完整的 `BoundSql` 交给 `Batch::Add`。

</details>

<a id="redis"></a>
## Redis · 带过期时间的读写

先配置并启动 [Redis 客户端](modules/webserver/src/web_server.cpp)。同一个 key 写入后保留 60 秒。读操作返回 `OI_ERR_NOT_FOUND` 表示键不存在，空字符串也可以是有效值。

```cpp
OI::Coro::TaskResult<int32_t> CacheMarker(std::string sKey, std::string sValue,
                                          std::string& sReadBack)
{
    const int32_t iCode = co_await OI::Redis::RedisSet(
        sKey, sValue, OI::Timer::Seconds(60));
    if (iCode != OI_OK)
    {
        co_return iCode;
    }
    co_return co_await OI::Redis::RedisGet(sKey, sReadBack);
}
```

标准接口每次操作一个 key。多 key 命令要显式使用 `CallRedis`。另见[租约锁与续期](docs/cbaselib.md#redis-租约锁)和[字符串、哈希、列表、集合及有序集合用例](modules/ipcclient/src/test_redis.cpp)。

<details>
<summary>用可续期的租约限制并发巡检</summary>

```cpp
OI::Rpc::RpcTask ProbeWithLease()
{
    OI::Redis::RedisLock stLease("corostack:probe:ipcserver", 1000);
    const int32_t iAcquire = co_await stLease.TryAcquire(200);
    if (iAcquire != OI_OK)
    {
        co_return iAcquire;
    }
    const int32_t iProbe = co_await CheckMarker();
    const int32_t iStatus = stLease.LeaseStatus();
    const int32_t iRelease = co_await stLease.Release();
    if (iProbe != OI_OK)
    {
        co_return iProbe;
    }
    if (iStatus != OI_OK)
    {
        co_return iStatus;
    }
    co_return iRelease;
}
```

`1000` 是续期间隔，`200` 是本次申请的等待上限，单位都是毫秒。租约可能在等待 RPC 时失效，`LeaseStatus` 只反映当前已知状态。涉及写入时还应在数据端检查版本。

</details>

<a id="web"></a>
## HTTP 与 WebSocket

编译后，在 `deploy/bin` 目录运行 `./webserver`（Windows 用 `.\Release\webserver.exe`）。在另一个终端运行 `curl -i http://127.0.0.1:18080/health`（Windows 用 `curl.exe`），应收到 `200` 和正文 `ok`。服务端和客户端可以这样写。

```cpp
OI::Coro::Task Health(const OI::Http::Request&, OI::Http::Response& stReply)
{
    stReply.sBody = "ok";
    co_return;
}

void InstallHealth(OI::Http::ServerManager& stServer)
{
    stServer.Register("GET", "/health", Health);
}

OI::Coro::TaskResult<int32_t> CheckHealth()
{
    OI::Http::Client stClient("127.0.0.1", 18080);
    const auto stReply = co_await stClient.Get("/health");
    if (stReply.iCode != OI_OK)
    {
        co_return stReply.iCode;
    }
    if (stReply.iStatus != 200 || stReply.sBody != "ok")
    {
        co_return OI_ERR_FAIL;
    }
    co_return OI_OK;
}
```

路由在监听前注册一次。先查框架返回码 `iCode`，再查 HTTP 状态 `iStatus`。完整工程还演示了 [JSON、二进制正文和流式接收](modules/webserver/src/web_server.cpp)、[HTTPS 客户端](modules/webclient/src/web_client.cpp)和[鉴权中间件](docs/module.md#http-中间件)。

<details>
<summary>WebSocket 服务端，按原消息类型回声</summary>

```cpp
OI::Coro::Task EchoSocket(OI::Http::WebSocketSession& stSession)
{
    OI::Http::WebSocketMessage stMessage;
    while (co_await stSession.Receive(stMessage) == OI_OK)
    {
        int32_t iCode = OI_OK;
        if (stMessage.bBinary)
        {
            iCode = stSession.SendBinary(stMessage.sData);
        }
        else
        {
            iCode = stSession.SendText(stMessage.sData);
        }
        if (iCode != OI_OK)
        {
            co_return;
        }
    }
}

void InstallSocket(OI::Http::ServerManager& stServer)
{
    stServer.RegisterWebSocket("/echo", EchoSocket);
}
```

`InstallSocket` 是新增路由的示例，默认服务没有开启 `/echo`。会话只在处理协程结束前有效。参见[握手、中间件与会话关闭](modules/webserver/src/test_middleware.cpp)。

</details>

<a id="examples"></a>
## 更多示例

<details>
<summary>向所有实例发 RPC，或向一台发通知</summary>

```cpp
OI::Rpc::RpcTask CheckInstances()
{
    auto& stRoute = OI::Rpc::RouteManager::GetInstance();
    OI::RpcData::HoldReq stRequest;
    stRequest.iDelayMilliseconds = 0;
    stRequest.iMark = 42;
    const auto vReplies = co_await stRoute.CallAll(
        "ipcserver", stRequest, OI::Timer::Seconds(3));
    for (const auto& stReply : vReplies)
    {
        if (stReply.GetRet() != OI_OK)
        {
            co_return stReply.GetRet();
        }
        if (stReply.GetRes().iMark != stRequest.iMark)
        {
            co_return OI_ERR_FAIL;
        }
    }
    OI::RpcData::PeerNoteReq stNote;
    stNote.iTag = 42;
    stNote.iServiceId = 1;
    co_return stRoute.Notify("ipcserver", stNote);
}
```

`CallAll` 先发后等，结果按实例号排序。`Notify` 返回 `OI_OK` 只表明任务启动，后续失败由任务错误处理器报告。已有连接需要沿原会话回调时使用 `stContext.Call`。详见[路由](modules/ipcclient/src/test_route.cpp)和[多实例](modules/ipcclient/src/test_multi.cpp)。

</details>

<details>
<summary>UDP，按对端地址取得会话再发 RPC</summary>

```cpp
OI::Rpc::RpcTask CheckDatagram(OI::Rpc::ProtoSessionManager& stUdp)
{
    sid_t iSessionId = INVALID_SID;
    const int32_t iOpen = stUdp.OpenPeer("127.0.0.1", "17983", iSessionId);
    if (iOpen != OI_OK)
    {
        co_return iOpen;
    }
    OI::RpcData::UdpEchoReq stRequest;
    stRequest.iSeq = 1;
    stRequest.sData = "ping";
    OI::RpcData::UdpEchoRes stReply;
    const int32_t iCode = co_await stUdp.Call(
        iSessionId, stRequest, stReply, OI::Timer::Seconds(3));
    if (iCode != OI_OK)
    {
        co_return iCode;
    }
    if (stReply.iSeq != stRequest.iSeq || stReply.sData != stRequest.sData)
    {
        co_return OI_ERR_FAIL;
    }
    co_return OI_OK;
}
```

传入已经绑定本地 UDP 地址的管理器。一个数据报中只能包含完整帧，丢包仍可能导致超时。[查看 UDP 收发用例](modules/ipcclient/src/test_udp.cpp)。

</details>

<details>
<summary>同一份协议数据，二进制和 JSON 两种表示</summary>

```cpp
bool RoundTrip()
{
    OI::RpcData::HoldReq stOriginal;
    stOriginal.iDelayMilliseconds = 50;
    stOriginal.iMark = 42;
    OI::Base::BytesStream stWire;
    stOriginal.serialize(stWire);
    OI::RpcData::HoldReq stDecoded;
    stDecoded.deserialize(stWire);
    OI::RpcData::HoldReq stJson;
    if (!stJson.FromJson(stDecoded.ToJson()))
    {
        return false;
    }
    return stJson.iDelayMilliseconds == 50 && stJson.iMark == 42;
}
```

对应的 JSON 是 `{"delay_ms":50,"mark":42}`。这里使用自己刚编码的数据。外部输入还要处理解析异常，参见[二进制边界用例](modules/ipcclient/src/test_binary.cpp)和 [JSON 用例](modules/ipcclient/src/test_json.cpp)。

</details>

<details>
<summary>单例周期任务和日志</summary>

```cpp
class HealthReporter
{
    DECLARE_SINGLETON(HealthReporter)
    HealthReporter() = default;

  public:
    OI::Coro::Task OnSecondUpdate(time_t)
    {
        const int32_t iCode = co_await CheckHealth();
        if (iCode != OI_OK)
        {
            LOG_ERROR("health check failed code=%d", iCode);
        }
    }
};
```

启动时调用一次 `HealthReporter::GetInstance()`。日历秒变化后触发检查，前一次还没结束就跳过这一轮。需要更细的粒度可改用 `OnTickUpdate`，同一个类只能选择一种。参见[定时任务](docs/timer.md)和[日志用例](modules/ipcclient/src/test_log.cpp)。

</details>

## 性能与验证

[2026-12-11 回声实测](docs/lasttesting.md#latest-echo)使用版本 `bb07983`。每组 100 万次，均为 `mismatch=0 rpc_fail=0`。表中是对应测试机上的每秒完成次数，适合用同一套用例复测。

| 环境 | 单线程 | 多线程 |
| --- | ---: | ---: |
| Windows | 137,627 | 176,803 |
| Linux | 46,926 | 44,334 |

更多数据见[协程、唤醒延迟与序列化](docs/lasttesting.md)及[协议解码与编译成本](docs/pb-dispatch.md)。协议默认使用宏字段表，可用 `--define OI_PB_DISPATCH=switch` 比较另一种生成方式。

<a id="guides"></a>
## 文档

| 我要做什么 | 从这里开始 |
| --- | --- |
| 接入框架、理解协程生命周期 | [基础库](docs/cbaselib.md) · [协程](docs/coroutine.md) |
| 新增协议、组件和服务实例 | [模块与协议](docs/module.md) · [服务注册](docs/registry.md) |
| 读写数据、调度后台任务 | [数据库](docs/database.md) · [定时器](docs/timer.md) |
| 参与开发和审查 | [开发标准](docs/develop.md) · [审查规范](docs/review.md) |
