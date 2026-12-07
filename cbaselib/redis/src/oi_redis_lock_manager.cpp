#include "oi_redis_lock_state.h"
#include "oi_redis.h"
#include "oi_timer_manager.h"

namespace OI::Redis
{
Thread::NativeMutex RedisLockManager::s_stMutex;
constinit std::atomic<RedisLockManager*> RedisLockManager::s_pLive{nullptr};

RedisLockManager::RedisLockManager()
{
	s_pLive.store(this);
}

RedisLockManager::~RedisLockManager()
{
	Thread::NativeMutexGuard stGuard(s_stMutex);
	s_pLive.store(nullptr);
}

int32_t RedisLockManager::Track(const std::shared_ptr<RedisLockLease>& pLease)
{
	{
		Thread::NativeMutexGuard stGuard(s_stMutex);
		if (pLease->iStatus.load() != OI_OK)
		{
			return OI_ERR_CANCELLED;
		}
		m_mLeases.emplace(pLease->iLeaseId, pLease);
	}
	return ScheduleRenewal(*pLease);
}

bool RedisLockManager::Remove(const std::shared_ptr<RedisLockLease>& pLease, bool bQueueDelete) noexcept
{
	if (!s_pLive.load())
	{
		return false;
	}
	Thread::NativeMutexGuard stGuard(s_stMutex);
	auto* pManager = s_pLive.load();
	if (!pManager)
	{
		return false;
	}
	pManager->m_mLeases.erase(pLease->iLeaseId);
	const bool bDelete = pLease->bDeleteNeeded.exchange(false);
	if (bDelete && bQueueDelete)
	{
		try
		{
			pManager->m_vDeletes.push_back(pLease);
		}
		catch (...)
		{
			std::fprintf(stderr, "redis lock cleanup could not be queued; lease will expire\n");
		}
	}
	return bDelete;
}

int32_t RedisLockManager::ScheduleRenewal(const RedisLockLease& stLease)
{
	const auto iDeadline = stLease.iDeadlineMilliseconds.load();
	const auto iRemaining = iDeadline - RedisLockLease::NowMilliseconds();
	if (iRemaining <= 0)
	{
		return OI_ERR_TIMEOUT;
	}
	auto fnRenew = [iLeaseId = stLease.iLeaseId]()
	{
		std::shared_ptr<RedisLockLease> pActive;
		{
			Thread::NativeMutexGuard stGuard(s_stMutex);
			const auto& mLeases = GetInstance().m_mLeases;
			auto it = mLeases.find(iLeaseId);
			if (it == mLeases.end())
			{
				return;
			}
			pActive = it->second;
		}
		auto stTask = Renew(std::move(pActive));
		stTask.Start();
	};
	// 与摘表串行，迟到的续租回执不能重新挂上已释放的租约。
	Thread::NativeMutexGuard stGuard(s_stMutex);
	if (stLease.iStatus.load() != OI_OK || !GetInstance().m_mLeases.contains(stLease.iLeaseId))
	{
		return OI_ERR_CANCELLED;
	}
	// 正常续期计入回执耗时。靠近硬截止时，Redis 仍按授予时记录的上限裁剪租期。
	auto iDelay = std::min<int64_t>(iRemaining, stLease.iRenewMilliseconds);
	if (iDeadline != stLease.iHoldDeadlineMilliseconds)
	{
		iDelay = std::max<int64_t>(1, iRemaining - (stLease.iLeaseMilliseconds - stLease.iRenewMilliseconds));
	}
	return Timer::BaseTimerManager::GetInstance().AddTimer(std::move(fnRenew), static_cast<int32_t>(iDelay));
}

std::vector<std::string> RedisLockLease::RenewCommand() const
{
	if (iMaxHoldMilliseconds == 0)
	{
		return {"EVAL", "if redis.call('get',KEYS[1]) == ARGV[1] then return redis.call('pexpire',KEYS[1],ARGV[2]) end return 0",
		    "1", sKey, sOwner, std::to_string(iLeaseMilliseconds)};
	}
	return {"EVAL", R"(if redis.call('GET', KEYS[1]) ~= ARGV[1] then return 0 end
local t = redis.call('TIME')
local now = t[1] * 1000 + math.floor(t[2] / 1000)
local deadline = tonumber(ARGV[3])
if now >= deadline then return 0 end
return redis.call('PEXPIREAT', KEYS[1], math.min(now + tonumber(ARGV[2]), deadline)))",
	    "1", sKey, sOwner, std::to_string(iLeaseMilliseconds), std::to_string(iRedisDeadlineMilliseconds)};
}

Coro::Task RedisLockManager::Renew(std::shared_ptr<RedisLockLease> pLease)
{
	auto iCode = pLease->Status();
	try
	{
		if (iCode == OI_OK)
		{
			const auto iStart = RedisLockLease::NowMilliseconds();
			auto stResult = co_await CallRedis(pLease->RenewCommand());
			if (pLease->iStatus.load() != OI_OK)
			{
				co_return;
			}
			iCode = stResult.GetRet();
			if (iCode == OI_OK)
			{
				if (RedisLockLease::NowMilliseconds() >= pLease->iHoldDeadlineMilliseconds)
				{
					iCode = OI_ERR_TIMEOUT;
				}
				else if (stResult.pReply->type != REDIS_REPLY_INTEGER || stResult.pReply->integer != 1)
				{
					const bool bAbsent = stResult.pReply->type == REDIS_REPLY_INTEGER && stResult.pReply->integer == 0;
					iCode = bAbsent ? OI_ERR_NOT_FOUND : OI_ERR_PROTOCOL;
				}
				else if (pLease->Status() != OI_OK)
				{
					iCode = OI_ERR_TIMEOUT;
				}
				else
				{
					pLease->iDeadlineMilliseconds.store(pLease->LeaseDeadline(iStart));
					iCode = ScheduleRenewal(*pLease);
				}
			}
		}
	}
	catch (...)
	{
		iCode = OI_ERR_FAIL;
	}
	if (iCode != OI_OK && pLease->Lost(iCode))
	{
		// Redis 已有独立的绝对到期点；本地保守截止可能略早，交给服务端自然到期。
		const bool bHardLimitReached = RedisLockLease::NowMilliseconds() >= pLease->iHoldDeadlineMilliseconds;
		Remove(pLease, !bHardLimitReached);
	}
}

Coro::TaskResult<int32_t> RedisLockManager::DeleteOwned(std::shared_ptr<RedisLockLease> pLease)
{
	auto stResult = co_await CallRedis(pLease->DeleteCommand());
	if (stResult.GetRet() != OI_OK)
	{
		std::fprintf(stderr, "redis lock release failed code=%d\n", stResult.GetRet());
		co_return stResult.GetRet();
	}
	if (stResult.pReply->type != REDIS_REPLY_INTEGER || (stResult.pReply->integer != 0 && stResult.pReply->integer != 1))
	{
		co_return OI_ERR_PROTOCOL;
	}
	co_return stResult.pReply->integer == 1 ? OI_OK : OI_ERR_NOT_FOUND;
}

Coro::Task RedisLockManager::OnTickUpdate(uint64_t)
{
	std::vector<std::shared_ptr<RedisLockLease>> vDeletes;
	{
		Thread::NativeMutexGuard stGuard(s_stMutex);
		m_vDeletes.swap(vDeletes);
	}
	for (auto& pLease : vDeletes)
	{
		auto stTask = DeleteOwned(std::move(pLease));
		stTask.Start();
	}
	co_return;
}
}
