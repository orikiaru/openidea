# Timers

[简体中文](timer.md) | English

Timers use a hierarchical timing wheel managed by `BaseTimerManager`.

| File | Purpose |
| --- | --- |
| `oi_timer` | One timer. `OnTimer` returning true reschedules it at the original interval; false stops it |
| `oi_timer_level` | One wheel level |
| `oi_timer_helper` | Day, week, month, and year boundaries, and weeks split by weekday. `TimeMark` stores time and offset; an offset of `86400` shifts another day |
| `oi_timer_manager` | Initializes and advances ticks and executes expired timers |

Business code registers callbacks and does not manage timer objects itself. Framework internals may register borrowed raw pointers or transfer ownership to the wheel with `unique_ptr`. The caller owns a borrowed object and must keep it alive until the callback ends or the wheel stops; the wheel does not destroy it. The wheel destroys owned objects when they stop recurring, on exceptions, or during shutdown cleanup. They must not delete themselves in callbacks.

## Configuration

The process TOML `[Timer]` section has these fields.

- `offset_ms` is milliseconds per tick and must divide 1000 evenly.
- `timer_lv_count` is the number of levels and must exceed 2.
- `timer_lvs` contains the slot count for each level. Its length equals the level count and its last entry must be 1.

`Init` reads these settings and attaches a libuv timer to the poll loop, waking it every `offset_ms`.

## Who Advances the Wheel

When libuv calls `OnSignal`, it runs `Update` directly on the poll thread, without handing it to a worker. This is the same in single-threaded and multithreaded builds. The wheel advances only on the poll thread.

For each tick, `Update` takes expired callbacks under the lock and runs them individually after releasing it. Callbacks can register other callbacks without blocking other threads from adding timers. Callbacks run on the poll thread, so networking stops while they run. They must not call `CallRedisSync`, `Lookup`, `PullSync`, or `Publish`. `CallRedisSync` throws `logic_error` here. Registry `Lookup`, `PullSync`, and `Publish` likewise throw `logic_error` if actual waiting is needed. Read `Snapshot` at runtime. Connection, registration, heartbeat, and full pulls are performed by `RegistryClient`'s singleton per-second update coroutine `OnSecondUpdate`. It runs once a second, skipping a run if the previous one has not finished. A `Snapshot` miss does not trigger an immediate pull; the next per-second update pulls it. To wait for a result, start a coroutine with `StartTask`.

If a callback throws, it is not rescheduled. The wheel releases its owned object, reports to the task error handler, and continues with the other callbacks in the batch. `OnSignal` separately catches exceptions from `Update` itself so they do not escape the libuv callback. On normal completion without rescheduling, owned objects and callback captures are also released; borrowed objects remain the caller's responsibility.

After normal shutdown or initialization callback failure, the framework waits for poll and workers to exit, removes pending entries from the wheel, and releases owned objects and captures outside the lock without running callbacks that have not expired. Registering another timer after cleanup returns `OI_ERR_CANCELLED`; registration attempts during destruction are also rejected. Borrowed objects are not destroyed by cleanup.

`Init` validates all three settings above. If invalid, it prints the reason to stderr, returns an error code, and the process exits.

Callback times align to `offset_ms` and use `steady_clock`. System clock adjustments do not affect relative delays; calendar time is updated separately from the system clock. A partially elapsed tick carries over to the next update. External `AddTimer` rounds up to the expiration tick and never fires early. Thread scheduling and callback execution can still add delay. The lambda passed to `AddTimer(lambda)` executes directly after `Update` removes the timer and releases the wheel lock, without a second enqueue. Keep callbacks short and hand time-consuming work to coroutines.

Timers already due at a level boundary are dispatched on the current tick. Higher levels first remove the entire slot and then reinsert timers that are not yet due, preventing the same slot from being processed repeatedly during the advance.

Business code registers a no-argument callback or a callback accepting `OI::Timer::TimerContext&` with `AddTimer(fn, interval_ms, count = 1)`. Both the interval in milliseconds and execution count must be positive, otherwise it returns `OI_ERR_INVALID_ARGUMENT`. Repeating timers wait the original interval from the end of the callback; missed periods are not replayed. The default is one execution. Registering or removing timer objects is not supported. Callbacks may move-capture resources. The context is borrowed only for the current callback and references or pointers to it must not be saved. `Remaining()` returns the count remaining after this execution, `SetRemaining(n)` replaces it (`n <= 0` prevents further firing), and `Stop()` stops subsequent firing. A callback can also increase the remaining count. Singleton periodic work still uses the singleton update interface.

## Singleton Updates

For periodic singleton work such as heartbeats, scheduled pulls, and expiration cleanup, declare a public `OI::Coro::Task OnSecondUpdate(time_t)` in the class. Use `OnTickUpdate(uint64_t)` only when finer than seconds is needed. A class can declare only one. The framework starts the coroutine from the timing wheel and skips a run if the previous one has not `co_return`ed, so the body can directly `co_await` RPC and Redis sequentially without an in-flight flag. Do not build periodic work using your own `BaseTimer`, `AddTimer` loop, `CallOnLoop` prompting, or callback chain. For due-time checks, record the next time with `GetTime`/`SteadyMilliseconds`. Another thread that wants to prompt a run only sets an atomic flag for the next Update.

