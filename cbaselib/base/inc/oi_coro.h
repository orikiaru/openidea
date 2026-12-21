#pragma once
#include "oi_blocking_pool.h"
#include "oi_lock.h"
#include "oi_duration.h"
#include <atomic>
#include <coroutine>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <tuple>
#include <utility>
#include <vector>

namespace OI
{
namespace Coro
{

// 协程 token。StartTask 分配任务标识，回调可选择接收。
// Coroutine token. StartTask assigns a task ID that callbacks can opt to receive.
typedef uint64_t Token;
typedef Token TaskUid;

// 分配进程内递增的任务标识。0 留给还没分配的状态。
// Assign increasing process-local task IDs. Zero means unassigned.
TaskUid AllocTaskUid();

// 挂起的协程放回运行队列。单线程进本线程队列，多线程进工人队列。RPC 回包和定时器都走这里。
// Requeue suspended coroutines locally in single-threaded builds or on the worker queue in multithreaded builds. RPC replies and timers use this path.
void Schedule(std::coroutine_handle<> stHandle);
// 已经取得结果的等待者。停服时仍交回原调度线程，直到这批完成通知传给父任务。
// A waiter already has its result. During shutdown, keep dispatching to its original scheduler until the parent receives the completion.
void ScheduleCompletion(std::coroutine_handle<> stHandle);

// 单消费者完成门。结果和挂起谁先到都能收口，不会把协程永久挂住。
// 完成方 exchange(Ready)，只有看见 Waiting 才 Schedule。
// 等待方 exchange(Waiting)，看见 Ready 就不挂起。
// Single-consumer gate. Completion and suspension can arrive in either order without losing a wake-up.
// The producer exchanges the state for Ready and calls Schedule only if it saw Waiting.
// The waiter exchanges the state for Waiting and skips suspension if it saw Ready.
enum class Gate : int32_t
{
	Idle,
	Ready,
	Waiting,
};

// 根协程跑完后不能在 final_suspend 里销毁自己。登记下来，等 resume 返回再释放。
// A root coroutine cannot destroy itself in final_suspend. Register it for destruction after resume returns.
void DetachFinished(std::coroutine_handle<> stHandle, void (*fnRelease)(std::coroutine_handle<>));
// 释放已经跑完、等 resume 返回后才能销毁的根协程。
// Release completed root coroutines once resume has returned.
void DrainDetached();
// 调度器唯一的 resume 入口。期间新建的任务当场跑到第一次挂起，协程外新建的任务入队。
// The scheduler's only resume entry. Tasks created here run to their first suspension. Tasks created outside a coroutine are queued.
void ResumeTask(std::coroutine_handle<> stHandle);
// 当前栈是否正在 ResumeTask 里。新任务用它决定能不能当场跑。
// Whether this stack is inside ResumeTask. New tasks use this to decide if they can start inline.
bool InTaskResume() noexcept;

// 单线程任务只能在 poll 所在线程创建/启动。违规先输出 warning，再抛 logic_error，绝不入队。
// 多线程构建不限制启动线程。
// Single-threaded tasks must be created and started on the poll thread. Violations log a warning and throw logic_error before enqueueing.
// Multithreaded builds allow any thread to start a task.
void CheckTaskStartThread();

// 新任务构造 promise 时取走。只在 StartTask、TaskScope 等框架入口里设置。
// The new promise consumes this context. Only framework entry points such as StartTask and TaskScope set it.
struct TaskLaunch
{
	// 这条任务的标识。0 表示构造时再分配。
	// Task ID. Zero requests allocation during construction.
	Token iToken = 0;
	// 没有人等。异常由任务自己报告，不留给 co_await。
	// No waiter. The task reports exceptions directly instead of deferring them to co_await.
	bool bDetached = false;
	// initial_suspend 必须入队，不在调用方栈上跑。
	// initial_suspend must enqueue the task and defer execution off the caller's stack.
	bool bPost = false;
};
// 取走当前线程刚设置的启动信息，取完就清空。
// Consume and clear the launch context just set on this thread.
TaskLaunch TakeTaskLaunch() noexcept;
// 构造时压入一份启动信息，析构时恢复上一份。
// Push a launch context on construction and restore the previous one on destruction.
class TaskLaunchScope
{
	// 进入之前线程上的那一份，析构时放回去。
	// Previous thread-local launch context, restored on destruction.
	TaskLaunch m_stPrevious;

