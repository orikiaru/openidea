# Modules and Protocols

[简体中文](module.md) | English

Generator inputs are in `modules/protoconfig`. Protocols and modules are `.proto` text, not XML. `db.proto`, `json.proto`, and `rpc.proto` are listed in `OI_PROTO_FILES` in the root `CMakeLists.txt` and read in that order.

| File | Purpose |
| --- | --- |
| `module.proto` | One `module` is one process |
| `db.proto` | Database rows, `DbChild` and `DbSample` |
| `json.proto` | JSON examples `Inner`, `JsonPlain`, `JsonDefault`, and `JsonAll`. `Inner` is also used by `rpc.proto`. `JsonPlain` uses `[json]` without renaming. `JsonDefault` fields have no markers and participate by default because the structure has `json` |
| `rpc.proto` | Business RPCs, enums, and error codes. Each line is `field-number type name;` |

The following is an excerpt from [`module.proto`](../modules/protoconfig/module.proto). The framework provides `logd` and `registry`. Do not declare them again in the application module list.

```
component IpcServer Server {
    rpc AllEcho;
    rpc Hold bind BindHold;
    rpc PeerProbe;
    notify PeerNote;
    rpc Empty;
}
component IpcUdp Server {
    rpc UdpEcho;
    notify UdpNote;
}
module IpcServer {
    component IpcServer;
    component IpcUdp;
}
```

After reading all listed files, the generator checks type references, enums, and comparators. Names of `rpcdata`, `enum`, `errordef`, and `rpc` must be unique, as must protocol numbers. `rpcdata` in one file can be referenced from another without requiring its definition to appear first. RPC requests and responses must also be found in these files. Generated `rpcdata` header names are lowercase type names, so type names that differ only in case are rejected if they produce the same filename. Header dependencies follow actual field types and container element types. Fields embedding other rpcdata directly by value must form an acyclic dependency graph. The generator reports the type chain and stops if it finds a cycle.

The protocol supports `//` line comments and `/* ... */` multiline block comments before declarations and at the end of field lines. Comments remain only in the protocol source and are not written into generated fields or SQL.

Write a field number at the start of each line. It is the wire number. Missing or duplicate numbers cause generation to fail; numbers are not inferred from order. To skip numbers, write the next number directly, for example `20 [json gap] int32_t iGap;`.

Applications maintain field-number reservations and additions. The generator does not strictly validate historical field-number compatibility across versions. MySQL persistence migrations are still checked under separate SQL history rules.

```
rpcdata DbSample json db {
    0 [db id] [dbkey] int64_t iId;
    1 [db] [dbtype VARBINARY 64] string sName;
    2 [nojson] int32_t iSecret;
    3 [nodb] string sCache;
    8 vector<int32_t> vNumbers;
    10 DbChild stChild;
    13 [dbjson] vector<int32_t> vJsonNumbers;
    14 [db notes] [dbjson] [dbtype TEXT] map<string, int32_t> mJsonFlags;
}
```

Integer fields use `int8_t`, `int16_t`, `int32_t`, `int64_t`, `uint8_t`, `uint16_t`, `uint32_t`, or `uint64_t`. `string` is `std::string`. A `map` key can be one of these scalars, `string`, or an `rpcdata` marked `key` after its name. `key` generates `operator<`. When nested in another `key` or used as a `map` key, the inner type must also have a comparator, which the generator checks. A `key` cannot also be marked `json`.

Write `json` and `db` after the structure name to generate the corresponding methods. Unmarked structures do not generate them. Once marked, fields participate by default and their serialized names are their field names. Each field marker has its own `[]` and markers can be consecutive. They are `[json]`, `[json key]`, `[nojson]`, `[db]`, `[db column]`, `[nodb]`, `[dbjson]`, `[dbkey]`, `[dbtype type length]`, and `[nullable]`. Names after `[json]` and `[db]` may be omitted, in which case the field name is used. A field cannot be both renamed and excluded. At least one participating field must remain. `rpc` generates neither JSON nor database methods. The library is JsonCpp.

JSON applies recursively. Nested `rpcdata`, `vector`, and `map` are generated recursively, and inner `rpcdata` must itself be marked `json` or the outer field cannot generate JSON. Fields marked `[nojson]` are not checked for JSON representability, so a map unsuitable for JSON can remain in the same structure if marked `[nojson]`. To retain an external key write `[json key]`, for example `0 [json count] int32_t iCount;`. To leave the name unchanged write `0 [json] int32_t iCount;`. The key is still `iCount`, just as when no marker is written.

