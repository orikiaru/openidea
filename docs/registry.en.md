# Service registration

[简体中文](registry.md) | English

An application process needs a connection list and a choice of whether to advertise its own address. Static or dynamic configuration is selected only on the registry process.

Without `Registry.ip`, the local list is used. `[Registry] instances` contains one entry per line in the form `name instance-id ip port`, followed by a partition number for partitioned services. Duplicate name and instance ID pairs or malformed entries cause startup to fail. `CallAll` sends one request to each instance in this list. Listed instances are always considered online, and a failure is exposed by connection failure. If this process is absent from the list or its address differs from its advertised address, an error is logged but startup is not rejected and the address is not reported.

```toml
[Registry]
instances = [
    "gameserver 1001 10.0.0.1 17981 1001",
    "gameserver 1002 10.0.0.2 17981 1002",
    "ipcserver 1 127.0.0.1 17981",
]
```

With `Registry.ip` configured, the process connects to the registry. The pull response contains the list and `bStatic`. If true, only the list is used. If false, the process registers its address and sends heartbeats every second. An older registry without this field defaults to registration. A failed query leaves the cache unchanged.

The registry process runs as one single-threaded instance. Its code is in `cbaselib/registry`. An absent `Registry.config` or `dynamic` selects dynamic configuration and application processes report their addresses. With `config = "static"`, operations maintain the list in the `oi_service_instance` table and application processes only pull it. The protocol declaration specifies this physical table name and the export script is `module/mysql_script/framework/oi_service_instance.sql`. Dynamic configuration currently uses Redis and static configuration uses MySQL. Changing engines does not change these names. Static database connections use `Registry.db_host`, `db_port`, `db_user`, `db_password`, `db_database`, and optional `db_tls_ca`. The build must include the MySQL client.

## Registry namespace

This section applies only to dynamic configuration. All keys are under `oi:{project.env}:`, with `project` and `env` specified only in `[Registry]` in `registry.toml`. Test and production environments run separate registry processes and cannot see each other even on the same Redis server. The registry refuses to start if either value is missing or contains characters other than letters, digits, `_`, or `-`. Braces form a Redis Cluster hash tag, placing keys in the same namespace in the same slot.

For example, `project = "CoroStack"` and `env = "dev"` produce the Redis prefix `oi:{CoroStack.dev}:`. Existing deployments must retain their original `project` and `env` to read existing data. Changing the project name switches registry namespaces and does not migrate old data.

| Key | Contents |
| --- | --- |
| `svc` | Set of registered names |
| `svc:<name>` | Set of IDs registered under this name |
| `svc:<name>:<id>` | One instance, with value `ip port` followed by the partition number for partitioned services, and an `expire_ms` expiry |

## Dynamic configuration with Redis

Use `RedisClient` to connect directly to Redis, configured in `[RedisClient]` in `registry.toml` without `service`. Each registration, renewal, revocation, and full pull uses `co_await CallRedis` with Lua. Poll continues while Redis is awaited, and other connections continue exchanging data. Set `timeout_ms` shorter than `expire_ms` so services have time to register again if Redis stalls.

If Redis cannot be reached or stalls, registration and renewal fail and the client retries on its next heartbeat. A failed full pull returns failure and leaves the client unchanged rather than marking peers offline. If startup `Publish` receives no registration acknowledgement, it logs the reason, accepts background heartbeat retries, and returns `OI_OK`. This indicates retry was accepted, not that synchronous registration succeeded. An explicit response that the instance ID is already online returns `OI_ERR_EXIST`.

## Registration and availability

`id` comes from `[Service] id` and must be a positive integer. The partition also comes from process configuration. Each listening manager registers under its configuration section name by default. The section’s `service_name` can specify an alias, and an empty string disables registration. Legacy `Service.name` retains its behavior for the first legacy listener. After `StartServer` succeeds, the listener synchronously sends one registration and waits up to 1 second. Multiple listeners share one registry connection but register and renew independently, and callers access them by name.

A named listener starts with its listen address as its advertised IP, overridden first by `Service.advertise_ip` and then by the listener section’s `advertise_ip`. Its port is the current listen port or that section’s `advertise_port`, without inheriting the process `advertise_port`. Legacy listeners may still use `Service.advertise_port`. A listener bound to `0.0.0.0`, `::`, `[::]`, or `*` without an advertised address does not register. The registered value is `ip port`, with IPv6 colons retained in the address. `::1` and `[::1]` are distinct address strings.

