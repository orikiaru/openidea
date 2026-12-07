#include "oi_redis_lock.h"
#include "oi_redis.h"
#include "oi_redis_lock_state.h"
#include "oi_timer_manager.h"
#include <chrono>
#include <cstdio>
#include <uv.h>

namespace OI::Redis
{
int32_t RedisLock::LeaseStatus() const noexcept
{
	auto pLease = m_pLease.load();
	if (!pLease)
	{
		return OI_ERR_NOT_FOUND;
	}
	const auto iCode = pLease->Status();
	return iCode == Lease::kPending ? OI_ERR_BUSY : iCode;
}

RedisLock::RedisLock(std::string sKey, int32_t iRenewMilliseconds)
    : RedisLock(std::move(sKey), RedisLockOptions{.iRenewMilliseconds = iRenewMilliseconds})
{
}

RedisLock::RedisLock(std::string sKey, RedisLockOptions stOptions)
    : m_sKey(std::move(sKey)), m_stOptions(stOptions)
{
}

RedisLock::~RedisLock()
{
	auto pLease = m_pLease.exchange(nullptr);
	if (pLease)
	{
		pLease->iStatus.store(OI_ERR_CANCELLED);
		RedisLockManager::Remove(pLease, true);
	}
}

Coro::TaskResult<int32_t> RedisLock::TryAcquire(uint32_t iTimeoutMilliseconds)
{
	// 普通函数先复制输入。异步帧只持有本次抢占状态。
	Coro::CheckTaskStartThread();
	auto pLease = std::make_shared<Lease>();
	pLease->sKey = m_sKey;
	if (!m_stOptions.IsValid() || m_sKey.empty())
	{
		pLease->iStatus.store(OI_ERR_INVALID_ARGUMENT);
	}
	else
	{
		pLease->iRenewMilliseconds = m_stOptions.iRenewMilliseconds;
		pLease->iLeaseMilliseconds = static_cast<int32_t>(m_stOptions.LeaseMilliseconds());
		pLease->iMaxHoldMilliseconds = m_stOptions.iMaxHoldMilliseconds;
		if (iTimeoutMilliseconds != 0)
		{
			pLease->iWaitDeadline = Lease::NowMilliseconds() + iTimeoutMilliseconds;
		}
		auto pOld = m_pLease.load();
		for (;;)
		{
			const int32_t iPrevious = pOld ? pOld->iStatus.load() : OI_ERR_NOT_FOUND;
			if (iPrevious == Lease::kPending || iPrevious == OI_OK)
			{
				pLease->iStatus.store(OI_ERR_BUSY);
				break;
			}
			if (m_pLease.compare_exchange_weak(pOld, pLease))
			{
				break;
			}
		}
	}
	return Acquire(std::move(pLease));
}

void RedisLockLease::ArmWaitTimeout(const std::shared_ptr<RedisLockLease>& pLease)
{
	const auto iRemaining = pLease->iWaitDeadline - NowMilliseconds();
	if (iRemaining <= 0)
	{
		pLease->Finish(OI_ERR_TIMEOUT);
		return;
	}
	auto fnTimeout = [pWeak = std::weak_ptr<RedisLockLease>(pLease)]()
	{
		if (auto pActive = pWeak.lock(); pActive && pActive->iStatus.load() == kPending)
		{
			ArmWaitTimeout(pActive);
		}
	};
	// 时间轮单次间隔为 int。超长等待按同一单调截止时间接续。
	const auto iDelay = static_cast<int32_t>(std::min<int64_t>(iRemaining, INT32_MAX));
	int32_t iCode;
	try
	{
		iCode = Timer::BaseTimerManager::GetInstance().AddTimer(std::move(fnTimeout), iDelay);
	}
	catch (...)
	{
		iCode = OI_ERR_FAIL;
	}
	if (iCode != OI_OK)
	{
		pLease->Finish(iCode);
	}
}

Coro::TaskResult<int32_t> RedisLock::Acquire(std::shared_ptr<Lease> pLease)
{
	const auto iStatus = pLease->iStatus.load();
	if (iStatus != Lease::kPending)
	{
		co_return iStatus;
	}
	if (pLease->iWaitDeadline != 0)
	{
		Lease::ArmWaitTimeout(pLease);
	}
	// 即使第一次 SET 晚到，管理器也能接手补偿删除。
	(void)RedisLockManager::GetInstance();
	auto stAttempt = Attempt(pLease);
	const auto iCode = co_await Lease::Wait{*pLease};
	co_return iCode;
}

std::vector<std::string> RedisLockLease::AcquireCommand() const
{
	if (iMaxHoldMilliseconds == 0)
	{
		return {"SET", sKey, sOwner, "NX", "PX", std::to_string(iLeaseMilliseconds)};
	}
	// 同一次原子操作取服务器时间、抢占并设置初始租期。占用时返回与 SET NX 相同的空回复。
	return {"EVAL", R"(local t = redis.call('TIME')
local now = t[1] * 1000 + math.floor(t[2] / 1000)
local deadline = now + tonumber(ARGV[3])
local expires = math.min(deadline, now + tonumber(ARGV[2]))
if redis.call('SET', KEYS[1], ARGV[1], 'NX', 'PXAT', expires) then return deadline end
return false)",
	    "1", sKey, sOwner, std::to_string(iLeaseMilliseconds), std::to_string(iMaxHoldMilliseconds)};
}

