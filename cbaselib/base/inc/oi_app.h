#pragma once
#include <cstdint>
#include <functional>

namespace OI
{
namespace Base
{
// 提取 --config <路径>，其他参数保留原顺序；未指定时保留调用方的路径。
// Extract --config <path> without reordering other arguments. Keep the caller's path if omitted.
int32_t ParseConfigArgument(int& iArgumentCount, char* vArguments[], const char*& pConfigPath);
int32_t StartFramework(const char* pDefaultConfigPath, int& iArgumentCount, char* vArguments[]);
// 读进程配置，再初始化线程池、定时器、IO 复用。成功返回 0。
// 失败时打印阶段和错误码，返回对应的框架错误码。
// Read process settings and initialize the thread pool, timers and I/O multiplexer. Return 0 on success.
// On failure, print the stage and error code and return the corresponding framework error.
int32_t StartFramework(const char* pConfigPath);
// 启动失败、不进 RunFramework 就要退出时调用：停掉并 join poll 线程，再从 main 返回。
// 否则 exit 的静态析构会和 poll 线程并发，碰到已经析构的会话和管理器。可重复调用。
// If startup fails before RunFramework, stop and join the poll thread before returning from main.
// Otherwise, polling may access sessions or managers during static destruction. Repeated calls are safe.
void StopFramework();
// 跑任务、定时器和协程，直到 RequestStop 或收到退出信号。线程都 join 完才返回退出码。
// Run tasks, timers and coroutines until RequestStop or a shutdown signal. Join all threads before returning the exit code.
int RunFramework();
// StartFramework 成功后调用。模块初始化失败时停止 poll 并返回原错误码，抛异常返回 OI_ERR_FAIL。
// Call after StartFramework succeeds. On module initialization failure, stop polling and return the original code, or OI_ERR_FAIL for an exception.
int RunFramework(const std::function<int32_t()>& fnInit);
}
}