The registry rejects a registration address of `0.0.0.0`, `::`, `[::]`, or `*`, does not write it to Redis, and excludes it from pulled snapshots. A listener bound to such an address without an advertised address remains listening but its client does not register. Explicitly configuring such an `advertise_ip` fails startup and closes the listener. Such an address in a static list causes the entire table reload to fail.

Identical name, ID, and address identify the same service. A new connection takes over the lease when it registers again. Subsequent heartbeats or registrations for that instance from the displaced connection receive `OI_ERR_EXIST`, and closing the old connection does not revoke the new registration. After the new connection closes, another fresh connection can register again. If Redis loses only the owner key at runtime, queries temporarily omit that instance. The current live session can restore its token through heartbeat or registration, while a displaced old session cannot reclaim the lease. The same applies when services reconnect after a registry restart. If the same name and ID in the same namespace are still online at a different address, the response is `OI_ERR_EXIST` and the later process refuses to start.

Thereafter the service reports online every `heartbeat_ms` and the registry renews registrations on that connection. If a key expires during a pause and remains unclaimed, the service claims it again. If another process has claimed it, registration stops with an error instead of taking it over.

When the registration connection closes, the registry immediately removes its registered keys and callers see it offline on their next pull. A frozen process with an open connection is marked offline by expiry, within at most `expire_ms + pull_ms`. Online, offline, and ownership conflicts are logged.

## Callers

When configuration specifies `<section>.service`, `SessionManager::Init` first performs a synchronous `Lookup` for that name and falls back to the same section’s ip/port if absent. The `RegistryClient` singleton’s `OnSecondUpdate` then pulls full lists of watched names at `pull_ms` intervals. Runtime routing reads only the local cache. In dynamic configuration, the registry pulls a full snapshot from the current engine every `pull_ms`, removes expired IDs and empty names, and serves that snapshot to clients. Static configuration rereads the list table at the same interval. When a name has multiple instances, the smallest ID is selected and remains in use after connection until it goes offline.

`NetAddr::Endpoint` identifies connections. IPv4 uses `ip:port` and IPv6 uses `[ip]:port`. When an address changes, only the session connected to the old address is removed. Sessions for other services are unaffected. An unchanged address requires no change.

## Existing session managers

`SessionManager::Init` uses `GetIDString()` as the configuration section name, reads `<name>.ip`, `<name>.port`, and `<name>.type`, and uses the registered address when found.

| Class | Byte stream | Reason for a separate class |
| --- | --- | --- |
| `IpcClient` / `IpcServer` | RPC frames using base `ProtoSession` | Mostly `GetIDString` and starting tests after connection |
| `LogClient` / `LogServer` | Standard RPC one-way message frames | The log server retains dedicated session parsing for write backpressure |
| `RedisClient` | RESP | Uses a different session type |
| `RedisServer` | RESP, directly inherits `SessionManager` | Also forwards commands to upstream Redis by connection |

`webclient` / `webserver` use HTTP and are not in this table.

## Future consolidation by byte stream

`IpcClient` / `IpcServer` need not each have a separate subclass. Create a `ProtoClientManager` / `ProtoSessionManager` by service name and attach test callbacks for connection and disconnection.

Logging uses standard RPC one-way frames, with dedicated log-server parsing and backpressure. Redis uses RESP. Managers follow service names, while session types follow encoding and backpressure requirements.

## sessionid

The framework must retain this identifier. A listener process can have multiple simultaneous connections, and the `SessionManager::SendBytes(sid)` table distinguishes where to send replies, disconnects, and Redis command responses.

A client already has one `iSessionId` per connection. Ordinary application calls use the service name. Handlers call back over the original connection with `stContext.Call(request, response, duration)`. Without an inbound context, use the RPC protocol manager’s `Call(sid, request, response, duration)`. Instance IDs and SIDs in a multi-instance manager are not interchangeable. `RpcHandlerBuilder::Run` retains the call SID for its response. `redisserver` uses SID in `Issue` / `OnReply` to identify the client connection, so it remains necessary.