  public:
	explicit TaskLaunchScope(TaskLaunch stLaunch) noexcept;
	~TaskLaunchScope();
	TaskLaunchScope(const TaskLaunchScope&) = delete;
	TaskLaunchScope& operator=(const TaskLaunchScope&) = delete;
};
using TaskErrorHandler = void (*)(Token, std::exception_ptr);
// 在工作线程调用；处理函数必须线程安全，不允许抛异常。nullptr 恢复默认 stderr 报告。
// Called on a worker. The handler must be thread-safe and must not throw. Pass nullptr to restore stderr reporting.
void SetTaskErrorHandler(TaskErrorHandler fnHandler);
// 把没人接住的任务异常交给处理器。处理器不得再抛。
// Forward an unhandled task exception to the handler. The handler must not throw.
void ReportTaskError(Token iToken, std::exception_ptr stError) noexcept;

// 单线程就绪队列。Poll 只跑进入时已经在队列里的句柄，这一轮新挂上的留到 poll 之后。
// Single-threaded ready queue. Poll runs only handles present on entry. New arrivals wait until after polling.
class StScheduler
{
  public:
	// 把句柄放进本线程队列。单线程的锁是空的，不能从别的线程写。
	// Enqueue on the current thread. Single-threaded locks are no-ops, so other threads must not write here.
	static void Post(std::coroutine_handle<> stHandle);
	// 只跑进入时已经在队列里的句柄。这一轮新挂上的留到下次。
	// Run only handles present on entry. Leave new arrivals for the next round.
	static bool Poll();
	// 队列里是否还有没跑的句柄。
	// Whether the queue contains handles yet to run.
	static bool Queued();
};

// 下一轮再跑，或者过 ms 毫秒再跑。到点就是 Schedule。
// Resume next round or after ms milliseconds. The deadline triggers Schedule.
struct SleepMs
{
	// 再过这么久唤醒。0 表示下一轮再跑，不睡真实时间。
	// Wake after this delay. Zero yields to the next round without a timed wait.
	int32_t iMilliseconds;
	bool await_ready() const noexcept
	{
		return false;
	}
	void await_suspend(std::coroutine_handle<> stHandle) const noexcept;
	void await_resume() const noexcept
	{
	}
};

inline SleepMs yield(int32_t iMilliseconds)
{
	return SleepMs{iMilliseconds};
}

SleepMs yield(::OI::Timer::MS stDelay);

namespace Detail
{
// 后台线程只执行 Execute。完成门及 Schedule 由 poll 线程处理。
// The background worker only runs Execute. The poll thread handles the completion gate and Schedule.
struct BlockingOperation
{
	OI::Thread::BlockingType iType = OI::Thread::BlockingType::Default;
	std::atomic<Gate> iGate{Gate::Idle};
	std::coroutine_handle<> stWaiter;
	std::exception_ptr stError;
	int32_t iStatus = 0;
	virtual ~BlockingOperation() = default;
	virtual void Execute() = 0;
};
void SubmitBlocking(std::shared_ptr<BlockingOperation> pOperation);

struct BlockingAwaiter
{
	std::shared_ptr<BlockingOperation> pOperation;
	bool await_ready() const noexcept
	{
		return false;
	}
	bool await_suspend(std::coroutine_handle<> stHandle)
	{
		// 发布后可能立即在另一协程工人上恢复，局部副本保活完成门。
		// A different worker may resume the coroutine immediately after publication. A local copy keeps the gate alive.
		auto pState = pOperation;
		pState->stWaiter = stHandle;
		SubmitBlocking(pState);
		return pState->iGate.exchange(Gate::Waiting, std::memory_order_acq_rel) != Gate::Ready;
	}
	int32_t await_resume()
	{
		if (pOperation->stError)
		{
			std::rethrow_exception(pOperation->stError);
		}
		return pOperation->iStatus;
	}
};

template <typename F>
struct BlockingState : BlockingOperation
{
	F fnFunction;
	int32_t iResult = 0;
	explicit BlockingState(F fnFunctionLocal)
	    : fnFunction(std::move(fnFunctionLocal))
	{
	}
	void Execute() override
	{
		iResult = std::invoke(fnFunction);
	}
};
}

// 等待节点放在调用方协程帧或 WhenAll 的稳定状态里，不按等待者另做包装协程。
// fnReady 为空时，完成即唤醒。WhenAll 只在最后一个任务完成时返回 true。
// Wait nodes live in the caller's coroutine frame or stable WhenAll state. No wrapper coroutine is allocated per waiter.
// An empty fnReady wakes on completion. WhenAll returns true only for the last task to finish.
struct TaskWaiter
{
	// 被挂起的等待方。
	// Suspended waiter.
	std::coroutine_handle<> stParent;
	// 同一条任务上的下一个等待者。
	// Next waiter on the same task.
	TaskWaiter* pNext = nullptr;
	// 空则完成即唤醒。WhenAll 用它等到最后一个子任务。
	// An empty callback wakes immediately on completion. WhenAll waits for the last child.
	bool (*fnReady)(TaskWaiter* pWaiter) = nullptr;
};
// 协程里新建的任务当场跑；协程外（网络回调、main）新建的或框架要求入队的，放进运行队列。
// Start inline inside a coroutine. Queue tasks created in network callbacks or main and any task that explicitly requires queueing.
struct TaskInitialSuspend
{
	// 真则不挂起，在当前 resume 栈上跑到第一次 co_await。
	// If true, start without suspending and run on the current resume stack until the first co_await.
	bool bInline;
	bool await_ready() const noexcept
	{
		return bInline;
	}
	void await_suspend(std::coroutine_handle<> stHandle) const noexcept
	{
		Schedule(stHandle);
	}
	void await_resume() const noexcept
	{
	}
};
struct TaskFinalSuspend
{
	bool await_ready() const noexcept
	{
		return false;
	}
	template <typename Promise>
	void await_suspend(std::coroutine_handle<Promise> stHandle) const noexcept
	{
		auto& stPromise = stHandle.promise();
		TaskWaiter* pWaiter;
		{
			OI::Thread::MutexGuard stLock(stPromise.stMutex);
			stPromise.bReady = true;
			pWaiter = std::exchange(stPromise.pWaiters, nullptr);
		}
		while (pWaiter)
		{
			// 完成前挂上的等待者都在这张链表里。先记下下一项再 Schedule：
			// 单线程下一轮才 resume，多线程可能立刻在别的工人上 resume 并销毁节点。
			// This list contains waiters registered before completion. Save the next node before calling Schedule.
			// A single thread resumes next round. Another worker may resume immediately and destroy the node.
			auto* pNext = pWaiter->pNext;
			const bool bWake = pWaiter->fnReady == nullptr || pWaiter->fnReady(pWaiter);
			if (bWake)
			{
				ScheduleCompletion(pWaiter->stParent);
			}
			pWaiter = pNext;
		}
		// 执行引用必须等 resume 返回后才释放，不能在 final_suspend 中销毁帧。
		// Release the execution reference only after resume returns. The frame must survive final_suspend.
		DetachFinished(stHandle, [](std::coroutine_handle<> stHandleLocal)
		{
			Promise::Release(std::coroutine_handle<Promise>::from_address(stHandleLocal.address()));
		});
	}
	void await_resume() const noexcept
	{
	}
};
// 任务状态。一条任务只从「在跑」进「完成」，不能再跑第二次。
// A task transitions from running to complete exactly once.
//
// 在跑：bReady 为假。协程里直接调用时 bInlineStart 为真，initial_suspend 不挂起，在当前 resume 栈上跑到第一次 co_await。
//       协程外新建，或 StartTask / TaskScope::Start，bInlineStart 为假，initial_suspend 把句柄放进运行队列。
// 完成：final_suspend 在锁里把 bReady 写成真，摘走 pWaiters 再逐个 Schedule。之后的 co_await 看见 bReady，不再挂起。
// 独立：bDetached 为真表示没有人等也要自己报告异常。Start() 只打这个标记，不重新执行。
// 异常：bObserved 表示某个等待者已经重抛过；bErrorReported 保证 ReportError 只进一次。没人看的异常在最后一个引用释放时再报。
// Running means bReady is false. Direct coroutine calls set bInlineStart and skip initial suspension, running to the first co_await on the current stack.
// Outside a coroutine and through StartTask or TaskScope::Start, bInlineStart is false and initial_suspend queues the handle.
// On completion, final_suspend sets bReady under the lock, detaches pWaiters and schedules each waiter. Later awaits see bReady and continue immediately.
// When bDetached is true, the task reports its own exceptions even without a waiter. Start() marks an existing task without rerunning it.
// bObserved records a rethrow by a waiter. bErrorReported limits ReportError to one call. Release of the last reference reports any unobserved exception.
struct TaskState
{
	// 保活启动时的闭包，避免带捕获的 lambda 在协程还活着时被销毁。
	// Keep the launch closure alive so its captures survive for the lifetime of the coroutine.
	std::shared_ptr<void> pCallable;
	// 协程里没接住的异常。等待者重抛，没人看则在最后一份引用释放时报告。
	// Unhandled coroutine exception. Waiters rethrow it. If unobserved, report it when the last reference is released.
	std::exception_ptr stError;
	// StartTask 或 Start 分配的标识。0 表示还没分配。
	// ID assigned by StartTask or Start. Zero means unassigned.
	Token iTaskId = 0;
	// 保护完成标记、等待者链表和任务标识。
	// Protect the completion flag, waiter list and task ID.
	OI::Thread::Mutex stMutex;
	// 完成前挂上来的等待者。final_suspend 一次摘走。
	// Waiters registered before completion. final_suspend detaches the entire list.
	TaskWaiter* pWaiters = nullptr;
	std::atomic<size_t> iReferences{2}; // 创建时两份：Task 对象一份，正在跑的帧一份。每个等待器再加一份。 / Initially held by the Task and its running frame. Each awaiter adds one reference.
	bool bReady = false;                // 假=还在跑或还没开始；真=已经 co_return 或异常结束。 / False while pending or running, true after co_return or an exception.
	bool bInlineStart = false;          // 真=initial_suspend 不挂起。 / True skips initial suspension.
	std::atomic<bool> bDetached{false}; // 真=独立任务，异常不等待者来取。 / True for detached tasks that report their own exceptions.
	// 已经有等待者重抛过异常。最后一份引用据此决定还要不要再报。
	// A waiter has already rethrown the exception. The last reference checks this before reporting.
	std::atomic<bool> bObserved{false};
	// ReportError 只进一次。
	// Allow only one call to ReportError.
	std::atomic<bool> bErrorReported{false};
	TaskState()
	{
		CheckTaskStartThread();
		const TaskLaunch stLaunch = TakeTaskLaunch();
		iTaskId = stLaunch.iToken;
		bDetached.store(stLaunch.bDetached, std::memory_order_relaxed);
		bInlineStart = !stLaunch.bPost && InTaskResume();
	}
	TaskInitialSuspend initial_suspend() noexcept
	{
		return {bInlineStart};
	}
	TaskFinalSuspend final_suspend() noexcept
	{
		return {};
	}
	void unhandled_exception() noexcept
	{
		stError = std::current_exception();
		if (bDetached.load(std::memory_order_acquire))
		{
			ReportError();
		}
	}
	void ReportError() noexcept
	{
		if (!bErrorReported.exchange(true, std::memory_order_acq_rel))
		{
			ReportTaskError(iTaskId, stError);
		}
	}
};

// 有返回值和无返回值任务共用同一套调度与完成门，不增加包装协程。
// Tasks with and without results share scheduling and completion logic without a wrapper coroutine.
template <typename T>
struct TaskReturn : TaskState
{
	// co_return 写下的值。按值复制给每个等待者，不从这里移走。
	// Value supplied by co_return. Copy it to each waiter so it stays available.
	std::optional<T> stResult;
	void return_value(T stValue)
	{
		stResult.emplace(std::move(stValue));
	}
};
template <>
struct TaskReturn<void> : TaskState
{
	void return_void() noexcept
	{
	}
};

// 一条任务只运行一次，可多次/并发等待；结果和异常保留到最后一个引用释放。
// Run once and allow repeated or concurrent awaits. Retain the result and exception until the last reference is released.
template <typename T = void>
struct BasicTask
{
	struct promise_type : TaskReturn<T>
	{
		BasicTask get_return_object()
		{
			return BasicTask{std::coroutine_handle<promise_type>::from_promise(*this)};
		}
		static void Release(std::coroutine_handle<promise_type> stHandle)
		{
			if (stHandle && stHandle.promise().iReferences.fetch_sub(1, std::memory_order_acq_rel) == 1)
			{
				// 没有人取走的异常在最后一个引用释放时报告，不会悄悄丢掉。
				// Report unobserved exceptions when the final reference is released.
				auto& stPromise = stHandle.promise();
				if (stPromise.stError && !stPromise.bObserved.load(std::memory_order_acquire))
				{
					stPromise.ReportError();
				}
				stHandle.destroy();
			}
		}
	};
	using Handle = std::coroutine_handle<promise_type>;
	// 协程帧。空句柄表示已经移走。
	// Coroutine frame. An empty handle indicates a moved-from object.
	Handle stHandle;
	explicit BasicTask(Handle stHandle)
	    : stHandle(stHandle)
	{
	}
	BasicTask(BasicTask&& stOther) noexcept
	    : stHandle(std::exchange(stOther.stHandle, {}))
	{
	}
	// 外层只是共享句柄，复制不复制协程帧，也不会再次执行任务。
	// Copying the shared handle neither copies the frame nor runs the task again.
	BasicTask(const BasicTask& stOther) noexcept
	    : stHandle(stOther.stHandle)
	{
		if (stHandle)
		{
			stHandle.promise().iReferences.fetch_add(1, std::memory_order_relaxed);
		}
	}
	BasicTask& operator=(const BasicTask& stOther) noexcept
	{
		BasicTask stCopy(stOther);
		std::swap(stHandle, stCopy.stHandle);
		return *this;
	}
	BasicTask& operator=(BasicTask&& stOther) noexcept
	{
		if (this != &stOther)
		{
			BasicTask stMoved(std::move(stOther));
			std::swap(stHandle, stMoved.stHandle);
		}
		return *this;
	}
	~BasicTask()
	{
		promise_type::Release(stHandle);
	}
	Token GetToken() const
	{
		if (!stHandle)
		{
			return 0;
		}
		auto& stPromise = stHandle.promise();
		OI::Thread::MutexGuard stLock(stPromise.stMutex);
		return stPromise.iTaskId;
	}