Coro::TaskResult<int32_t> RedisLock::Attempt(std::shared_ptr<Lease> pLease)
{
	int32_t iCode = OI_ERR_FAIL;
	try
	{
		pLease->sOwner.resize(16);
		if (uv_random(nullptr, nullptr, pLease->sOwner.data(), pLease->sOwner.size(), 0, nullptr) != 0)
		{
			pLease->Finish(iCode);
			co_return iCode;
		}
		while (pLease->iStatus.load() == Lease::kPending)
		{
			const auto iStart = Lease::NowMilliseconds();
			if (pLease->iWaitDeadline != 0 && iStart >= pLease->iWaitDeadline)
			{
				iCode = OI_ERR_TIMEOUT;
				break;
			}
			auto stResult = co_await CallRedis(pLease->AcquireCommand());
			iCode = stResult.GetRet();
			if (iCode != OI_OK)
			{
				// 命令可能已生效。只补偿本次令牌，不重发 SET。
				pLease->bDeleteNeeded.store(true);
				break;
			}
			if (stResult.pReply->type == REDIS_REPLY_NIL)
			{
				if (pLease->iWaitDeadline == 0)
				{
					iCode = OI_ERR_EXIST;
					break;
				}
				const int64_t iRemaining = pLease->iWaitDeadline - Lease::NowMilliseconds();
				if (iRemaining <= 0)
				{
					iCode = OI_ERR_TIMEOUT;
					break;
				}
				co_await Coro::yield(static_cast<int32_t>(std::min<int64_t>(50, iRemaining)));
				continue;
			}
			pLease->bDeleteNeeded.store(true);
			if (pLease->iMaxHoldMilliseconds != 0)
			{
				if (stResult.pReply->type != REDIS_REPLY_INTEGER || stResult.pReply->integer <= 0)
				{
					iCode = OI_ERR_PROTOCOL;
					break;
				}
				pLease->iRedisDeadlineMilliseconds = stResult.pReply->integer;
				pLease->iHoldDeadlineMilliseconds = iStart + pLease->iMaxHoldMilliseconds;
			}
			else if (stResult.pReply->type != REDIS_REPLY_STATUS || !stResult.pReply->str ||
			         std::string_view(stResult.pReply->str, stResult.pReply->len) != "OK")
			{
				iCode = OI_ERR_PROTOCOL;
				break;
			}
			pLease->iDeadlineMilliseconds.store(pLease->LeaseDeadline(iStart));
			if (pLease->iWaitDeadline != 0 && Lease::NowMilliseconds() >= pLease->iWaitDeadline)
			{
				iCode = OI_ERR_TIMEOUT;
				break;
			}
			if (pLease->Finish(OI_OK, pLease))
			{
				co_return OI_OK;
			}
			break;
		}
	}
	catch (...)
	{
		iCode = OI_ERR_FAIL;
	}
	pLease->Finish(iCode);
	RedisLockManager::Remove(pLease, true);
	co_return iCode;
}

Coro::TaskResult<int32_t> RedisLock::Release()
{
	Coro::CheckTaskStartThread();
	return ReleaseOwned(m_pLease.exchange(nullptr));
}

Coro::TaskResult<int32_t> RedisLock::ReleaseOwned(std::shared_ptr<Lease> pLease)
{
	if (!pLease)
	{
		co_return OI_ERR_NOT_FOUND;
	}
	pLease->iStatus.store(OI_ERR_CANCELLED);
	const bool bDelete = RedisLockManager::Remove(pLease, false);
	if (!bDelete)
	{
		co_return OI_ERR_NOT_FOUND;
	}
	co_return co_await RedisLockManager::DeleteOwned(std::move(pLease));
}

}
