# Development Standards

[简体中文](develop.md) | English

Before writing business code or changing the framework, follow these standards and read the relevant topic documents. Ask about uncertain designs instead of deciding unilaterally. Check headers and documentation before calling an interface, and do not invent interfaces.

## 1. Layers

See the [framework class diagram](class-diagram.md) for inheritance and ownership.

- Channel is the I/O layer. TCP, UDP, Unix, and FIFO only send and receive bytes. Session is the protocol layer and handles framing, deserialization, and serialization. Business code must not handle raw packets, parse headers itself, or call `recvfrom` / `sendto` itself.
- Session managers (`ProtoSessionManager` and `ProtoClientManager` components) only manage sessions and forward protocols. A protocol arrives, is forwarded to a logic manager, and the manager handles it, fills the response, and returns an error code.
- A logic manager manages a collection of one kind of entity, including loading, caching, saving, and reading configuration. Operations on an entity belong in its class. For example, `RoomServer` forwards a protocol to `RoomMgr`, which obtains a `Room`; the actual operation is in `Room`.
- Express read, modify, and save as Load, Handle, and Save rather than many helpers that fill structures externally. Pass output parameters directly to the callee to fill.
- Read configuration once in the manager's `Init` and store it in members. The manager passes it as parameters when an entity is handled. Entities do not read configuration themselves.
- Override `CloneSession` to change the session type. Do not add your own parsing layer outside the channel.
- Add missing framework capabilities to cbaselib, add regression coverage, and run the full suite instead of working around them in business code. For example, use `UDP_Channel` with `type = "udp"` for UDP, as described in the net section of the [base library](cbaselib.en.md). For one-way sends on a session, use `Notify(sid)` or `RpcContext::Notify`; for sends by service name or across multiple connections, use `Notify` on `RouteManager` or `ProtoMultiClientManager`, as described in [coroutines](coroutine.en.md). `RpcNotify` is the low-level function for sending by sid. Register handlers on the manager receiving that connection, using `RegisterRpcHandler(&Class::Member)` in its own `Init` or `manager.RegisterRpcHandler(&Class::Member)` elsewhere.
- To call back over the original connection from a handler, use `stContext.Call(request, response, timeout)`. Without an inbound context, use `Call(sid, request, response, timeout)` on the RPC protocol manager. Independent background tasks capture the context by value, but this does not extend the lifetime of the connection or manager and calls still fail after disconnection. Direct clients use their own `Call(request, response, timeout)`; use the corresponding entry points for service names or instances. An instance number on a multi-instance manager is not a sid. Low-level `RpcCall` remains available for compatibility and specialized framework use.

## 2. Modules and Code Organization

