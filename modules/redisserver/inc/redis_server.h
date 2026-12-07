#pragma once
#include "oi_session_manager.h"
#include "oi_singleton.h"
#include <string>
#include <vector>
#include <deque>
#include <set>

struct redisAsyncContext;

struct RedisPending
{
	sid_t iSessionId;
	size_t iBytes;
};

struct RedisLink
{
	std::deque<RedisPending> vPending;
	size_t iAbandoned = 0;
	int64_t iLastProgressMilliseconds = 0;
	bool AllRequestsAbandoned() const
	{
		return iAbandoned != 0 && iAbandoned == vPending.size();
	}
	std::set<sid_t> vPaused;
	std::deque<sid_t> vReady;
	bool bResuming = false;
	size_t iPendingBytes = 0;
	bool bResumeArmed = false;
	redisAsyncContext* pAsyncContext;
	int32_t iIndex;
	bool bDialing;
	RedisLink()
	    : pAsyncContext(NULL), iIndex(0), bDialing(false)
	{
	}
};

// 单线程进程。上游 hiredis 连接数走 Redis.connections。一条客户端会话固定绑一条，回包顺序才不会乱。
class RedisServer : public ::OI::Net::SessionManager
{
	DECLARE_SINGLETON(RedisServer)
	RedisServer();
	std::string m_sRedisIp;
	int32_t m_iRedisPort = 0;
	int32_t m_iConnections;
	int32_t m_iNext;
	std::vector<RedisLink> m_vLinks;
	size_t m_iMaxPendingBytes = 64 * 1024 * 1024;
	size_t m_iMaxPendingCommands = 65536;
	int32_t m_iBackpressureTimeoutMilliseconds = 30000;
	void Resume(RedisLink* pLink);
	void ArmResume(RedisLink* pLink);
	void ResetLink(RedisLink& stLink);

  public:
	virtual ~RedisServer();
	const std::string GetIDString() override
	{
		return "RedisServer";
	}
	int32_t Init() override;
	OI::Coro::Task OnSecondUpdate(time_t);
	// cmd 是一条完整的 RESP 命令，原样转给上游
	// false 表示额度不足，调用方保留当前完整命令并暂停读取。
	bool Issue(int32_t iLink, sid_t iSessionId, const char* pCmd, size_t iLength);
	size_t MaxCommandBytes() const
	{
		return m_iMaxPendingBytes;
	}
	void ReleaseCredit(RedisLink* pLink);
	void Pause(int32_t iLink, sid_t iSessionId);
	void Open(RedisLink* pLink);
	void ArmReconnect(RedisLink* pLink);

  private:
	::OI::Net::Session* CloneSession() override;
	void OnAddSession(::OI::Net::Session* pSession) override;
	void OnDelSession(const ::OI::Net::Session* pSession) override;
};
