#pragma once
#include <atomic>
#include <exception>
#include <coroutine>
#include <deque>
#include <map>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <list>
#include <memory>
#include <type_traits>
#include <utility>
#include "oi_config.h"
#include "oi_singleton.h"
#include "oi_lock.h"
#include <cstdint>

namespace OI
{
namespace Thread
{
// 协程、定时器、停止回调等调度入口的异常统一报到这里；处理器不得抛异常，nullptr 恢复 stderr 报告。
// Report coroutine, timer and shutdown callback exceptions here. The handler must not throw. Pass nullptr to restore stderr reporting.
using TaskErrorHandler = void (*)(std::exception_ptr);
void SetTaskErrorHandler(TaskErrorHandler fnHandler);
void ReportTaskError(std::exception_ptr stError) noexcept;

class ThreadPool
{
	DECLARE_SINGLETON(ThreadPool)
	ThreadPool() = default;
	// RequestStop 已调用。之后 AddStopHandler 拒绝注册。
	// RequestStop has been called. AddStopHandler now rejects registration.
	std::atomic<bool> m_bStopRequested{false};
	// 保护停止回调列表。
	// Protect the stop handler list.
	::OI::Thread::Mutex m_stStopHandlerMutex;
	// 停止时在 poll 线程执行，回调不可阻塞。
	// Run on the poll thread during shutdown. Callbacks must not block.
	std::vector<void (*)()> m_vStopHandlers;
	// 跑完停止回调，置 bStop 并唤醒卡在 StartWork 里的线程。
	// Finish stop handlers, set bStop and wake threads waiting in StartWork.
	void FinishStop();

  public:
	struct ThreadData
	{
		// 协程句柄运行队列。工人取到就 resume，挂起后线程立刻去拿下一个。
		// Queue of runnable coroutine handles. Each worker resumes a handle and takes the next one as soon as the coroutine suspends.
		std::deque<std::coroutine_handle<>> vCoroutines;
		std::deque<std::coroutine_handle<>> vStopCompletions;
		// 正睡在 stCondition 上的工人数。为 0 时投递不用 notify，省一次 futex。
		// Number of workers sleeping on stCondition. Skip notification and a futex call if none are asleep.
		int32_t iIdleThreadCount = 0;
		// 多线程工人数，配置 [ThreadPool] threadcount。
		// Worker count from [ThreadPool] threadcount in multithreaded builds.
		int32_t iThreadCount = 0;
		// 保护运行队列和空闲计数。
		// Protect the run queue and idle worker count.
		::OI::Thread::Mutex stMutex;
		// 没有协程可跑时，空闲工人睡在这里。
		// Idle workers wait here while no coroutine is ready.
		::OI::Thread::MutexCond stCondition;
	} stThreadData;

	// 单线程每轮先排空已经在队列里的协程。由协程运行时注册。
	// Registered by the coroutine runtime to drain previously queued coroutines before each single-threaded iteration.
	bool (*fnDrain)() = nullptr;
	// 队列里还有留到下一轮的协程时返回真。PumpOnce 据此不堵在 poll 上。
	// Return true if coroutines remain queued for the next round so PumpOnce will not block in poll.
	bool (*fnPending)() = nullptr;
	// 工人 resume 协程的入口。运行时用来标记正在跑协程，并释放跑完的根协程。
	// Workers resume through this entry point so the runtime can track execution and release completed root coroutines.
	void (*fnResume)(std::coroutine_handle<>) = nullptr;
	// 停止回调已经跑完。工人看到后退出，StartWork 被唤醒。
	// Stop callbacks have finished. Workers may exit and StartWork wakes up.
	std::atomic<bool> bStop{false};
	// RequestStop 写入，RunFramework 把它交回 main。
	// Set by RequestStop and returned to main by RunFramework.
	int32_t iExitCode = 0;
	// StartWork 拿着它等停止完成。
	// StartWork holds this lock while waiting for shutdown to complete.
	::OI::Thread::Mutex stStopMutex;
	// 停止回调跑完后 Signal，叫醒 StartWork。
	// Signal after stop handlers finish to wake StartWork.
	::OI::Thread::MutexCond stStopCondition;