Singletons update with the timing wheel. In a class using `DECLARE_SINGLETON`, declare public `OI::Coro::Task OnTickUpdate(uint64_t iNowMilliseconds)` or `OI::Coro::Task OnSecondUpdate(time_t iNow)`. Only one is allowed; declaring both fails compilation and returning anything other than `OI::Coro::Task` fails a `static_assert`. Without either, nothing is registered, equivalent to an empty Update. The millisecond argument is the seconds timestamp multiplied by 1000 plus milliseconds; the seconds argument is `time_t`. `OnTickUpdate` starts only when a tick advances, and `OnSecondUpdate` only when the calendar second changes. Missed seconds are not replayed. Timestamps are written only in `Update`.

Registration happens automatically after the singleton is first constructed by `GetInstance`, and unregistration before destruction. After unregistration no new update starts, but already running coroutines are not cancelled. The registry is constructed before and destroyed after all singletons, so destruction order does not access destroyed objects. No dispatch occurs before `RunFramework` starts, and all `Init` calls in `main` finish before the first Update. Singletons first obtained later receive updates from the next tick. After advancing a tick on the poll thread, the wheel calls `StartTask` for an independent coroutine for each registered singleton, starting without waiting. Single-threaded builds put it on the current thread's run queue; multithreaded builds put it on the worker queue. A slow singleton does not block other singletons or the wheel. A singleton's next coroutine does not start before its preceding coroutine `co_return`s; ticks or seconds due in the meantime are skipped, not replayed or queued. Updates may `co_await` RPC, Redis, `yield`, and similar operations, but cannot call `CallRedisSync`, `Lookup`, `PullSync`, `Publish`, or `sleep`. Exceptions are reported to the task error handler, the running flag for that update is cleared, and the next tick or second starts normally. In multithreaded builds, update coroutines run concurrently with workers and other singleton updates, so members must be protected as needed. The framework itself uses this mechanism to scan RPC timeouts. `RpcCallManager::OnTickUpdate` scans once per tick.

## Yielding and Durations

Coroutines do not wait inside poll callbacks. `OI::Coro::yield` accepts an integer number of milliseconds or `OI::Timer::MS`. `MS` is converted to milliseconds before suspension. For a positive value, it first switches to the poll thread to call `AddTimer`, then puts the coroutine handle back on the scheduler queue at expiration. For zero or negative values it skips the wheel and simply returns the handle to the queue.

The only application-level duration type is `OI::Timer::MS`. `Milliseconds`, `Seconds`, `Minutes`, `Hours`, and `Days` convert to milliseconds on construction. Use `SteadyMilliseconds()` for a monotonic clock unaffected by system clock adjustment.

Redis timeouts do not use this wheel. A separate 200 ms periodic timer scans the waiting queue, with timeout from `RedisClient.timeout_ms`. The argument to `RedisExpire` is also `MS`, and `PEXPIRE` sent to Redis sets milliseconds. RPC timeouts are scanned each tick by `RpcCallManager::OnTickUpdate`. Buckets still use 200 ms increments, with exact deadlines checked within each bucket and `OI::Timer::SteadyMilliseconds` used for timing. The scanning coroutine runs on a worker thread in multithreaded builds and on the poll thread's run queue in single-threaded builds. Timeout precision depends on one wheel tick (`offset_ms`, normally 10–50 ms).

## Calendar Time and Unix Seconds

`Shift` adds an offset in seconds to a timestamp and clamps results outside the `time_t` range to the appropriate minimum or maximum. Period calculations and same-period or cross-period comparisons still fail on offset overflow or local-time conversion failure. Period calculations return 0 and comparisons return false.

`OI::Timer::DateTime` represents year, month, day, hour, minute, and second, with years from 1 to 9999. `ToUnixSeconds` converts calendar time to signed Unix seconds and `FromUnixSeconds` converts back. Negative Unix seconds represent dates before 1970. Both default to UTC and accept a fixed offset in minutes, such as `480` for UTC+8, in the open interval `(-1440, 1440)`. Fixed offsets do not include daylight-saving rules.

All four conversion interfaces return `std::optional` directly. Success contains the result; invalid input or an out-of-range result returns `std::nullopt`. For example.

```cpp
OI::Timer::DateTime stDate{1970, 1, 1, 8, 0, 0};
auto stTimestamp = OI::Timer::ToUnixSeconds(stDate, 480);
if (stTimestamp)
{
    // *stTimestamp is 0; convert back using the same fixed offset.
    auto stResult = OI::Timer::FromUnixSeconds(*stTimestamp, 480);
}
```

`FormatUnixSeconds` and `ParseUnixSeconds` accept string arguments as `const std::string&` and use C++20 chrono percent formats, defaulting to `%F %T`. For example, `%F` is the date, `%T` the time, `%S` seconds, `%m` month, `%M` minutes, `%z` numeric offset, and `%%` a literal percent sign. Do not use nonstandard `%s`. Formatting outputs UTC. Parsing accounts for the numeric offset in `%z` and assumes UTC if omitted. Parsing requires a complete date, assumes midnight when a date has no time, and must consume the whole input.

```cpp
auto stText = OI::Timer::FormatUnixSeconds(0);
if (stText)
{
    // *stText is "1970-01-01 00:00:00".
    auto stTimestamp = OI::Timer::ParseUnixSeconds(*stText);
    if (stTimestamp)
    {
        // *stTimestamp is 0.
    }
}
```

Parsing uses the private MIT-licensed HowardHinnant/date v3.0.3 headers consistently across platforms. Applications continue to use the interfaces above.