A field can use `[json key, omitempty]` or `[json key, required]`. `omitempty` affects JSON output only. Empty strings, empty `vector` / `map`, numeric 0, and `false` are omitted; emptiness is not inferred for nested `rpcdata`. `required` affects JSON reading only. A missing key fails, while explicitly supplied `0` or `false` succeeds if the value matches the field type. Fields without options retain their behavior. These options do not affect PB or database field encoding.

Options must follow the JSON key, separated by commas, and each field may select only one. Unknown, repeated, or combined options, use with `[nojson]`, and `omitempty` on nested `rpcdata` are rejected. The old form `[json required]` still means the JSON key is `required` and does not enable required validation. A `[dbjson]` field may recursively contain `rpcdata`, but its JSON-participating fields and deeper nested fields must not use either option, protecting database JSON read/write compatibility. Otherwise generation fails.

`db` does not recurse and maps only the first level. A structure marked `db` generates `constexpr DbTableName()`. The default table name is the entire structure name in lowercase without inserted underscores, for example `DbSample` generates `dbsample`. Use `rpcdata ServiceLease db(oi_service_instance)` to specify a physical table name. Names allow only letters, digits, and underscores, up to 64 characters. Single-table interfaces can omit the table name or explicitly specify a custom table. Integers, floats, `bool`, `string`, and `Bytes` each occupy one column. By default, `vector`, `map`, and nested `rpcdata` are stored whole as PB blobs. The field number is fixed at 0, each container has exactly one field, and even an empty container contains a zero-count payload. `[dbjson]` switches to existing JSON text for storage. Its contained `rpcdata` must itself be marked `json`; scalar fields cannot use `[dbjson]`. Without `[dbjson]` this JSON path is not used. Structures in blobs need not be marked `db`. Column names default to field names; only `[db column]` renames them, while `[db]` alone leaves the field name. A structure without `db` cannot use `[db]`, `[nodb]`, or `[dbjson]`. A field marked `[nodb]` is no longer a database field and cannot also use `[db]`, `[dbjson]`, `[dbkey]`, `[dbtype]`, or `[nullable]`.

`[nullable]` applies only to non-primary-key database fields in a `db` structure. It cannot be combined with `[nodb]`, `[dbkey]`, or the auto-increment marker, or repeated. For example.

```proto
rpcdata Profile db {
    0 [dbkey] int64_t iId;
    1 [nullable] [dbtype VARCHAR 40] string sName;
    2 [nullable] [dbjson] vector<int32_t> vTags;
}
```

The generated field is `std::optional<T>`, initially empty. The created column is `NULL`; an empty value writes SQL NULL and a value is encoded using its original type or `[dbjson]`. Reading SQL NULL resets it to empty and non-NULL decodes to a value. Unmarked fields retain their original type and `NOT NULL`. In PB, an empty value omits the field, a missing field decodes as empty, and present values are retained even when zero or an empty container. The field number stays unchanged. Adding this marker to an old field changes the generated C++ type and missing-field semantics, so relevant readers and writers must coordinate upgrades. An SQL column migration alone does not guarantee protocol compatibility.

When the structure is also marked `json`, an empty value normally outputs JSON `null`. With `[json key, omitempty]`, an empty value is omitted and a present value is emitted even if zero, false, or an empty container. Reading explicit `null` resets it to empty; a missing key retains its old value. `required` requires the key to exist, and explicit `null` remains acceptable.

