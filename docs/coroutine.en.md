# Coroutines

[简体中文](coroutine.md) | English

Use `OI::Coro::Task` for tasks without a return value and `OI::Coro::TaskResult<T>` for those with one. RPC servers use its alias `OI::Rpc::RpcTask` to return an `int32_t` status. Single- and multithreaded modes use the same suspension and wakeup paths, differing in the queue receiving the handle.

## Mandatory constraints

Read this section before writing coroutines, RPC, Redis calls or blocking regressions. Later sections explain mechanisms; the rules here take precedence.

- The synchronous `RunBlocking` callback and its own call chain must not call `co_await`, `yield`, `StartTask`, `TaskScope`, or asynchronous RPC, Redis or HTTP interfaces. An `int32_t` return signature does not prove there are no asynchronous calls inside. Review must follow the call chain. Framework completion notification and main coroutine scheduling are not part of the user's synchronous callback. Blocking work completion is signaled through a separate nonblocking writer, whose reader is monitored by poll and handled by a session.
- A `RunBlocking` lambda may capture temporary variables by value only. An init-capture moves the temporary into the closure, where it lives until the task finishes. `[&]`, reference captures, bare `this`, members, and pointers or references to local objects on the caller's stack are forbidden. To bring a named local into the background, first make a temporary and capture it, or pass it as an rvalue argument to `RunBlocking`. Outputs still use lvalue reference arguments, which the caller must keep alive until completion. Review must inspect captures, not just signatures.
- Lambdas permit named captures only. Default captures `[&]`, `[=]` and defaults with additional captures are forbidden under section 6 of `docs/09-key-rules.md`, without coroutine or `RunBlocking` exceptions. Named reference captures, bare `this`, members, and pointers or references to caller-stack locals do not extend the referent's lifetime. If a task is `co_await`ed on the current coroutine stack before leaving its creation point, including `co_await WhenAll` in the same frame until completion, the caller frame stays alive. Use reference parameters for coroutine functions and named references only to objects still alive for that operation. Do not copy objects already in the current frame by value into the task. If a task leaves its creation point without being awaited on the current stack, as with `StartTask`, `TaskScope::Start`, storing a `Task` or handing it to another coroutine before the creator returns, objects brought in must use named value captures or be moved into the closure by init-capture. Review the task's actual lifetime and prove named references remain valid; otherwise capture by value. Value capture preserves only the captured copy, not the lifetimes of pointers, references, iterators, `string_view` or `span` within it. `StartTask` and `TaskScope::Start` keep the closure itself alive until completion. Reference parameters of coroutine functions are not copied into the frame. Directly invoking a temporary capturing coroutine lambda is invalid because the lambda is destroyed at the end of the statement. `RunBlocking` callbacks run on another thread and still require named value captures even when the outer coroutine is awaiting them.
- Other coroutines run while `co_await` or `yield` suspends, and multithreaded resumption may use a different worker. To continue using an iterator, container element reference or pointer, `string_view` or `span` acquired before suspension, ensure the container is not inserted into, erased from, reallocated, rehashed, moved or destroyed during suspension. Iterators are stable for a local container exclusive to the coroutine frame, a container held by value in the frame, or a temporary extended by range-for through the loop only if no code changes it during suspension. Members, shared containers and objects accessible by other coroutines or threads are not stable. If unstable, copy a key, index or value first and look it up again after resumption. `vector<bool>` proxy references and JSON iterators also cannot cross suspension. Check hidden range-for iterators by the same rule. The framework keeps `RpcContext` valid throughout the handler coroutine, so handlers can use it across suspension.
- `MutexGuard`, `SpinLockGuard` and `NativeMutexGuard` must end before `co_await` or `yield`. In multithreaded mode `Mutex` is held by the locking thread, while resumption may occur on another worker and the lock remains held until guard destruction. In single-threaded mode `Mutex` and `SpinLock` are no-ops, so other coroutines can still change data during suspension. `NativeMutex` is a real lock even in single-threaded builds. Release the guard first, then reacquire and recheck the condition after resumption.
- In single-threaded mode tasks must be created and started on the poll thread. Cross-thread calls log a warning and throw `std::logic_error`, rejecting creation or startup. Multithreaded mode does not restrict the starting thread. Fault-injection negative tests may deliberately use another thread to verify rejection; they are not business examples.
- In single-threaded mode the poll thread is recorded only in `Poll::Init`. Before that, interfaces guarded by `CheckThreadAccess` (`SessionManager::Init`, `AddTimer`, `AddStopHandler`, RPC, Registry and others) all return `OI_ERR_WRONG_THREAD`. The framework initializes in `StartFramework` order. Applications and third-party integrations must call these interfaces after `Poll::Init`.
- Blocking regressions must use a real synchronous blocking read or synchronous SDK. Verify foreground liveness with timer and RPC before unblocking. Return values, sleep or polling alone do not substitute for real blocking. Reference inputs and outputs must live until actual task completion and must not be released on an earlier timeout.
- Call output-reference interfaces such as Redis/RPC in order: `co_await` in a separate statement, check the status, then use the output. When dependent on a previous output, do not chain multiple awaits in one `&&` / `||` expression. Use `vector<int64_t>` for Redis integer flag arrays because Redis integer replies are 64-bit, not because 0/1 needs 64 bits. `vector<bool>` is a standard library specialization and is forbidden as a template result. `WhenAll` gathering `TaskResult<bool>` returns 0/1 as `vector<int32_t>`. Regression cases follow the same rules and failure logs must identify the specific check.

### Use the reply-taking interface for a single RPC

Normally call by service name using `RouteManager::GetInstance().Call(sName, stRequest, stResponse, stTimeout)`, adding a partition number when targeting a partition. Pass the reply object and `co_await` an `int32_t`. Check the status before reading the reply. On nonzero status the reply keeps its previous value. `CallAll` and `CallMany` infer the reply type from the request and still return an `RpcResult` per entry; explicit `<Res>` remains supported.

