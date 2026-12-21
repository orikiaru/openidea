#pragma once
#include "oi_coro.h"
#include "oi_errno.h"
#include <string>

namespace OI::Redis
{
struct RedisLockLease;

struct RedisLockOptions
{
	int32_t iRenewMilliseconds = 1000;
	int32_t iLeaseMilliseconds = 0;    // 0 使用续期间隔的三倍。 / Zero uses three renewal intervals.
	uint32_t iMaxHoldMilliseconds = 0; // 0 允许持续续租。 / Zero permits indefinite renewal.

	int64_t LeaseMilliseconds() const noexcept
	{
		return iLeaseMilliseconds == 0 ? int64_t(iRenewMilliseconds) * 3 : iLeaseMilliseconds;
	}

	bool IsValid() const noexcept
	{
		const auto iLease = LeaseMilliseconds();
		return iRenewMilliseconds > 0 && iLease > iRenewMilliseconds && iLease <= INT32_MAX;
	}
};

// 栈上持有或由业务共享同一个 Guard；最后一个持有者析构时释放租约。
// Keep a Guard on the stack or share it. Destroying the last owner releases the lease.
class RedisLock
{
	using Lease = RedisLockLease;
	const std::string m_sKey;
	const RedisLockOptions m_stOptions;
	std::atomic<std::shared_ptr<Lease>> m_pLease;
	static Coro::TaskResult<int32_t> Acquire(std::shared_ptr<Lease> pLease);
	static Coro::TaskResult<int32_t> Attempt(std::shared_ptr<Lease> pLease);
	static Coro::TaskResult<int32_t> ReleaseOwned(std::shared_ptr<Lease> pLease);

  public:
	RedisLock(std::string sKey, int32_t iRenewMilliseconds);
	RedisLock(std::string sKey, RedisLockOptions stOptions);
	~RedisLock();
	RedisLock(const RedisLock&) = delete;
	RedisLock& operator=(const RedisLock&) = delete;
	// 0 只试一次；正数限制等待时间。只有确认别人占用时才重试。
	// Zero tries once. Positive values bound the wait. Retry only after confirming another owner holds the lease.
	Coro::TaskResult<int32_t> TryAcquire(uint32_t iTimeoutMilliseconds = 0);
	int32_t LeaseStatus() const noexcept;
	Coro::TaskResult<int32_t> Release();
};
}