Multiple instances of a service name are distinguished by the global and partitioned service mechanisms below, while retaining SID.

## Global and partitioned services

Service names cannot contain `.` or `*`. Pass the partition number separately rather than appending it to the service name.

Stateless calls by service name use the process-wide `OI::Rpc::RouteManager::GetInstance()`. For one call, pass the response object and `co_await` an `int32_t`.

| Call | Meaning |
| --- | --- |
| `Call(name, req, res)` | Choose one instance, preferring an existing connection. |
| `Call(name, partition, req, res)` | Call the smallest instance ID in that partition. Global services reject partition numbers. A negative partition returns `OI_ERR_FAIL` without sending. |
| `CallAll(name, req)` | Suspend to read the local cache, wait for the next second update if never pulled, then send to every instance concurrently. Waiting does not occupy a thread and is limited to min(remaining budget, 3000ms). Results are ordered by ascending instance ID. Routing failure yields one entry. |
| `CallMany(name, partitions, req)` | Call only partitions in the `vector<int32_t>`. Result count and order match the list, including duplicates. An unregistered partition gets `OI_ERR_CONNECT`. Overall errors such as routing timeout fill every entry. Negative partitions or a partition on a global service yield `OI_ERR_FAIL` per entry. An empty list returns an empty result. |

Route one-way notifications correspond to the four calls above and default to a 180-second timeout. `Notify(name, msg)` chooses one instance, `Notify(name, partition, msg)` targets a partition, `NotifyAll(name, msg)` sends to every instance currently listed, and `NotifyMany(name, partitions, msg)` sends only to those partitions. `OI_OK` indicates only that the task started. A negative partition synchronously returns `OI_ERR_FAIL` without starting a task. The coroutine task error handler reports routing, send, or acknowledgement failures through `OI::Coro::ReportTaskError` / `OI::Coro::SetTaskErrorHandler`. Missing services or partitions follow this path, with routing failure mapped to `OI_ERR_CONNECT`. These connections are `PeerConnection`. Notifications not yet sent after disconnection are buffered and sent after reconnection.

Registration identifies a service as global or partitioned. Global services reject calls with partition numbers to avoid addressing the wrong kind of process.

`Call` targets one instance. `CallAll` and `CallMany` send all requests first and then await their individual replies. Total time depends on the slowest instance rather than the sum of latencies. The duration starts when the call begins. Routing time is deducted from the same `RpcDeadline`, and only remaining milliseconds are sent. Entries with exhausted budgets are not sent and receive `OI_ERR_TIMEOUT`. The wait table still uses one call ID, one response, and one wakeup per call. A missing response times out or disconnects independently without affecting the others. Partitions registered during the wait are not added to the batch, and `CallMany` does not add partitions absent from its list.

Partition numbers are registration fields and `Call` arguments, not encoded in `sessionid` or IP. Another process in the same partition still creates another connection, and `sessionid` routes each response to its connection.

## One connection per instance

`ProtoClientManager` connects to only one instance per name. To directly connect to multiple global instances with the same name concurrently, inherit `ProtoMultiClientManager`. Its configuration section follows an ordinary client.

| Configuration | List |
| --- | --- |
| `service` is configured and found in the registry | One persistent connection per listed ID, using the registered `[Service] id` as instance ID |
| `<section>.instances` is configured | `["instance-id ip port [partition]", ...]`. ip/port are not required when this is configured. Connect to this list initially if registry is not configured or has no result yet |
| Neither `service` nor `instances` is configured | Connect to one instance using the section’s ip/port, with instance ID 0 |

The list is ready after `Init`. `Start` initiates a connection to each instance without `StartClient`. `OnPeerConnect(instance ID, sid)` and `OnPeerDisconnect(instance ID, sid)` run on the poll thread. Disconnected peers reconnect automatically, retrying after `RetryMilliseconds()` on failure.

The registry distributes the full list for the name at `pull_ms` intervals through `RegistryClient::WatchList`, and calls `ApplyServiceList` when it changes. A new subscriber also receives the list on the next successful pull even if the shared list is unchanged. Newly registered IDs connect automatically. Disappearing IDs are retired and in-flight calls return `OI_ERR_CONNECT`. An address change for an existing ID retires the old connection before creating a new one.