Handlers call back over the original connection with `stContext.Call(stRequest, stResponse, stTimeout)`. Without an inbound context the RPC protocol manager's `Call(sid, stRequest, stResponse, stTimeout)` can be used. Direct `ProtoClientManager::Call` and calls to a specific session are only for stateful peers such as player connections. Regression `IpcClient` is a fixed test connection and should not be used as a new business example.

The single-call overload taking only a request and specifying the reply type as a template argument, returning `RpcResult`, remains for compatibility. Examples, new code and documentation should not use it as the primary interface.

### Do not sleep application threads

For an application idle wait, first open `docs/coroutine.en.md` and `Pump` in `modules/ipcclient/src/test_log.cpp` and confirm the form `co_await OI::Coro::yield(iMilliseconds)` before writing it. Do not replace it with `sleep`, `sleep_for`, `Sleep` or `usleep`. In single-threaded mode sleeping the only thread stops poll.

## Usage

Calling a coroutine function starts execution. To obtain its result, `co_await` the returned Task. For concurrency, call functions to obtain several Tasks, then `co_await OI::Coro::WhenAll(std::move(vTasks))`. Void tasks wait until all finish; valued tasks produce `std::vector<T>` in original order. It returns only after all finish. If one fails, the others still run to completion and the first exception by index is thrown. An empty list completes immediately. `std::vector<bool>` is a standard library specialization rather than an ordinary array of `bool`. Its `operator[]` returns a proxy reference that cannot be treated as an ordinary element or referenced normally, causing problems in template instantiation. Therefore interfaces with a `bool` template parameter and `vector<T>` result must reject this specialization. Awaiting `TaskResult<bool>` alone still yields `bool`; passing it to `WhenAll` yields `vector<int32_t>` in original order, with 1 for true and 0 for false. Redis integer replies are 64-bit, so 0/1 flag arrays use `vector<int64_t>` and the same decoding as native integers, not because flags require 64 bits. `int32_t` holds 0/1, but larger integer arrays fail on overflow. Dependent steps should still be awaited individually. Do not use an atomic counter with `yield` polling or create a `TaskScope` solely to join. `ipcclient`'s `TestHold::Pump` uses this pattern to call each topic manager in order, each returning a failure count. Use `OI::Coro::StartTask` for capturing coroutine lambdas and tasks that need an independent call number. Yield for a duration using `co_await OI::Coro::yield(iMilliseconds)`.

