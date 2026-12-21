# 基础库

简体中文 | [English](cbaselib.en.md)

`cbaselib` 编成两套静态库。多线程是 `base_m_static`、`net_m_static`、`proto_m_static`、`timer_m_static`、`logger_m_static`、`redis_m_static`、`http_m_static`。单线程是不带 `_m_` 的同名库，编译时定义 `_SINGLE_THREAD_`。

`_SINGLE_THREAD_` 下 `Mutex` 和 `SpinLock` 的加锁是空操作。多线程的 `Mutex` 是 `std::recursive_mutex`。

## 接入

每一行是一类功能。中间链到接入说明，右边直接跳到声明。注意点写在对应的子文档里，用 **注意** 标出。

| 功能 | 接入 | 接口 |
| --- | --- | --- |
| 类图 | [框架类图](class-diagram.md) | 继承树、组合和索引 |
| 工程 | [工程](cbaselib/project.md) | [`framework.cmake`](../framework.cmake#L1) |
| 进程启动 | [进程](cbaselib/process.md) | [`StartFramework`](../cbaselib/base/inc/oi_app.h#L17) |
| 协程 | [协程](cbaselib/coro.md) | [`StartTask`](../cbaselib/base/inc/oi_coro.h#L784) |
| 请求回包 | [RPC](cbaselib/rpc.md) | [`RpcCall`](../cbaselib/proto/inc/oi_rpc_coro.h#L617) |
| 单向消息 | [单向消息](cbaselib/notify.md) | [`Notify`](../cbaselib/proto/inc/oi_rpc_session_manager.h#L186) |
| UDP | [UDP](cbaselib/udp.md) | [`OpenPeer`](../cbaselib/net/inc/oi_session_manager.h#L167) |
| Redis | [Redis](cbaselib/redis.md) | [`RedisGet`](../cbaselib/redis/inc/oi_redis_string.h#L12) |
| 数据库 | [数据库](database.md) | 连接池、参数绑定与事务 |
| HTTP 客户端 | [HTTP](cbaselib/http.md) | [`Client::Get`](../cbaselib/http/inc/oi_http.h#L84) |
| HTTP 服务端 | [HTTP 中间件](module.md#http-中间件) | `ServerManager::Register` |
| WebSocket 服务端 | [WebSocket 服务端](module.md#websocket-服务端) | `ServerManager::RegisterWebSocket` |
| 时间 | [时间](cbaselib/time.md) | [`AddTimer`](../cbaselib/timer/inc/oi_timer_manager.h#L132) |
| 服务名 | [服务注册](cbaselib/registry.md) | [`Lookup`](../cbaselib/proto/inc/oi_registry_client.h#L38) |
| 锁 | [锁](cbaselib/lock.md) | [`Mutex`](../cbaselib/base/inc/oi_lock.h#L188) |

## 目录

`base` 是进程里的公共件。`Bytes` 是二进制缓冲，`BytesStream` 做序列化，线上整数和浮点统一小端，不看主机字节序。`Config` 读 toml。`ThreadPool` 只有一条协程句柄队列：多线程工人只 `resume` 协程，单线程由 `PumpOnce` 推进协程和 IO。协程任务、`WhenAll`、`yield` 在 `OI::Coro`（`oi_coro.h`），RPC、Redis、HTTP 复用它，不把协程运行时放在协议头里。应用层写协程。`DECLARE_SINGLETON(T)` 提供 `T::GetInstance()`，返回唯一实例的引用，不进入继承链。`FilePath` 检查路径在不在，并补齐中间目录。锁在 `oi_lock.h`，自有代码用 `OI::Thread::Mutex`、`MutexGuard`、`SpinLock`、`SpinLockGuard`、`MutexCond`。`MutexCond::WaitUntil(Mutex&, steady_clock::time_point)` 到截止时间返回 false，不带条件参数，等待要自己写 while 循环。单线程编译下这些加锁和等待都是空实现，`WaitUntil` 直接返回 false。

`BytesStream` 读取上限可嵌套并由守卫恢复；嵌套协议和容器在原流内解码，不另复制子包。RPC 收包在 IO 线程按帧上限完成请求与回包解码；编码仍使用原来的追加和临时缓冲。每个独立帧有逻辑解码预算：`BytesStream` 默认 64 MiB，RPC 会话按 max(64 MiB, 4 × 帧上限) 调用 `SetDecodeBudget`，嵌套容器与多个字段累计共用，读取事务回滚时恢复，下一独立帧重新计数。vector 按元素对象大小计费，map 按键值对象加四个指针估算节点，string 和 Bytes 正文另计；容器扩容余量、分配器与其他内存不精确计入，因此不是精确 RSS 硬上限。

`GetConfigAndAssert` 在读取失败时触发断言，关闭断言的构建仍会执行读取；`TryGetConfigAndReturnFalse` 仅用于返回 `bool` 的函数，读取失败时返回 false。返回错误码的函数应使用 `TryGetConfig` 并自行处理失败。`ParseConfig` 返回错误码，解析失败返回 `OI_ERR_INVALID_ARGUMENT` 且保留已有配置。

`net` 是网络，类型在 `OI::Net`。`Poll` 包 libuv 的事件循环。文件读写改走 Linux io_uring、Windows IOCP 已排期，套接字和文件共用这条完成队列，见 [异步 IO](async-io.md)，现在还没改。`NetSocket`、`AcceptChannel`、`ConnectChannel`、`TcpChannel` 负责监听、连接和收发。`Session` 和 `SessionManager` 管一类连接，组件配置里的 ip、port、type 从这里读。ip 可以是 IPv4、IPv6 或域名。监听只认字面地址。普通 TCP 客户端连接域名时由 poll 发起解析，有 IPv4 时只选其中一个 IPv4，否则只选一个 IPv6；本次连接失败不会顺拨其他候选。解析结果用于本次连接，不覆盖配置中的域名，重连时重新解析。HTTP 客户端另有候选地址顺拨，不能据此推断通用 TCP 也支持。`SendBytes` 只在查会话表时持管理器锁，拷贝数据在锁外、持会话锁做；会话带引用计数，通道销毁时先断开会话到通道的指针再释放引用。创建套接字、绑定地址和启动监听失败分别返回 `OI_ERR_SOCKET`、`OI_ERR_BIND`、`OI_ERR_LISTEN`，原始系统原因保留在日志。TCP 监听在 Linux 上于 `bind` 前打开 `SO_REUSEADDR`，在 Windows 上使用 `SO_EXCLUSIVEADDRUSE`，防止重叠地址的另一个监听抢占端口。进程退出后旧连接可能留在 `TIME_WAIT`；实际重启行为以对应平台回归为准。客户端连出去不走 `bind`。按服务名发现地址在 [服务注册](registry.md)。表由 `registry` 进程管，存在 Redis，应用只连 registry。配置里写了 `<名字>.service` 时，`SessionManager::Init` 先向 registry 查，查不到再用同一段的 ip/port。监听方在 `StartServer` 成功后登记，在线心跳由 `RegistryClient` 的单例秒更新 `OnSecondUpdate` 报告。空间按 registry 的 `[Registry] project/env` 分开。

`type = "udp"` 的组件是 `UDP_Channel`：`StartServer` 和 `StartClient` 都只绑定本端口，绑定通道是唯一读取数据报的通道，这时还没有会话；`co_await StartClient()` 可等待绑定结果。按对端地址各开一条会话和发送通道，每条通道拥有由绑定套接字复制的独立描述符，源端口一致。业务发送时按 sid 选择对端。会话从 `CloneSession` 克隆，业务照常走 `Session` 和 RPC，不碰裸包。端口填 `"0"` 由系统分配，`LocalPort()` 取实际端口。启动不会隐式指定远端；主动发用 `OpenPeer(ip, port, sid)` 显式指定对端并输出会话号，成功返回 `OI_OK`，失败保留原输出，同一地址重复打开返回同一条，地址只认字面 IPv4/IPv6。`GetPeerAddr(sid, addr)` 取对端地址，新会话的 `OnAddSession` 回调中即可查询。发送按 sid 入队，返回成功表示已接纳；相邻 RPC/Notify 完整帧可自动合并，目标大小 1200 字节，超过目标的单帧仍单独发送；原始数据每次独立发送，即使外观像帧也不合并。端口以一个 peer 到通道的哈希表管理对端，遍历有包的通道，每个 peer 使用独立队列；遇到 `EAGAIN` 保留队首，等可写后重试。超过 IPv4 的 65507 字节或 IPv6 的 65527 字节、队列繁忙或 sid 已失效时立即拒绝。入队后本地发送发生硬错误会丢弃该数据报，不自动重发，也不调用 `OnBytesSend`；只有 `sendto` 接受整包才刷新活跃时间。入队成功不表示对端已收到；收到的数据报按整帧解析，坏包只丢这一个，不断会话、不起残包计时。管理器按 `idle_timeout_ms` 检查会话活跃时间（默认 60000），期间没收没发就关会话并走 `OnDelSession`。待发队列里还没发出去的包随会话丢掉，入队成功不保证送达。之后再来包或再 `OpenPeer` 会建新会话。UDP 绑定不开 `SO_REUSEADDR`，两个进程抢不到同一个口；Windows 关掉了 ICMP 端口不可达导致的 `WSAECONNRESET`。UDP 口不向 registry 登记。

`proto` 是自有协议，类型在 `OI::Rpc`。`Protocol` 是协议基类，`Rpc` 是远程调用。`oi_rpc_coro.h` 是协程任务和 RPC 等待。`ProtoClientManager` 只连一台，只在第一次连上前暂存调用。同名多台每台各连一条用 `ProtoMultiClientManager`，见 [服务注册](registry.md) 的「每台各连一条」。按服务名的无状态调用走进程内唯一的 `RouteManager`：`Call`、`CallAll`、`CallMany` 和对应的 `Notify`。一条出站连接的状态（建连、暂存、补发、重连）在 `oi_rpc_peer.h` 的 `PeerConnection`，多连接客户端和路由连接池共用；这两处断线后会暂存并在重连后补发。收包按协议号交给 `RpcCallManager::Deliver`。请求在 poll 线程解开后再启动处理协程，回包在 `FinishSlot` 里解开后再唤醒等待方。请求用接收方管理器的 `FindRpcHandler` 查自己的处理表，不再按协议号克隆存根。组包用 `EncodePbFrame`，收包在会话里直接拆帧。`proto_tool` 是 cmake 时跑的 Python 生成器，输入是 `.proto` 文本。协议解码目前生成宏字段表，编译更便宜；运行更快的 `switch` 编译更贵，由使用方自己选，测量见 [字段分发](pb-dispatch.md)。

`timer` 是分层时间轮，类型在 `OI::Timer`，见 [定时器](timer.md)。应用层时长是 `MS`，由 `Milliseconds`、`Seconds`、`Minutes`、`Hours`、`Days` 构造。

`logger` 是日志客户端，类型在 `OI::Log`。业务进程的 `[Log] mode` 默认是 `remote`，也可显式写 `mode = "remote"`，沿用发送到 `logd` 的行为。`min_level` 默认 `debug`，可设置为 `debug`、`info`、`warning` 或 `error`，级别名称不区分大小写；兼容旧调用的 TRACE 枚举和 `min_level = "TRACE"` 配置均按 debug 处理。低于阈值的日志不会格式化、入队或远发。

日志宏传一个参数时按流插入解释，可在括号里拼成完整的一行；调用返回入队状态。裸字符串中的 `%`、`%%` 和 `%s` 均原样保留，`std::string`、已有 `std::ostringstream` 和支持 `std::ostream` 插入的自定义类型也可直接使用。两个及以上参数沿用 printf 格式化。

```cpp
int32_t iCode = LOG_DEBUG("id=" << id << " value=" << customValue);
LOG_INFO("progress 100% %% %s");
LOG_INFO(sMessage);       // std::string
LOG_INFO(existingStream); // std::ostringstream
LOG_INFO(std::hex << std::setw(4) << id);
LOG_INFO("id=%d", id);   // 多参数 printf 格式化
```

`customValue` 可通过为其类型定义 `std::ostream& operator<<(std::ostream&, const 类型&)` 输出。被级别过滤时，整个单参数表达式不会求值。流插入抛出异常时不会输出半行。

不依赖 `logd` 的进程内异步日志配置示例（加入业务进程的 TOML 配置）：

```toml
[Log]
mode = "local"
root_path = "./logs" # 可省略，默认当前工作目录
min_level = "warning" # 保留 warning 和 error；省略时为 debug
```

本地模式把接纳的日志按接纳顺序追加到 `root_path/local.log.txt`，运行中不再向 stdout 写副本。队列有界，满时返回 `OI_ERR_BUSY`；磁盘故障会暴露出来，调用方应检查返回结果。正常停止时排空队列、刷新并关闭文件，不保证意外掉电时的数据持久化。`OI_OK` 表示已接纳，不表示已经写盘。

远程模式没有活动会话时 `SendLog` 把完整帧放入待发队列，额度为 4 MiB 与发送队列上限中较小者；放不下返回 `OI_ERR_BUSY`，调用方自己决定要不要再试。有活动会话时返回发送接口的结果，失败不自动回退到待发队列。`OI_OK` 只表示当前已接纳，不保证对端已经收到或落盘。远程模式格式化日志入口仍写 stdout；忽略非零返回码可能使文件缺少该条日志。`logd` 自己的服务端在 `cbaselib/logd`。

远程日志由 logd 直接写入其 `[Log] root_path`，不创建日期子目录；四个级别分别使用 `debug_YYYY-MM-DD.log.txt`、`info_YYYY-MM-DD.log.txt`、`warning_YYYY-MM-DD.log.txt` 和 `error_YYYY-MM-DD.log.txt`，日期按日志服本地时间确定。例如 `root_path = "../logs"` 时，2024 年 1 月 2 日的 info 日志写入 `../logs/info_2024-01-02.log.txt`。跨日切换到新日期文件；同日重启会追加到已有文件，保留此前内容。

logd 的 `[Log] max_pending_bytes` 默认 64MiB，所有日志级别共享，包含排队和正在写入、尚未 fflush 的批次及时间前缀。满时保留完整输入帧并暂停该连接读取，写线程完成后通过 poll 恢复；连接关闭后仍排空已读取的完整帧。进程正常退出先排空等待会话，再 join 写线程。logd 自身日志返回 `OI_ERR_BUSY` 表示当前不能接纳，仍已按原规则输出到 stdout；不能在 poll 中阻塞等待磁盘。此限额不含接收缓冲、内核缓冲及分配器开销，不是 RSS 上限。

`python3 tools/run_regressions.py --case log-backpressure` 使用现有 TestLog 发送 64MiB，在 Linux 通过临时 LD_PRELOAD、Windows 通过测试钩子延迟 logd 写盘线程，核对每条落盘正文和行数、实际字节、队列峰值不超限、发生暂停且最终 pending=0；普通日志用例继续验证 1GiB 吞吐。所有测试行正文相同，因此这些断言不能证明逐条 FIFO 或排除丢失和重复互相抵消；TestLog 直接调用 `SendLog`，也没有逐次断言返回码或格式化入口的 stdout。断连时已接纳与被拒绝的各条日志及恢复后的落盘仍需单独验证。全套 `--case all` 包含慢盘用例，两种客户端/服务端线程模式均需运行。

定向用例 `python3 tools/run_regressions.py --case log-contract` 停止真实 logd 并观察客户端断线，由 TestLog 经格式化入口逐条发送带序号日志，直到 4096 字节待发额度返回 `OI_ERR_BUSY`；随后重启 logd，检查所有调用返回码、stdout 中成功和拒绝的序号，以及最终文件中成功序号按顺序各出现一次、拒绝序号不出现、恢复后的末条日志出现一次。它不覆盖活动会话发送失败的竞态，也不保证已接纳日志在任意时刻断电或断连后送达。

`redis` 是连 `redisserver` 的客户端，类型在 `OI::Redis`，字节是 RESP，不进 proto。一条连接上的命令按发送顺序对回包。超时后这条命令仍留在队列里，等它自己的回包来认领，避免后面的应答串位。如果所有在途项均已超时，队列满额时关闭该会话；未满额时从最老队首的截止时间起再等待一个超时周期，仍无回包则关闭。关闭后清理配对项并重连，不自动重放命令。超时单位是毫秒，来自 `RedisClient.timeout_ms`，由 200 毫秒的周期定时器扫描。先到的那个算数。`RedisResult.iStatus` 区分 Ok、Timeout、Disconnected、InvalidArgument、SendFailed、ServerError、ProtocolError、Busy；`bTimeout` 仅在真正超时时为真。错误回执仍保留在共享 `pReply` 中，`if (result)` 只对 Ok 成立。

### Redis 租约锁

应用自行配置并启动 Redis 客户端，包含 `oi_redis_lock.h` 后可单次尝试获取锁：

```cpp
OI::Redis::RedisLock stLock("myservice:login:user-id", 10000);
int32_t iRet = co_await stLock.TryAcquire();
if (iRet != OI_OK)
{
    co_return iRet;
}

// 关键业务操作前检查最近已知的租约状态。
int32_t iLeaseStatus = stLock.LeaseStatus();
if (iLeaseStatus != OI_OK)
{
    // 停止受锁保护的操作，并仍然尝试释放。
}

// 需要确认删除结果时显式等待；析构时也会异步尝试释放。
int32_t iRelease = co_await stLock.Release();
if (iRelease != OI_OK)
{
    // 记录释放失败；是否影响业务结果由调用方决定。
}
```

快捷构造参数是完整 key 和正整数续期间隔（毫秒），Redis 租期默认为该间隔的三倍，不限制总持锁时间；间隔不得超过 `INT32_MAX / 3`。key 由业务加命名空间。`TryAcquire()` 的等待时间为 `uint32_t` 毫秒，默认 0 表示只尝试一次，已被占用返回 `OI_ERR_EXIST`；完整 `uint32_t` 范围内的正值表示限时等待，只有确认被占用才重试，超时返回 `OI_ERR_TIMEOUT`。空 key 或无效间隔返回 `OI_ERR_INVALID_ARGUMENT`。获取返回码直接由 `co_await` 取得。

也可通过配置对象分别指定续期间隔、单次租期和最长持锁毫秒：

```cpp
OI::Redis::RedisLockOptions stOptions{
    .iRenewMilliseconds = 1000,
    .iLeaseMilliseconds = 10000,
    .iMaxHoldMilliseconds = 30000,
};
OI::Redis::RedisLock stLock("myservice:login:user-id", stOptions);
int32_t iRet = co_await stLock.TryAcquire(60000);
```

这里等待获取最多 60 秒，成功后以 1 秒间隔续期、单次租期 10 秒，最长持锁 30 秒。显式租期必须大于续期间隔，且不超过 `INT32_MAX`；租期为 0 时使用续期间隔的三倍。最长持锁期为 0 时不设总时长上限；非零时使用本次获得锁时的 Redis 服务器时间确定绝对截止时间。等待获取的时长、单次租期和最长持锁期互相独立。持锁协程若 `co_await OI::Coro::yield(60000)`，醒来后必须自行检查 `LeaseStatus()`，不能假设锁仍有效；其他请求可能已在硬上限后获得锁。

这是单 Redis 租约。无硬上限时使用 `SET NX PX` 获取，后台核对持有令牌后执行 `PEXPIRE`。设置硬上限时，获取脚本以 Redis 服务器时间计算截止并使用 `SET NX PXAT`；续租脚本核对令牌后使用 `PEXPIREAT`，到期时间不超过该截止。续租失败停止后续续租并保留错误。`LeaseStatus()` 返回本地最近已知状态，包括本地判断超时或续租失败，不是实时查询 Redis。释放通过随机持有令牌比较后删除，过期、已释放或已被其他持有者接管返回 `OI_ERR_NOT_FOUND`，不会删除其他持有者的锁。

显式 `Release()` 或销毁对象取消待定的获取申请时，只唤醒等待者一次；若获取成功回执晚到，按原申请令牌补偿释放。

锁对象不可复制；单把锁可放在栈上，多处共享时使用 `std::shared_ptr<RedisLock>`。最后一个业务引用析构时立即撤销管理器登记并标记结束，下一 tick 统一提交异步比较删除，不等待结果。已挂时间轮的条目只保存租约 ID，到点查不到登记就不启动续租；在途续租回包也会检查取消标记。续租按租约调度，到点只提交一条，成功后才安排下一次，管理器不扫描全表。停服或清理无法提交时不能保证删除执行，租约依靠 TTL 过期清理。需要等待删除回执时，显式 `co_await Release()`。单线程模式下创建协程遵守 poll 线程限制；对象可在其他线程析构。

网络分区、进程停顿或故障切换时，状态查询不能证明操作执行瞬间仍持锁；关键写入仍需数据侧校验或栅栏。网络超时或断连时命令可能已经执行，客户端不自动重放，调用方须结合业务幂等和租约到期处理不确定结果。

`Release()` 只比较并删除本次持有令牌，不会删除其他持有者的锁；持锁授权到期或失效也无法撤销已经执行的外部副作用。

标准命令包含 `oi_redis_cmd.h`；只用原生客户端则包含 `oi_redis.h`，两个入口不循环包含。常用命令不再返回 hiredis 回执：`int32_t iRet = co_await RedisGet("key", stOutput)`，`co_await RedisSet("key", stValue)`。输出为 `std::string` 时直接接收二进制字符串，为 rpcdata 时按模板类型反序列化。写入 rpcdata 使用其现有二进制序列化，不增加额外包头；读写双方须约定同一数据类型，不能靠字节自动推断协议类型。key 和 hash field 均为 `std::string`，支持内嵌 NUL。返回非 0 状态码时不覆盖原输出，数组/字典整份解码成功才提交。内存分配失败或自定义 rpcdata 抛出的其他 C++ 异常仍可传播；自定义输出类型的最终移动赋值应保证不抛异常，不承诺对任意抛异常赋值做事务回滚。

错误码统一为 `int32_t`：0 成功；连接、超时、容量不足沿用 `OI_ERR_CONNECT / TIMEOUT / BUSY`；不存在的标量返回 `OI_ERR_NOT_FOUND`，空字符串和空集合仍然成功；错误 key 类型为 `OI_ERR_REDIS_WRONGTYPE`；其他服务端错误为 `OI_ERR_REDIS`；回执形状错误为 `OI_ERR_PROTOCOL`；rpcdata 内容损坏为 `OI_ERR_DECODE`，序列化失败为 `OI_ERR_ENCODE`。Redis 返回的计数、排名或分数通过输出参数取得，不把它们当错误码。读取 TTL 的 -1/-2 是成功返回的数据，含义沿用 Redis。

命令按五类数据结构提供；统一包含 `oi_redis_cmd.h`，也可按需包含 `oi_redis_string.h`、`oi_redis_hash.h`、`oi_redis_list.h`、`oi_redis_set.h`、`oi_redis_zset.h`。下列名称均加 `Redis` 前缀，同步版本加 `Sync`，返回统一状态码，原生数据通过输出参数取得。

- key/string：Get、Set（可带毫秒 TTL）、SetNx、GetSet、GetDel、GetEx、GetPersist、Append、StrLen、GetRange、SetRange、Incr、Decr、IncrBy、DecrBy、IncrByFloat；Del、Unlink、Exists、Type、Ttl、PTtl、Expire、ExpireAt、PExpireAt、Persist。
- hash：HSet（单字段或 map）、HSetNx、HGet、HMGet、HGetAll、HDel（单字段或字段数组）、HExists、HLen、HStrLen、HKeys、HVals、HIncrBy、HIncrByFloat、HScan。
- list：LPush、RPush、LPushX、RPushX（单元素或数组）、LPop、RPop（单元素或指定数量）、LRange、LIndex、LPos、LInsertBefore、LInsertAfter、LRem、LSet、LTrim、LLen。
- set：SAdd、SRem（单成员或成员数组）、SIsMember、SMIsMember、SMembers、SCard、SPop、SRandMember（单成员或指定数量）、SScan。
- zset：ZAdd（单成员或带分数数组）、ZAddNx、ZAddXx、ZAddChanged、ZRem（单成员或成员数组）、ZScore、ZMScore、ZIncrBy、ZRank、ZRevRank、ZCard、ZCount、ZLexCount；ZRange、ZRevRange、ZRangeByScore、ZRevRangeByScore 及其 WithScores 版本；ZRangeByLex、ZRevRangeByLex、ZRemRangeByRank、ZRemRangeByScore、ZRemRangeByLex、ZPopMin、ZPopMax、ZScan。

范围查询保留 Redis 语义：下标可为负；分数边界传字符串（例如 `"-inf"`、`"+inf"`、`"(10"`），字典边界使用 `"-"`、`"+"`、`"[abc"`、`"(abc"`。反向分数/字典查询的参数顺序是最大值、最小值，正向相反。按字典查询要求参与比较的成员分数相同。分数/字典范围可传 offset、count（默认 0、-1，表示全部）；大量数据应分页。字符串局部修改只接收 string，不对 rpcdata 二进制内容做片段修改。

列表和集合的普通结果为 `vector<string>` 或 `vector<rpcdata>`；hash 全量为 `map<string, T>`；带分数结果为 `vector<RedisScored<T>>`，成员为 `stMember`、分数为 `dScore`。SMIsMember 返回与原生整数回执一致的 `vector<int64_t>`（每项 0/1）。`vector<bool>` 是标准库特化，元素是代理引用，模板解码直接 `static_assert` 拦住。用 `int64_t` 是因为 Redis 整数回执本身是 64 位，和 Lua 等整数数组同一条解码；0/1 用 `int32_t` 也装得下，但超过 32 位的值会按协议错误拒绝，不截断。HMGet 返回 `vector<optional<T>>`，ZMScore 返回 `vector<optional<double>>`，缺失元素是空 optional，保留请求位置，不把整批判成失败。单 key 多元素输入不能为空，空输入返回 `OI_ERR_INVALID_ARGUMENT`。

HScan、SScan、ZScan 返回 `RedisScanPage<T>`：`iCursor` 是下次扫描游标，`stValues` 分别为 map、vector 或带分数 vector。从游标 0 开始，直到返回 0 才结束；中间空页不代表结束，COUNT 是提示而非页大小保证，可能重复返回元素。调用方按业务去重；并发修改时扫描不是快照。MATCH 用原始 Redis glob 匹配，rpcdata 二进制成员通常使用默认 `"*"`。

ZAdd 更新已有成员返回成功，默认计数表示新成员数量，0 不是失败；ZAddChanged 对应 CH，计数包含分数实际变化的成员。SetNx/HSetNx 的 bool 输出表示是否写入。LInsert 未找到 pivot 时返回成功、输出 -1；LPushX/RPushX 对缺失列表输出 0。SPop 返回单元素时空集合为 NOT_FOUND，带数量版本为空数组；LPop/RPop 带数量时缺失 key 仍按 Redis nil 返回 NOT_FOUND。SRandMember 的负 count 允许重复采样。Expire 接收带单位时长，例如 `RedisExpire("key", OI::Timer::Seconds(60), iChanged)`；ExpireAt 是 Unix 秒，PExpireAt 是 Unix 毫秒。

命令语义参照 Redis 官方 [HMGET](https://redis.io/docs/latest/commands/hmget/)、[HSCAN](https://redis.io/docs/latest/commands/hscan/)、[ZRANGEBYSCORE](https://redis.io/docs/latest/commands/zrangebyscore/)、[ZPOPMIN](https://redis.io/docs/latest/commands/zpopmin/)。新增 GetEx/GetDel/LPos/SMIsMember/ZMScore 等接口要求服务端支持对应命令，未知命令保留为服务端错误，不隐式降级或重放。

**单 key 接口约束**

- 常用 Redis 命令提供明确的单 key 接口，key 使用 std::string；值支持 string 和 rpcdata，按模板序列化/反序列化，统一返回 int32_t 错误码。
- 禁止隐式多 key 查询、自动合并成 MGET/MSET 或隐藏跨 key 操作。标准接口可以不提供多 key 能力；不得假设 Redis 集群的不同 key 位于同一槽。
- PING、Lua 及确需多 key 的特殊命令保留原生 CallRedis，由调用方显式指定命令和参数并处理集群约束。
- 输出引用接口的 `co_await` 写法和 0/1 数组类型见 [协程](coroutine.md) 的硬性约束。

标准接口严格只操作一个 key；HGetAll、SMembers、范围查询访问的是同一个 key 的多个元素。没有 MGET/MSET、批量 DEL 或隐式跨 key 合并。集群多 key 操作必须由调用方通过原生接口显式指定并处理同槽要求；当前 redisserver 仍是既有代理，不因此获得 Redis Cluster 的 MOVED/ASK 自动路由能力。

PING、Lua 和特殊选项保留原生 `CallRedis({"PING"})` / `CallRedisSync(...)`，不带输出参数时返回共享 hiredis 回执 `RedisResult`，可用 `GetRet()` 取得统一错误码，并按需读取原始回执/错误文本。需要类型化结果时直接 `co_await CallRedis({"PING"}, sPong)`、`co_await CallRedis({"EVAL", "return 42", "0"}, iNumber)`；同步对应 `CallRedisSync(args, output)`。它们同样返回 int32_t，支持字符串、整数、布尔、double、数组、rpcdata 等输出；Lua 返回 rpcdata 的二进制字符串时直接按指定模板解码。Lua 的 false/nil 在 RESP 中是空值，返回 NOT_FOUND，不擅自转换成 bool false；bool 输出只接受整数 0/1。原生命令不会自动合并或改写 key 参数。

依赖前一步结果的命令分条语句等待和检查，不把多个 `co_await` 与同一输出变量的读写塞进一个 `&&` / `||` 表达式。当前 GCC13 回归中，这种复合写法会产生错误的中间结果判断；分步写法保留每个返回码和结果检查，也便于定位哪条命令失败。

应用层直接使用输出参数，不需要自己解析 hiredis 类型：

```cpp
OI::RpcData::RegInstance stInstance;
const int32_t iRet = co_await OI::Redis::RedisGet("service:one", stInstance);
if (iRet != OI_OK)
{
    co_return iRet;
}
// stInstance 已按其 rpcdata 类型反序列化，可以直接使用。

std::vector<OI::Redis::RedisScored<std::string>> vTop;
const int32_t iRangeRet = co_await OI::Redis::RedisZRevRangeWithScores("rank:one", 0, 9, vTop);
if (iRangeRet != OI_OK)
{
    co_return iRangeRet;
}
// 每项 stMember 是成员，dScore 是分数；输出对象都属于当前协程帧。
```

原生 RedisCall 仍只允许 await 一次，重用在发送前抛 logic_error；标准命令返回 `TaskResult<int32_t>`，可共享等待，命令只执行一次。输入在调用返回前已拷贝/序列化；输出对象须活到任务完成。任务副本不代表输出对象所有权，不能在完成前销毁输出，也不能把同一输出用于同时执行的不同请求。

`RedisClient.max_pending` 默认 65536，包含已超时但尚未收到回执的配对项，满后返回 Busy；全部在途项超时且满额时扫描会关闭会话、释放配对项并重连。重连窗口内请求可能失败；不会自动重试或重放写操作。超时不等于命令未执行，应用不能无条件重试 INCR、LPUSH 等写操作。

语义依据：[GET](https://redis.io/docs/latest/commands/get/)、[ZADD](https://redis.io/docs/latest/commands/zadd/)、[ZRANGE](https://redis.io/docs/latest/commands/zrange/)。


共享上游连接不支持改变连接状态的命令（切库、认证、事务、订阅、CLIENT 等）。代理收到这类命令会记录错误并关闭该下游连接，避免本地错误回包与在途回包错位。阻塞命令仍会阻塞共用该上游的其他会话，生产环境应单独部署这类调用。同步 Redis 调用在 poll 回调里会抛 `std::logic_error`，单线程和多线程都一样；那里应使用协程接口。

`http` 是 HTTP/1.1 客户端，在 `OI::Http`，支持使用 `TlsOptions` 启用 HTTPS 并校验证书链和主机名。外层是 `Client` 的 `Get` / `Post`。连接坐在 `SessionManager` 上：`TCP_Channel` 只管字节，HTTPS 由 `TlsSession` 解密，再由 `HttpSession::OnPlaintext` 解析 HTTP。`Client` 默认从进程共享池复用空闲的 keep-alive 连接，并发请求使用独立会话；构造参数 `bReuse` 传 `false` 时每个请求写 `Connection: close`，收完就关。对端要求关闭、半包断开、解析失败，或当前响应后面还粘着未消费字节时关掉会话，下一个请求再连。`co_await` 之后由 poll 线程收完，再 `Schedule` 把协程句柄交回去，不在回调里 `resume`，也不睡线程。查询参数编码时，ASCII 字母、数字和 `-_.!~*'()` 原样保留，其余字节使用大写十六进制百分号编码。body 按 `Content-Length` 原样发送。单线程模块链 `http_static`，多线程模块链 `http_m_static`。服务端同在 `OI::Http`，通过会话管理器接收请求并启动处理协程。

`port` 是套接字的平台差异。`port/win` 给 MSVC 补头文件。

`3rd` 放进来一起编的第三方代码：`cpptoml`、`libuv`、`hiredis`、`jsoncpp`、`wslay`。`webserver` 使用基础库 HTTP 服务端监听端口，WebSocket 使用 Wslay 处理帧；JSON 只用 JsonCpp。Windows 的事件循环用 libuv 自己的实现。

`include` 是给业务包含的汇总头：`oi_header.h`、`oi_base.h`、`oi_net.h`。

### 容器二进制格式

PB 每个字段只有一条 `uint32 index + uint32 bytesize + payload`，整数和长度均为小端。`vector` payload 是 `uint32 count` 后逐个流式元素；`map` payload 是 `uint32 count` 后逐对流式 key/value。嵌套容器递归使用相同格式；标量定宽，流式 string 和 Bytes 保留原长度前缀。流式 rpcdata 使用 `uint32` 字节长加完整对象，PB 字段中的 rpcdata 仍使用字段自身的长度，不额外嵌套流式长度。空容器仍有一个 count 为 0 的字段。

容器解码先检查数量与剩余字节，再逐项解码到临时容器，成功后替换输出；字段内多余字节、截断和重复 map key 会被拒绝；生成的 rpcdata 使用按字段号排序的静态字段表，表项由无捕获回调读取成员，每次解码用局部数组记录已见字段；各结构共用底层解码循环，不生成逐结构 switch；它拒绝重复的已知字段，允许字段乱序和未知字段。旧版容器格式和新版不兼容，通信两端须同步升级；持久化的旧容器 blob 须使用旧版本读取后迁移为新格式，不能直接交给新版解码。

## 进程里谁先起来

时序在 [时序图](sequence-diagram/README.md)。生成的 `main` 按以下顺序启动。

1. `OI::Base::StartFramework(默认配置路径, argc, argv)` 读取配置并初始化日志输出、线程池、定时器和 poll。初始化失败时返回对应的错误码。配置解析、线程池、定时器和 poll 失败会向 stderr 输出配置路径、错误码及阶段（`parse config`、`thread pool`、`timer manager`、`poll`），线程池和定时器阶段可分别检查 `[ThreadPool] threadcount` 和 `[Timer]`。
2. `RunFramework(fnInit)` 的初始化回调先调用 `OI::Log::Init`，再调用生成的 `ModuleComponents::Start`。声明接收协议的组件初始化后调用生成的 `RegisterProtocols()`，服务端调用 `StartServer()`，生成的客户端调用 `Start()`。手写直连可用 `StartClient()`。
3. 回调返回非零时停止并等待 poll，返回原错误码。抛异常时记录原因，停止 poll 并返回 `OI_ERR_FAIL`。成功才进入主循环。

手动启动时也应在初始化后、监听或连接前登记协议。`StartFramework` 成功后若在进入 `RunFramework` 前提前退出，先调用 `StopFramework()`。无参数 `RunFramework()` 用于已完成初始化的调用方。

`logd` 不调 `OI::Log::Init`，不作为日志客户端连自己。它在 `LogManager::Init` 之后调 `OI::Log::InitLocal`，自己的日志直接进本地文件。

`[ThreadPool] threadcount` 是多线程工人数，必须配且大于 0，否则 `ThreadPool::Init` 返回 `OI_ERR_INVALID_ARGUMENT`。旧键 `normal`、`urgent`、`queue`、`max_task_count` 不再读取。线程池没有任务队列，只有一条协程句柄队列。

## 发送缓冲限额与同步等待

普通 TCP/RPC 组件段支持 `max_receive_buffer_bytes`，默认 67108872 字节（64 MiB + 8），限制每会话尚未解析的输入；对 RPC 而言包含 8 字节帧头。默认按内网对端可信放宽；面向游戏客户端等外部连接的入口应在组件段收紧，例如只配 `max_receive_buffer_bytes = 1048576`，正文上限自动取它减 8（1048568）。TCP 首次读取按 4096 字节（4 KiB）申请，随后按需增长且不超过接收限额，不在连接建立时预分配整个限额。RPC 组件另支持会话级 `max_frame_bytes`（正文上限，默认 67108864 字节即 64 MiB，未配时取接收限额减 8）与 `incomplete_frame_timeout_ms`（默认 10000）。接收限额至少为正文上限加 8 字节帧头；这些配置须满足初始化校验。服务端请求与客户端回包两端均检查，包头声明超限立即断连；残包从首次出现开始计时，滴流不延期，完整包取消计时，空闲连接不启动计时。这些限制与 `[Rpc]` 已接收请求的执行额度及每帧逻辑解码预算（max(64 MiB, 4 × 帧上限)）相互独立，也不是整个进程的 RSS 上限。

HTTP 使用独立额度：客户端 `kMaxHeader + kMaxBody`（64 KiB 头部加 8 MiB 正文），不跟随普通 TCP/RPC 的接收默认值；普通缓冲正文既有 8 MiB 限制不变，服务端也保留自己的头部/正文限制。流式正文另按其接口处理，见 [HTTP](cbaselib/http.md)。

Redis 超时扫描直接运行在 poll 的 200ms 周期计时器上，工人上调用同步接口不会堵住这次扫描。超时项先保留到对应回执或断连，防止响应串位；全部超时后按满额或老队首额外一个超时周期的条件关闭会话，避免永久占满。`--case redis-queue-timeout` 通过现有 TestRedis 的 `[Regression] redis_queue_timeout` 开关复测；`--case rpc-ingress` 注入超大声明、残包、滴流和合法边界分片后，再运行现有回声负载。这两项已纳入 `--case all`。

各网络组件配置段可设置 `max_send_queue_bytes`，默认每条连接 67108864（64MiB），配置必须为正数。计数包括会话和通道内尚未交给操作系统的字节，缓冲移动不恢复额度，实际写出才恢复。不是整个进程 RSS 上限，也不包含内核缓冲；大于配置上限的单条消息同样被拒绝，需要按业务大小调整配置。

连接已关闭或容量不足时 `SendBytes` 分别返回 `OI_ERR_CONNECT` 或 `OI_ERR_BUSY`，不追加半条消息。客户端 RPC 按发送失败结束等待；日志调用方可让出后重试，框架不自动重放写请求。服务端 RPC、Redis 和注册服务若无法排入回复，会关闭该连接，避免无声丢回复或 RESP 配对错位。会话关闭状态通过原子变量发布，缓冲仍由框架 Mutex 保护，单线程下该锁为空操作。

`CallRedisSync`、`RegistryClient::Lookup`、`PullSync`、`Publish` 不能在 poll 回调（含定时器回调）里调，适合在启动阶段调用。Redis 运行期用 `co_await` 版本。`Lookup`、`PullSync`、`Publish` 在 poll 回调里且需要真正等待（已配置 `[Registry]`）时会抛 `logic_error`。运行期选路读 `Snapshot` 的本地缓存。登记、心跳和整量拉取由 `RegistryClient` 的单例秒更新 `OnSecondUpdate` 协程做：每秒一次，上一次没结束就跳过；`Snapshot` 未命中不立刻拉取，由下一次秒更新拉。路由缓存未命中最多再等 min(剩余预算, 3000ms)。`CallRedisSync` 在 poll 回调里两种线程模式都抛 `logic_error`。在协程里直接调这些同步接口：多线程会占住一个工人；单线程的 `CallRedisSync` 先扫一次超时，再在当前协程里转 `PumpOnce`，等待期间会跑其他协程和 IO。注册表这几个在单线程里只转 `PollWait(1)`，不跑协程队列。只建议测试或特殊场景使用。

HTTP 客户端忽略临时 1xx 响应并继续读最终响应（最多 16 个，101 升级不支持）；204/304 在头部完成后结束，不等待 EOF。长度字段必须是完整十进制数；重复的 Content-Length（数值相同也拒绝）、同时出现 Transfer-Encoding 和 Content-Length、未支持的传输编码、损坏的 chunk 长度及数据分隔符均按协议失败处理。chunked 支持扩展和 trailer。

客户端建连和服务地址切换统一在 poll 线程执行。`StartClient()` 调用即发起非阻塞连接，返回可等待对象；忽略对象为异步启动，`co_await StartClient()` 等结果（成功为 `OI_OK`，失败、地址切换或停止入口时返回对应错误码）。没有同步布尔开关。已有连接时成功，建连中的并发调用共享同一代连接；旧代次迟到的成功或失败不能改变当前状态。等待不占线程，管理器须覆盖网络操作生命周期。

Redis 入队、发送、解析和断连处理都在 poll 线程，等待项与实际发送使用同一个 sid；收包必须携带 sid，旧会话的数据直接丢弃。新连接会先结束旧等待再重建解析器。Redis 单条超时并不立即重置连接；全部在途项超时后按上述条件关闭会话。注册发现走标准 RPC，调用号和会话号共同匹配回包；发送失败、超时和断连独立完成对应调用，不因单条超时重置连接。

二进制 bool 字段只接受字节 0 和 1，其他值抛 ParserException，保留输出值及读取位置；普通流和字段格式都做相同校验。HTTP 在完成、失败或超时时先释放请求和原始响应缓冲容量，再唤醒调用方；晚到的超时仅持有轻量状态，不保留大包。

停服时，ThreadPool 先发布 StopRequested，再在 poll 上运行初始化阶段注册的停止回调，最后通知工人退出并 join，之后才停止 poll。Redis 的停止回调以 Disconnected 结束等待并关闭连接；停止后同步/协程 Redis 新调用直接失败，不再排到已退出的网络循环。停止回调不能阻塞；业务自身的 TaskScope 仍须按协程文档在正常退出前 Join。

正常停服和初始化失败收尾都会在 poll 线程、当前回调退出后关闭框架接管的已建立 TCP 会话；正常停服先执行已有停止回调。清理移除 sid、释放通道持有的会话引用，并由协议层关闭残帧计时器；逻辑上已关闭但通道尚未物理回收的会话也会收尾。外部仍持有的引用到其最终释放时才销毁对象；仅借用的 watch 保持原有归属。

redisserver 的 `[Redis] ip` 和 `port` 指定上游地址；`port` 必须是完整的十进制数字字符串，数值范围为 1 到 65535，不接受符号、空白或其他字符。配置缺失或端口不合法时初始化失败。

redisserver 的 `[Redis] max_pending_bytes`（默认 64MiB）和 `max_pending_commands`（默认 65536）按每条上游连接计费，字节数包含完整 RESP 请求；收到回执或上游断连时归还额度，不因客户端超时而提前归还。任一额度不足就保留未发送命令并暂停该下游读取；两项都降到各自限额一半后恢复，并先处理已有输入缓冲。恢复通过 `Poll::PostOnLoop` 排到后续事件循环，不再依赖时间轮；每轮按等待队列轮转，每个会话最多转发一条命令，未处理完的排队尾。额度不足的大请求保留队首，避免被小请求持续挤占；新到请求不能越过已有等待者。单条命令超过字节限额会关闭下游连接，解析长度时即拒绝，不能等待一个永远凑不齐的额度；格式错误或超限时记一条 `redisserver rejects malformed or oversized command sid=... limit=...` 错误日志。当上游在途命令的下游会话均已失效时，代理释放旧上游并重连；停读可能使 FIN 暂时不可见，存在下游因额度暂停且上游持续无回执达到 `[Redis] backpressure_timeout_ms`（默认 30000，必须为正）时，单线程秒更新关闭已发命令的下游会话并重建上游，未发送的等待者由额度归还唤醒。已发送命令不重放，断连和短暂重连期间调用可能失败；写操作是否执行仍须由业务确认。这是请求积压上限，并非进程 RSS 上限：分配器容量、下游输入缓冲、内核缓冲及响应内存另计。

复测使用 `python3 tools/run_regressions.py --case redis-shutdown`、`redis-backpressure-bytes`、`redis-backpressure-count`；用例都在现有 TestRedis，通过临时配置的 `[Regression] redis_shutdown / redis_pressure / redis_oversized` 启用。停服测试在同步等待时发送 SIGTERM；背压测试暂停并恢复本机 Redis，检查限额、内存增量及 64 条大响应逐条配对，还验证超大命令拒绝后的重连。`--case all` 包含这三项，需在两种线程模式分别运行。

`Poll::CallOnLoop` 在 poll 线程上可以立即执行；`PostOnLoop` 始终入队。每次只消费进入时已有的一批操作，回调中新投的操作留到下一次唤醒，防止递归执行及持续自投递饿死 IO。

新增 `--case redis-fairness`：TestRedis 建立两条真实下游连接，在上游额度为 1、服务端时间轮 tick 为 1000ms 时发送 64+1 条命令；驱动通过 Redis MONITOR 核对后者最迟第三条执行，并检查全部回复和恢复耗时。`TestTaskStart` 覆盖不 await 即启动，以及 poll 回调里新建任务只入队。`TestConnect` 覆盖延迟投递不内联、首次和重复建连、32 个并发建连等待者。`TestTaskShare` 覆盖完成后再 await。两项纳入 `--case all`，单、多线程分别复测。

共享 Redis 上游禁止 `SCRIPT DEBUG` 子命令（大小写不敏感，所有模式均拒绝；子命令内嵌 NUL 也拒绝，防止 C 字符串比较截断绕过），避免调试模式污染其他下游的 EVAL/PING；SCRIPT LOAD 和 EVALSHA 保留。普通 TestRedis 回归强制使用一条上游，以两条下游验证调试命令被断开、另一条仍收到正常脚本结果，并验证重连后的 PING 与脚本加载/执行。

过滤同时覆盖 hiredis 自己识别的异步状态命令，包括 PMONITOR 和命令名内嵌 CRLF 的监控/订阅/退订变体；不能只依赖 Redis 返回未知命令错误，因为 hiredis 在收到回复前就已改变连接状态。这些命令按已有规则关闭发起的下游连接，共享上游及其他下游保持可用。

HTTP Call 与 RPC/Redis 请求一样只能 await 一次，重复等待、并发等待或等待已移走对象会抛出 std::logic_error；要重复请求须重新调用 Get/Post。建连返回的 TaskResult 则支持复制和多个协程共享结果，区别在于不会重复提交业务请求。


## RPC / Redis 异常诊断

RPC 服务端解包、handler、响应序列化及发送异常通过现有日志接口记录 `rpc failure`：包含 `stage`、`token`、`call`、`sid`、`proto`、`ret` 和原始异常 `reason`。调用号尚未解出时为 0；非标准异常记为 `non-std exception`。保留原来的错误回执和任务异常钩子，日志异常不能阻止回包或连接清理。

Redis 收到错误回执时记录 `redis failure stage=server_reply`，包含进程内唯一 `request`、`sid`、命令名 `command` 和 Redis 原始错误 `reason`。迟到的错误仍记录并标记 `late=1`，不重复唤醒任务；hiredis 解析失败则记录 `reader_feed` / `reader_reply` 及原始 `errstr`，随后执行原有失败清理。

错误正文最多输出 4096 字节（转义后的长度），截断标记为 `truncated=1`；换行、NUL、其他控制字符及反斜杠按 `\xHH` 转义，保留可辨识的原始内容。命令名最多取 64 字节，不附加 key、value、Lua 脚本或请求正文。原始错误文本本身可能含业务内容，业务异常消息不要包含凭据或敏感值；这里不声称能自动识别任意错误文本中的秘密。日志正常走 stdout 和 logd，写日志抛异常时退回 stderr，不能把这条兜底误认为日志服已经落盘。


Redis 上游连接断开时，代理在 hiredis 释放上下文前记录 `redis upstream disconnect`：连接索引、host、port、回调 status、hiredis error 及原始 reason。沿用诊断文本的控制字符转义、截断标记及本地刷新；写日志异常不阻止原有自动重连。正常主动断开可能没有错误文本，异常断开保留 hiredis 的具体原因，不只输出通用 `redis down`。

Redis 客户端发送预算不足（包括单条命令超过预算）返回 `OI_ERR_BUSY`，发送时会话已关闭返回 `OI_ERR_CONNECT`，其他发送失败才返回通用失败。被拒绝的请求从等待队列中回滚，不占用后续回执的位置；失败不覆盖输出、不自动重试。发送诊断使用 `stage=send`，记录请求号、会话、命令名、底层错误码和请求字节数，不输出 key/value。
