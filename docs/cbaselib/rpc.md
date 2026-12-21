# 请求回包

一条 rpc 有请求和回复，共用一个协议号。0 成功，负数是框架错误，正数是业务错误。细节见 [协程](../coroutine.md) 的服务端和客户端。

## 接口

| 用途 | 声明 |
| --- | --- |
| 从形参推出，含成员函数 | [`RegisterRpcHandler`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L58) |
| 显式请求类型 | [`RegisterRpcHandler`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L96) |
| 显式请求和回包 | [`RegisterRpcHandler`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L101) |
| 回调本次请求的原会话 | [`RpcContext::Call`](../../cbaselib/proto/inc/oi_rpc_coro.h#L65) |
| 指定会话调用，结果写入输出 | [`ProtoSessionManager::Call`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L173) |
| 客户端这条连接 | [`ProtoClientManager::Call`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L284) |
| 按服务名任选一台 | [`RouteManager::Call`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L560) |
| 多连接任选一台 | [`CallAny`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L481) |
| 带响应体的结果 | [`RpcResult`](../../cbaselib/proto/inc/oi_rpc_coro.h#L533) |

普通模块在组件声明中列出接收的协议，由生成代码登记。下面的手动登记示例适用于未由模块声明生成注册的接入：

```cpp
::OI::Rpc::RpcTask RoomServer::HandleJoin(const ::OI::Rpc::RpcContext& stContext, const ::OI::RpcData::JoinReq& stRequest, ::OI::RpcData::JoinRes& stResponse)
{
	co_return co_await RoomMgr::GetInstance().Join(stContext, stRequest, stResponse);
}

int32_t RoomServer::Init()
{
	RegisterRpcHandler(&RoomServer::HandleJoin);
	return ::OI::Rpc::ProtoSessionManager::Init();
}
```

```cpp
auto& stRoute = OI::Rpc::RouteManager::GetInstance();
const int32_t iRet = co_await stRoute.Call("gameserver", stRequest, stResponse, ::OI::Timer::Seconds(3));
if (iRet != OI_OK)
{
	co_return iRet;
}
```

> **注意：** 平时按服务名调用，见 [服务注册](../registry.md)。处理函数回调原会话用 `stContext.Call(请求, 回复, 时长)`；没有入站上下文时用 RPC 协议管理器的 `Call(sid, 请求, 回复, 时长)`。`ProtoClientManager::Call` 用于有状态的直连对端。独立后台任务按值捕获上下文不延长连接或管理器寿命，断线后仍失败。

> **注意：** 处理函数 `co_return` 错误码。回包不再另带一个 `iCode`。失败时框架不序列化回复体。

> **注意：** 普通模块按组件声明生成登记，不再手动重复登记。手写接入时注册是会话管理器的成员调用：在自己的 `Init` 里写 `RegisterRpcHandler(fn)` 或 `RegisterRpcHandler(&类::成员)`；在别处写 `管理器.RegisterRpcHandler(fn)`。请求处理表是 `ProtoSessionManager` 的私有锁和 map，按管理器各存一份，登记 `BindRpcHandler`，查找 `FindRpcHandler`（实现在 `oi_rpc_session_manager.cpp`）。只有登记到接收该连接的那个管理器上才生效。同一管理器重复登记同一协议号记日志并抛 `std::logic_error`，不覆盖，模块初始化失败退出。

> **注意：** `RegisterRpcHandler(fn)` 从形参推出类型。显式写 `RegisterRpcHandler<Req>(fn)` 或 `RegisterRpcHandler<Req, Res>(fn)`，这两个重载收自由函数或 lambda。成员函数在登记时把当前管理器 `dynamic_cast` 成所属类：当前对象必须是该类或其派生，否则抛 `std::logic_error`。该类还须继承 `ProtoSessionManager`。

> **注意：** 输出引用版 `RpcCall` 先看返回码，再读输出。非 0 时输出保持调用前的值。时长用 [`OI::Timer::MS`](../../cbaselib/timer/inc/oi_duration.h#L71)，默认 [`Seconds(180)`](../../cbaselib/proto/inc/oi_rpc_coro.h#L619)。

> **注意：** 不带输出的直连等待对象只能 `co_await` 一次。再次等待或等待已经移走的对象会抛 `std::logic_error`。

> **注意：** 服务端额度满返回 `OI_ERR_BUSY`，不创建业务协程。框架不自动重放。`Rpc.max_inflight_count` 等仍在第一次用到时读取，非法配置让 `ProtoSessionManager::Init` 返回 `OI_ERR_INVALID_ARGUMENT`。

> **注意：** 请求在 poll 线程的 `Deliver` 里解开，解不开直接回失败，不进处理函数。回包在 `RpcCallManager::FinishSlot` 里解开，然后再把等待协程排回队列。

> **注意：** 超时由 `RpcCallManager::OnTickUpdate` 每跳扫描，按 200 毫秒刻度分桶，桶内用精确截止时间。精度取决于时间轮一跳（`offset_ms`），不另挂定时器扫队头。单向消息见 [单向消息](notify.md)。
