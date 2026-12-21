#pragma once
#include <sys/time.h>
#include <stdio.h>
#include <string.h>
#include "oi_header.h"
#include <deque>
#include <list>
#include <vector>
#include <time.h>
#include "oi_timer_level.h"
#include "oi_thread.h"
#include <assert.h>
#include <string>
#include "oi_singleton.h"
#include "oi_lock.h"
#include "oi_poll.h"
#include "oi_errno.h"
#include <type_traits>
#include <utility>
#include <memory>
#include <chrono>
namespace OI
{
namespace Timer
{

typedef std::deque<TimerLevel> TimerLevelVector;

// 到点后在 poll 线程放锁执行，不能阻塞或同步等待。lambda 是 ()，要用的数据自己捕获。
// Run on the poll thread outside the lock when due. Never block or wait synchronously. The no-argument lambda must capture its data.
template <typename F>
class FnTimer : public BaseTimer
{
	F m_fnFunction;
	int32_t m_iCount;

  public:
	FnTimer(F fnFunction, int32_t iCount)
	    : m_fnFunction(std::move(fnFunction)), m_iCount(iCount)
	{
	}
	bool OnTimer() override
	{
		// Update 已释放时间轮锁，直接执行。
		// Update has released the wheel lock. Run directly.
		TimerContext stContext(m_iCount - 1);
		if constexpr (std::is_invocable_v<F&, TimerContext&>)
		{
			m_fnFunction(stContext);
		}
		else
		{
			m_fnFunction();
		}
		m_iCount = stContext.Remaining();
		if (m_iCount == 0)
		{
			return END_TIMER;
		}
		return RESET_TIMER;
	}
};

class BaseTimerManager
{
	DECLARE_SINGLETON(BaseTimerManager)
	BaseTimerManager();

  public:
	// 读 tick 间隔，记下单调时钟起点，并在 poll 上挂重复定时器。
	// Read the tick interval, record the monotonic origin and install a repeating timer on the poll loop.
	int32_t Init();
	// libuv 定时器到点，在 poll 线程直接调用 Update
	// Call Update directly on the poll thread when the libuv timer fires.
	void OnSignal();
	// 定时器实际触发。只在 poll 线程执行，回调里不能同步等待网络或 Redis，耗时工作交给协程
	// Fire only on the poll thread. Never wait synchronously for network or Redis in callbacks. Delegate long work to coroutines.
	void Update();

	// 已经推进到的 tick。相对定时用它，不看系统时间。
	// Last tick reached. Relative timers use it independently of wall time.
	timer_tick_t GetCurTick()
	{
		::OI::Thread::MutexGuard stLock(m_stWheelMutex);
		return m_iCurrentTick;
	}
	// 最近一次 Update 的日历时间。
	// Wall time of the last Update.
	struct timeval GetCurTickTime()
	{
		::OI::Thread::MutexGuard stLock(m_stWheelMutex);
		return m_stCurrentTimeValue;
	}
	// 最近一次 Update 的秒。
	// Seconds at the last Update.
	time_t GetTime()
	{
		::OI::Thread::MutexGuard stLock(m_stWheelMutex);
		return m_iCurrentTime;
	}
	// 最近一次 Update 的本地日历。
	// Local calendar time of the last Update.
	tm GetTm()
	{
		::OI::Thread::MutexGuard stLock(m_stWheelMutex);
		return m_stCurrentCalendarTime;
	}
	// 一跳多少毫秒，来自配置。
	// Configured milliseconds per tick.
	int GetTickOffsetMS()
	{
		return m_iTickOffsetMilliseconds;
	}

	uint32_t milling2tick(int iMillisecond)
	{
		if (!m_iTickOffsetMilliseconds)
		{
			return 0;
		}
		int iOffset = iMillisecond / m_iTickOffsetMilliseconds;
		//定时器时间向tick时间修正取整
		// Round the timer duration to tick boundaries.
		iOffset += iMillisecond % m_iTickOffsetMilliseconds > 0 ? 1 : 0;
		return iOffset;
	}

