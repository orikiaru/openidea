#pragma once
#include "oi_errno.h"
#include "oi_poll.h"
#include "oi_redis_lock.h"
#include "oi_singleton.h"
#include <algorithm>
#include <unordered_map>
#include <vector>
#include <string>
#include <chrono>
#include <cstdio>

namespace OI::Redis
{
class RedisLockManager
{
	DECLARE_SINGLETON(RedisLockManager)
	static Thread::NativeMutex s_stMutex;
	static std::atomic<RedisLockManager*> s_pLive;
	std::unordered_map<uint64_t, std::shared_ptr<RedisLockLease>> m_mLeases;
	std::vector<std::shared_ptr<RedisLockLease>> m_vDeletes;
	RedisLockManager();
	~RedisLockManager();
	static int32_t ScheduleRenewal(const RedisLockLease& stLease);
	static Coro::Task Renew(std::shared_ptr<RedisLockLease> pLease);

  public:
	int32_t Track(const std::shared_ptr<RedisLockLease>& pLease);
	static bool Remove(const std::shared_ptr<RedisLockLease>& pLease, bool bQueueDelete) noexcept;
	static Coro::TaskResult<int32_t> DeleteOwned(std::shared_ptr<RedisLockLease> pLease);
	Coro::Task OnTickUpdate(uint64_t iNowMilliseconds);
};

struct RedisLockLease
{
	const uint64_t iLeaseId = Coro::AllocTaskUid();
	std::string sKey;
	std::string sOwner;
	std::vector<std::string> AcquireCommand() const;
	std::vector<std::string> RenewCommand() const;
	std::vector<std::string> DeleteCommand() const
	{
		return {"EVAL", "if redis.call('get',KEYS[1]) == ARGV[1] then return redis.call('del',KEYS[1]) end return 0", "1", sKey, sOwner};
	}
	int32_t iLeaseMilliseconds;
	int32_t iRenewMilliseconds;
	uint32_t iMaxHoldMilliseconds = 0;
	int64_t iHoldDeadlineMilliseconds = INT64_MAX; // 本机单调时钟，只用于判断自己还能否继续工作。
	int64_t iRedisDeadlineMilliseconds = 0;        // 本次授予时由 Redis 确定，全部续期共用。
	int64_t LeaseDeadline(int64_t iStartMilliseconds) const
	{
		return std::min(iStartMilliseconds + iLeaseMilliseconds, iHoldDeadlineMilliseconds);
	}
	static constexpr int32_t kPending = 1;
	std::atomic<int32_t> iStatus{kPending};
	std::atomic<bool> bDeleteNeeded{false};
	OI::Thread::NativeMutex stResultMutex;
	int32_t iResult = kPending;
	std::coroutine_handle<> stWaiter;
#ifdef _SINGLE_THREAD_
	Net::Poll::QueuedCall stWake;
#endif
	int64_t iWaitDeadline = 0;
	static void ArmWaitTimeout(const std::shared_ptr<RedisLockLease>& pLease);

	void Cancel()
	{
		if (iStatus.exchange(OI_ERR_CANCELLED) == kPending)
		{
			Finish(OI_ERR_CANCELLED);
		}
	}

	bool Finish(int32_t iCode, const std::shared_ptr<RedisLockLease>& pGranted = {})
	{
		std::coroutine_handle<> stResume;
		{
			OI::Thread::NativeMutexGuard stGuard(stResultMutex);
			if (iResult != kPending)
			{
				return false;
			}
			int32_t iExpected = kPending;
			if (!iStatus.compare_exchange_strong(iExpected, iCode))
			{
				iCode = iExpected;
			}
			else if (pGranted)
			{
				try
				{
					iCode = RedisLockManager::GetInstance().Track(pGranted);
				}
				catch (...)
				{
					iCode = OI_ERR_FAIL;
				}
				if (iCode != OI_OK)
				{
					iStatus.store(iCode);
				}
			}
			iResult = iCode;
			stResume = stWaiter;
		}
		if (stResume)
		{
#ifdef _SINGLE_THREAD_
			// 最后一份业务引用可在后台线程销毁。挂起的 Acquire 帧持有租约，
			// 唯一取得 stWaiter 的完成方投递一次，直到 poll 取走节点才会恢复。
			auto& stPoll = Net::Poll::GetInstance();
			if (!stPoll.InLoopThread())
			{
				stWake.fnCall = [](void* pHandle)
				{
					Coro::Schedule(std::coroutine_handle<>::from_address(pHandle));
				};
				stWake.pArgument = stResume.address();
				stPoll.PostOnLoop(stWake);
				return iCode == OI_OK;
			}
#endif
			Coro::Schedule(stResume);
		}
		return iCode == OI_OK;
	}

	struct Wait
	{
		RedisLockLease& stLease;
		bool await_ready() const noexcept
		{
			return false;
		}
		bool await_suspend(std::coroutine_handle<> stParent) const
		{
			OI::Thread::NativeMutexGuard stGuard(stLease.stResultMutex);
			if (stLease.iResult != kPending)
			{
				return false;
			}
			stLease.stWaiter = stParent;
			return true;
		}
		int32_t await_resume() const
		{
			OI::Thread::NativeMutexGuard stGuard(stLease.stResultMutex);
			return stLease.iResult;
		}
	};
	std::atomic<int64_t> iDeadlineMilliseconds{0};

	static int64_t NowMilliseconds() noexcept
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	int32_t Status() const noexcept
	{
		const auto iCode = iStatus.load();
		if (iCode == OI_OK && NowMilliseconds() >= iDeadlineMilliseconds.load())
		{
			return OI_ERR_TIMEOUT;
		}
		return iCode;
	}

	bool Lost(int32_t iCode)
	{
		int32_t iExpected = OI_OK;
		if (iStatus.compare_exchange_strong(iExpected, iCode))
		{
			std::fprintf(stderr, "redis lock renewal stopped code=%d\n", iCode);
			return true;
		}
		return false;
	}
};
}