	// 任务创建即运行。Start 只把它标成独立任务：分配 token、保活闭包、异常直接报告。可重复调用。
	// Tasks start on creation. Start marks a task as detached, assigns its token, keeps its closure alive and enables direct exception reporting. Repeated calls are safe.
	Token Start(std::shared_ptr<void> pCallable = {}, Token iToken = 0) const
	{
		CheckTaskStartThread();
		if (!stHandle)
		{
			throw std::logic_error("cannot start a moved-from Task");
		}
		auto& stPromise = stHandle.promise();
		OI::Thread::MutexGuard stLock(stPromise.stMutex);
		if (stPromise.iTaskId == 0)
		{
			stPromise.iTaskId = iToken ? iToken : AllocTaskUid();
		}
		if (!stPromise.pCallable)
		{
			stPromise.pCallable = std::move(pCallable);
		}
		if (!stPromise.bDetached.exchange(true, std::memory_order_acq_rel) && stPromise.bReady && stPromise.stError)
		{
			stPromise.ReportError();
		}
		return stPromise.iTaskId;
	}

	// 多个 co_await 共用这一条任务。完成前：挂进 pWaiters。完成后：await_ready 看见 bReady，不挂起。
	// 一前一后：先来的由 final_suspend 唤醒，后来的在锁里看见 bReady，当场 await_resume。
	// 结果按值复制，不从 stResult 里移走。
	// Multiple co_awaits share one task. Before completion they join pWaiters. Afterward await_ready sees bReady and skips suspension.
	// final_suspend wakes earlier waiters. A later waiter sees bReady under the lock and calls await_resume immediately.
	// Copy the result by value so stResult stays available.
	struct Awaiter : TaskWaiter
	{
		Handle stChild;
		explicit Awaiter(Handle stChild)
		    : stChild(stChild)
		{
			if (!stChild)
			{
				throw std::logic_error("cannot await a moved-from Task");
			}
			stChild.promise().iReferences.fetch_add(1, std::memory_order_relaxed);
		}
		Awaiter(const Awaiter&) = delete;
		~Awaiter()
		{
			promise_type::Release(stChild);
		}
		bool await_ready()
		{
			// 当场跑完的子任务的执行引用在这里放，不等最外层协程挂起，避免帧堆在线程局部队列里。
			// Release the execution reference of a child that completed inline here, before the outer coroutine suspends, to prevent frames from accumulating in the thread-local queue.
			DrainDetached();
			auto& stPromise = stChild.promise();
			OI::Thread::MutexGuard stLock(stPromise.stMutex);
			return stPromise.bReady;
		}
		bool await_suspend(std::coroutine_handle<> stParentLocal)
		{
			// 登记和完成共用锁。登记后子任务可能在别的线程立即完成并调度本协程，之后不再访问 this。
			// Registration and completion share a lock. Once registered, another thread may finish the child and reschedule this coroutine immediately. Do not access this afterward.
			auto& stPromise = stChild.promise();
			OI::Thread::MutexGuard stLock(stPromise.stMutex);
			if (stPromise.bReady)
			{
				return false;
			}
			stParent = stParentLocal;
			pNext = stPromise.pWaiters;
			stPromise.pWaiters = this;
			return true;
		}
		T await_resume()
		{
			auto& stPromise = stChild.promise();
			if (stPromise.stError)
			{
				stPromise.bObserved.store(true, std::memory_order_release);
				std::rethrow_exception(stPromise.stError);
			}
			if constexpr (!std::is_void_v<T>)
			{
				static_assert(std::is_copy_constructible_v<T>, "shared TaskResult needs a copyable result; use shared_ptr<T> for move-only data");
				if (!stPromise.stResult)
				{
					throw std::logic_error("Task has no result");
				}
				return *stPromise.stResult; // 不移走共享结果，后续等待者仍得到完整值。 / Keep the shared result intact for later waiters.
			}
		}
	};
	Awaiter operator co_await() const
	{
		return Awaiter(stHandle);
	}
};

using Task = BasicTask<void>;
template <typename T>
using TaskResult = BasicTask<T>;

namespace Detail
{
template <typename F>
TaskResult<int32_t> RunBlockingTask(OI::Thread::BlockingType iType, F fnFunction)
{
	auto pState = std::make_shared<Detail::BlockingState<F>>(std::move(fnFunction));
	pState->iType = iType;
	const int32_t iStatus = co_await Detail::BlockingAwaiter{pState};
	co_return iStatus != 0 ? iStatus : pState->iResult;
}
}

// 普通同步函数在后台执行，返回 int32_t 状态码，输出参数按引用传入。
// 左值参数借用，右值参数及函数对象按值保活；引用必须覆盖任务执行期。
// 丢弃 Task 不取消工作；退出作用域/框架前必须 await/Join，不能后台访问单线程业务对象。
// Run a synchronous function in the background. It returns an int32_t status and takes output parameters by reference.
// Borrow lvalues and own rvalues and the callable by value. References must remain valid until the task finishes.
// Dropping a Task does not cancel work. Await or Join before leaving the scope or framework. Background work must not access single-threaded application objects.
template <typename F, typename... Args>
[[nodiscard]] TaskResult<int32_t> RunBlocking(OI::Thread::BlockingType iType, F fnFunction, Args&&... stArguments)
{
	static_assert(std::is_same_v<std::invoke_result_t<F&, Args...>, int32_t>, "RunBlocking function must return int32_t status");
	// 前端不做协程，先把右值放进闭包，避免转发引用跨挂起后悬空。
	// The entry point is synchronous. Move rvalues into the closure before any suspension can leave forwarding references dangling.
	return Detail::RunBlockingTask(iType, [fnFunction = std::move(fnFunction), stArguments = std::tuple<Args...>(std::forward<Args>(stArguments)...)]() mutable -> int32_t
	{
		return std::apply(fnFunction, std::move(stArguments));
	});
}

template <typename F, typename... Args>
    requires(!std::is_same_v<std::decay_t<F>, OI::Thread::BlockingType>)
[[nodiscard]] TaskResult<int32_t> RunBlocking(F fnFunction, Args&&... stArguments)
{
	return RunBlocking(OI::Thread::BlockingType::Default, std::move(fnFunction), std::forward<Args>(stArguments)...);
}

// 节点放在堆上。awaiter 被协程帧挪走时，已经链进任务的地址不能跟着变。
// Allocate nodes on the heap so moving the awaiter cannot invalidate addresses already linked into tasks.
template <typename T>
struct WhenAllState
{
	struct Slot : TaskWaiter
	{
		WhenAllState* pState = nullptr;
	};
	// 调用方的任务数组。await 期间必须还活着。
	// The caller's task array must outlive the await.
	std::vector<BasicTask<T>>* pTasks = nullptr;
	// 每个子任务一个等待节点。挂上链表之后不能再重新分配。
	// One wait node per child. Never reallocate after linking.
	std::vector<Slot> vSlots;
	// 还没完成的子任务数。减到 0 才考虑唤醒父协程。
	// Number of unfinished children. Consider waking the parent only when this reaches zero.
	std::atomic<size_t> iLeft{0};
	// 完成和挂起谁先到。只有从 Waiting 换成 Ready 的那一方负责唤醒。
	// Coordinate completion with suspension. Only the Waiting-to-Ready transition triggers a wake-up.
	std::atomic<Gate> iGate{Gate::Idle};