`[dbkey]` marks primary-key fields. Multiple fields form a composite primary key, used by `BuildCreateTable` and primary-key read, update, and delete statements. See single-table statements in the [database client](database.en.md). Primary keys may only be integers, `bool`, `string`, or `Bytes`, and `string` and `Bytes` also require a fixed-length `[dbtype]`. Floats, `vector`, `map`, `rpcdata`, and `[dbjson]` cannot be primary keys. `[dbtype]` changes the created column type. Type names are case-insensitive and normalized to uppercase. `VARCHAR` takes a character count from 1 to 16383 under the default `utf8mb4`; row size and length prefixes can make the actual usable length lower. `VARBINARY` takes 1 to 65535 bytes, validated by the generator, and actual table creation is also limited by row size. `CHAR` and `BINARY` take lengths from 1 to 255. `TEXT`, `MEDIUMTEXT`, `LONGTEXT`, `BLOB`, `MEDIUMBLOB`, and `LONGBLOB` take no length, for example `[dbtype VARBINARY 64]`. `string` can use any of these types. `Bytes` and PB blobs can use only binary types. PB blobs cannot explicitly specify `BINARY(n)` because MySQL padding with zeros breaks strict decoding; use `VARBINARY` or `BLOB`. `string` and `Bytes` may still use `BINARY(n)` under the original rules. `[dbjson]` only accepts text types, and numeric fields cannot specify `[dbtype]`. Reads match columns by name and leave missing columns unchanged. Nullable fields accept NULL; non-nullable fields fail on NULL. Wrong types, duplicate columns, and mismatched column counts fail while preserving the original object. See the [database client](database.en.md) for module access.

Database structures may declare ordinary `index` and `uniqueindex`, mapping members to actual column names in declared order. For example, a composite primary key distinguishes records by zone and role; the auto-increment role ID has a single-column unique index enforcing uniqueness across zones. That index also satisfies the requirement that an auto-increment field be the first column of an index.

```proto
rpcdata Role db {
    0 [dbkey] int32_t iZone;
    1 [dbkey, autoincrement] int64_t iRole;
    2 [dbtype VARCHAR 64] string sName;
    index idx_zone_name(iZone, sName);
    uniqueindex uq_role(iRole);
}
```

Write `[dbkey, autoincrement]` for an auto-increment field. There may be at most one per table, it must be an integer and part of the primary key, and it must be the first column of an index. On insert or upsert, zero binds native SQL NULL so the database assigns the value; explicit nonzero values are bound unchanged. A single insert can read the generated value from `iInsertId` in the write result. MySQL upsert updates an existing row on conflict with any UNIQUE key. Use Insert when a conflict must produce an error.

