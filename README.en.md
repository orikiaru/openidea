# CoroStack

[简体中文](README.md) | English

CoroStack is a cross-platform framework for building backend services with C++20 coroutines. It generates RPC registration code, binary and JSON serialization code, and MySQL row mappings from protocol definitions. Built-in features include service discovery, HTTP, WebSocket, and Redis, with single- and multithreaded builds available for the same application code.

## Features

| Feature | Usage |
| --- | --- |
| Request and response | `RouteManager::Call`. The handler uses `co_return` to return a status code |
| One-way messages | `RouteManager::Notify`. Use `Notify(sid)` for stateful connections |
| UDP | `OpenPeer`. Application code still uses sessions and RPC |
| Redis | `co_await RedisGet` / `RedisSet`, one key at a time. `RedisLock` supports lease renewal and an optional maximum hold time. See [Redis lease locks](docs/cbaselib.md#redis-租约锁) |
| HTTP | `co_await Client::Get` / `Post`. Clients can use HTTPS. Servers register routes and set status codes with `Status`. See [Web](docs/module.md#web) |
| HTTP middleware | Authentication, login locks, and tracing can be enabled for ordinary routes and WebSocket handshakes. See [HTTP middleware](docs/module.md#http-中间件) |
| WebSocket server | Register a coroutine with `RegisterWebSocket`, and exchange messages with `Receive` and `SendText` / `SendBinary`. See [WebSocket server](docs/module.md#websocket-服务端) |
| Database | MySQL connection pools, parameter binding, strongly typed queries (filtering, joins, and grouping), conditional updates, and transactions. See [Database](docs/database.md) |
| Timers | Periodic tasks use `OnSecondUpdate`. Idle waits use `co_await yield` |
| Service names | `RouteManager::Call` selects one instance by name. Use `ProtoMultiClientManager` for a separate connection to each instance |
| Logging | `SendLog` buffers logs while the logging service is disconnected |

See the [library integration table](docs/cbaselib.md#接入) for interfaces and caveats. Linked topic documentation is in Chinese.

## How an RPC works

Normally, call by service name without holding a connection. For server registration, see `AllEcho` in `modules/ipcserver/src/ipcserver.cpp`. `IpcClient::Call` in `modules/ipcclient/src/test_echo.cpp` uses a fixed direct connection for regression testing. In application code, use direct connections for stateful peers, such as player connections.

1. Define the request, response, and an `rpc` in `rpc.proto`. Write field numbers explicitly. The generator does not assign them.
2. The process calls `StartFramework` to read TOML and start polling, timers, and coroutines.
3. The session manager receiving the connection registers `RegisterRpcHandler(fn)` or `RegisterRpcHandler(&Class::Member)` in its `Init`. Each manager has its own handler table.
4. When a request arrives, the framework dispatches it by protocol number. The handler fills the response and returns `0`. On failure, only the error code is returned, without a response body.
5. The client uses `co_await RouteManager::Call(service, request, response, duration)` to obtain the status code. Read the response only when the code is `0`. Otherwise, the response retains its previous value. Pass a partition number to target a partition.
6. The call matches the response by call ID. Timeouts, disconnections, and a busy peer produce explicit error codes. The framework does not replay calls automatically.

```cpp
static int32_t HandleAllEcho(const OI::RpcData::AllEchoReq& stRequest, OI::RpcData::AllEchoRes& stResponse)
{
    stResponse.stData = stRequest.stData;
    stResponse.iCode = 1;
    return 0;
}

// In IpcServer::Init. Elsewhere, use manager.RegisterRpcHandler(fn).
RegisterRpcHandler(HandleAllEcho);
```

```cpp
::OI::RpcData::AllEchoReq stRequest;
::OI::RpcData::AllEchoRes stResponse;
auto& stRoute = OI::Rpc::RouteManager::GetInstance();
const int32_t iRet = co_await stRoute.Call("gameserver", stRequest, stResponse, ::OI::Timer::Seconds(3));
if (iRet != OI_OK)
{
    co_return iRet;
}
```

To add a call, follow [Add an echo protocol](docs/module.md#加一个回声协议). Add the request, response, and `rpc` to `rpc.proto`, register the handler in the server's `Init`, and `co_await` the call after the client connects. Complete server handler and client examples are in the server and client sections of [Coroutines](docs/coroutine.md). See the [integration table](docs/cbaselib.md#接入) for the entry point for each feature.

## Performance

Integers and floating-point values on the wire use little-endian byte order. The generator's first argument selects the decoding approach. See [Field dispatch](docs/pb-dispatch.md) for the reasoning.

```shell
python tools/gen_dispatch_bench.py array
python tools/gen_dispatch_bench.py switch
```

`array` uses a macro field table and compiles quickly. `switch` decodes about 1 microsecond faster but takes about six times as long to compile. This measurement used 1,000 protocols with 128 `int32_t` fields each, on a four-core Intel Xeon Platinum 8255C rated at 2.50 GHz and measured at 2494 MHz.

On the same machine, one million echo calls completed in 12.9 seconds, about 77,000 calls per second, with `ok=1000000 mismatch=0 rpc_fail=0`. The coroutine stress test measures memory for 100,000 simultaneously suspended coroutines and throughput from `StartTask` to completion. The suspended path (create, suspend, and wake) and empty-task path are recorded separately. See the [latest test](docs/lasttesting.md) for current figures. Neither test is part of the default regression suite. Run them separately when needed.

## Documentation

The following documents are in Chinese.

- [Base library](docs/cbaselib.md)
- [Coroutines](docs/coroutine.md)
- [Modules and protocols](docs/module.md)
- [Database](docs/database.md)
- [Service registration](docs/registry.md)
- [Timers](docs/timer.md)
- [Development standards](docs/develop.md)
- [Review standards](docs/review.md)