  public:
	// 读 [ThreadPool] threadcount。单线程固定 1。键缺失、类型不对或值不大于 0 时返回 false。
	// Read [ThreadPool] threadcount. Single-threaded builds use 1. A missing, mistyped or nonpositive value returns false.
	int32_t Init();
	// 多线程把协程句柄放进运行队列并叫醒一个工人。不分配 CoroTask。
	// In multithreaded builds, queue the coroutine handle and wake one worker without allocating a CoroTask.
	void PostCoroutine(std::coroutine_handle<> stHandle, bool bStopCompletion = false);
	// 进入主循环直到停止。单线程在调用线程里 PumpOnce；多线程拉起工人并等它们退出。
	// Run until stopped. In single-threaded builds call PumpOnce on this thread. Otherwise start workers and wait for them to exit.
	void StartWork();
	// 单线程主循环及同步适配器共用：协程和 IO 都必须推进。
	// Shared by the single-threaded main loop and synchronous adapters. Both coroutines and I/O must progress.
	void PumpOnce();
	// 初始化时注册；停止开始后拒绝注册。回调在 poll 上执行且不可阻塞。
	// Register during initialization. Registration closes when shutdown begins. Handlers run on the poll thread and must not block.
	int32_t AddStopHandler(void (*fnHandler)());
	// 已经 RequestStop，新的停止回调不再接受。
	// RequestStop has closed registration for new stop handlers.
	bool StopRequested() const
	{
		return m_bStopRequested.load();
	}
	// 先关闭入口并执行停止回调，再置 Stopping 并通知工人，join 完最后停止 poll。
	// SIGINT、SIGTERM、SIGQUIT 也走这里，退出码为 0；重复请求不重复执行回调。
	// Close admission, run stop handlers, set Stopping and notify workers. Join workers before stopping poll.
	// SIGINT, SIGTERM and SIGQUIT use this path with exit code 0. Repeated requests run the handlers only once.
	void RequestStop(int iCode);
	// 停止回调已经跑完，工人可以退出。
	// Stop handlers have finished and workers can exit.
	bool Stopping() const
	{
		return bStop.load();
	}
	// RunFramework 交回 main 的退出码。
	// Exit code returned to main by RunFramework.
	int32_t ExitCode() const
	{
		return iExitCode;
	}
	// 注册单线程每轮排空协程的函数。
	// Register the coroutine drain function used each round in single-threaded builds.
	void SetDrain(bool (*fnFunction)());
	// 单线程这一轮没跑到、但已经挂进协程队列的。yield(0) 靠它留到下一轮。
	// Coroutines queued for a later single-threaded iteration. This is how yield(0) defers execution.
	void SetPending(bool (*fnFunction)());
	// 工人通过它 resume 协程。协程运行时借此标记“正在跑协程”并释放跑完的根协程，不在 base 里直接依赖 proto。
	// Workers use this hook to resume coroutines. The runtime tracks execution and releases finished roots without a direct dependency from base to proto.
	void SetResume(void (*fnFunction)(std::coroutine_handle<>));

	// 多线程开一条独立线程，句柄交给调用方 join。线程函数要等 stOutput 写好才开始跑。单线程直接断言失败。
	// Start a separate thread and return its handle for the caller to join. The function waits until stOutput is set. Single-threaded builds assert.
	static int32_t CreateSpecThread(std::thread& stOutput, void* (*fnThreadHandle)(void*), void* pArgument);
	// 忽略 SIGPIPE 和 SIGHUP，避免对端关掉连接时把进程打死。
	// Ignore SIGPIPE and SIGHUP so a peer closing the connection cannot terminate the process.
	static void InitIgnoreSig();
	// 把指定信号恢复成默认处理。
	// Restore the default disposition for the specified signal.
	static void InitUnIgnoreSig(int iSig);

  private:
	void DrainStopCompletions();
	// 单线程主循环：反复 PumpOnce，直到 Stopping。
	// Single-threaded main loop. Call PumpOnce until Stopping.
	void SingleThreadStartWork();
	// 多线程主循环：拉起 threadcount 个工人，等停止完成后 join，再停 poll。
	// Multithreaded main loop. Start threadcount workers, wait for shutdown, join the workers and stop poll.
	void MultiThreadStartWork();
};
}
}