| Call | Meaning |
| --- | --- |
| `Call(instance ID, req, res)` | Call only this instance. An absent ID returns `OI_ERR_CONNECT`. A listed but disconnected instance buffers the request until connected. |
| `CallAny(req, res)` | Round-robin among connected instances, or among the list when none are connected. |
| `CallMany(instance IDs, req)` | Call only the given instances in list order. An absent ID gets `OI_ERR_CONNECT`. |
| `CallAll(req)` | Send to every instance in the list at send time, sending all before waiting. Results are sorted by instance ID, each with `iInstanceId`. |
| `NotifyPeer(instance ID, msg)` | Start an asynchronous notification to the specified instance. An absent ID returns `OI_ERR_CONNECT`. A disconnected instance buffers and reconnects. |
| `NotifyAny(msg)` | Route as `CallAny`. An empty list returns `OI_ERR_CONNECT`. |
| `NotifyAll(msg)` | Start one notification per instance currently listed and return the number started. A wrong thread returns an error code. Disconnected instances buffer and reconnect. |
| `NotifyMany(instance IDs, msg)` | Notify only these instances, skipping absent IDs, and return the number started. A wrong thread returns an error code. Disconnected instances buffer and reconnect. |

Notifications copy the message and start tasks that send through the existing RPC path, with a default 180-second timeout. `NotifyPeer` and `NotifyAny` return `OI_OK`, while `NotifyAll` and `NotifyMany` return the number started. These values indicate tasks started, not peer receipt. `OI::Coro::ReportTaskError` passes send, acknowledgement, or timeout failures to `OI::Coro::SetTaskErrorHandler`.

Register server-pushed messages on the receiving manager. In its own `Init`, use `RegisterNotifyHandler(&Class::Member)`. Elsewhere, use `manager.RegisterNotifyHandler(&Class::Member)`. `this` in the member function is that manager. `InstanceIds()` returns the current list, `ConnectedSid(instance ID)` returns the current session for that instance, and `IsConnect()` indicates at least one connected instance.

For a fixed address, call `UseAddress(ip, port)` after `Init` to change servers at runtime. The old connection retires, in-flight calls return `OI_ERR_CONNECT`, and instance ID remains 0. If `Start` has run, the new address connects immediately. `GetStrIP()` and `GetStrPort()` update accordingly. Configured `service` returns `OI_ERR_INVALID_ARGUMENT`. Success returns `OI_OK`, and an unchanged address does nothing.

The module generator’s Client component uses this class by default. Server and Client are singletons with `OI::Coro::Task OnSecondUpdate(time_t)`, whose default body is `co_return;`. See the multi regression in testing.md.

## Sessions are hidden from applications

`Session` and `SessionManager` remain inside the framework. Applications do not inherit them or call `SendBytes`, `CloseSession`, or `CloneSession`.

Applications declare their service name, global or partitioned role, and encoding, register handlers, and call by service name. The framework handles connection, reconnection, buffering while disconnected, and instance selection by name.

An echo handler uses the following signature.

```cpp
OI::Rpc::RpcTask HandleAllEcho(const OI::Rpc::RpcContext&, const OI::RpcData::AllEchoReq& stRequest, OI::RpcData::AllEchoRes& stResponse)
{
    stResponse.stData = stRequest.stData;
    stResponse.iCode = 1;
    co_return 0;
}
```

Outgoing calls do not pass a manager or `sessionid`. Durations use `OI::Timer::MS`, defaulting to `Seconds(180)`.

```cpp
auto& stRoute = OI::Rpc::RouteManager::GetInstance();
OI::RpcData::AllEchoRes stAny;
const int32_t iAny = co_await stRoute.Call("gameserver", req, stAny);
OI::RpcData::AllEchoRes stOne;
const int32_t iOne = co_await stRoute.Call("gameserver", 1001, req, stOne);
auto vSome = co_await stRoute.CallMany("gameserver", std::vector<int32_t>{1001, 1002}, req, OI::Timer::Seconds(3));
auto vAll = co_await stRoute.CallAll("gameserver", req);
```

Batch calls infer the response type from the request type. The older explicit `<response type>` form remains available and both forms have the same result type. Service name and partition are passed separately rather than concatenated as `name.partition`, and `name.*` is no longer parsed. `CallAll` and `CallMany` send the whole batch first, then await already in-flight waiters one by one and return all results together. Callers need not write this loop. Total time depends on the slowest instance. A timeout or disconnect affects only that instance’s result.

