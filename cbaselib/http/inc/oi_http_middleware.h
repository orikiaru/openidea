#pragma once
#include "oi_coro.h"
#include "oi_http_message.h"
#include "oi_redis_lock.h"
#include <functional>

namespace OI::Http
{
struct Context
{
	const Request& stRequest;
	Response& stReply;
	std::string sIdentity;
	std::string sTraceId;
	int64_t iElapsedMicroseconds = 0;
	Context(const Request& stRequestLocal, Response& stReplyLocal)
	    : stRequest(stRequestLocal), stReply(stReplyLocal)
	{
	}
	Context(const Context&) = delete;
};

class Middleware
{
  public:
	using Handler = std::function<Coro::Task(Context&)>;
	using Wrap = std::function<Handler(Handler)>;
	using Verify = std::function<Coro::TaskResult<int32_t>(Context&)>;
	using LockKey = std::function<std::string(const Context&)>;
	using TraceLog = std::function<void(const Context&)>;
	static Wrap Authenticate(Verify fnVerify);
	static Wrap LoginLock(std::string sKey, int32_t iRenewMilliseconds);
	static Wrap LoginLock(std::string sKey, Redis::RedisLockOptions stOptions);
	static Wrap LoginLock(LockKey fnKey, int32_t iRenewMilliseconds);
	static Wrap LoginLock(LockKey fnKey, Redis::RedisLockOptions stOptions);
	static Wrap LogTrace(TraceLog fnLog = {});

  private:
	static Coro::Task RunAuthentication(const Verify& fnVerify, const Handler& fnNext, Context& stContext);
	static Coro::Task RunLoginLock(const LockKey& fnKey, Redis::RedisLockOptions stOptions, const Handler& fnNext, Context& stContext);
	static Coro::Task RunTrace(const TraceLog& fnLog, const Handler& fnNext, Context& stContext);
};
}