	static bool OnReady(TaskWaiter* pWaiter)
	{
		WhenAllState* pState = static_cast<Slot*>(pWaiter)->pState;
		if (pState->iLeft.fetch_sub(1, std::memory_order_acq_rel) != 1)
		{
			return false;
		}
		const Gate iPrevious = pState->iGate.exchange(Gate::Ready, std::memory_order_acq_rel);
		return iPrevious == Gate::Waiting;
	}
};

template <typename T>
struct WhenAllAwaiter
{
	// 堆上的汇合状态。awaiter 被协程帧挪走时，已经链进任务的地址不变。
	// Heap-allocated join state keeps linked node addresses stable when the awaiter moves.
	std::shared_ptr<WhenAllState<T>> pState;

	explicit WhenAllAwaiter(std::vector<BasicTask<T>>& vTasks)
	    : pState(std::make_shared<WhenAllState<T>>())
	{
		pState->pTasks = &vTasks;
	}
	bool await_ready()
	{
		DrainDetached();
		return pState->pTasks->empty();
	}
	bool await_suspend(std::coroutine_handle<> stParent)
	{
		std::vector<BasicTask<T>>& vTasks = *pState->pTasks;
		const size_t iCount = vTasks.size();
		for (size_t iIndex = 0; iIndex < iCount; ++iIndex)
		{
			if (!vTasks[iIndex].stHandle)
			{
				throw std::logic_error("cannot await a moved-from Task");
			}
		}
		pState->vSlots.resize(iCount);
		pState->iLeft.store(iCount, std::memory_order_relaxed);
		for (size_t iIndex = 0; iIndex < iCount; ++iIndex)
		{
			typename WhenAllState<T>::Slot& stSlot = pState->vSlots[iIndex];
			stSlot.pState = pState.get();
			stSlot.stParent = stParent;
			stSlot.fnReady = &WhenAllState<T>::OnReady;
			auto& stPromise = vTasks[iIndex].stHandle.promise();
			bool bReady = false;
			{
				OI::Thread::MutexGuard stLock(stPromise.stMutex);
				if (stPromise.bReady)
				{
					bReady = true;
				}
				else
				{
					stSlot.pNext = stPromise.pWaiters;
					stPromise.pWaiters = &stSlot;
				}
			}
			if (bReady && pState->iLeft.fetch_sub(1, std::memory_order_acq_rel) == 1)
			{
				pState->iGate.exchange(Gate::Ready, std::memory_order_acq_rel);
			}
		}
		const Gate iPrevious = pState->iGate.exchange(Gate::Waiting, std::memory_order_acq_rel);
		return iPrevious != Gate::Ready;
	}
	void await_resume() const noexcept
	{
	}
};

// 等到全部结束再返回。有返回值时按原顺序给出副本。
// 某一条失败时，其余任务仍会跑完，再按序号抛出第一条异常。空列表直接完成。
// Wait for every task and return copies of any results in input order.
// If a task fails, wait for the others and rethrow the first exception by input index. An empty list completes immediately.
inline Task WhenAll(std::vector<Task> vTasks)
{
	if (!vTasks.empty())
	{
		co_await WhenAllAwaiter<void>(vTasks);
	}
	for (auto& stTask : vTasks)
	{
		co_await stTask;
	}
}

// bool 不能走这条。vector<bool> 是特化，元素是代理引用。下面的重载改回 int32_t。
// Exclude bool because vector<bool> uses proxy references. The overload below returns int32_t elements.
template <typename T>
    requires(!std::is_void_v<T> && !std::is_same_v<T, bool>)
[[nodiscard]] TaskResult<std::vector<T>> WhenAll(std::vector<TaskResult<T>> vTasks)
{
	static_assert(!std::is_same_v<T, bool>, "bool must not instantiate vector<bool>; WhenAll returns vector<int32_t> for TaskResult<bool>");
	if (!vTasks.empty())
	{
		co_await WhenAllAwaiter<T>(vTasks);
	}
	std::vector<T> vResults;
	vResults.reserve(vTasks.size());
	for (auto& stTask : vTasks)
	{
		vResults.push_back(co_await stTask);
	}
	co_return vResults;
}

// bool 单独 co_await 仍得到 bool。汇合时收成 0/1，避免 vector<bool> 的代理引用。
// Awaiting a single bool still returns bool. Joining converts results to 0 or 1 to avoid vector<bool> proxies.
[[nodiscard]] inline TaskResult<std::vector<int32_t>> WhenAll(std::vector<TaskResult<bool>> vTasks)
{
	if (!vTasks.empty())
	{
		co_await WhenAllAwaiter<bool>(vTasks);
	}
	std::vector<int32_t> vResults;
	vResults.reserve(vTasks.size());
	for (auto& stTask : vTasks)
	{
		vResults.push_back(co_await stTask ? 1 : 0);
	}
	co_return vResults;
}

// 在 stLaunch 下调用 fnFunction，它新建的第一条任务取走这份启动信息。
// Invoke fnFunction under stLaunch. The first task it creates consumes this launch context.
template <typename F>
auto InvokeTask(TaskLaunch stLaunch, F&& fnFunction)
{
	CheckTaskStartThread();
	TaskLaunchScope stScope(stLaunch);
	return std::forward<F>(fnFunction)();
}

namespace Detail
{
// 协程可以按 const Token& 接收标识，标识和回调一起保活到任务结束。
// A coroutine can accept its ID as const Token&. Both token and callback stay alive until completion.
template <typename F>
struct StartedCall
{
	const Token iToken;
	F fnTask;
	auto operator()()
	{
		if constexpr (std::is_invocable_v<F&, const Token&>)
		{
			return fnTask(iToken);
		}
		else
		{
			return fnTask();
		}
	}
};
}

// 闭包按值保活到任务结束，带捕获的协程 lambda 必须经这里启动。任务总是入队，不在调用方栈上跑。
// 只允许具名捕获。没在当前栈 co_await 的任务，要带进去的对象按值具名捕获。具名引用和裸 this 不延长被指对象的寿命。
// Keep the closure by value until completion. Start capturing coroutine lambdas here. Tasks always enter the queue before running.
// Use named captures only. For tasks not awaited on this stack, capture objects by value. Reference captures and raw this do not extend lifetimes.
template <typename F>
auto StartTask(F&& fnFunction)
{
	CheckTaskStartThread();
	using Call = Detail::StartedCall<std::decay_t<F>>;
	const Token iTokenLocal = AllocTaskUid();
	auto pCall = std::make_shared<Call>(iTokenLocal, std::forward<F>(fnFunction));
	auto stTask = InvokeTask(TaskLaunch{iTokenLocal, true, true}, *pCall);
	stTask.Start(std::move(pCall), iTokenLocal);
	return stTask;
}

// 协作停止：不会销毁仍被 IO/定时器引用的帧。模块销毁前必须 await Join。
// Stopping is cooperative. Frames referenced by I/O or timers stay alive. Await Join before destroying the module.
class StopToken
{
	// 和 TaskScope 共享的停止标记。真表示不要再开工，已经挂在 IO 上的帧不会被拆掉。
	// Stop flag shared with TaskScope. When set, start no new work. Frames already waiting for I/O remain valid.
	std::shared_ptr<std::atomic<bool>> m_pStop;