- Each module corresponds to one process. Place business code in `modules/<process>/inc` and `src`. Shared code for several processes belongs in `modules/include` or a separate directory, not `src` at the repository root.
- Use `framework.cmake` for the base library. Both this repository's root `CMakeLists.txt` and external projects include it instead of listing libraries again in business projects. Process modules are still generated from the caller's own `module.proto` and added by the caller, as described in [modules](module.en.md). See the integration table in the [base library](cbaselib.en.md) for individual interfaces.
- Declare processes and their server/client components in `protoconfig/module.proto`. `proto_tool` generates the skeleton, as described in [modules](module.en.md). Existing business files are preserved; the generator updates component startup and build manifests.
- Use `--config <path>` at startup to specify a configuration file, for example `ipcserver --config "../config/my server.toml"`. Relative paths are resolved against the process working directory. Without it each process retains its existing default path. ipcserver also accepts its old first positional path argument, with `--config` taking precedence when both are supplied. Missing, empty, or repeated paths and a following option beginning with `--` are rejected. Existing ipcclient and logd probes can appear before or after the configuration argument.
- After `StartFramework` succeeds, pass a module initialization callback returning `int32_t` to `RunFramework(fnInit)`. The main loop starts only if the callback returns 0. On a nonzero result, the poll thread is stopped and joined before returning the original error. If it throws, the reason is logged, polling is stopped, and `OI_ERR_FAIL` is returned. Callers that have already initialized can still use `RunFramework()` without arguments.
- Do not write C-style functions outside classes or use global state. Put externally callable behavior in class members according to responsibility. If a free helper is needed within a file, use an anonymous namespace or internal linkage in a `.cpp`; `inline` or a `Detail` namespace in a public header does not prevent external calls. Handlers are component members registered on that manager using `RegisterRpcHandler(&Class::Member)` / `RegisterNotifyHandler(&Class::Member)`. Do not use friends to put an external function inside a class. Each `ProtoSessionManager` has its own private lock and map for the request handler table, exposed through `BindRpcHandler` / `FindRpcHandler`. The member function's class must inherit `ProtoSessionManager`, and the current manager must be an instance of that class or a derived class at registration, otherwise `std::logic_error` is thrown.
- Store state in members, not static variables or piles of temporary variables.
- Do not casually call `StartTask` in sessions or managers. Tasks are started by framework entry points (`RegisterRpcHandler`, `RegisterNotifyHandler`, or a test manager's `Start`), as described in [coroutines](coroutine.en.md).

## 3. Protocols

- Define all protocol data structures as rpcdata in `.proto` files and use generated `oi_rpcdata_*.h` for serialization. Do not write structures or serialization by hand. Values stored in Redis also use rpcdata directly. Business RPCs are in `rpc.proto`, JSON examples in `json.proto`, and database rows in `db.proto`.
- Every rpc must declare a request and a response. One-way messages with call number 0 do not return a response. The `NotifyPeer` / `NotifyAny` RPC wrappers use nonzero call numbers and receive a default-constructed response on success.
- Define constants and error codes using `enum` and `errordef` in `rpc.proto`. These generate ordinary C enums and do not participate in serialization; fields still use fixed-width integers. See enums and error codes in [modules](module.en.md). Record protocol features not yet supported in `todo.md` instead of creating another system.

## 4. Error Codes

- 0 means success. Framework error codes in `oi_errno.h` are negative; business error codes defined as `errordef` in `rpc.proto` are positive. Handlers `co_return` the error code. Do not add another `iCode` to the response or define separate error codes in business code.

## 5. Time, Timers, and Expiration

- Use framework time. Use `GetTime()` for seconds and `BaseTimerManager::GetCurTickTime()` for tick time. Do not measure time using `std::chrono` directly. Do not use milliseconds when seconds suffice.
- Use `AddTimer` for timers or `co_await OI::Coro::yield(milliseconds)` in coroutines, as described in [timers](timer.en.md). Do not sleep or maintain your own timers.
- For expiration, each object records its own last-active timestamp and cleans up through an existing entry point such as a heartbeat. Do not start a separate scanning task.
- Implement only what the requirement asks for. A cache checks memory on Load and writes back on Save, without adding a consistency scheme. Do not add unrequested precision or fallback behavior.

## 6. Thread Model

- Choose according to load. Use a single thread for a simple forwarding server and multiple threads for a client connected to a Windows UI. Switch using `_SINGLE_THREAD_` in the module's CMake, as described in the [base library](cbaselib.en.md).

Streaming source/sink callbacks must not block poll or retain borrowed spans or views. Returning `OI_ERR_BUSY` means the current chunk was not consumed, and must have no consumption side effects before retry. Regression tests for stream cancellation and release must have observable evidence that the old state was cancelled and released. Verify new request health separately. Ordinary coroutine handlers may finish after client disconnection and discard the response.

## 7. Testing

- For new framework features, prefer extending existing `ipcclient` / `ipcserver` test themes and switches, reusing the relevant configuration, startup, and assertions. Add a new test theme or case only when existing scenarios cannot express the required isolation. Define independent cases in `tools/regression/cases/<group>.py` and register them using the existing approach. Check what `--case all` actually includes and update coverage and ports in the [testing guide](testing.md). The entry point remains `python tools/run_regressions.py`. For example, `udp` corresponds to `TestUdp` and `IpcUdp`.
- Tests start temporary instances of dependencies such as Redis themselves. Do not borrow the user's services or ask the user to start them.
- The full suite runs both multithreaded and single-threaded builds on Windows and Linux. Follow the [testing guide](testing.md), and delegate builds and the matrix to a subagent (see `AGENTS.md`). Application repositories also run their own cases, for example lanroom's `python test\run_cases.py`.
- Build once locally after changing code so clangd's compilation database is current and navigation works. Ninja/Makefiles use `compile_commands.json` in the corresponding build directory. For Visual Studio, build the `oi_clangd_db` target to generate a database in the build directory's `clangd` subdirectory. Configure the editor's clangd arguments with `--compile-commands-dir=<database directory>`, for example `--compile-commands-dir=E:/CoroStack/build-win/clangd` on Windows or `--compile-commands-dir=/home/username/CoroStack-build-gcc13` on Linux, substituting the actual path. Configuring a build does not rewrite `.clangd` in the source directory.
- Distinguish passes, failures, and environmental blockers in reports. Do not remove assertions, relax timeouts, or use retries to conceal failures.

## 8. Submodules, Commits, and To-dos

- When CoroStack is a submodule, application changes do not go into it. If a framework change is actually needed, explain first, commit it separately in the submodule, then update the submodule pointer in the parent repository.
- “Commit” includes committing and pushing the current branch, as described in `AGENTS.md`. Do not change Git configuration or force push.
- Record unfinished work and future capabilities in `todo.md`, including requirements, current status, and a general direction.