- `yield(ms)` enters the timing wheel when `ms > 0` and runs at expiry without consuming CPU while waiting.
- When `ms <= 0`, it only returns the handle to the queue and does not run it again in the current round. The main loop polls before running newly queued work.
- See “Do not sleep application threads” in [Mandatory constraints](#mandatory-constraints). Sleeping in single-threaded mode stops poll and socket data cannot be sent either.

Tasks run on creation. See the [single-threaded](sequence-diagram/single-thread/task.md) and [multithreaded](sequence-diagram/multi-thread/task.md) sequence diagrams. Calling a coroutine function inside a coroutine runs the child immediately on the caller's stack until its first suspension, then returns its Task. If the child finishes immediately, a later `co_await` gets the result without suspending the caller. When called outside a coroutine (network callback, timer callback or main), the child is only queued and does not run on the callback thread. Once the child stops to wait for a reply or timer, `co_await` registers the caller in its wait list, and child completion `Schedule`s each waiter.

Avoid layers of child-task calls before the first suspension because stack usage grows with depth. `StartTask` and `TaskScope::Start` always queue and do not add stack depth.

See [Mandatory constraints](#mandatory-constraints) for task creation and startup thread restrictions.

A `OI::Coro::Task` ends only at `co_return`. The same Task / TaskResult may be awaited repeatedly or concurrently while executing only once. If two waiters arrive before completion, both join `pWaiters` and are individually `Schedule`d on completion. If one arrives before completion and one after, the first queues and the second sees `bReady` and takes the result immediately. If both arrive after completion, neither suspends and each copies the result. See the [single-threaded](sequence-diagram/single-thread/waiters.md) and [multithreaded](sequence-diagram/multi-thread/waiters.md) diagrams. Waiting after completion directly obtains the stored result or exception. `StartTask` accepts a no-argument task function and also supports one taking `Token`. If both forms are callable, it prefers passing `Token` to preserve existing behavior. A `const Token&` remains valid during task execution and must not be stored or used afterward. It starts an independent task and returns its Task / TaskResult, which can be awaited directly or passed by value to multiple coroutines. Use `stTask.GetToken()` for the call number. Ignoring the return value still allows independent execution and does not cancel the task. Low-level `task.Start()` only marks the task independent (allocates a token and reports exceptions directly); it can be repeated without rerunning it.

The Task object, each waiter and the running frame each hold a reference. Destroying a task object does not cancel a started task, and waiters can keep it alive independently. The frame is destroyed only when the last reference is released. Tasks can be copied or moved. Copying adds a shared reference without copying the task or result, and registered waits are unaffected. Starting or awaiting a moved-from object throws logic_error. Concurrently moving or destroying the same C++ object while accessing it on another thread is unsupported.

For sharing across coroutines, use `auto stTask = OI::Coro::StartTask(fnTask);` directly, then capture `[stTask]` by value in subsequent `StartTask` callbacks and `co_await stTask`, without an outer shared_ptr. The task runs normally without waiting for all waiters. An incomplete task registers a waiter; a completed one immediately returns the stored result without requeueing. There is no two-waiter limit. Destruction of the creator's instance does not affect other copies. Copy/move assignment and self-assignment are also safe. Different copies can be used concurrently, while assignment/destruction and access to the same instance still require application synchronization.

Each TaskResult wait returns a copy of the result rather than moving the shared result. For large or noncopyable objects use `TaskResult<std::shared_ptr<T>>` so waiters share one object; the application still synchronizes concurrent access to its business data. Exceptions are retained and rethrown on every await. The RPC output-reference interface itself returns TaskResult<int32_t> and supports shared waiting. Direct RPC awaitables without output and Redis/HTTP request awaitables remain single-use requests and can be wrapped in a TaskResult for sharing.

Write output-reference calls as separate statements: first `const int32_t iRet = co_await Call(..., stOutput);`, then check the status and read the output. In a minimal standalone coroutine reproduction on current GCC13, alternating two awaits with reads and reuse of the same output in one `||` condition incorrectly evaluates the intermediate result at both -O0 and -O3. Separate waits work correctly. Do not chain dependent commands in one complex condition. This restriction comes from local compiler verification and does not mean the framework permits concurrent modification of one output. Redis 0/1 arrays use `vector<int64_t>` rather than bringing `vector<bool>` proxy references into coroutine expressions.

## Blocking functions

Functions that block a thread, such as synchronous file operations or third-party synchronous SDKs, can be passed to `RunBlocking` while poll continues processing events during the coroutine wait.

```cpp
int32_t ReadFile(const std::string& sPath, std::string& sData);

const std::string sPath = "data.txt";
std::string sData;
const int32_t iRet = co_await OI::Coro::RunBlocking(ReadFile, sPath, sData);
if (iRet == 0)
{
    UseData(sData);
}
```

Pass the synchronous function and arguments directly. The function must return `int32_t`; the interface returns `TaskResult<int32_t>`. Nonzero status is returned unchanged, not automatically converted to an exception. Exceptions from the function are rethrown at `co_await`. Lvalue arguments borrow the original objects, including output references. Rvalue arguments and callable objects are retained by value. Outputs and other borrowed objects must live until work finishes. Discarding the Task does not cancel work. The synchronous function decides when to write output, and whether failure preserves it depends on that function. The same task can be awaited repeatedly or concurrently while the function executes only once. Applications need not manage file descriptors or task IDs.

See [Mandatory constraints](#mandatory-constraints) for lambda captures passed to `RunBlocking`.

In single-threaded builds, a background thread calling a guarded synchronous send entry point receives `OI_ERR_WRONG_THREAD` and the operation name is logged to stderr. The call should remain on the poll thread. Multithreaded builds retain existing behavior. This check does not replace the restriction against asynchronous calls in synchronous callbacks.

Blocking work is classified by `OI::Thread::BlockingType` and executed by separate fixed thread pools. If omitted, `Default` uses 4 threads, 1024 queued items and 1024 in flight by default. Each category's in-flight limit is the smaller of thread count plus queue limit and `iInFlightLimit`, default 1024. In-flight work includes queued, executing and completed work whose notification has not been consumed. The separate queue limit excludes executing work. To exceed 1024, increase both the queue and `iInFlightLimit` before the first submission. Other types require explicit `OI::Thread::ConfigureBlockingPool(type, threads, queueLimit, inFlightLimit)` before first use. Configuring a type after it first starts returns `OI_ERR_BUSY`. Thread count must be 1–256, and queue and in-flight limits must both be positive. An unconfigured type returns `OI_ERR_NOT_FOUND`, a full queue or in-flight limit returns `OI_ERR_BUSY`, and a closed pool returns `OI_ERR_CONNECT`. For example, configure `OI::Thread::BlockingType::File` first, then select it with `co_await OI::Coro::RunBlocking(OI::Thread::BlockingType::File, ReadFile, sPath, sData)`. Callers must check configuration status.

Workers synchronize with the project's `NativeMutex`, `NativeMutexGuard` and `NativeMutexCond`, which provide real thread synchronization even in single-threaded builds. The blocking-work session manager uses FIFO type and completed results enter a local ready list. When the thread-safe background queue changes from empty to nonempty, it writes one wake byte through a reused FIFO channel and its persistent nonblocking local socketpair. The multithreaded poll operation queue also wakes through a separate FIFO channel. Its reader only notifies, while the poll thread handles actual operations. The poll reader takes completed work and passes it to the session. Results and exceptions stay in process memory; wake bytes carry no business data. The blocking pool does not use `uv_queue_work` and is not controlled by `UV_THREADPOOL_SIZE`. Execution order and thread affinity are not guaranteed. Background functions must not access non-thread-safe single-thread business managers; applications synchronize concurrent access to borrowed objects. See [Mandatory constraints](#mandatory-constraints) for forbidden calls in synchronous callbacks and their call chains.

The framework provides neither timeout nor forced cancellation. Output references must remain alive until the function actually completes. Synchronous SDKs may configure their own timeout and return a status. Global shutdown closes the entry point and drains accepted work in every category. Shutdown cannot be called from a pool worker. Before application exit, wait for tasks or Join the task scope before stopping the framework, since business continuations are not guaranteed to run after a global stop request.

See the [single-threaded](sequence-diagram/single-thread/blocking.md) and [multithreaded](sequence-diagram/multi-thread/blocking.md) diagrams.

## Suspension

Suspension puts the handle back on a queue and does not call `resume` directly in callbacks. RPC replies and timeouts also use `Schedule`.

Single waits use `OI::Coro::Gate`. `Idle` means unclaimed, `Ready` means the result is written, and `Waiting` means the caller has suspended. The completing side writes the result to state, then `exchange(Ready)` and only `Schedule`s if it saw `Waiting`. The waiting side records and publishes its handle, then `exchange(Waiting)`; if it sees `Ready`, it does not suspend and calls `await_resume` immediately. See the [single-threaded](sequence-diagram/single-thread/gate.md) and [multithreaded](sequence-diagram/multi-thread/gate.md) diagrams. Multiple `Task` waiters still use the completion list rather than this gate.

The timing wheel can be modified only on the poll thread. `yield` reaches the poll thread through `OI::Net::Poll::CallOnLoop` and then calls `AddTimer`. At expiry it returns the handle to the queue.

## Single-threaded and multithreaded modes

Single-threaded `PumpOnce` calls `StScheduler::Poll` first, `resume`ing the current coroutine queue as a batch. During that round `yield(0)` and `StartTask` enter the original queue and are not reached in this pass. It then calls `PollWait(0)` if coroutines are ready or blocks in `PollWait(1000)` otherwise.

Multithreaded mode uses `ThreadPool::PostCoroutine` to put handles on the worker queue. Both workers and the single-threaded queue resume coroutines via `OI::Coro::ResumeTask`. Tasks created during this are considered “inside a coroutine” and execute immediately. The coroutine registers its execution reference for reclamation in `final_suspend`, and `DrainDetached` releases it after this `resume` returns. A child task that completes immediately is reclaimed on the caller's next `co_await`, without waiting for the outermost coroutine to suspend. The frame and result remain while task objects or waiters exist.

Completion and waiter registration use the framework Mutex, which is a no-op in single-threaded mode. Wait nodes are embedded in parent coroutine frames without separate heap allocations. Before wakeup, the node's next item and parent handle are cached; after publication the potentially destroyed node is no longer accessed. The execution reference keeps the child frame valid during notification.

Scheduling and root-frame reclamation hooks are registered by the coroutine runtime itself and do not depend on application RPC or HTTP calls. The statically linked coroutine-only path is verified with `python3 tools/check_coro_runtime.py --asan` for yield, returned results and closure release in both threading modes. Business send/receive still uses ipcclient's TestHold regression.

## Server

Handlers are registered on the session manager receiving the connection. A handler registered by `RegisterRpcHandler` is unpacked in place at frame boundaries on the IO thread. The request object, session and in-flight quota lease are handed to the root coroutine, which `co_await`s the business task and writes the reply. Request and response bodies both begin with an 8-byte call number. Clients match replies by call number, so replies need not queue in acceptance order and are sent on completion.

```cpp
RegisterRpcHandler([](const OI::Rpc::RpcContext&, const ::OI::RpcData::AllEchoReq& stRequest, ::OI::RpcData::AllEchoRes& stResponse) -> OI::Rpc::RpcTask
{
    stResponse.stData = stRequest.stData;
    stResponse.iCode = 1;
    co_return 0;
});
```

To wait in a handler, directly `co_await OI::Coro::yield(iMilliseconds)` instead of occupying a worker while idle. `Hold` delays its reply this way.

`StartTask` retains the callable by value until the task ends and supports capturing coroutine lambdas. `RegisterRpcHandler` also retains the handler in a wrapping coroutine. Captured references and bare `this` do not extend their referents' lifetimes. The caller must ensure validity or capture a `shared_ptr` by value.

## Client

Normally a task uses `co_await RouteManager::Call(sName, stRequest, stResponse, stTimeout)` without a session ID. A handler calls the original connection with `stContext.Call(stRequest, stResponse, stTimeout)`. Without an inbound context it can explicitly use the RPC protocol manager's `Call(sid, stRequest, stResponse, stTimeout)`. The wait key is a newly allocated call number for each call. The wait table, call numbers and in-flight quota live in the singleton `RpcCallManager`, locked by call-number shard. Exactly one of reply, timeout or send failure `Schedule`s the coroutine back. A late reply whose call number has already been removed is discarded and never assigned to the next call.

Replies are decoded at frame boundaries on the IO thread into waiter-private objects and committed to caller output only on success after resumption. Decode failure returns `OI_ERR_FAIL` without overwriting output.

The new interface duration is `OI::Timer::MS`, constructed with `OI::Timer::Milliseconds(500)`, `Seconds(10)`, `Minutes`, `Hours` or `Days`, defaulting to `Seconds(180)`. Timeouts uniformly use unit-bearing durations rather than bare integer seconds. `RpcCallManager::OnTickUpdate` scans each tick, with buckets on a 200 ms scale and exact deadlines checked within buckets. Thus `MS` does not imply millisecond wakeup precision; precision depends on one timing-wheel tick (`offset_ms`, normally 10–50 ms). A nonpositive timeout logs an error and becomes 30 seconds rather than waiting indefinitely. Disconnection still ends the wait. `yield` accepts either integer milliseconds or `MS`.

Service-name calls do not pass `sessionid`. See [Service registration](registry.en.md) and the [single-threaded](sequence-diagram/single-thread/route.md) and [multithreaded](sequence-diagram/multi-thread/route.md) diagrams. The entry point is `OI::Rpc::RouteManager::GetInstance()`. `Call(sName, req, res)` chooses any instance, `Call(sName, iZoneId, req, res)` targets a partition, `CallAll(sName, req)` calls every current instance, and `CallMany(sName, vZoneIds, req)` calls the specified partitions. The call records an `RpcDeadline`; lookup, connection and reply share the budget, and only remaining milliseconds are sent. Instance selection suspends while waiting for the registry cache without occupying a thread. `CallAll` and `CallMany` send all calls first, then wait individually, returning an `RpcResult` for each. A single `Call` returns `TaskResult<int32_t>` and starts instance selection and the request when called. Multiple coroutines can wait on the same object, sending only one request and receiving the same result.

```cpp
OI::Coro::StartTask([n]() {
    return RunOne(n);
});

int ret = co_await OI::Rpc::RouteManager::GetInstance().Call("gameserver", req, res, OI::Timer::Seconds(3));
```

`ret == OI_OK` means the server succeeded and the response was decoded. `OI_ERR_TIMEOUT` means timeout after sending, `OI_ERR_CONNECT` means no connection or disconnection, and `OI_ERR_FAIL` means send or decode failure.

A direct client can buffer calls before its first connection and send them once connected. An explicit session call fixes the sid and does not wait for the first connection. Waits bind the manager, session and reply protocol number; replies from other connections do not consume them. On disconnection the framework automatically ends that connection's RPCs without extra business cleanup. If a previously connected direct client disconnects, the call fails immediately instead of buffering.

The overload without an output, returning `RpcResult`, remains but is not the normal interface. This explicit-session example has the awaitable retain the request by value.

```cpp
auto result = co_await mgr.Call(sid, req, OI::Timer::Seconds(10));
if (result.GetRet() != 0) { co_return; }
auto& res = result.GetRes();
```

A coroutine frame records only the lambda object's address and does not copy captures. Directly calling a temporary capturing coroutine lambda destroys it at the end of the statement, leaving dangling accesses to captures after the first suspension. Capturing coroutine lambdas must start through `StartTask` or `TaskScope::Start`, which retain the closure until completion. Value parameters of ordinary and member functions are copied into the frame and can be called directly. Reference parameters are not copied into the frame and their referents must live until completion.

See [Mandatory constraints](#mandatory-constraints) for lambda captures, iterator and view stability after suspension, and guards not crossing suspension. Section 6 of [Key rules](09-key-rules.md) also applies. Keeping a closure alive does not preserve referents of pointers, references and views inside value-captured objects. The task list held by value in `WhenAll` is a local container exclusive to that coroutine frame and can be traversed across suspension when no code modifies it during the wait.

Application duration parameters uniformly use `OI::Timer::MS`. `Milliseconds(n)`, `Seconds(n)`, `Minutes(n)`, `Hours(n)` and `Days(n)` convert to milliseconds on construction and can be passed directly to `yield` and RPC.

`Days(n)` is a duration of 24 hours per unit. Calendar day/week rollover checks still use time helper interfaces.

## C# correspondence

These are the application-level concepts, retaining current names rather than introducing another set.

| C# | Here |
| --- | --- |
| `Task` / `Task<T>` | `OI::Coro::Task` / `TaskResult<T>` |
| `await` | `co_await` |
| `Task.WhenAll` | `OI::Coro::WhenAll` |
| `Task.Run` | `OI::Coro::StartTask` |
| `Task.Yield` | `co_await OI::Coro::yield(0)` |
| `CancellationToken` | `OI::Coro::StopToken`; the task checks `StopRequested()` itself |
| `TaskCompletionSource` | Completion gate `OI::Coro::Gate`. Write the result first, then use gate state to decide whether to wake a suspended waiter. Used for single RPC, Redis and HTTP waits. |
| A group of background tasks, canceled together then `WhenAll` | `OI::Coro::TaskScope` |

`TaskScope` is not `TaskCompletionSource`. It groups tasks with `Start`, supplies a `StopToken` through `RequestStop`, and waits for completion with `Join`. To cancel only one wait, pass a `StopToken` without creating a scope.

The thread pool schedules coroutine handles only. `PostCoroutine`, `PumpOnce`, `SetDrain`, `SetPending` and `SetResume` are runtime-only and not called by applications.

## Exceptions and task scopes

Exceptions in child tasks are rethrown at the parent's `co_await` and can be caught with try/catch. Independent root-task exceptions default to stderr, or a thread-safe error handler can be installed with `SetTaskErrorHandler`. Coroutine task exceptions never retrieved by `co_await` before the last reference is released also go to that handler rather than being silently lost.

`TaskScope` holds a group of tasks. The fn passed to `scope.Start(fn)` takes `(OI::Coro::Token, OI::Coro::StopToken)` and checks `StopRequested()` in its loop. `RequestStop()` closes the entry point and requests cooperative stop. `co_await scope.Join()` waits for all tasks, then propagates the first exception. Join itself also closes the entry point. Join must finish before module destruction and before stopping the framework thread pool. Destruction only requests stop and cannot replace asynchronous Join.

Normal framework `RequestStop` closes new RPC registration, completes pending calls with `OI_ERR_CONNECT`, and returns pending frames for requests not yet initially connected. RPC completion notifications produced after framework stop is requested and their parent waiters still return to scheduler threads. Ordinary timers and `yield` do not prolong shutdown. Independent business tasks still need cooperative stop and `Join` according to their own lifetimes; framework shutdown cannot replace business cleanup.

Scope `RequestStop()` does not forcibly interrupt pending RPC, Redis or timer waits. The task checks its stop flag after they complete or time out normally. Scope tasks therefore need finite timeouts to avoid indefinite waits. Module Join ensures the lifetime of a captured bare this.

Route connections immediately revoke the old session on logical disconnection. The next call can start reconnecting and queue directly without application polling of session state. Both connected route sends and sends after connection distinguish errors uniformly: insufficient send budget returns `OI_ERR_BUSY`, while a missing or closed session returns `OI_ERR_CONNECT`. Backpressure does not proactively close the connection.

Before the first connection, RPC defaults to at most 65536 queued calls and 64 MiB. `SetPendingCallLimits(count, bytes)` adjusts the limits, with 0 disallowing queueing. Reaching either limit returns `OI_ERR_BUSY`, and timeout removal uses a call-number index.

```cpp
OI::Coro::TaskScope tasks;
tasks.Start([](OI::Coro::Token token, OI::Coro::StopToken stop) -> OI::Coro::Task {
    while (!stop.StopRequested()) {
        // One business round; network calls must have finite timeouts.
        co_await OI::Coro::yield(OI::Timer::Milliseconds(100));
    }
});
// In the module exit coroutine, stop tasks before destroying business data.
tasks.RequestStop();
try { co_await tasks.Join(); }
catch (const std::exception& e) { /* Log the error; all tasks have finished. */ }
```

After successful RPC registration, framing, queueing or sending exceptions first complete the wait through the existing completion mechanism and then are rethrown at `co_await`. Even if timeout or disconnection already removed the wait entry, the callback must finish before destroying the awaitable. Registration failure itself is rolled back under the shard lock.

`RpcCallManager::OnTickUpdate` scans RPC timeouts on every tick using `OI::Timer::SteadyMilliseconds`. In multithreaded mode the scan coroutine runs on workers; in single-threaded mode it runs on the poll thread's run queue. Timeout buckets use 200 ms ticks of monotonic absolute deadlines. Scanning stops at a future tick without traversing later long-timeout buckets. Entries in the current tick are individually checked against exact deadlines, so out-of-order registration cannot block expired requests, and neither early firing nor an extra rounding cycle occurs. Precision depends on one timing-wheel tick (`offset_ms`, normally 10–50 ms), with actual wakeup also affected by scheduling delay. Reply, rate limiting, send failure, explicit completion and disconnection remove timeout records directly via list indices and reclaim empty buckets. `RpcCallManager::WaitStats()` provides a diagnostic snapshot of wait entries, timeout records and bucket counts, locking each shard separately. Concurrent changes mean it is not a globally simultaneous snapshot.

## Simplified client calls

For a single call, the recommended form has the caller provide the response and returns `OI::Coro::TaskResult<int32_t>`, the same task type as server `RpcTask`. The task owns the request by value and associates the response type with the request automatically. A wrong response type fails compilation.

```cpp
OI::RpcData::HoldRes stResponse;
const int32_t iRet = co_await OI::Rpc::RouteManager::GetInstance().Call("gameserver", stRequest, stResponse, OI::Timer::Seconds(3));
if (iRet != 0)
{
    co_return iRet;
}
// Use stResponse directly here.
```

This is the usual form. `ProtoClientManager::Call(req, res, duration)` uses the client's own connection and existing strategies such as first-connection queueing, and is only for stateful peers. A handler calls back to the original connection using `stContext.Call(req, res, duration)`. Without an inbound context use the RPC protocol manager's `Call(sid, req, res, duration)`; both fix the session. Call by service name with `RouteManager::Call(sName, req, res, duration)` or target a partition with `RouteManager::Call(sName, iZoneId, req, res, duration)`. For direct connections to multiple same-name instances use `ProtoMultiClientManager`: `Call(iInstanceId, req, res)`, `CallAny(req, res)`, `CallMany(vInstanceIds, req)` and `CallAll(req)`. Instance numbers and sids are different identifiers; do not pass a sid to an instance-number `Call`. The low-level free function `RpcCall` remains for compatibility and specialized waiter/send strategies. Named interfaces save a monotonic deadline at entry. Local cache reads, preconnection queueing and replies share the remaining budget; no request is sent after exhaustion. If no list has ever been pulled, they wait at most min(remaining budget, 3000ms) for the next `OnSecondUpdate` to put the list in cache. A nonpositive RPC duration logs an error and becomes 30 seconds, shared by lookup, queueing and reply. Actual wakeup still depends on timing-wheel and scheduling granularity.

For example, a handler calls back over the original connection.

```cpp
OI::RpcData::PeerProbeReq stRequest;
OI::RpcData::PeerProbeRes stResponse;
const int32_t iRet = co_await stContext.Call(stRequest, stResponse, OI::Timer::Seconds(3));
```

The framework guarantees the context throughout the handler coroutine. An independent background task should capture the context by value to retain origin information. A context copy does not extend the connection or manager lifetime, so the caller must ensure the manager remains alive. Calls fail after the original connection disconnects and do not move to a new one. Use `stContext.Notify(stMessage)` for one-way notification on the original session.

A task can be saved and awaited later or passed by value to multiple waiting coroutines. The request is sent once and response written once; repeated waits return the saved status without modifying the response again. Local responses used across suspension in a coroutine live in its frame. The response and manager must outlive task execution. **Discarding the task object does not cancel the request**, so an output-reference call must complete before leaving the response's scope. Do not pass one response to multiple independent concurrent requests. The original request may be modified or destroyed after task creation; a large request can be transferred with `std::move`.

After task resumption, the reply is decoded into a temporary response and move-assigned to the caller's response only after complete success. Business error, timeout, disconnection or decode failure preserves the original value. The underlying callback's lifetime is finished before task completion, and late replies no longer write output. A custom response whose move assignment may throw is responsible for its own exception safety. Large results do not pass through `RpcResult` or get copied again for multiple task waiters. At output-task completion, including errors or exceptions, the held request is destroyed. Keeping the task for repeated waiting does not retain large request resources.

Low-level `MakeRpcCallAwaiter` is only for framework and fault-injection cases. It borrows request and response and can be awaited once. Applications use the task interface above. Existing self-contained result interfaces remain for independent tasks or calls where managing an output reference is inconvenient.

The generator associates request and response types and makes `rpc_ids.h` include the corresponding response definition. Recommended form:

```cpp
auto result = co_await client.Call(req, OI::Timer::Seconds(3));
if (result.GetRet() != 0) { co_return; }
auto& res = result.GetRes(); // Automatically paired response type
```

The direct interface without output selects the current session when actually submitted by await and decides whether to queue or bind the reply source in the same client critical section. Constructing the awaitable does not capture a session ID, and before first connection it still queues by the existing rules. An awaitable can be created first and awaited after connection succeeds. To fix a session use the RPC protocol manager's `Call(sid, req, duration)`, which does not redirect to a new connection. Low-level free functions and explicit response-template interfaces remain for compatibility. Framework code needing low-level awaiters uses MakeRpcCallAwaiter. The interface takes explicit duration types. The request is copied on awaitable creation; callers can use `std::move(req)` to transfer a large request without copying. Unused tasks or RPC awaitables produce nodiscard compiler diagnostics.

`CallRedisSync`, `RegistryClient::Lookup`, `PullSync` and `Publish` cannot be called in poll callbacks, including timers, and are suitable for startup. Runtime routing reads the local `Snapshot` cache rather than pulling synchronously in the caller coroutine. Registration, heartbeat and full pulls run in `RegistryClient`'s singleton second-update `OnSecondUpdate` coroutine once per second, skipping when the previous update is unfinished. A `Snapshot` miss does not immediately pull, but waits for the next update. `Lookup`, `PullSync` and `Publish` throw `logic_error` when actual waiting is needed in a poll callback. Calling these synchronous APIs directly in a coroutine occupies a worker in multithreaded mode. In single-threaded mode `CallRedisSync` runs `PumpOnce` in the current coroutine, while the registry APIs run `PollWait`. This is recommended only for tests or special cases.

## Standard RPC replies

The request body is `uint64_t call_id + Req`, and the reply is `uint64_t call_id + int32_t retcode` followed by serialized `Res` only if `retcode == 0`. This changes the wire format, so client and server must upgrade together and cannot mix with older versions.

`0` means success, negative numbers are reserved for framework errors such as timeout, disconnect and send/decode failure, and positive numbers are business errors. The client reads status first and does not parse the response body on nonzero status. Output references are updated only after successful decoding; all errors preserve the caller's original value.

Both client interfaces share the same reply and completion mechanism.

```cpp
auto result = co_await client.Call(req);
if (result.GetRet() != 0) { co_return; }
auto& res = result.GetRes();

// Or let the caller provide the response object:
Response output;
int32_t ret = co_await client.Call(req, output);
```

`GetRet()` returns `int32_t`. On success `GetRes()` returns a reference and the result object must remain alive. Alternatively, `auto res = result.GetRes()` copies the response or `auto res = std::move(result).GetRes()` transfers it. Accessing the response on error throws `std::logic_error` instead of presenting a default response as success. Access result fields through these methods.

RPC handlers in bundled business code return `OI::Rpc::RpcTask` and take `(const RpcContext&, stRequest, stResponse)` in order. Notify handlers take `(const RpcContext&, stMessage)`. Context contains `iToken`, a reference `stManager` and `iSessionId`. The framework guarantees it throughout the handler coroutine; independent tasks must save it by value and respect manager lifetime. Register on the manager receiving the connection. Request and response types are inferred from handler parameters, and a response mismatched to the request fails compilation. If `auto` handler parameters prevent inference, use `RegisterRpcHandler<Req>` and the response type is paired automatically. Handwritten framework integration still supports omitting Context or synchronously returning `int32_t`. Old five-argument callbacks and void `OI::Coro::Task` handlers are not accepted.

```cpp
RegisterRpcHandler([](const OI::Rpc::RpcContext&, const HoldReq& stRequest, HoldRes& stResponse) -> OI::Rpc::RpcTask
{
    if (stRequest.iDelayMilliseconds < 0)
    {
        co_return 1001;
    }
    stResponse.iMark = stRequest.iMark;
    co_return 0;
});
```

`RpcTask` is an alias for `OI::Coro::TaskResult<int32_t>` and shares the same frame, scheduling and completion gate with void `OI::Coro::Task` without another wrapper. Valued tasks also support nested `co_await`, `StartTask` and exception propagation. Request decoding or handler exceptions return `OI_ERR_FAIL`, and handler exceptions also go to the task error handler. Local C++ exceptions during wait registration or sending are still thrown from `co_await` under the existing contract.

## Recommended application pattern: named functions and registration

Protocol names and generated types correspond as `NameReq / NameRes`. A module declares received protocols and the generator registers them. For example, `IpcServer` declares `rpc Hold bind BindHold;`, with business code binding a custom handler. Write the business function signature directly.

```cpp
static OI::Rpc::RpcTask HandleHold(const OI::Rpc::RpcContext&, const OI::RpcData::HoldReq& stRequest, OI::RpcData::HoldRes& stResponse)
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
    co_return 0;
}

```

Bundled business handlers use `co_return int32_t` and access iToken, stManager and iSessionId through the first parameter as needed. The framework also supports handwritten synchronous handlers returning `int32_t`.

Generated code registers protocols declared by a module; do not register them manually again. For handwritten framework integration registration is a session-manager member call. In its own `Init`, write `RegisterRpcHandler(fn)`, `RegisterRpcHandler(&Server::HandleRequest)` or `RegisterNotifyHandler(...)`; elsewhere use `stManager.RegisterRpcHandler(fn)`. The request handler table is a private lock and map of `ProtoSessionManager`, held separately per manager, with `BindRpcHandler` / `FindRpcHandler` exposed (implemented in `oi_rpc_session_manager.cpp`). Registration works only on the manager receiving the connection.

`RegisterRpcHandler(fn)` infers request and reply from parameters. Parameters are `(stRequest, stResponse)` or `(const RpcContext&, stRequest, stResponse)`; mismatched request and reply types fail compilation. Pass free functions or lambdas directly. For handwritten member registration pass `&Server::HandleRequest`; the current manager must be that class or derived from it, otherwise an error is logged and `std::logic_error` thrown. The class must also inherit `ProtoSessionManager` or compilation fails. Generic lambdas with `auto` parameters cannot infer types, so use `RegisterRpcHandler<Req>(fn)`. For protocols not named NameReq/NameRes, use `RegisterRpcHandler<Req, Res>(fn)`; both overloads accept free functions or lambdas. Re-registering a protocol number on the same manager logs an error and throws `std::logic_error`, leaving the original handler unchanged and causing module initialization to fail. Use a member function when the handler needs component state.

## One-way messages

Call number 0 is a one-way message, with no registered wait or reply. Use `Notify(sid, msg)` on a manager, `stContext.Notify(msg)` on the current request's context, or `stContext.Notify(sid, msg)` for another session. It returns the `SendBytes` status, with `OI_ERR_ENCODE` on encoding failure. For UDP first use `OpenPeer(ip, port, sid)` and check its status before using the output. Receive shares that manager's protocol-number table with RPC, so each protocol number is registered once.

```cpp
::OI::Rpc::RpcTask IpcUdp::HandleUdpNote(const ::OI::Rpc::RpcContext& stContext, const ::OI::RpcData::UdpNoteReq& stRequest)
{
    co_return stContext.Notify(stRequest);
}

```

`IpcUdp` declares `notify UdpNote;` in the module; the generator registers it without duplicate manual registration. Handwritten framework integration can use `RegisterNotifyHandler(fn)` on the receiving manager, including member pointers. Parameters may be `(stMessage)` or `(const RpcContext&, stMessage)`. Member class checks and duplicate registration follow `RegisterRpcHandler`. With `auto` parameters use `RegisterNotifyHandler<Msg>(fn)`. The generator requires every rpc to declare a response. When call number is 0, the handler status is not sent back, and a full server execution quota drops the message without returning `OI_ERR_BUSY`.

`ProtoMultiClientManager`'s `NotifyPeer` and `NotifyAny` copy the message and start an asynchronous RPC task, reusing protocol number and connection buffering/reconnection paths, with a default timeout of 180 seconds. `OI_OK` means only that the task started. Send, reply or timeout failures are reported by the task error handler. Receivers need the newer RPC-adapted `RegisterNotifyHandler`: for nonzero call numbers it returns the handler status and on success adds a default-constructed associated response; a full execution quota returns `OI_ERR_BUSY`. Older receivers handling only call number 0 do not reply to wrapped notifications, so the send task waits until timeout.

`NotifyAll` starts one task for each instance on the current list, while `NotifyMany` sends only to specified instances and skips those absent from the list. Both return the number started, or an error code on the wrong thread. The count means only tasks started. After disconnection `PeerConnection` buffers and resends after successful reconnection. Failures go through `OI::Coro::ReportTaskError` to `OI::Coro::SetTaskErrorHandler`.

`RouteManager::Notify(sName, msg)` selects any instance, `Notify(sName, iZoneId, msg)` targets a partition, `NotifyAll(sName, msg)` targets each current instance, and `NotifyMany(sName, vZoneIds, msg)` targets only those partitions. `OI_OK` means only the task started. A negative partition returns `OI_ERR_FAIL` synchronously without starting a task. Missing services or partitions are reported to the coroutine task error handler, with routing failures mapped to `OI_ERR_CONNECT`. Disconnected route connections likewise buffer first and resend after successful reconnect.

Exceptions from timer and stop callbacks go to `OI::Thread::SetTaskErrorHandler`, defaulting to stderr. Exceptions thrown by the handler itself do not escape to the caller. Server response encoding failure discards the partial frame and sends an `OI_ERR_FAIL` reply without a body. If encoding or sending that failure reply fails, the connection closes so callers do not discover the error only by timeout.

## Waiting for connection

`StartClient()` is uniformly an immediately starting awaitable interface and no longer accepts a boolean argument.

```cpp
client.StartClient(); // No wait: starts nonblocking connection immediately; discarding the temporary does not cancel it.
if ((co_await client.StartClient()) != OI_OK)
{
    co_return;
} // Wait for a successful connection before proceeding.
```

An existing connection returns success. Concurrent calls wait for the same connection generation without creating duplicate sockets. Success returns `OI_OK`; connection failure, service address switching or stopping the entry point returns the corresponding error. In single-threaded mode calling from outside poll throws `std::logic_error` under task-creation rules. Waiting suspends only the coroutine and queues completion to the existing scheduler rather than directly resuming. One may first use `auto connecting = client.StartClient();` and later `co_await connecting`; completion before the await does not lose the wakeup. The returned `TaskResult<int32_t>` can be copied or moved and awaited concurrently by multiple coroutines. It can also be awaited again after completion, with all waiters reading the same generation result. Awaiting a moved-from object throws std::logic_error.

The manager must outlive network operations and waiters. Join before global shutdown according to TaskScope rules. The interface has no separate connection timeout; failure timing depends on the network connection result. The old `StartClient(false)` synchronous and separate `Connect()` entry points have been removed. Applications uniformly use `co_await StartClient()` to wait.

Connection waiters register before starting the socket. On completion, waiters for that generation are detached before the successful connection callback runs. If the success callback closes the old connection and calls StartClient again, the new generation does not receive the old connection's success result. `TestConnect` covers this reentrancy and requires first `OI_OK`, then a connection error.

## Request consumption and server capacity

A direct RPC request awaitable without output can be awaited only once. Repeated or concurrent waiting and waiting on a moved-from object throw `std::logic_error` before changing the handle or submitting. A submitted low-level awaitable cannot be moved again. The output-reference version returns TaskResult<int32_t>, which can be awaited repeatedly or concurrently without resending. Create a new call to resend. Explicit-sid overloads always fix the session and do not queue before first connection. Only automatic-session overloads can wait for initial connection.

Before creating the handler coroutine, the server checks `[Rpc]` process-wide and per-session quotas. `max_inflight_count` defaults to 65536, `max_inflight_bytes` to 67108864, `session_max_inflight_count` to 4096 and `session_max_inflight_bytes` to 16777216. These settings are still read on first use, and invalid configuration makes `ProtoSessionManager::Init` return `OI_ERR_INVALID_ARGUMENT`. Each must be a positive integer. Byte accounting covers received request bodies including call number, not total process RSS. Business-generated responses, external resources and network input buffers are additional.

Exceeding a limit immediately returns standard `OI_ERR_BUSY` without creating a business coroutine. The session closes if the error reply cannot be sent. A movable RAII object in the existing root coroutine closure holds the quota, without an additional wrapper coroutine or separate heap allocation. It is returned automatically on normal completion, business exception or response encoding failure. Disconnect does not prematurely release quota for business work still executing, preventing reconnection from bypassing process limits. On Busy the application chooses its own backoff; the framework does not replay writes automatically.

`TestRpcAwait` retains regressions for shared connection, repeated and concurrent request waits, and moved-from use. `TestRpcOutput` covers fixed sid before initial connection. `python3 tools/run_regressions.py --case rpc-admission-count` and `rpc-admission-bytes` use temporary quotas to verify multi-connection overload, standard Busy replies, quota recovery and error paths. Both are in `--case all`.

### Direct send errors and response diagnostics

Direct clients, explicit sid calls and resends of pending requests after initial connection retain underlying send errors. Insufficient send budget returns `OI_ERR_BUSY`, while missing or closed sessions return `OI_ERR_CONNECT`, instead of overwriting them with generic FAIL. BUSY does not close a healthy connection. Applications may rate-limit themselves; the framework does not automatically replay writes.

Client response decoding failure preserves the original output, returns `OI_ERR_FAIL`, and logs `rpc failure stage=decode_response`, call number, protocol number and original parse exception. The sid comes from the actual matched waiter, not a new lookup of a possibly reconnected manager. The coroutine token is read at suspension (framework tasks read it under their state lock; other coroutine types log 0). Internal `RpcCallManager::Bind` response callbacks take `(BytesStream&, sid_t)`; the application RpcCall interface is unchanged.
