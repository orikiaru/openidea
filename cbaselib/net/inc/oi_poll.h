#pragma once
#include <thread>
#include <cstdint>
#include "oi_singleton.h"
struct uv_loop_s;
struct uv_timer_s;
namespace OI::Thread
{
class ThreadPool;
}
namespace OI
{
namespace Net
{

class Channel;
class TCP_Channel;
class SessionManager;

// 套接字在 poll 上关心的事件。REG 表示读或写至少打开了一个。
// Socket events watched by poll. REG means that reading, writing or both are enabled.
enum IO_EVENT_MASK
{
	IO_EV_READ = 0x001,
	IO_EV_WRITE = 0x004,
	IO_EV_ERR = 0x008,
	IO_EV_REG = IO_EV_READ | IO_EV_WRITE,
};

class Poll
{
	DECLARE_SINGLETON(Poll)
	friend class ::OI::Thread::ThreadPool;
	friend class UDP_Channel;
	friend class SessionManager;
	void CloseTcpSessions();
	void DrainStopOutput(void (*fnDone)());
	// loop 接管已初始化的计时器，和本通道的 watch 一起关闭。
	// The loop takes ownership of the initialized timer and closes it with the channel watcher.
	void AdoptWatchTimer(Channel* pChannel, uv_timer_s* pTimer);
	struct State;
	std::unique_ptr<State> m_pState;
	Poll();
	int32_t RegisterOnLoop(Channel* pChannel, int32_t iMask, TCP_Channel* pOwnedTcp = nullptr);
	// 跑 libuv 的线程。单线程就是调用 Init 的那条。
	// Thread running libuv. In single-threaded builds, this is the thread that called Init.
	std::thread::id m_stLoopThread;
	// 多线程下的 poll 线程。StopAndJoin 等它结束。
	// Poll thread in multithreaded builds. StopAndJoin waits for it to exit.
	std::thread m_stThread;

  public:
	// 节点由调用方持有到回调执行，每个节点只能入队一次。
	// Caller owns the node until its callback runs; enqueue each node only once.
	struct QueuedCall
	{
		QueuedCall* pNext = nullptr;
		void (*fnCall)(void*) = nullptr;
		void* pArgument = nullptr;
	};

	~Poll();

	// 准备 loop。多线程拉起 poll 线程并等到就绪；线程创建失败返回 false。
	// Prepare the loop. In multithreaded builds start the poll thread and wait for readiness. Return false if thread creation fails.
	int32_t Init();
	// 正在 poll 里。单线程看 PollWait 的嵌套深度；多线程看是不是 loop 线程。同步等待不能从这里发起。
	// Detect polling by PollWait nesting depth in single-threaded builds or loop-thread identity otherwise. Synchronous waits cannot start here.
	bool InPollCallback() const;

	// 当前线程是不是跑 libuv 的那条。
	// Whether the current thread runs libuv.
	bool InLoopThread() const
	{
		return std::this_thread::get_id() == m_stLoopThread;
	}
	// 单线程必须由 loop 线程访问；违规记录操作名并返回错误码，多线程直接成功。
	// Require the loop thread in single-threaded builds. Log the operation and return an error on violations. Multithreaded builds succeed immediately.
	int32_t CheckThreadAccess(const char* pOperation) const;
	// 套接字事件只从 Channel 的 DataIn / DataOut 进来。只在 poll 线程里用。
	// Deliver socket events only through Channel::DataIn and Channel::DataOut on the poll thread.
	::uv_loop_s* Loop();
	// 已经在 poll 线程就直接执行，否则丢进 libuv 再执行。定时器轮子只能在这条线程上改。
	// Run inline on the poll thread or post through libuv from other threads. Only the poll thread may modify the timer wheel.
	void CallOnLoop(void (*fnFunction)(void*), void* pArgument);
	// 启动监听时在 loop 上完成注册后再返回状态。
	// Return the listener registration status once registration on the loop has completed.
	int32_t StartListener(int32_t (*fnStart)(void*), void* pArgument);
	// 始终排队；本批回调中新投的调用留到下次唤醒，避免重入和饿死 IO。
	// Always enqueue. Defer calls submitted by this batch to the next wake-up to avoid reentrancy and I/O starvation.
	void PostOnLoop(void (*fnFunction)(void*), void* pArgument);
	// 预先分配完成通知节点，任务执行后入队无需再分配内存。
	// Preallocated completion path: no queue allocation after work has executed.
	void PostOnLoop(QueuedCall& stCall) noexcept;

	// 按读写开关把通道挂上 loop。返回实际注册结果。多线程调用者等 loop 完成；单线程错线程返回 OI_ERR_WRONG_THREAD。
	// Register the channel with its read/write settings and return the actual result. Multithreaded callers wait for the loop. Wrong-thread calls in single-threaded builds return OI_ERR_WRONG_THREAD.
	int32_t IOEventRegister(Channel* pChannel, bool bAllowRead = true, bool bAllowWrite = false);
	// loop 上用通道的完整掩码更新监听。
	// Update the watch on the loop using the channel's entire event mask.
	void IOEventMod(Channel* pChannel);
	// 提交需要打开和关闭的事件位；工作线程只提交请求。
	// Request that event bits be enabled or disabled. Workers only submit requests.
	void ChangeEvents(Channel* pChannel, int32_t iEnable, int32_t iDisable);
	// 只在 poll 线程调用。先摘掉事件，ms 毫秒后恢复成暂停前的掩码。通道注销后丢弃本次恢复。
	// Poll thread only. Unregister events and restore the old mask after ms milliseconds unless the channel has been removed.
	void PauseEvents(Channel* pChannel, unsigned iMilliseconds);
	// bCloseDescriptor 为假时把套接字交回调用方。跨线程销毁须在派生类析构开始前先注销并等返回。
	// Return the socket to the caller if bCloseDescriptor is false. For cross-thread destruction, finish unregistering before the derived destructor starts.
	void IOEventUnRegister(Channel* pChannel, bool bCloseDescriptor = true);
	// poll 线程入口，跑到停止为止。
	// Poll thread entry point. Run until stopped.
	static void* StartThreadPollWait(void* pArgument);
	// 通知 loop 退出，并等 poll 线程结束。
	// Ask the loop to exit and wait for the poll thread to finish.
	int32_t StopAndJoin();
	// wait_ms 为 0 时只试一次已经就绪的事件，不睡。否则堵住等网络或定时器。
	// A zero wait_ms checks ready events once without sleeping. Otherwise wait for network activity or timers.
	void PollWait(int iWaitMilliseconds = 1000);
	// libuv 重复定时器。循环起来之前调用，到点在 poll 线程执行 fn。
	// Register a repeating libuv timer before starting the loop. Run fn on the poll thread at each deadline.
	void ArmTick(unsigned iRepeatMilliseconds, void (*fnFunction)());
};

}
}