A single `RpcCall` still sends in `await_suspend`. Creating unsent waiters and `co_await`ing them one by one would wait for each instance before sending the next. `CallAll` and `CallMany` instead `Submit` first and then wait. If construction or submission throws partway through, they wait only for successfully registered calls before rethrowing the original exception to the caller. Unregistered entries have no waiter to wake.

Logging, Redis, and HTTP services within this framework use the same calling pattern, with encoding inside the framework. Applications do not write session subclasses. External HTTP URLs and the real Redis behind `redisserver` are not registry services and their addresses still require configuration.

A listener connection remains a `sessionid` inside the framework. Repository application handlers use their first parameter `const OI::Rpc::RpcContext& stContext` to call or notify the original connection. The framework guarantees the context for the current handler. Independent background tasks must capture it by value, but this does not extend the connection or manager lifetime and calls still fail after disconnect. Disconnect cleanup removes waiters by both manager pointer and `sessionid`, leaving the same number on another manager unaffected.

Batch calls copy the service name into the task. Once running, the task reads the local cache and, if never pulled, waits for the next second update up to min(remaining budget, 3000ms). This suspends without occupying a thread. The original string can be modified or destroyed after task creation. Targets come from the cache at that time, and later registrations are not added to the batch. The route connection pool manager remains resident without adding shared ownership per call. Connection failures still return errors through send, disconnect, and timeout paths.

After selecting targets from the registered list, single and batch calls use the persistent connections for that service on `RouteManager` rather than borrowing the caller’s connection. The target is fixed after routing. Failure of the original target returns an error without automatically redirecting to another partition.

## Runtime cache, timeouts, and route connection retirement

At startup, `Publish`, `PullSync`, and `Lookup` synchronously register and force a pull, writing results to the local cache. When these operations actually need to wait, they cannot be called in poll callbacks, including timer callbacks, and throw `logic_error`.

At runtime, calls no longer query the registry individually. `RegistryClient` inherits `ProtoSessionManager` and is declared in `cbaselib/proto/inc/oi_registry_client.h`. `cbaselib/base/inc/oi_registry.h` retains only `ServiceInstance`, `ServiceTable`, and `StaticRegistry`. The singleton starts `OI::Coro::Task OnSecondUpdate(time_t)` when the calendar second changes, skipping a second if the previous update has not `co_return`ed. It connects if disconnected, registers or sends heartbeats when due, and pulls all watched names when `Registry.pull_ms` elapses or a `Snapshot` miss prompts a pull. Registration, heartbeat, and pull sequentially `co_await Call(sid, request, response, OI::Timer::Milliseconds(1000))` in this coroutine. A failed pull retries the next second. `Snapshot` reads only this cache. If never pulled, it returns false and records the name. A miss does not pull immediately but waits for the next second update.

Routing reads the local cache before sending a protocol. A hit resolves immediately. If never pulled, it checks every 10ms until a pull succeeds or min(remaining budget, 3000ms) expires, returning `OI_ERR_TIMEOUT` on timeout. A target absent from the list is treated as offline and returns `OI_ERR_CONNECT`.

Registration, heartbeats, and pulls use standard RPC. Request and response share a protocol number. The request body contains a request-marked call ID and request data. The response body contains call ID, status, and response data on success. Logging uses standard one-way message frames with call ID zero. Both ends must upgrade together and cannot mix with the old frame format.

The named RPC duration covers cache reads, connection queuing, and replies. If the cache is not ready, it waits at most min(remaining budget, 3000ms), and does not send once the budget is exhausted. Scheduling and timer-wheel granularity may make the return slightly later than the deadline, so this is not a hard real-time guarantee.

Route connection send queues, receive buffers, frame limits, and partial-frame time limits use the `RpcRoute` configuration section, the `RouteManager` session configuration. The process has one route manager and all service names share its SID space. Each name has a connection group whose list follows the registry. Instances retire only when removed from the list. There is no idle eviction or client count limit. Disconnected connections reconnect to the original address, and calls queue on that connection until connected. Sent requests are not automatically resent.
