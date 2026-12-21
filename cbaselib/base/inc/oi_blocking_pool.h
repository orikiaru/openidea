#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>

namespace OI
{
namespace Thread
{
enum class BlockingType : uint32_t
{
	Default,
	Mysql,
	File,
	Sdk
};
// 常驻管理器构造时调用，保证后台池晚于管理器析构。
// Call from the constructor of a process-wide manager so the background pool outlives the manager.
void InitializeBlockingPools();
// 在首次提交前配置。每类固定线程数，队列上限不含正在执行的任务。
// 未配置 Default 使用 4 线程、1024 队列、1024 在途。其他类型必须显式配置。
// iInFlightLimit 是该类型的在途上限，含排队、执行中和完成通知尚未消费的工作。默认 1024。实际在途数还受线程数加队列上限约束。
// Configure before the first submission. Each type has a fixed worker count. Running tasks do not count toward queue capacity.
// An unconfigured Default uses 4 workers, 1,024 queue slots and 1,024 in-flight slots. Configure other types explicitly.
// iInFlightLimit counts queued and running work plus pending completion notifications. The default is 1,024. Worker count and queue capacity also bound concurrency.
int32_t ConfigureBlockingPool(BlockingType iType, size_t iThreads, size_t iQueueLimit = 1024, size_t iInFlightLimit = 1024);
// 该类型还能同时接纳多少工作。未配置或已停止时为 0。
// Number of additional jobs this type can accept. Zero when stopped or unconfigured.
size_t BlockingPoolCapacity(BlockingType iType);
int32_t SubmitBlockingWork(BlockingType iType, std::function<void()> fnWork);
// 关闭入口并排空已接纳任务，只能在非池工作线程调用。
// Close admission and drain accepted jobs. Call from outside the pool's workers.
void StopBlockingPools();
}
}