Protocol export generates a separate `module/mysql_script/<table>.sql` per physical table. Framework data definitions reside in its `framework/` subdirectory. Scripts carry version history; select the target database before importing. See the [database client](database.en.md#protocol-indexes-and-per-table-sql) for an example. The target is MySQL 8 and the executing account needs session temporary-table privileges; routine privileges are not needed for normal business use. Newly added non-null PB or JSON complex columns receive decodable empty values for existing rows; new nullable columns use NULL for existing rows. Existing non-null columns may be relaxed to nullable, generating the corresponding column modification. Export rejects changing nullable back to non-null. Re-export without changes preserves file timestamps. New columns, indexes, or compatible embedded-structure changes append a version. Except for relaxing non-null columns to nullable as above, incompatible changes to old columns, primary keys, existing indexes, or field auto-increment attributes are rejected. Back up data first, then the user must manually delete that table's SQL history and rebuild the database table. The generator does not execute `DROP TABLE`.

The base library is in `framework.cmake`. It builds third-party libraries and `cbaselib` and generates `cbaselib/proto/protocol/framework.proto` with `--data-only` without adding process modules. Protocol numbers start at -1000. `logd` and `registry` are also in the framework and are not written in `module.proto`. The root `CMakeLists.txt` includes it, then calls `cbaselib/proto/proto_tool/main.py`. Before `--` are `module.proto`, header directory, module directory, deployment directory, and module manifest; after it is `OI_PROTO_FILES`. Output goes to `modules/include`, `modules`, and `deploy`. Changing any input triggers reconfiguration and generation; generation failure terminates configuration. External projects likewise include `CoroStack/framework.cmake` with their own protocol list, module text, and output directories instead of manually listing base libraries. See section 2 of the [development standards](develop.en.md).

## What Is Rewritten

Serialization headers and `rpc_ids.h` in `modules/include` are rewritten on every CMake run. Edits to these files have no effect. Each `rpcdata` is written to `oi_rpcdata_<name>.h`, such as `oi_rpcdata_alltypesdata.h`, in `OI::RpcData`. Serialization base classes remain in `OI::Rpc`. An `rpc` declaration generates no extra wrapper class. The generator does not insert function bodies into classes via `#include`. It removes any legacy `protocol` directory under the module.

A process may combine multiple server and client components. The generator updates `inc/oi_module_components.h` and `oi_module_components.cmake` every time. Once main calls `ModuleComponents::Start()` and CMake uses `include(oi_module_components.cmake)`, adding or removing components updates startup and build manifests. Old unmodified generated skeletons migrate automatically. Customized old entry points are not overwritten; export explains how to integrate them, after which export should be rerun.

Components declare protocols received and handled by their manager with `rpc` and `notify`. Send-only components can still call generated protocol types. When an ordinary handler is missing, export adds a declaration at the header marker and generates a business skeleton once. Custom bindings such as `rpc Hold bind BindHold` call the specified binding method. Each manager's registration method is generated in `generated/<manager>_protocols.cpp` and called once at startup after `Init` succeeds and before listening or connecting. Adding or removing protocols updates registration code; removing a protocol does not delete existing business implementation.

RPC and notify business handlers supplied with the repository all return `OI::Rpc::RpcTask`, take `const OI::Rpc::RpcContext&` first, and use `co_return` for results. RPC then takes request and response, notify takes request. The framework still supports manually integrated synchronous handlers and handlers without Context.

The following business files are generated only if absent, preserving existing content. Existing configuration sections are preserved and sections for new components are added.

- `modules/<name>/src/main.cpp`
- `modules/<name>/CMakeLists.txt`
- Component `inc/*.h` and `src/*.cpp`
- `deploy/config/<name>.toml`

In new configuration templates, `Service.name` is the process log label. Each listener section independently specifies its registered service name with `service_name`.

Generated main wraps component initialization in try/catch. Any startup failure, error code or exception, first calls `StopFramework()` to stop the poll thread before returning, preventing static destruction from running concurrently with poll during exit.

Generated components are singletons (`DECLARE_SINGLETON`) with `OI::Coro::Task OnSecondUpdate(time_t)`, whose default body is `co_return;`. When the calendar second changes, `StartTask` starts it without waiting. Server inherits `ProtoSessionManager`; Client inherits `ProtoMultiClientManager` and its configuration section has an additional `service`. If empty and `instances = ["instance-number ip port [partition]", ...]` is specified, it connects to that list without requiring ip/port. Without instances, it connects only to ip/port as instance 0. With a service name it connects to each instance in the registry, as described under “One connection per instance” in [service registration](registry.en.md).

`module.proto` is the sole source of module registration. CMake adds modules using the generated manifest; no separate handwritten list is needed. Module names must match ASCII pattern `[A-Za-z0-9_][A-Za-z0-9_-]*` and be unique ignoring case. Generated directories and manifests use lowercase names.

Protocol decoding generates macro field tables by default. Configure CMake with `-DOI_PB_DISPATCH=switch` to use switch dispatch; reconfiguration regenerates protocol headers. In benchmarks after inlining the hot path, macro dispatch of a 128-field packet took about 1597 ns and switch about 499 ns. Switch compiles more slowly with large protocol sets. See [field dispatch](pb-dispatch.md) for measurements and tradeoffs.

RPC frames decode in place on the IO thread under the read limit. Nested structures and containers share the same stream limit rather than copying the packet at each level. A request is decoded before its handler coroutine is scheduled, and a response before its waiter is awakened. The wire format is unchanged. Each independent frame has a logical decode budget of max(64 MiB, 4 × session frame limit). The default 64 MiB frame limit gives 256 MiB, while a public entry point restricted to 1 MiB still gets 64 MiB. Vectors are charged by element object size, maps by key and value objects plus four pointers as an estimated node, and string and Bytes contents separately. This is not a precise heap memory limit. Nested structures share the budget, read transaction rollback restores it, and the next independent frame starts a new count.

## Add an Echo Protocol

Add request and response `rpcdata` to `rpc.proto`, writing field numbers explicitly. Put each `rpc` on one line at the end of the file. Request and response share one protocol number. The high bit of the call number being 1 indicates a request; responses clear it. Database rows go in `db.proto` and JSON examples in `json.proto`.

Components generate RPC and one-way message registration from declarations. Normally clients `co_await RouteManager::Call`, as described in [service registration](registry.en.md) and [coroutines](coroutine.en.md).

The existing server example is `AllEcho`. `ipcserver`'s coroutine `HandleAllEcho` copies `stData` into the response and writes `iCode = 1`. `ipcclient` echo uses `IpcClient::Call` on a fixed connection. This is a direct connection for regression tests and should not be copied for business calls. `Hold` tests timeout and response arriving together. The server uses `co_await OI::Coro::yield(stRequest.iDelayMilliseconds)` before responding, and the client identifies the call by call number.

## ipcclient Test Switches

In `[Test]` of `deploy/config/ipcclient.toml`, `echo`, `log`, `redis`, and `hold` each control a test. Only echo is enabled by default. Enable one at a time. `coro` is coroutine stress testing, disabled by default and excluded from `--case all`.

With `log = true`, the log server must already be listening and `ipcserver` must also be running. `TestLog` starts sending only after connecting to `ipcserver`; if it cannot connect, it never sends and CPU is 0. After `SendLog` fails the test immediately schedules another send, adding and subtracting the byte count, so it never reaches the target or exits.

## Web

HTTP wire status can use the `OI::Http::Status` enum, for example `stReply.iStatus = OI::Http::Status::HTTP_OK;`. It is separate from framework call return code `iCode`. `Response::ReasonPhrase(iStatus)` returns the reason phrase for known statuses.

### WebSocket Server

Before listening, register a route with `ServerManager::RegisterWebSocket(path, handler, middleware)`. The handler is a coroutine receiving `OI::Http::WebSocketSession&`. Handshake and upgrade use the same session and sid. The framework guarantees the reference remains valid until the handler coroutine returns; applications must not retain or use it afterward. The handshake passes through existing global, group, and route middleware. The authenticated identity is available through `GetIdentity()`. A middleware rejection prevents upgrade.

The framework uses Wslay for WebSocket frames. `co_await Receive(stMessage)` receives a complete text or binary message. `WebSocketMessage::bBinary` distinguishes types and `sData` stores the contents. Only one receive wait is allowed at a time, and the output object must live until the wait ends.

`SendText` and `SendBinary` synchronously return a status. `OI_OK` means the framework accepted the entire message, `OI_ERR_BUSY` means insufficient pending-send queue capacity and the message was not consumed, and `OI_ERR_CONNECT` means the connection ended. A single send over 1 MiB or invalid UTF-8 text returns `OI_ERR_INVALID_ARGUMENT`. Both pending-send and unconsumed-receive queues are limited to 128 messages and 4 MiB. A received message over 1 MiB or receive queue overflow closes with Close 1009.

`Close()` initiates a normal close, as does returning from the handler coroutine. Messages fully received before a peer's normal Close remain readable; after they are drained, receive returns a connection error. Abnormal disconnection wakes a waiting receiver with a connection error and subsequent sends also fail.

### HTTP Middleware

Before listening, `Use` can register global middleware for all parsed requests or group middleware by path prefix. A scope can be registered repeatedly or passed a list at once. `Use` and route registration can occur in either order.

```cpp
OI::Coro::TaskResult<int32_t> Verify(OI::Http::Context& stContext);
OI::Http::Middleware::Wrap AdminAudit();
OI::Http::Middleware::Wrap AdminAccess();

stServer.Use(OI::Http::Middleware::LogTrace());
stServer.Use("/v1", OI::Http::Middleware::Authenticate(Verify));
stServer.Use("/v1/admin", {AdminAudit(), AdminAccess()});
```

Prefixes match path segments. `/v1/` and `/v1` are equivalent and match `/v1` and its subpaths, but not `/v10`.

#### Authentication Order at Higher and Lower Levels

**Entry order**　For `GET /v1/admin/who`, the order is global → `/v1` parent group → `/v1/admin` child group → route middleware → business handler. Within a level, middleware executes in registration order. The next level is entered only when current middleware calls `fnNext(stContext)`, so child and route checks depend on preceding checks passing.

**Rejection and return**　If `/v1/admin` rejects the request, neither route middleware nor the business handler runs. The rejection response returns through entered levels in reverse order, so outermost tracing still records it. Matching groups authenticate even if the path does not exist. For example, `/v1/admin/missing` returns 401 without valid credentials and returns 404 only after authentication. [Group ordering and short-circuit regression](../tools/regression/web_coro.py#L110-L139)

**Identity at each level**　After the parent authenticates the login identity, a child that only checks administrator permission can use ordinary middleware to read `sIdentity` from the same `Context`. If the child registers another `Authenticate`, the framework saves the previous identity and calls that level's verifier with an empty identity.

- A successful verifier at this level must write a nonempty identity. The business handler and outer middleware on the way back both see the new identity.
- If this level rejects, returns success with an empty identity, or throws, the framework restores the previous identity first. Verifier exceptions propagate outward so outer `LogTrace` can record that identity and the 500 response. [Nested authentication and identity rollback regression](../tools/regression/web_coro.py#L142-L163)

#### Route Authentication, Login Locks, and Tracing

Before listening, ordinary route registration accepts a coroutine handler receiving `OI::Http::Context&` and a middleware list. The first list item is outermost; entry follows list order and return reverses it. The application implements the verifier below, writing a nonempty identity and returning `OI_OK` on success. The application must configure and start the Redis client.

```cpp
OI::Coro::TaskResult<int32_t> Verify(OI::Http::Context& stContext);
OI::Coro::Task HandleLogin(OI::Http::Context& stContext);

stServer.Register("POST", "/login", HandleLogin,
                  {OI::Http::Middleware::LogTrace(),
                   OI::Http::Middleware::Authenticate(Verify),
                   OI::Http::Middleware::LoginLock(
                       [](const OI::Http::Context& stContext) {
                           return "myservice:login:" + stContext.sIdentity;
                       },
                       30000)});
```

`Context` is borrowed per request and valid during the awaited callback. `stRequest` and `stReply` reference the current request and response, and tracing middleware generates `sTraceId`. A successful verifier fills `stContext.sIdentity`. Authentication should precede locks that depend on identity. If the verifier returns `OI_ERR_NOT_FOUND`, or returns `OI_OK` without an identity, the response is 401. Other non-`OI_OK` results return 503.

The login lock can accept a selector receiving `const Context&` and returning a complete Redis key per request as above, or a fixed string such as `Middleware::LoginLock("myservice:login:global", 30000)`. A fixed key makes accounts share one lock; identity-based keys give accounts separate locks. The second argument is a positive renewal interval in milliseconds, and the Redis lease lasts three times that interval. Applications must namespace keys to avoid collisions between services. An empty fixed key fails registration; an empty key returned by a selector produces 400.

Both login lock forms also accept `OI::Redis::RedisLockOptions`.

```cpp
OI::Redis::RedisLockOptions stOptions{
    .iRenewMilliseconds = 1000,
    .iLeaseMilliseconds = 10000,
    .iMaxHoldMilliseconds = 30000,
};
auto stLockMiddleware = OI::Http::Middleware::LoginLock("myservice:login:global", stOptions);
```

This configures a 1-second renewal interval, 10-second lease, and maximum 30-second hold after acquisition. An explicit lease must exceed the renewal interval. The deadline is determined from Redis server time at acquisition; acquisition and renewal use `SET NX PXAT` and `PEXPIREAT` to constrain expiration. A maximum hold of 0 means no total duration limit. Time spent waiting for acquisition is independent of these three values. If a handler coroutine yields for 60 seconds before resuming, the lock may have expired and been acquired by another request, so exclusivity cannot still be assumed. The hard limit cannot undo external side effects already performed.

Middleware uses the [Redis lease lock](cbaselib.en.md#redis-lease-lock). An existing lock returns 409; a Redis failure while acquiring returns 503. The lease renews automatically in the background while held. Renewal failure stops renewal and retains diagnostics. During network partitions or process pauses, business-critical writes must still validate on the data side or use fencing. A failed release or expired lease produces diagnostics while preserving the original business result rather than changing it to 503.

`LogTrace` sets `X-Trace-Id` and logs elapsed microseconds from entering the middleware to return of inner processing, excluding response transmission. When outermost, it also includes waits for inner authentication and locks. An optional `void(const Context&)` callback can read `iElapsedMicroseconds` and log it independently. The default logs trace ID, status, and elapsed time. It catches inner exceptions and produces 500. Do not log credentials or complete requests.

Streaming routes also pass through global and matching group middleware, but enter the handler and middleware only after the entire body has been received. They cannot authenticate before creating a sink or receiving the body. See the [to-do](../todo.md#流式上传前异步鉴权) for the capability and acceptance criteria.

`webserver` and `webclient` are separate processes. The server provides HTTP; the client supports HTTP and HTTPS. JSON uses JsonCpp. If the body is `rpcdata`, use its own `FromJson` / `ToJson`.

`webserver` uses the framework HTTP server, listening on `WebServer.ip` (default 127.0.0.1) and integer `WebServer.port` (default 18080). Its five routes are `GET /health`, which returns body `ok`; `GET /query`, which echoes the decoded query and returns 400 if `text` is missing; `POST /json`, which adds `ok` to a JSON object; `POST /rpcjson`, which runs all fields through `JsonAll`'s `FromJson` / `ToJson` and increments `gap`, returning 400 for invalid JSON; and `POST /bin`, which echoes the body unchanged. Framework poll receives requests and starts handler coroutines, returning responses on a connection in request order. Header and body limits are 64 KiB and 8 MiB respectively, with Content-Length and chunked request bodies supported. With optional `[WebRpc]` string settings `port`, `ip`, and `type` and integer `delay_ms`, `/query` first awaits a direct Hold RPC. With optional `[RedisClient]` string settings `port`, `ip`, `type`, and `timeout_ms`, it then awaits Redis PING. Upstream failure returns 502. This is an example HTTP service without HTTPS or production authentication and access control. `c` and `gap` are aliases. Fields such as `iPlain` use `[json]` without renaming. `iDefault`, `sDefault`, `vDefault`, `mDefault`, and `stDefault` have no `[json]` marker and participate by default because the structure is marked `json`; their keys remain field names. `iNumber` and `sText` inside `stDefault` likewise have no marker. `iSkip` and `stDefault.iSkip` are marked `[nojson]`, are omitted from JSON, and keep their old values on input even if those keys are supplied. The client checks all these cases.

The `webclient` cases for bodyless and interim responses live in the separate `test_http_bodyless.cpp`, dispatched by the same client entry point according to test configuration. The accompanying server fixture verifies persistent connection reuse and request ordering.

`webclient` uses the base library `OI::Http::Client`. `Start` launches `Run` with `StartTask`, and all nine requests use `co_await`. It first requests `/query` without parameters and checks 400, then requests `/health` with the same client and checks 200 and the body. Four GETs cover an ordinary path, existing query, trailing question mark, and trailing `&`; three POSTs cover JSON, rpcdata, and binary. Appending GET parameters preserves any existing query and uses `?` or `&` as needed; parameter names and values are URL-encoded. On completion the poll thread `Schedule`s the coroutine handle instead of calling `resume` in the callback. The default single-threaded module links `http_static`. Set `OI_WEBCLIENT_SINGLE_THREAD` to OFF to build a multithreaded client linking `http_m_static` and reading thread-pool configuration. Exit code 0 means all checks passed. From `deploy/bin`, run `webserver` first and, once it is listening, run `webclient`. Both read their own TOML files under the sibling `config` directory. `WebClient` optionally accepts `timeout_ms`, `reuse`, `https`, and `ca_file`, defaulting to 5000, true, false, and an empty string respectively. With `https` enabled, the client verifies the certificate chain and hostname. `ca_file` can specify a trusted CA file; an empty string uses OpenSSL default trust paths on Linux and the system certificate store on Windows. If the HTTP service is later replaced with Go or another language, keep this client and change only the address.

`host` accepts IPv4, IPv6 literals, or domain names. IPv6 literals may have brackets or omit them; the request `Host` header always uses brackets. A port is appended when HTTP is not on 80 or HTTPS is not on 443. Domains are resolved once by libuv's `uv_getaddrinfo` in its own thread pool; the callback returns to the poll thread and passes the result to `SessionManager` to connect without blocking poll. The final `Client` argument `bReuse` defaults to reuse. Requests reuse idle connections from a process-shared pool, concurrent requests use separate sessions, and the header is `Connection: keep-alive`. Passing `false` changes the header to `Connection: close`, actively closes after that response, and reconnects for the next request. A session is closed and the next request reconnects if the peer sends `Connection: close`, HTTP/1.0 lacks keep-alive, the peer disconnects before the message is complete, response parsing fails, or unconsumed bytes remain after the current response. Responses recognize `Content-Length`, `chunked`, and connection close as endings. When the server receives a client write half-close, a fully received request can still finish and send a response; an incomplete request closes the connection. When the client receives FIN, it marks the connection non-reusable before handling the received response. If FIN arrives after the connection is borrowed again, the affected request ends with a connection error and is not automatically retried. Timeout timers find request state through weak references and do not extend the lifetime of completed requests; late timeouts do not overwrite completed results.

When retaining a client object is unnecessary, `Client::GetUrl`, `Client::DeleteUrl`, `Client::PostUrl`, or `Client::SendUrl` can request a complete URL directly, with timeout and CA file set through `ClientOptions`. URL requests share a process-level HTTP session manager, and concurrent requests use separate sessions. HTTP, HTTPS, and different CA configurations do not share connections. Limits are counted by scheme, normalized host, and port; different CA configurations for the same target share the limit. Set `Request::bFreshConnection` when a single request needs a new connection. `[HttpClientPool] max_connections_per_server` defaults to 4; requests queue at the limit and their timeout includes queue time. `max_waiting_per_server` defaults to 1024 and `max_waiting_bytes_per_server` to 67108864, counting encoded headers and body. Setting either to 0 disables queuing; exceeding a limit returns `OI_ERR_BUSY`. `idle_timeout_ms` defaults to 60000, with idle connections reclaimed periodically at second granularity. New connections count toward the limit; at the limit an idle connection must be reclaimed before a new one can be created.

When HTTP DNS resolution produces multiple addresses, a failed connection may try the next address if the request has not yet been sent. Requests are not replayed automatically after sending. On receiving `Expect: 100-continue`, the server sends an interim response before receiving the body. Unknown expectations return 417.

`ipcserver` also links this client, with multithreaded modules linking `http_m_static`. When `[HttpProbe]` in `ipcserver.toml` specifies `host`, startup uses `StartTask` to send one GET and print `http probe ... status=... bytes=... title=...`. It is empty by default and should not be enabled during load tests.

## Field Naming and JSON Compatibility

Protocol fields use a type prefix plus UpperCamelCase name. See the project AGENTS.md for complete rules. The generator checks both text and XML protocols and reports nonconforming names without guessing business names.

Field names and JSON keys can differ. Once a structure is marked `json`, `0 [json count] int32_t iCount;` has C++ field `iCount` while JSON still uses `count`. Without `[json key]`, the JSON key is the field name. The XML equivalents are `<rpcdata name="Example" json="true">` and `<member name="iCount" type="int32_t" seq="0" json="count"/>`. JSON-participating names must not duplicate within a structure. Database column names must also be unique.

Only C++ field names change here. Field numbers, types, order, existing JSON keys, and configuration keys remain unchanged. Do not manually fix generated headers; rerun CMake after changing protocol sources.

JSON decoding accepts integer fields only from JSON integer tokens, rejecting decimals including `1.0`, out-of-range values, and negative values for unsigned types. Integer map keys must fully match decimal integers without whitespace, plus signs, trailing characters, or overflow. Generated `FromJson` preserves the original object on false. On success it updates supplied fields, leaves missing fields unchanged, and replaces containers as a whole. This guarantee covers ordinary validation failures and does not disguise allocation exceptions as false.

## Enums and Error Codes

Text protocols recognize `rpcdata`, `rpc`, `enum`, and `errordef`. `enum` and `errordef` generate ordinary C enums only and do not participate in serialization. All are written to `modules/include/rpc_enums.h` in namespace `OI::RpcData`, which `rpc_ids.h` already includes.

```text
enum UdpProbe {
    UDP_PROBE_PEER_ADDR = -1;
    UDP_PROBE_SESSIONS = -2;
}

errordef UdpError {
    UDP_ERR_REJECTED = 1001;
}
```

- Each entry is `NAME = value;` with an explicitly written value. Names use uppercase underscores, are unscoped, and must be unique across all `enum` and `errordef`. Values must be unique within an enum.
- `errordef` defines business error codes in 1..2147483647, with unique values across all `errordef`. Ordinary `enum` value rules are unchanged. Framework errors in `oi_errno.h` are negative and 0 means success. A handler can directly `co_return ::OI::RpcData::UDP_ERR_REJECTED;`, and client `RpcCall` receives that value unchanged.
- `rpcdata` fields cannot use enum types. Use fixed-width integers, usually `int32_t`, and use enum constants for comparisons and assignments.
- Only text protocols support these declarations, not XML protocols. Examples are `UdpProbe` and `UdpError` in `modules/protoconfig/rpc.proto`, covered by the `udp` regression.

During normal shutdown, HTTP server responses that have started sending share a five-second drain window. Connections not drained when the window expires are closed, without waiting for handlers that have not yet produced a response.

The HTTP server matches routes by registered method and path. HEAD must be registered separately. HEAD responses send no body. An ordinary body can determine Content-Length, while a streaming source is not read and is cancelled.