  public:
	explicit StopToken(std::shared_ptr<std::atomic<bool>> pStop)
	    : m_pStop(std::move(pStop))
	{
	}
	bool StopRequested() const
	{
		return m_pStop->load(std::memory_order_acquire);
	}
};

class TaskScope
{
	struct State
	{
		// 保护计数、等待者和第一条异常。
		// Protect the count, waiter and first exception.
		::OI::Thread::Mutex stMutex;
		// 协作停止标记。RequestStop 或某个任务失败时置真。
		// Cooperative stop flag set by RequestStop or any task failure.
		std::shared_ptr<std::atomic<bool>> pStop = std::make_shared<std::atomic<bool>>(false);
		// 还没跑完的任务数。减到 0 时唤醒 Join。
		// Number of unfinished tasks. Wake Join when it reaches zero.
		size_t iActive = 0;
		// 在 Join 里挂起的协程。
		// Coroutine suspended in Join.
		std::vector<std::coroutine_handle<>> vWaiters;
		// 已经 RequestStop 或析构，不能再 Start。
		// RequestStop or destruction has closed the scope to new Start calls.
		bool bClosed = false;
		// 第一个失败任务的异常。Join 时重抛。
		// Exception from the first task to fail. Join rethrows it.
		std::exception_ptr stError;
	};
	// 作用域和它启动的任务共享的停止、计数和异常。
	// Stop state, count and exception shared by the scope and its tasks.
	std::shared_ptr<State> m_pState = std::make_shared<State>();
	template <typename F>
	static Task Run(std::shared_ptr<State> pState, F fnFunction, Token iToken)
	{
		try
		{
			co_await fnFunction(iToken, StopToken(pState->pStop));
		}
		catch (...)
		{
			::OI::Thread::MutexGuard stLock(pState->stMutex);
			if (!pState->stError)
			{
				pState->stError = std::current_exception();
			}
			pState->pStop->store(true, std::memory_order_release);
		}
		std::vector<std::coroutine_handle<>> vWaitersLocal;
		{
			::OI::Thread::MutexGuard stLock(pState->stMutex);
			if (--pState->iActive == 0)
			{
				vWaitersLocal.swap(pState->vWaiters);
			}
		}
		for (const auto& stWaiter : vWaitersLocal)
		{
			Schedule(stWaiter);
		}
	}
	struct JoinAwaiter
	{
		std::shared_ptr<State> pState;
		bool await_ready() const noexcept
		{
			return false;
		}
		bool await_suspend(std::coroutine_handle<> stWaiter);
		void await_resume();
	};
	static Task Wait(std::shared_ptr<State> pState);