	// 每次登记独立持有闭包。次数包括首次触发；上下文中的次数表示本次之后还剩几次。
	// Each registration owns its closure. The count includes the first firing, while the context counts executions after the current one.
	template <typename F>
	    requires(std::is_invocable_v<F&, TimerContext&> || std::is_invocable_v<F&>)
	int32_t AddTimer(F fnHandler, int iIntervalMilliseconds, int32_t iCount = 1)
	{
		if (iIntervalMilliseconds <= 0 || iCount <= 0)
		{
			return OI_ERR_INVALID_ARGUMENT;
		}
		if constexpr (std::is_pointer_v<F>)
		{
			if (!fnHandler)
			{
				return OI_ERR_INVALID_ARGUMENT;
			}
		}
		auto pTimer = std::make_unique<FnTimer<F>>(std::move(fnHandler), iCount);
		return RegisterTimer(TimerEntry(std::move(pTimer)), iIntervalMilliseconds);
	}

	// 最近一次 Update 的单调时间和日历时间，给诊断用。
	// Monotonic and wall times of the last Update for diagnostics.
	std::string GenTraceLog();

  private:
	friend class FrameworkTimer;
	int32_t RegisterTimer(TimerEntry stTimer, int iMillisecond);
	// 相对延时只用单调时钟；系统校时只影响日历快照。
	// 把毫秒换成相对上次 tick 的跳数，用单调时钟，不受系统校时影响。
	// Use only monotonic time for relative delays. Clock adjustments affect only the calendar snapshot.
	// Convert milliseconds to ticks relative to the last tick using monotonic time, unaffected by clock adjustments.
	int64_t TicksFromNow(int iMillisecond) const;

	// 按目标 tick 找到对应的槽。调用方已持有时间轮锁。
	// Find the slot for the target tick. The caller holds the wheel lock.
	TimerList& FindSlot(const BaseTimer& stTimer);
	// 锁外执行 OnTimer。要续期再加锁挂回去。
	// Run OnTimer outside the lock. Reacquire it to reschedule.
	void RunDueTimer(TimerList& vDue);
	// 推进 1 tick，这一跳到点的放进 vDue。调用方已持有时间轮锁。
	// Advance one tick and collect due timers in vDue. The caller holds the wheel lock.
	void run_tick(TimerList& vDue);
	// 把高层到期的定时器下放到更细的层。
	// Cascade due timers from higher levels to finer ones.
	void try_uniform(TimerList& vDue);
	// 取出最低层这一跳到点的定时器。
	// Collect timers due this tick from the lowest level.
	void try_run_timer(TimerList& vDue);
	// 推进过 tick 后，为单例的 OnTickUpdate / OnSecondUpdate 各启动协程，不等它们结束。
	// After advancing ticks, start singleton OnTickUpdate and OnSecondUpdate coroutines without waiting for them.
	void DispatchUpdates();

  private:
	friend class TimerTestAccess;
	// 保护层级数组和 tick 游标。回调在锁外执行。
	// Protect the level array and tick cursor. Callbacks run outside the lock.
	::OI::Thread::Mutex m_stWheelMutex;

	// 最后一个已执行 tick 的单调时钟基点，未满一跳的余数留到下一次。
	// Monotonic origin of the last processed tick. Carry fractional ticks forward.
	std::chrono::steady_clock::time_point m_stLastTickMonotonic;

	// 最近一次 Update 的日历时间，独立于相对定时。
	// Wall time of the last Update, independent of relative timers.
	struct timeval m_stCurrentTimeValue;

	//当前tick数
	// Current tick count.
	timer_tick_t m_iCurrentTick;
	//每tick的时间间隔
	// Interval per tick.
	uint32_t m_iTickOffsetMilliseconds;
	//timer层级数
	// Number of wheel levels.
	size_t m_iTimerLevelCount;
	//当前timer层级数组,0代表与tick同步的定时器列表
	// Wheel levels. Level 0 advances with every tick.
	TimerLevelVector m_vTimerLevels; // 分级的timer / Hierarchical timer wheel.

	// 最近一次 Update 的秒。
	// Seconds at the last Update.
	time_t m_iCurrentTime;
	// 已经分发给秒回调的秒。秒没变就不再调用。只在 Update 里读写。
	// Last second dispatched to callbacks. Skip repeats within the same second. Access only in Update.
	time_t m_iDispatchedSecond = 0;
	// 同一时刻的本地日历。
	// Local calendar time at the same instant.
	struct tm m_stCurrentCalendarTime;
};
}
}
