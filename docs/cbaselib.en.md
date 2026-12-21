# Base Library

[简体中文](cbaselib.md) | English

`cbaselib` is built as two sets of static libraries. The multithreaded libraries are `base_m_static`, `net_m_static`, `proto_m_static`, `timer_m_static`, `logger_m_static`, `redis_m_static`, and `http_m_static`. The single-threaded libraries have the same names without `_m_` and are compiled with `_SINGLE_THREAD_` defined.

With `_SINGLE_THREAD_`, locking with `Mutex` and `SpinLock` is a no-op. In multithreaded builds, `Mutex` is a `std::recursive_mutex`.

## Integration

Each row covers one feature. The middle column links to integration instructions (mostly in Chinese) and the right column links directly to declarations. The corresponding pages mark caveats with **Note**.

| Feature | Integration | Interface |
| --- | --- | --- |
| Class diagram | [Framework class diagram](class-diagram.md) | Inheritance tree, composition and index |
| Project | [Project](cbaselib/project.md) | [`framework.cmake`](../framework.cmake#L1) |
| Process startup | [Process](cbaselib/process.md) | [`StartFramework`](../cbaselib/base/inc/oi_app.h#L17) |
| Coroutines | [Coroutines](cbaselib/coro.md) | [`StartTask`](../cbaselib/base/inc/oi_coro.h#L784) |
| Request and response | [RPC](cbaselib/rpc.md) | [`RpcCall`](../cbaselib/proto/inc/oi_rpc_coro.h#L617) |
| One-way messages | [One-way messages](cbaselib/notify.md) | [`Notify`](../cbaselib/proto/inc/oi_rpc_session_manager.h#L186) |
| UDP | [UDP](cbaselib/udp.md) | [`OpenPeer`](../cbaselib/net/inc/oi_session_manager.h#L167) |
| Redis | [Redis](cbaselib/redis.md) | [`RedisGet`](../cbaselib/redis/inc/oi_redis_string.h#L12) |
| Database | [Database](database.en.md) | Connection pools, parameter binding and transactions |
| HTTP client | [HTTP](cbaselib/http.md) | [`Client::Get`](../cbaselib/http/inc/oi_http.h#L84) |
| HTTP server | [HTTP middleware](module.en.md#http-middleware) | `ServerManager::Register` |
| WebSocket server | [WebSocket server](module.en.md#websocket-server) | `ServerManager::RegisterWebSocket` |
| Time | [Time](cbaselib/time.md) | [`AddTimer`](../cbaselib/timer/inc/oi_timer_manager.h#L132) |
| Service names | [Service registration](cbaselib/registry.md) | [`Lookup`](../cbaselib/proto/inc/oi_registry_client.h#L38) |
| Locks | [Locks](cbaselib/lock.md) | [`Mutex`](../cbaselib/base/inc/oi_lock.h#L188) |

## Directory

`base` contains common process components. `Bytes` is a binary buffer and `BytesStream` handles serialization. Integers and floating-point values on the wire are always little-endian regardless of host byte order. `Config` reads TOML. `ThreadPool` has one coroutine handle queue. Multithreaded workers only `resume` coroutines, while single-threaded builds use `PumpOnce` to advance coroutines and IO. Coroutine tasks, `WhenAll` and `yield` live in `OI::Coro` (`oi_coro.h`). RPC, Redis and HTTP reuse them without putting the coroutine runtime in protocol headers. Application code uses coroutines. `DECLARE_SINGLETON(T)` provides `T::GetInstance()`, returning a reference to the sole instance without adding a base class. `FilePath` checks whether a path exists and creates intermediate directories. Locks are in `oi_lock.h`. Project code uses `OI::Thread::Mutex`, `MutexGuard`, `SpinLock`, `SpinLockGuard` and `MutexCond`. `MutexCond::WaitUntil(Mutex&, steady_clock::time_point)` returns false at the deadline and takes no predicate, so callers must write a while loop. In single-threaded builds these locks and waits are no-ops, and `WaitUntil` immediately returns false.

`BytesStream` read limits can be nested and are restored by guards. Nested protocols and containers are decoded in the original stream without copying subpackets. On receipt, RPC decodes requests and responses on the IO thread subject to the frame limit. Encoding still uses appends and temporary buffers. Each independent frame has a logical decode budget. `BytesStream` defaults to 64 MiB. RPC sessions call `SetDecodeBudget` with max(64 MiB, 4 × frame limit). Nested containers and multiple fields share the accumulated budget, which is restored on read transaction rollback and reset for the next independent frame. A vector is charged for its element objects, a map estimates each node as its key and value objects plus four pointers, and string and Bytes payloads are charged separately. Spare container capacity, allocators and other memory are not accounted for precisely, so this is not an exact RSS hard limit.

`GetConfigAndAssert` asserts when reading fails, but still performs the read in builds with assertions disabled. `TryGetConfigAndReturnFalse` is only for functions returning `bool` and returns false on read failure. Functions returning error codes should use `TryGetConfig` and handle failure themselves. `ParseConfig` returns an error code. On parse failure it returns `OI_ERR_INVALID_ARGUMENT` and preserves the existing configuration.

`net` provides networking under `OI::Net`. `Poll` wraps the libuv event loop. Moving file IO to Linux io_uring and Windows IOCP is planned but not yet implemented. Sockets and files will share that completion queue, as described in [Async IO](async-io.md). `NetSocket`, `AcceptChannel`, `ConnectChannel` and `TcpChannel` handle listening, connecting and sending and receiving. `Session` and `SessionManager` manage a class of connections and read ip, port and type from component configuration. The ip may be IPv4, IPv6 or a domain name. Listeners accept literal addresses only. For a normal TCP client connecting to a domain, poll initiates resolution and selects just one IPv4 address if available, otherwise one IPv6 address. If that connection fails it does not try the other candidates. The result applies only to that connection and does not overwrite the configured domain, which is resolved again on reconnect. The HTTP client separately supports trying candidate addresses in sequence, which does not imply that generic TCP does so. `SendBytes` holds the manager lock only while looking up the session table and copies data outside it under the session lock. Sessions are reference-counted. When a channel is destroyed, its session's channel pointer is disconnected before the reference is released. Socket creation, address binding and listener startup failures return `OI_ERR_SOCKET`, `OI_ERR_BIND` and `OI_ERR_LISTEN` respectively, with the original system reason retained in logs. TCP listeners enable `SO_REUSEADDR` before `bind` on Linux and use `SO_EXCLUSIVEADDRUSE` on Windows to prevent another listener on an overlapping address from taking the port. Old connections may remain in `TIME_WAIT` after process exit. Actual restart behavior depends on the platform regression results. Outbound clients do not call `bind`. See [Service registration](registry.en.md) for service-name address discovery. The `registry` process manages the table stored in Redis, and applications connect only to registry. When configuration contains `<component>.service`, `SessionManager::Init` queries registry first and falls back to the ip/port in the same section if the lookup fails. A listener registers after `StartServer` succeeds. `RegistryClient` reports online heartbeats from its singleton second update `OnSecondUpdate`. Namespaces are separated by the registry's `[Registry] project/env`.

`type = "udp"` components use `UDP_Channel`. Both `StartServer` and `StartClient` only bind the local port. The bound channel is the only channel reading datagrams, and there are no sessions yet. `co_await StartClient()` can wait for the bind result. Each peer address gets a session and sending channel. Each channel owns an independent descriptor duplicated from the bound socket and uses the same source port. Business sends select the peer by sid. Sessions are cloned with `CloneSession`, and application code uses `Session` and RPC as usual without handling raw packets. Port `"0"` lets the system allocate a port, and `LocalPort()` returns the actual port. Startup does not implicitly select a remote endpoint. To send proactively, explicitly specify one with `OpenPeer(ip, port, sid)`, which writes the session ID, returns `OI_OK` on success, and leaves the output unchanged on failure. Reopening the same address returns the same session. Only literal IPv4/IPv6 addresses are accepted. `GetPeerAddr(sid, addr)` retrieves the peer address and can be called in the new session's `OnAddSession` callback. Sends are queued by sid, and success means accepted into the queue. Adjacent complete RPC/Notify frames may be combined automatically with a target size of 1200 bytes. A single frame larger than the target is still sent separately. Raw data is sent separately each time even if it resembles a frame. The port manages peers in a peer-to-channel hash table and iterates channels with queued packets. Each peer has its own queue. On `EAGAIN`, the head remains queued and is retried when writable. Payloads over 65507 bytes for IPv4 or 65527 bytes for IPv6, a busy queue, or an invalid sid are rejected immediately. A hard local send error after enqueue drops the datagram without automatic retry or an `OnBytesSend` callback. Activity time is refreshed only when `sendto` accepts the entire datagram. Enqueue success does not mean the peer received it. Incoming datagrams are parsed as complete frames. A malformed datagram alone is dropped, without disconnecting the session or starting a partial-packet timer. The manager checks session activity against `idle_timeout_ms` (default 60000). A session with no receives or sends during that interval is closed and receives `OnDelSession`. Unsent queued packets are dropped with the session, so successful enqueue does not guarantee delivery. A later packet or `OpenPeer` creates a new session. UDP binding does not enable `SO_REUSEADDR`, so two processes cannot claim the same port. On Windows, `WSAECONNRESET` caused by ICMP port unreachable is disabled. UDP ports are not registered with registry.

`proto` provides the project's protocol under `OI::Rpc`. `Protocol` is the protocol base class, and `Rpc` handles remote calls. `oi_rpc_coro.h` provides coroutine tasks and RPC waiting. `ProtoClientManager` connects to one server and buffers calls only until the first connection. Use `ProtoMultiClientManager` to maintain one connection to each of multiple servers with the same name. See “One connection per instance” in [Service registration](registry.en.md#one-connection-per-instance). Stateless calls by service name use the process-wide `RouteManager` with `Call`, `CallAll`, `CallMany` and their corresponding `Notify` operations. Outbound connection state (connecting, buffering, resending and reconnecting) lives in `PeerConnection` in `oi_rpc_peer.h`, shared by the multi-connection client and route connection pool. Both buffer after disconnection and resend after reconnecting. Received packets go to `RpcCallManager::Deliver` by protocol number. Requests are decoded on the poll thread before starting the handler coroutine. Responses are decoded in `FinishSlot` before waking the waiter. Requests use the receiving manager's `FindRpcHandler` to look up its own handler table instead of cloning a stub by protocol number. `EncodePbFrame` builds frames and sessions split incoming frames directly. `proto_tool` is a Python generator run by CMake from `.proto` text. Protocol decoding currently generates macro field tables for cheaper compilation. A faster `switch` costs more to compile and users choose for themselves. See [Field dispatch](pb-dispatch.md) for measurements.

`timer` is a hierarchical timing wheel under `OI::Timer`. See [Timers](timer.en.md). Application durations are `MS`, constructed using `Milliseconds`, `Seconds`, `Minutes`, `Hours` and `Days`.

`logger` is a logging client under `OI::Log`. In business processes, `[Log] mode` defaults to `remote` and can also be explicitly set to `mode = "remote"`, retaining the behavior of sending to `logd`. `min_level` defaults to `debug` and accepts `debug`, `info`, `warning` or `error`, case-insensitively. The TRACE enum for older callers and the `min_level = "TRACE"` setting both act as debug. Messages below the threshold are not formatted, queued or sent remotely.

A log macro with one argument interprets it as stream insertion, allowing a complete line to be composed inside the parentheses. The call returns the enqueue status. `%`, `%%` and `%s` in bare strings remain literal. `std::string`, an existing `std::ostringstream` and custom types supporting `std::ostream` insertion can also be used directly. Two or more arguments retain printf formatting.

```cpp
int32_t iCode = LOG_DEBUG("id=" << id << " value=" << customValue);
LOG_INFO("progress 100% %% %s");
LOG_INFO(sMessage);       // std::string
LOG_INFO(existingStream); // std::ostringstream
LOG_INFO(std::hex << std::setw(4) << id);
LOG_INFO("id=%d", id);   // Multi-argument printf formatting
```

`customValue` can be printed by defining `std::ostream& operator<<(std::ostream&, const Type&)` for its type. When filtered by level, the entire single-argument expression is not evaluated. If stream insertion throws, no partial line is emitted.

Example configuration for in-process asynchronous logging without `logd` (add to the business process TOML configuration):

```toml
[Log]
mode = "local"
root_path = "./logs" # Optional, defaults to the current working directory
min_level = "warning" # Keep warning and error; defaults to debug
```

Local mode appends accepted logs to `root_path/local.log.txt` in acceptance order and does not write copies to stdout while running. The queue is bounded and returns `OI_ERR_BUSY` when full. Disk failures are exposed and callers should check the result. Normal shutdown drains the queue, flushes and closes the file, but does not guarantee durability on unexpected power loss. `OI_OK` means accepted, not written to disk.

In remote mode, when there is no active session, `SendLog` puts the complete frame in a pending queue limited to the smaller of 4 MiB and the send queue limit. If it does not fit, it returns `OI_ERR_BUSY` and the caller decides whether to retry. With an active session it returns the send interface result and does not automatically fall back to the pending queue on failure. `OI_OK` means accepted at present and does not guarantee receipt or persistence by the peer. The formatted logging entry point still writes to stdout in remote mode. Ignoring a nonzero return can leave a log missing from the file. The `logd` server itself is in `cbaselib/logd`.

Remote logs are written directly by logd under its `[Log] root_path`, without date subdirectories. The four levels use `debug_YYYY-MM-DD.log.txt`, `info_YYYY-MM-DD.log.txt`, `warning_YYYY-MM-DD.log.txt` and `error_YYYY-MM-DD.log.txt`. The date uses the log server's local time. For example, with `root_path = "../logs"`, info logs for January 2, 2024 go to `../logs/info_2024-01-02.log.txt`. A new date switches to a new file. Restarting on the same day appends to the existing file and preserves its contents.

The logd `[Log] max_pending_bytes` defaults to 64 MiB and is shared by all levels. It includes queued batches, batches being written and not yet flushed with fflush, and timestamp prefixes. When full, it retains the complete input frame and pauses reading that connection. The write thread resumes it through poll after completing writes. Complete frames already read are drained even after the connection closes. Normal process shutdown first drains waiting sessions and then joins the write thread. `OI_ERR_BUSY` from logd's own logging means it cannot accept the message now, though it has still been written to stdout under the existing rules. Poll must not block waiting for disk. This limit excludes receive buffers, kernel buffers and allocator overhead and is not an RSS limit.

`python3 tools/run_regressions.py --case log-backpressure` uses the existing TestLog to send 64 MiB and delays the logd disk writer using a temporary LD_PRELOAD on Linux or a test hook on Windows. It checks every written message and line count, actual bytes, that peak queued bytes stay within the limit, that a pause occurs and pending eventually reaches zero. The ordinary logging case still verifies 1 GiB throughput. All test lines have identical bodies, so these assertions cannot prove per-message FIFO or rule out loss and duplication canceling each other out. TestLog calls `SendLog` directly and does not assert each return code or stdout from the formatted entry point. Individual accepted and rejected logs at disconnection and persistence after recovery still need separate verification. The full `--case all` includes the slow-disk case and must run in both client/server threading modes.

The targeted `python3 tools/run_regressions.py --case log-contract` case stops a real logd, observes client disconnection, and uses TestLog to send numbered logs one by one through the formatted entry point until the 4096-byte pending limit returns `OI_ERR_BUSY`. It then restarts logd and checks all call return codes, the accepted and rejected numbers in stdout, and that the final file contains each accepted number once in order, no rejected numbers, and the final post-recovery log once. It does not cover the race where sending on an active session fails and does not guarantee delivery of accepted logs after arbitrary power loss or disconnection.

`redis` is a client for `redisserver` under `OI::Redis`. Its wire format is RESP and does not use proto. Commands on one connection are matched to replies in send order. A timed-out command remains in the queue to claim its own reply and avoid mismatching later responses. If all in-flight entries have timed out, the session closes when the queue is full. Otherwise it waits another timeout period from the oldest head entry's deadline and closes if there is still no reply. Closing clears the matching entries and reconnects without automatically replaying commands. The timeout is in milliseconds, comes from `RedisClient.timeout_ms`, and is scanned by a 200 ms periodic timer. Whichever occurs first takes effect. `RedisResult.iStatus` distinguishes Ok, Timeout, Disconnected, InvalidArgument, SendFailed, ServerError, ProtocolError and Busy. `bTimeout` is true only for an actual timeout. Error replies remain in the shared `pReply`, and `if (result)` is true only for Ok.

### Redis lease lock

The application configures and starts the Redis client itself. After including `oi_redis_lock.h`, it can attempt to acquire a lock once.

```cpp
OI::Redis::RedisLock stLock("myservice:login:user-id", 10000);
int32_t iRet = co_await stLock.TryAcquire();
if (iRet != OI_OK)
{
    co_return iRet;
}

// Check the last known lease state before a critical operation.
int32_t iLeaseStatus = stLock.LeaseStatus();
if (iLeaseStatus != OI_OK)
{
    // Stop protected operations and still attempt to release.
}

// Wait explicitly when the deletion result matters; destruction also attempts release asynchronously.
int32_t iRelease = co_await stLock.Release();
if (iRelease != OI_OK)
{
    // Log the release failure; the caller decides whether it affects the business result.
}
```

The convenience constructor takes a complete key and a positive renewal interval in milliseconds. The Redis lease defaults to three times that interval, with no total hold-time limit. The interval must not exceed `INT32_MAX / 3`. The application namespaces the key. `TryAcquire()` takes a `uint32_t` wait time in milliseconds. The default 0 attempts only once and returns `OI_ERR_EXIST` if occupied. A positive value across the full `uint32_t` range means a bounded wait, retrying only after confirmed contention and returning `OI_ERR_TIMEOUT` on expiry. An empty key or invalid interval returns `OI_ERR_INVALID_ARGUMENT`. The acquisition status comes directly from `co_await`.

A configuration object can independently specify the renewal interval, each lease duration and maximum hold time in milliseconds.

```cpp
OI::Redis::RedisLockOptions stOptions{
    .iRenewMilliseconds = 1000,
    .iLeaseMilliseconds = 10000,
    .iMaxHoldMilliseconds = 30000,
};
OI::Redis::RedisLock stLock("myservice:login:user-id", stOptions);
int32_t iRet = co_await stLock.TryAcquire(60000);
```

This waits up to 60 seconds to acquire the lock, then renews every second with a 10-second lease and a maximum hold of 30 seconds. An explicit lease must exceed the renewal interval and not exceed `INT32_MAX`. A lease of 0 uses three times the renewal interval. A maximum hold of 0 imposes no total limit. When nonzero, Redis server time at acquisition determines the absolute deadline. Acquisition wait, lease duration and maximum hold are independent. If the holding coroutine calls `co_await OI::Coro::yield(60000)`, it must check `LeaseStatus()` on waking and cannot assume the lock remains valid. Another request may have acquired it after the hard limit.

This is a single-Redis lease. Without a hard limit, acquisition uses `SET NX PX`, and a background operation checks the owner token before `PEXPIRE`. With a hard limit, the acquisition script calculates the deadline using Redis server time and uses `SET NX PXAT`. The renewal script checks the token before `PEXPIREAT`, with an expiry no later than that deadline. A renewal failure stops further renewals and retains the error. `LeaseStatus()` reports the most recent locally known state, including a locally determined timeout or renewal failure. It is not a live Redis query. Release compares the random owner token before deletion. An expired, released or taken-over lock returns `OI_ERR_NOT_FOUND` and does not delete another owner's lock.

When explicit `Release()` or object destruction cancels a pending acquisition, the waiter is woken only once. If the successful acquisition reply arrives late, a compensating release uses the original request token.

The lock object is noncopyable. A single lock can live on the stack; use `std::shared_ptr<RedisLock>` to share it. Destruction of the last business reference immediately removes the manager registration and marks it finished. The next tick submits asynchronous compare-and-delete without waiting for the result. Entries already on the timing wheel retain only the lease ID and do not start renewal if registration is gone. In-flight renewal responses also check the cancellation flag. Renewal is scheduled per lease, with only one submitted when due and the next scheduled only on success. The manager does not scan the whole table. Deletion cannot be guaranteed if shutdown or cleanup prevents submission, so TTL eventually clears the lease. Explicitly `co_await Release()` when the deletion reply is needed. In single-threaded mode coroutine creation obeys the poll-thread restriction; the object may be destroyed on another thread.

During a network partition, process pause or failover, a status check cannot prove ownership at the instant an operation executes. Critical writes still need data-side validation or fencing. A command may already have executed when a network timeout or disconnect occurs. The client does not replay it automatically, so the caller must handle uncertain results using business idempotency and lease expiry.

`Release()` compares and deletes only this owner's token and cannot delete another owner's lock. Expiry or invalidation of lock authorization also cannot revoke external side effects already performed.

Include `oi_redis_cmd.h` for standard commands, or `oi_redis.h` for the native client alone. The two entry points do not include each other cyclically. Common commands no longer return hiredis replies. For example, use `int32_t iRet = co_await RedisGet("key", stOutput)` and `co_await RedisSet("key", stValue)`. A `std::string` output receives the binary string directly, while rpcdata is deserialized according to its template type. Writing rpcdata uses its existing binary serialization without an additional header. Readers and writers must agree on the data type; bytes cannot automatically identify the protocol type. Keys and hash fields are `std::string` and support embedded NULs. A nonzero status leaves the original output unchanged, and arrays and dictionaries are committed only after the entire decode succeeds. Allocation failures and other C++ exceptions thrown by custom rpcdata may still propagate. Final move assignment of a custom output type should not throw. Transactional rollback is not promised for arbitrary throwing assignments.

Error codes are uniformly `int32_t`. Zero means success. Connection, timeout and capacity failures use `OI_ERR_CONNECT / TIMEOUT / BUSY`. A missing scalar returns `OI_ERR_NOT_FOUND`, while an empty string or collection is still successful. A wrong key type returns `OI_ERR_REDIS_WRONGTYPE`, other server errors `OI_ERR_REDIS`, an invalid reply shape `OI_ERR_PROTOCOL`, damaged rpcdata `OI_ERR_DECODE`, and serialization failure `OI_ERR_ENCODE`. Counts, ranks and scores returned by Redis are obtained through output parameters and are not error codes. TTL values -1/-2 are successful data with the usual Redis meanings.

Commands cover five data structures. Include `oi_redis_cmd.h` for all, or include `oi_redis_string.h`, `oi_redis_hash.h`, `oi_redis_list.h`, `oi_redis_set.h` and `oi_redis_zset.h` as needed. All names below have a `Redis` prefix; synchronous versions add `Sync`. They return a uniform status code and provide native data through output parameters.

- key/string: Get, Set (optional millisecond TTL), SetNx, GetSet, GetDel, GetEx, GetPersist, Append, StrLen, GetRange, SetRange, Incr, Decr, IncrBy, DecrBy, IncrByFloat; Del, Unlink, Exists, Type, Ttl, PTtl, Expire, ExpireAt, PExpireAt, Persist.
- hash: HSet (one field or map), HSetNx, HGet, HMGet, HGetAll, HDel (one field or array of fields), HExists, HLen, HStrLen, HKeys, HVals, HIncrBy, HIncrByFloat, HScan.
- list: LPush, RPush, LPushX, RPushX (one element or array), LPop, RPop (one element or specified count), LRange, LIndex, LPos, LInsertBefore, LInsertAfter, LRem, LSet, LTrim, LLen.
- set: SAdd, SRem (one member or array of members), SIsMember, SMIsMember, SMembers, SCard, SPop, SRandMember (one member or specified count), SScan.
- zset: ZAdd (one member or array with scores), ZAddNx, ZAddXx, ZAddChanged, ZRem (one member or array), ZScore, ZMScore, ZIncrBy, ZRank, ZRevRank, ZCard, ZCount, ZLexCount; ZRange, ZRevRange, ZRangeByScore, ZRevRangeByScore and their WithScores versions; ZRangeByLex, ZRevRangeByLex, ZRemRangeByRank, ZRemRangeByScore, ZRemRangeByLex, ZPopMin, ZPopMax, ZScan.

Range queries retain Redis semantics. Indices may be negative. Score bounds are strings such as `"-inf"`, `"+inf"` and `"(10"`, while lexicographic bounds use `"-"`, `"+"`, `"[abc"` and `"(abc"`. Reverse score and lexicographic queries take maximum then minimum, the opposite of forward queries. Lexicographic queries require compared members to have equal scores. Score and lexicographic ranges accept offset and count (default 0 and -1, meaning all). Page large results. Partial string updates accept only string and do not modify fragments of rpcdata binary content.

Ordinary list and set results are `vector<string>` or `vector<rpcdata>`. A full hash is `map<string, T>`. Results with scores are `vector<RedisScored<T>>`, with `stMember` and `dScore` members. SMIsMember returns `vector<int64_t>` (each 0/1), consistent with native integer replies. `vector<bool>` is a standard library specialization with proxy references and is rejected directly by `static_assert` in template decoding. `int64_t` is used because Redis integer replies are 64-bit and share decoding with integer arrays such as Lua results. `int32_t` can hold 0/1, but values outside 32 bits are rejected as protocol errors rather than truncated. HMGet returns `vector<optional<T>>` and ZMScore returns `vector<optional<double>>`. Missing elements are empty optionals that preserve request positions rather than failing the entire batch. Multi-element input for one key cannot be empty; empty input returns `OI_ERR_INVALID_ARGUMENT`.

HScan, SScan and ZScan return `RedisScanPage<T>`. `iCursor` is the next scan cursor and `stValues` is respectively a map, vector or scored vector. Start at cursor 0 and continue until the returned cursor is 0. An empty intermediate page does not mean completion, COUNT is a hint rather than a page-size guarantee, and elements may be returned more than once. Callers deduplicate as needed. Scans are not snapshots during concurrent updates. MATCH uses raw Redis glob matching; binary rpcdata members generally use the default `"*"`.

ZAdd succeeds when updating an existing member. Its default count is the number of new members, and 0 is not failure. ZAddChanged corresponds to CH and includes members whose scores actually changed. The bool output of SetNx/HSetNx says whether a write occurred. LInsert succeeds with output -1 when the pivot is missing. LPushX/RPushX output 0 for a missing list. SPop returns NOT_FOUND for an empty set when returning one element and an empty array in the count version. LPop/RPop with a count still return NOT_FOUND for a missing key according to Redis nil. Negative SRandMember count permits repeated sampling. Expire takes a duration with units, for example `RedisExpire("key", OI::Timer::Seconds(60), iChanged)`. ExpireAt uses Unix seconds and PExpireAt uses Unix milliseconds.

Command semantics follow official Redis documentation for [HMGET](https://redis.io/docs/latest/commands/hmget/), [HSCAN](https://redis.io/docs/latest/commands/hscan/), [ZRANGEBYSCORE](https://redis.io/docs/latest/commands/zrangebyscore/) and [ZPOPMIN](https://redis.io/docs/latest/commands/zpopmin/). New interfaces such as GetEx/GetDel/LPos/SMIsMember/ZMScore require server support for the corresponding commands. Unknown commands remain server errors, with no implicit fallback or replay.

**Single-key interface constraint**

- Common Redis commands expose explicit single-key interfaces using std::string keys. Values support string and rpcdata, serialized and deserialized by template, with uniform int32_t error codes.
- Implicit multi-key queries, automatic merging into MGET/MSET and hidden cross-key operations are forbidden. Standard interfaces need not offer multi-key operations. Do not assume different Redis Cluster keys share a slot.
- PING, Lua and special commands that require multiple keys use native CallRedis. The caller explicitly supplies commands and arguments and handles cluster constraints.
- See the mandatory constraints in [Coroutines](coroutine.en.md#mandatory-constraints) for `co_await` with output references and 0/1 array types.

Standard interfaces operate strictly on one key. HGetAll, SMembers and range queries access multiple elements of the same key. There is no MGET/MSET, batch DEL or implicit cross-key merging. Cluster multi-key operations must be explicitly specified through the native interface by the caller, who must handle same-slot requirements. The current redisserver remains the existing proxy and does not gain Redis Cluster MOVED/ASK automatic routing from this.

PING, Lua and special options use native `CallRedis({"PING"})` / `CallRedisSync(...)`. Without an output parameter they return the shared hiredis reply `RedisResult`, whose `GetRet()` supplies the uniform error code, with the raw reply/error text available as needed. For typed results, use `co_await CallRedis({"PING"}, sPong)` or `co_await CallRedis({"EVAL", "return 42", "0"}, iNumber)` directly; the synchronous equivalent is `CallRedisSync(args, output)`. These also return int32_t and support string, integer, bool, double, array and rpcdata outputs. A binary rpcdata string returned by Lua is decoded directly as the specified template type. Lua false/nil is null in RESP and returns NOT_FOUND instead of being silently converted to bool false. Bool output accepts only integers 0/1. Native commands do not automatically merge or rewrite key arguments.

Wait for and check dependent commands in separate statements. Do not put multiple `co_await` operations and reads/writes of the same output variable into one `&&` / `||` expression. In current GCC13 regression tests, that compound form produces incorrect intermediate result checks. Separate steps retain each return code and result check and help identify the failing command.

Application code uses output parameters directly without parsing hiredis types.

```cpp
OI::RpcData::RegInstance stInstance;
const int32_t iRet = co_await OI::Redis::RedisGet("service:one", stInstance);
if (iRet != OI_OK)
{
    co_return iRet;
}
// stInstance has been deserialized as its rpcdata type and is ready to use.

std::vector<OI::Redis::RedisScored<std::string>> vTop;
const int32_t iRangeRet = co_await OI::Redis::RedisZRevRangeWithScores("rank:one", 0, 9, vTop);
if (iRangeRet != OI_OK)
{
    co_return iRangeRet;
}
// Each stMember is a member and dScore is its score; outputs belong to this coroutine frame.
```

Native RedisCall can still be awaited only once. Reuse throws logic_error before sending. Standard commands return `TaskResult<int32_t>`, which supports shared waiting while executing the command only once. Inputs are copied or serialized before the call returns. The output object must live until the task finishes. A task copy does not own the output object, which must not be destroyed before completion or shared by different simultaneous requests.

`RedisClient.max_pending` defaults to 65536 and includes matching entries that have timed out but not yet received a reply. It returns Busy when full. When all in-flight entries have timed out and the queue is full, the scan closes the session, releases the matching entries and reconnects. Requests may fail during reconnection. Writes are not automatically retried or replayed. A timeout does not mean a command did not execute, so applications cannot unconditionally retry writes such as INCR or LPUSH.

Semantics follow [GET](https://redis.io/docs/latest/commands/get/), [ZADD](https://redis.io/docs/latest/commands/zadd/) and [ZRANGE](https://redis.io/docs/latest/commands/zrange/).

Shared upstream connections do not support commands that change connection state (database selection, authentication, transactions, subscriptions, CLIENT, etc.). On receiving one, the proxy logs an error and closes that downstream connection to avoid mismatching a local error reply with in-flight replies. Blocking commands still block other sessions sharing the upstream, so deploy such calls separately in production. Synchronous Redis calls in poll callbacks throw `std::logic_error` in both threading modes. Use coroutine interfaces there.

`http` is an HTTP/1.1 client under `OI::Http`, with HTTPS enabled using `TlsOptions` and certificate chain and hostname verification. The outer interface is `Client`'s `Get` / `Post`. Connections use `SessionManager`. `TCP_Channel` handles bytes, HTTPS is decrypted by `TlsSession`, and `HttpSession::OnPlaintext` parses HTTP. By default `Client` reuses idle keep-alive connections from a process-wide pool, with separate sessions for concurrent requests. Passing `false` for constructor argument `bReuse` writes `Connection: close` for each request and closes after the response. The session closes when the peer requests closure, disconnects mid-packet, parsing fails, or unconsumed bytes follow the current response. The next request reconnects. After `co_await`, the poll thread receives the response and `Schedule` returns the coroutine handle, without `resume` in the callback or sleeping a thread. Query encoding leaves ASCII letters, digits and `-_.!~*'()` unchanged and percent-encodes other bytes with uppercase hexadecimal. The body is sent unchanged according to `Content-Length`. Single-threaded modules link `http_static`, multithreaded modules link `http_m_static`. The server also lives in `OI::Http`, receiving requests via a session manager and starting handler coroutines.

`port` contains platform socket differences. `port/win` supplies compatibility headers for MSVC.

`3rd` contains third-party code built with the project: `cpptoml`, `libuv`, `hiredis`, `jsoncpp` and `wslay`. `webserver` listens through the base library HTTP server and uses Wslay for WebSocket frames. JSON uses only JsonCpp. The Windows event loop uses libuv's implementation.

`include` contains aggregate headers for business code: `oi_header.h`, `oi_base.h` and `oi_net.h`.

### Container binary format

Each PB field has one `uint32 index + uint32 bytesize + payload`, with integers and lengths in little-endian. A `vector` payload consists of `uint32 count` followed by streamed elements. A `map` payload consists of `uint32 count` followed by streamed key/value pairs. Nested containers recursively use the same format. Scalars are fixed-width, while streamed string and Bytes retain their original length prefixes. Streamed rpcdata uses a `uint32` byte length followed by the complete object. An rpcdata in a PB field still uses the field's own length without an additional streamed length. An empty container still has a field with count 0.

Container decoding first checks count against remaining bytes, then decodes entries into a temporary container and replaces the output on success. Extra bytes within a field, truncation and duplicate map keys are rejected. Generated rpcdata uses a static field table sorted by field number. Captureless callbacks in the table read members, and a local array records seen fields for each decode. Structures share the underlying decoding loop without a generated per-structure switch. Duplicate known fields are rejected, while out-of-order and unknown fields are allowed. Old and new container formats are incompatible and both communication endpoints must upgrade together. Persisted old container blobs must be read with the old version and migrated to the new format, not passed directly to the new decoder.

## Process startup order

See the [sequence diagrams](sequence-diagram/README.md). Generated `main` follows this order.

1. `OI::Base::StartFramework(defaultConfigPath, argc, argv)` reads configuration and initializes log output, the thread pool, timers and poll. It returns the actual failure status. Configuration parsing, thread pool, timer and poll failures report the config path, error code and stage to stderr (`parse config`, `thread pool`, `timer manager`, or `poll`). For thread pool and timer failures, check `[ThreadPool] threadcount` and `[Timer]` respectively.
2. The `RunFramework(fnInit)` initialization callback calls `OI::Log::Init`, then the generated `ModuleComponents::Start`. Components declaring received protocols call generated `RegisterProtocols()` after initialization. Servers call `StartServer()` and generated clients call `Start()`. Handwritten direct clients can use `StartClient()`.
3. A nonzero callback result stops and joins poll and is returned unchanged. An exception is logged, poll is stopped, and `OI_ERR_FAIL` is returned. Only success enters the main loop.

When starting components manually, register protocols after initialization and before listening or connecting. If exiting after `StartFramework` succeeds but before entering `RunFramework`, call `StopFramework()` first. The no-argument `RunFramework()` is for callers that have completed initialization.

`logd` does not call `OI::Log::Init` or connect to itself as a logging client. It calls `OI::Log::InitLocal` after `LogManager::Init` and writes its own logs directly to local files.

`[ThreadPool] threadcount` is the number of multithreaded workers and must be configured greater than 0, otherwise `ThreadPool::Init` returns `OI_ERR_INVALID_ARGUMENT`. The old keys `normal`, `urgent`, `queue` and `max_task_count` are no longer read. The thread pool has no task queue, only one coroutine handle queue.

## Send buffer limits and synchronous waiting

Normal TCP/RPC component sections support `max_receive_buffer_bytes`, defaulting to 67108872 bytes (64 MiB + 8), limiting unparsed input per session. For RPC this includes the 8-byte frame header. The default is relaxed for trusted internal peers. Entrances exposed to external connections such as game clients should tighten the component setting, for example `max_receive_buffer_bytes = 1048576`, which automatically sets the body limit to 8 bytes less (1048568). TCP initially allocates 4096 bytes (4 KiB) for reading, then grows as needed up to the receive limit rather than preallocating the whole limit at connection time. RPC components also support session-level `max_frame_bytes` (body limit, default 67108864 bytes or 64 MiB, or receive limit minus 8 when unset) and `incomplete_frame_timeout_ms` (default 10000). The receive limit must be at least the body limit plus the 8-byte frame header. These settings must pass initialization validation. Both server requests and client responses are checked, and a header declaring an oversized frame disconnects immediately. Timing of a partial frame starts when first seen; trickling data does not extend it. A complete frame cancels the timer and an idle connection starts none. These limits are independent of the `[Rpc]` execution quota for received requests and the per-frame logical decode budget (max(64 MiB, 4 × frame limit)); they are not a process RSS limit.

HTTP has separate limits. The client uses `kMaxHeader + kMaxBody` (64 KiB headers plus 8 MiB body), independent of ordinary TCP/RPC receive defaults. The existing 8 MiB buffered body limit remains, and the server retains its own header/body limits. Streaming bodies are handled separately by their interface. See [HTTP](cbaselib/http.md).

Redis timeout scanning runs directly on poll's 200 ms periodic timer, so synchronous calls on workers do not block it. Timed-out entries remain until their replies or disconnection to prevent response mismatches. Once all have timed out, the session closes when full or after an additional timeout period from the oldest head, preventing permanent exhaustion. `--case redis-queue-timeout` retests through the existing TestRedis `[Regression] redis_queue_timeout` switch. `--case rpc-ingress` injects oversized declarations, partial frames, trickles and valid boundary fragments, then runs the existing echo load. Both are included in `--case all`.

Network component sections can configure `max_send_queue_bytes`, default 67108864 (64 MiB) per connection, and the value must be positive. The count includes bytes in sessions and channels not yet handed to the OS. Moving buffers does not restore capacity; actual writes do. It is not a process RSS limit and excludes kernel buffers. A single message larger than the limit is also rejected, so adjust it for business message sizes.

`SendBytes` returns `OI_ERR_CONNECT` when the connection is closed or `OI_ERR_BUSY` when capacity is insufficient, without appending a partial message. Client RPC completes its wait on send failure. Logging callers can yield and retry, but the framework does not automatically replay writes. Server RPC, Redis and the registry close a connection if a reply cannot be queued, avoiding silent reply loss or RESP mismatches. Session closure is published atomically, while buffers remain protected by the framework Mutex, which is a no-op in single-threaded mode.

`CallRedisSync`, `RegistryClient::Lookup`, `PullSync` and `Publish` cannot be called from poll callbacks, including timers, and are suitable for startup. Use the `co_await` Redis version at runtime. `Lookup`, `PullSync` and `Publish` throw `logic_error` in a poll callback if real waiting is required (`[Registry]` is configured). Runtime routing reads the local `Snapshot` cache. Registration, heartbeats and full pulls run in the `RegistryClient` singleton's `OnSecondUpdate` coroutine once per second, skipping an update if the previous one is unfinished. A `Snapshot` miss does not pull immediately but waits for the next second update. A route cache miss waits at most min(remaining budget, 3000ms). `CallRedisSync` throws `logic_error` in poll callbacks in both threading modes. Calling these synchronous APIs directly from a coroutine occupies a worker in multithreaded mode. In single-threaded mode `CallRedisSync` scans timeouts once and then runs `PumpOnce` in the current coroutine, allowing other coroutines and IO to run while waiting. The registry APIs only run `PollWait(1)` in single-threaded mode and do not run the coroutine queue. This is recommended only for tests or special cases.

The HTTP client ignores interim 1xx responses and continues reading the final response (at most 16; 101 upgrades are unsupported). 204/304 complete after headers without waiting for EOF. Length fields must be complete decimal numbers. Duplicate Content-Length, even identical values, simultaneous Transfer-Encoding and Content-Length, unsupported transfer encodings, malformed chunk lengths and data delimiters are protocol failures. Chunked encoding supports extensions and trailers.

Client connection and service address switching run on the poll thread. Calling `StartClient()` starts a nonblocking connection and returns an awaitable. Ignoring it starts asynchronously; `co_await StartClient()` waits for the result (`OI_OK` on success, or the corresponding error on failure, address change or stopping the entry point). There is no synchronous boolean switch. An existing connection succeeds, and concurrent calls while connecting share the same generation. Late success or failure from an older generation cannot change current state. Waiting does not occupy a thread, and the manager must outlive network operations.

Redis enqueueing, sending, parsing and disconnection handling all occur on the poll thread. Wait entries and actual sends use the same sid, and received data must include sid so old-session data can be discarded. A new connection ends old waits before recreating the parser. One Redis timeout does not immediately reset the connection; after all in-flight entries time out the session closes under the conditions above. Registry discovery uses standard RPC, matching replies by both call number and session ID. Send failure, timeout and disconnection independently complete the corresponding calls, without resetting the connection on a single timeout.

Binary bool fields accept only bytes 0 and 1. Other values throw ParserException while preserving the output and read position. Both normal stream and field formats use the same validation. HTTP releases request and raw response buffer capacity before waking the caller on completion, failure or timeout. A late timeout holds only lightweight state and does not retain large packets.

On shutdown, ThreadPool first publishes StopRequested, then runs stop callbacks registered during initialization on poll, notifies workers to exit and joins them, and only then stops poll. The Redis stop callback completes waits as Disconnected and closes connections. After stopping, new synchronous and coroutine Redis calls fail directly instead of queuing to the exited network loop. Stop callbacks must not block. Business TaskScopes still need Join before normal exit as described in the coroutine documentation.

Both normal shutdown and initialization-failure cleanup close established TCP sessions owned by the framework on the poll thread after the current callback exits. Normal shutdown runs existing stop callbacks first. Cleanup removes sids, releases session references held by channels and lets the protocol layer close partial-frame timers. Sessions logically closed but whose channels have not yet been physically reclaimed are also cleaned up. Objects held by external references are destroyed only when those references are finally released. Borrowed watches retain their existing ownership.

The redisserver `[Redis] ip` and `port` specify the upstream address. `port` must be a complete decimal digit string from 1 through 65535, without signs, whitespace or other characters. Missing configuration or an invalid port fails initialization.

The redisserver `[Redis] max_pending_bytes` (default 64 MiB) and `max_pending_commands` (default 65536) are charged per upstream connection, with bytes including complete RESP requests. Capacity is returned on reply or upstream disconnection, not early on client timeout. If either limit is insufficient, the unsent command is retained and downstream reading pauses. Reading resumes when both fall to half their respective limits, processing existing input buffers first. Resumption uses `Poll::PostOnLoop` on a later event loop rather than the timing wheel. Each round rotates through the waiting queue, forwarding at most one command per session and putting unfinished sessions at the tail. A large request lacking capacity stays at the head to avoid starvation by small ones, and new requests cannot bypass existing waiters. A command exceeding the byte limit closes the downstream connection and is rejected as soon as its length is parsed, rather than waiting for impossible capacity. Malformed or oversized commands produce a `redisserver rejects malformed or oversized command sid=... limit=...` error log. When all downstream sessions for in-flight upstream commands are invalid, the proxy releases and reconnects the old upstream. Paused reads can temporarily hide FIN. If a downstream is paused by capacity and the upstream continuously has no reply for `[Redis] backpressure_timeout_ms` (default 30000, must be positive), the single-thread second update closes downstream sessions that sent commands and rebuilds the upstream. Unsent waiters are woken when capacity returns. Sent commands are not replayed, and calls may fail during disconnection and brief reconnection. The business must determine whether writes executed. This is a request backlog limit, not an RSS limit. Allocator capacity, downstream input buffers, kernel buffers and response memory are additional.

Retest with `python3 tools/run_regressions.py --case redis-shutdown`, `redis-backpressure-bytes` and `redis-backpressure-count`. All cases use existing TestRedis, enabled through temporary `[Regression] redis_shutdown / redis_pressure / redis_oversized` settings. The shutdown test sends SIGTERM during synchronous waiting. Backpressure tests pause and resume local Redis, check limits, memory growth and individual matching of 64 large replies, and verify reconnect after oversized command rejection. `--case all` includes all three and must run separately in both threading modes.

`Poll::CallOnLoop` may execute immediately on the poll thread. `PostOnLoop` always queues. Each pass consumes only the batch present at entry, leaving operations posted by callbacks for the next wakeup to prevent recursive execution and continuous self-posting from starving IO.

The `--case redis-fairness` case has TestRedis establish two real downstream connections and send 64+1 commands with upstream capacity 1 and server timing-wheel tick 1000ms. The driver checks through Redis MONITOR that the latter executes no later than third, and checks all replies and recovery time. `TestTaskStart` covers starting without await and tasks created in poll callbacks being queued only. `TestConnect` covers deferred posting without inlining, first and repeated connections, and 32 concurrent connection waiters. `TestTaskShare` covers awaiting after completion. Both are included in `--case all` and retested in single- and multithreaded modes.

Shared Redis upstreams forbid `SCRIPT DEBUG` subcommands case-insensitively in all modes, including subcommands with embedded NUL to prevent bypass through truncated C string comparison. This prevents debug mode from affecting other downstream EVAL/PING calls. SCRIPT LOAD and EVALSHA remain available. The ordinary TestRedis regression forces one upstream and uses two downstreams to verify that the debug command disconnects its sender while the other receives normal script results, and verifies PING and script loading/execution after reconnect.

Filtering also covers asynchronous state commands recognized by hiredis itself, including PMONITOR and monitor/subscribe/unsubscribe variants with embedded CRLF in the command name. It cannot rely solely on Redis returning unknown command because hiredis changes connection state before receiving a reply. These commands close the initiating downstream under existing rules while the shared upstream and other downstreams remain usable.

HTTP Call, like RPC/Redis requests, may be awaited only once. Repeated or concurrent waits and waiting on a moved-from object throw std::logic_error. Call Get/Post again for another request. The connection TaskResult supports copying and sharing the result among multiple coroutines because it does not resubmit a business request.

## RPC / Redis error diagnostics

RPC server unpacking, handler, response serialization and send exceptions are recorded through the existing logging interface as `rpc failure`, including `stage`, `token`, `call`, `sid`, `proto`, `ret` and the original exception `reason`. The call number is 0 if not yet decoded. Nonstandard exceptions are logged as `non-std exception`. Existing error replies and task exception hooks remain, and logging exceptions cannot prevent replies or connection cleanup.

On an error reply Redis logs `redis failure stage=server_reply` with a process-unique `request`, `sid`, command name `command` and original Redis error `reason`. Late errors are still logged with `late=1` without waking the task again. Hiredis parse failures log `reader_feed` / `reader_reply` and the original `errstr`, then perform existing failure cleanup.

Error text is limited to 4096 bytes after escaping and marked `truncated=1` when truncated. Newlines, NUL, other control characters and backslashes are escaped as `\xHH` while preserving recognizable content. Command names are limited to 64 bytes; key, value, Lua script and request body are omitted. Original error text can itself contain business data, so business exception messages should not contain credentials or sensitive values. This does not claim to identify arbitrary secrets in error text automatically. Logs normally go to stdout and logd. If logging throws, stderr is the fallback, which must not be mistaken for persistence by the log server.

On Redis upstream disconnection, before hiredis frees its context the proxy logs `redis upstream disconnect` with connection index, host, port, callback status, hiredis error and original reason. It uses the same control-character escaping, truncation marker and local flushing for diagnostic text. Logging exceptions do not prevent existing automatic reconnect. Normal intentional disconnection may have no error text. Abnormal disconnections retain the specific hiredis reason instead of only a generic `redis down`.

When the Redis client send budget is insufficient, including when one command exceeds it, the result is `OI_ERR_BUSY`. A session already closed at send returns `OI_ERR_CONNECT`; other send failures return the generic failure. Rejected requests are rolled back from the wait queue and do not occupy subsequent reply positions. Failure leaves outputs unchanged and does not automatically retry. Send diagnostics use `stage=send` and record request number, session, command name, underlying error code and request byte count without key/value.