  public:
	TaskScope() = default;
	TaskScope(const TaskScope&) = delete;
	TaskScope& operator=(const TaskScope&) = delete;
	~TaskScope();
	// 置停止标记并关闭 Start。不取消已经挂在 IO 或定时器上的帧。
	// Set the stop flag and close Start. Frames waiting on I/O or timers stay registered.
	void RequestStop();
	// 入队一条任务并计入还在跑的数量。作用域已关闭时抛 logic_error。
	// Queue a task and count it as running. Throws logic_error if the scope is closed.
	template <typename F>
	Token Start(F&& fnFunction)
	{
		CheckTaskStartThread();
		::OI::Thread::MutexGuard stLock(m_pState->stMutex);
		if (m_pState->bClosed)
		{
			throw std::logic_error("TaskScope is closed");
		}
		Token iTokenLocal = AllocTaskUid();
		// 任务入队后要等这把锁才能结束，计数晚一步加不会被提前减到零。
		// Queued tasks must acquire this lock to finish, so the count cannot drop to zero before the increment.
		auto stTask = InvokeTask(TaskLaunch{iTokenLocal, true, true}, [this, &fnFunction, iTokenLocal]()
		{
			return Run(m_pState, std::forward<F>(fnFunction), iTokenLocal);
		});
		++m_pState->iActive;
		return stTask.Start();
	}
	// 等到已启动的任务都结束。某个任务失败时重抛第一条异常。
	// Wait for all started tasks. Rethrow the first exception on failure.
	Task Join();
};

}
}
