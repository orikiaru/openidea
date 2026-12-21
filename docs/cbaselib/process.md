# 进程启动

`main` 按这个顺序。标准例子是 [`ipcserver` 的 `main`](../../modules/ipcserver/src/main.cpp#L8)。

## 接口

| 用途 | 声明 |
| --- | --- |
| 读配置并初始化线程池、定时器、poll | [`StartFramework`](../../cbaselib/base/inc/oi_app.h#L12) |
| 进入主循环，直到停止 | [`RunFramework`](../../cbaselib/base/inc/oi_app.h#L28) |
| 日志客户端 | [`OI::Log::Init`](../../cbaselib/logger/inc/oi_log.h#L52) |
| 日志服自己写本地 | [`InitLocal`](../../cbaselib/logger/inc/oi_log.h#L56) |
| 打一条日志 | [`LOG_INFO`](../../cbaselib/logger/inc/oi_log.h#L112) |
| 服务端开始听 | [`StartServer`](../../cbaselib/net/inc/oi_session_manager.h#L186) |
| 生成的客户端启动 | [`Start`](../../cbaselib/proto/inc/oi_rpc_session_manager.h#L376) |
| 手写直连客户端开始连 | [`StartClient`](../../cbaselib/net/inc/oi_session_manager.h#L185) |

这个示例使用仓库中的 `ipcserver` 配置。业务进程应提供自己的默认配置路径，启动时可通过 `--config` 覆盖。

```cpp
#include "oi_app.h"
#include "oi_errno.h"
#include "oi_log.h"
#include "oi_module_components.h"
#include <cstdio>

int main(int argc, char* argv[])
{
    int32_t iCode = ::OI::Base::StartFramework("../config/ipcserver.toml", argc, argv);
    if (iCode != OI_OK)
    {
        fprintf(stderr, "StartFramework failed: code=%d\n", iCode);
        return iCode;
    }
    return ::OI::Base::RunFramework([]() -> int32_t
    {
        int32_t iStatus = ::OI::Log::Init();
        if (iStatus != OI_OK)
        {
            fprintf(stderr, "Log Init failed: code=%d\n", iStatus);
            return iStatus;
        }
        return ModuleComponents::Start();
    });
}
```

生成的组件先执行 `Init`。声明接收协议的组件随后调用生成的 `RegisterProtocols()`，再由服务端调用 `StartServer()`，生成的客户端调用 `Start()`。手写直连客户端可使用 `StartClient()`。`RunFramework` 的初始化回调失败时停止并等待 poll，再返回原错误码。回调抛异常时记录原因，停止 poll 并返回 `OI_ERR_FAIL`。

`StartFramework` 返回具体失败状态。配置解析、线程池、定时器和 poll 失败时向 stderr 输出阶段、配置路径和错误码，分别为 `parse config`、`thread pool`（检查 `[ThreadPool] threadcount`）、`timer manager`（检查 `[Timer]`）和 `poll`。

手动启动组件也要在初始化成功后、监听或连接前登记协议。若在 `StartFramework` 成功后、进入 `RunFramework` 前提前退出，必须调用 `StopFramework()`。无参数 `RunFramework()` 适用于已完成初始化的调用方。

> **注意：** `logd` 不调用 `OI::Log::Init`。它在自己的管理器初始化之后调用 [`InitLocal`](../../cbaselib/logger/inc/oi_log.h#L56)。

> **注意：** `[ThreadPool] threadcount` 必须大于 0。多线程工人数从这里读。
