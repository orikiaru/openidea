# CoroStack

[简体中文](README.md) | English

**CoroStack is a C++20 coroutine framework for network services on Windows and Linux.** Build the same application in single-threaded or multithreaded mode.

[Quick start](#start) · [An RPC end to end](#rpc) · [MySQL](#mysql) · [Redis](#redis) · [HTTP and WebSocket](#web) · [More examples](#examples) · [Guides](#guides)

| What you write | What CoroStack handles |
| --- | --- |
| Message and row definitions | Generate RPC registration, binary and JSON codecs, MySQL mappings and schema scripts |
| A service name and an awaited RPC | Select an instance, connect, match replies by call ID and report timeouts or disconnects |
| Filters, joins and groups using C++ member pointers | Build parameterized SQL and export a MySQL script with bound values for replay |
| HTTP, Redis and database calls in one coroutine | Keep the thread available for other requests and run synchronous database drivers in a blocking pool |

This call asks a service to wait 50 ms and echo the marker `42`.

<details>
<summary>Headers used by the C++ examples</summary>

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

The three seconds cover discovery, connection and the reply. Read the reply only on success (zero). Positive codes are application errors and negative codes are framework errors. A timeout never triggers an automatic replay.

<a id="start"></a>
## Quick start

Install Git, Python 3 and CMake. On Windows x64, install the Visual Studio 2022 Desktop development with C++ workload. On Linux x64, install `gcc-13`, `g++-13` and Make. Run the build and test commands from the repository root.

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

Look for `echo PASS`. The runner creates temporary configuration, starts the log server, RPC server and client, verifies the counts and payloads, then cleans up. This exercise uses `AllEcho` over a fixed connection and needs no separate Redis or MySQL server. Change `mt` to `st` for a single-threaded build. The modes have separate build directories. Executables go to `deploy/bin` on Linux and `deploy/bin/Release` on Windows.

### Follow one request through HTTP, RPC and Redis

To see whether other requests can make progress while a coroutine waits, put `redis-server` on `PATH` and run the example below. The runner starts a separate, temporary Redis instance.

```sh
# Linux
python3 tools/run_regressions.py --case web-coro
```

```powershell
# Windows
python tools/run_regressions.py --case web-coro --bin-dir deploy/bin/Release
```

[This test](tools/regression/web_coro.py) configures `/query?text=slow` to await a 1.2-second RPC. While it waits, `/health` on a second connection must return `200 ok` first. The original request then checks the RPC reply, sends a Redis `PING` and returns JSON. Look for `web-coro PASS`.

<a id="rpc"></a>
## An RPC end to end

`CheckMarker` uses the existing `Hold` RPC. The following excerpts trace it through the project. The include list is above. Follow the source links for the surrounding code. These declarations already exist in the checkout.

### 1. Define the messages and operation

The [protocol file](modules/protoconfig/rpc.proto) uses CoroStack's schema syntax. Field numbers identify binary fields. The `[json ...]` annotations specify external JSON keys.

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

### 2. Declare the receiver

The [component manifest](modules/protoconfig/module.proto) lists the RPCs and notifications each manager receives. Two entries are shown below. CMake configuration generates the types, protocol IDs and registration code. A regular RPC needs only `rpc Name;`. This example uses `bind` so the test server can switch handlers.

```text
component IpcServer Server {
    rpc Hold bind BindHold;
    notify PeerNote;
}
```

### 3. Suspend and reply on the server

In the [server](modules/ipcserver/src/ipcserver.cpp), `BindHold` normally registers the handler below. Negative delays return application code `1001` without a response body. Positive delays suspend the coroutine and leave the thread free for I/O.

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

### 4. Call by service name

For local development, replace the caller's `[Registry]` section with this list to run without a registry process. Each entry contains a service name, instance ID, IP and port matching the [sample server configuration](deploy/config/ipcserver.toml). The server also needs a valid registry configuration. For a local demo, use this list on both sides. Run `const int32_t iCode = co_await CheckMarker();` in an application coroutine and check the return code.

```toml
[Registry]
instances = ["ipcserver 1 127.0.0.1 17981"]
```

For multiple instances, choose [dynamic registration with Redis or a static MySQL list](docs/registry.en.md). The example uses `oi:{CoroStack.dev}:`. When upgrading, keep your existing `project` and `env` values to read the same registry data.

<a id="mysql"></a>
## MySQL · From typed queries to replayable SQL

Add `--define OI_ENABLE_MYSQL=ON` to the build command. [Configure the blocking and connection pools](docs/database.en.md#build-and-initialization), then use the generated [DbSample](modules/protoconfig/db.proto) mapping. This query retrieves only the names of the next 20 active rows after a given ID.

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

`Where`, `OrderBy` and `Select` build the query. `ToList` executes it. Read `vNames` only after `OI_OK`. In tests, export the same query independently to inspect the generated SQL.

```cpp
std::string InspectNames(OI::Db::Client& stDb, int64_t iAfterId)
{
    const auto stSql = ActiveNames(stDb, iAfterId).ToSql();
    return stSql.ToMySqlScript();
}
```

`ToSql()` keeps SQL and bound values separate. `ToMySqlScript()` produces a script with real values or an empty string on export failure. Replay only against an isolated test database. Write scripts change data. Keep scripts out of logs. See the [replay tests](modules/ipcclient/src/test_db_script.cpp).

<details>
<summary>Grouping, left joins and concurrent writes</summary>

Group by code and return only codes with at least three rows, together with their counts.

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

- To [find accounts without orders](docs/database.en.md#joins-and-grouping), apply `WhereRight` after `LeftJoin` and test the right table's non-nullable primary key for NULL.
- To [guard against stale writes](docs/database.en.md#version-conditional-updates), use `UpdateVersioned` to match the key and version. A missing row can also cause a zero-row match.
- In a [transaction](docs/database.en.md#transactions), pass the whole `BoundSql` to `Batch::Add` to retain expected row counts.

</details>

<a id="redis"></a>
## Redis · Read and write with a TTL

Configure and start the [Redis client](modules/webserver/src/web_server.cpp) first. This example sets a key with a 60-second TTL. A missing key returns `OI_ERR_NOT_FOUND`. An empty string can be a valid value.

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

Standard operations take one key. Use `CallRedis` explicitly for multi-key commands. See [lease locks and renewal](docs/cbaselib.en.md#redis-lease-lock) and [examples for strings, hashes, lists, sets and sorted sets](modules/ipcclient/src/test_redis.cpp).

<details>
<summary>Limit concurrent probes with a renewable lease</summary>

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

The renewal interval is 1,000 ms and this acquisition can wait up to 200 ms. The lease can expire during the RPC. `LeaseStatus` reflects only the current known state. For writes, also check the version at the data store.

</details>

<a id="web"></a>
## HTTP and WebSocket

After building, run `./webserver` from `deploy/bin` (`.\Release\webserver.exe` on Windows). From another terminal, run `curl -i http://127.0.0.1:18080/health` (use `curl.exe` on Windows). Expect status `200` and the body `ok`. Here are both sides of the request.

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

Register each route once before listening. Check the framework result `iCode` before the HTTP status `iStatus`. The sample projects also cover [JSON, binary bodies and streaming](modules/webserver/src/web_server.cpp), [HTTPS clients](modules/webclient/src/web_client.cpp) and [authentication middleware](docs/module.en.md#http-middleware).

<details>
<summary>WebSocket server preserving text and binary message types</summary>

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

`InstallSocket` illustrates adding a route. The stock server does not expose `/echo`. The session reference is valid only until the handler returns. See [handshake, middleware and session shutdown](modules/webserver/src/test_middleware.cpp).

</details>

<a id="examples"></a>
## More examples

<details>
<summary>Call every instance or notify one instance</summary>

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

`CallAll` submits requests before waiting and orders replies by instance ID. `OI_OK` from `Notify` means the task started. The task error handler reports later failures. Use `stContext.Call` to call back on the originating session. See [routing](modules/ipcclient/src/test_route.cpp) and [multiple instances](modules/ipcclient/src/test_multi.cpp).

</details>

<details>
<summary>UDP from peer address to an RPC session</summary>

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

Pass a manager already bound to a local UDP address. Each datagram must contain complete frames, and packet loss can still cause timeouts. [See the UDP tests](modules/ipcclient/src/test_udp.cpp).

</details>

<details>
<summary>Binary and JSON representations of one message</summary>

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

The equivalent JSON is `{"delay_ms":50,"mark":42}`. This example reads data it just encoded. Handle parse exceptions for external inputs. See [binary boundary tests](modules/ipcclient/src/test_binary.cpp) and [JSON tests](modules/ipcclient/src/test_json.cpp).

</details>

<details>
<summary>Periodic singleton tasks and logging</summary>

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

Call `HealthReporter::GetInstance()` once at startup. Each change of calendar second triggers a check, skipping a turn if the previous one is still running. For finer granularity, use `OnTickUpdate`. Choose one hook per class. See [timers](docs/timer.en.md) and [logging examples](modules/ipcclient/src/test_log.cpp).

</details>

## Performance and verification

The [December 11, 2026 echo run](docs/lasttesting.md#latest-echo) used revision `bb07983`. Each run completed one million calls with `mismatch=0 rpc_fail=0`. The table shows calls per second on those specific test hosts.

| Environment | Single-threaded | Multithreaded |
| --- | ---: | ---: |
| Windows | 137,627 | 176,803 |
| Linux | 46,926 | 44,334 |

See [coroutine, wake-up and serialization measurements](docs/lasttesting.md) and [decoding versus build time](docs/pb-dispatch.md) (in Chinese). Protocols use macro-based field tables by default. Build with `--define OI_PB_DISPATCH=switch` to compare switch-based dispatch.

<a id="guides"></a>
## Guides

| Task | Start here |
| --- | --- |
| Integrate the framework and understand coroutine lifetimes | [Base library](docs/cbaselib.en.md) · [Coroutines](docs/coroutine.en.md) |
| Add protocols, components and service instances | [Modules and protocols](docs/module.en.md) · [Service registration](docs/registry.en.md) |
| Access data and schedule periodic work | [Database](docs/database.en.md) · [Timers](docs/timer.en.md) |
| Contribute and review changes | [Development standards](docs/develop.en.md) · [Code review](docs/review.en.md) |
