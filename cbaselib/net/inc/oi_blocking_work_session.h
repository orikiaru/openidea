#pragma once
#include "oi_blocking_pool.h"
#include "oi_session_manager.h"
#include <exception>
#include <functional>
#include <vector>
#include <utility>

namespace OI
{
namespace Net
{
// 进程常驻的后台工作会话管理器。业务通过 Coro::RunBlocking 使用。
// Submit 从协程线程投递；工作函数在后台，完成通知经 Session 回到 poll。
// Process-wide manager for background work sessions. Applications use Coro::RunBlocking.
// Submit from a coroutine thread. Work runs in the background and completion returns to poll via Session.
class BlockingWorkSessionManager : public SessionManager
{
	DECLARE_SINGLETON(BlockingWorkSessionManager)
	class BlockingWorkSession;
	struct Submission;
	BlockingWorkSessionManager();
	std::unique_ptr<BlockingWorkSession> m_pSession;
	struct Pending
	{
		OI::Thread::BlockingType iType;
		std::function<void(int32_t, std::exception_ptr)> fnDone;
	};
	std::map<uint64_t, Pending> m_mPending;
	std::map<OI::Thread::BlockingType, size_t> m_mCounts;
	uint64_t m_iNextOperation = 0;
	bool m_bClosed = false;
	std::vector<std::pair<void (*)(void*), void*>> m_vDrained;
	void SubmitOnLoop(Submission& stSubmission) noexcept;
	void CheckDrained();
	Session* CloneSession() override;
	void OnAddSession(Session*) override;
	void OnDelSession(const Session*) override;

  public:
	~BlockingWorkSessionManager();
	// 闭包按值保活，工作异常交给完成回调；完成回调不得抛异常或阻塞。
	// 在途上限由 ConfigureBlockingPool 决定，默认 1024。容量不足返回 BUSY，停止/会话关闭返回 CONNECT，函数异常单独交回。
	// Own the closure by value. Forward exceptions to the completion callback, which must neither throw nor block.
	// ConfigureBlockingPool sets the in-flight limit, default 1,024. Return BUSY at capacity and CONNECT on shutdown or session closure. Deliver exceptions separately.
	void Submit(OI::Thread::BlockingType iType, std::function<void()> fnWork, std::function<void(int32_t, std::exception_ptr)> fnDone);
	// Session 在 poll 线程交回操作号；同一操作只消费一次。
	// Session returns the operation ID on the poll thread. Consume each operation once.
	void Complete(uint64_t iOperation, std::exception_ptr stError);
	// 仅 poll 线程调用。关闭入口，已接纳工作全部返回后调用 fnDone。
	// Poll thread only. Stop accepting submissions and invoke fnDone when all accepted jobs have returned.
	void Drain(void (*fnDone)(void*), void* pArgument);
};
}
}
