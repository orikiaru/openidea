#include "oi_http_middleware.h"
#include <uv.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <utility>

namespace OI::Http
{
namespace
{
std::string RandomId()
{
	std::array<unsigned char, 16> vBytes;
	if (uv_random(nullptr, nullptr, vBytes.data(), vBytes.size(), 0, nullptr) != 0)
	{
		throw std::runtime_error("HTTP request random id unavailable");
	}
	constexpr char sDigits[] = "0123456789abcdef";
	std::string sId;
	sId.reserve(vBytes.size() * 2);
	for (auto iByte : vBytes)
	{
		sId.push_back(sDigits[iByte >> 4]);
		sId.push_back(sDigits[iByte & 15]);
	}
	return sId;
}
}

Middleware::Wrap Middleware::Authenticate(Verify fnVerify)
{
	if (!fnVerify)
	{
		throw std::invalid_argument("empty HTTP verifier");
	}
	return [fnVerify = std::move(fnVerify)](Handler fnNext) -> Handler
	{
		return std::bind_front(&Middleware::RunAuthentication, fnVerify, std::move(fnNext));
	};
}

Coro::Task Middleware::RunAuthentication(const Verify& fnVerify, const Handler& fnNext, Context& stContext)
{
	auto sPreviousIdentity = std::exchange(stContext.sIdentity, {});
	int32_t iCode;
	try
	{
		iCode = co_await fnVerify(stContext);
	}
	catch (...)
	{
		stContext.sIdentity = std::move(sPreviousIdentity);
		throw;
	}
	if (iCode != OI_OK || stContext.sIdentity.empty())
	{
		stContext.sIdentity = std::move(sPreviousIdentity);
		stContext.stReply.iStatus = iCode == OI_ERR_NOT_FOUND || iCode == OI_OK ? Status::HTTP_UNAUTHORIZED : Status::HTTP_SERVICE_UNAVAILABLE;
		co_return;
	}
	co_await fnNext(stContext);
}

Middleware::Wrap Middleware::LoginLock(std::string sKey, int32_t iRenewMilliseconds)
{
	return LoginLock(std::move(sKey), Redis::RedisLockOptions{.iRenewMilliseconds = iRenewMilliseconds});
}

Middleware::Wrap Middleware::LoginLock(std::string sKey, Redis::RedisLockOptions stOptions)
{
	if (sKey.empty())
	{
		throw std::invalid_argument("empty HTTP login lock key");
	}
	auto fnKey = [sKey = std::move(sKey)](const Context&)
	{
		return sKey;
	};
	return LoginLock(std::move(fnKey), stOptions);
}

Middleware::Wrap Middleware::LoginLock(LockKey fnKey, int32_t iRenewMilliseconds)
{
	return LoginLock(std::move(fnKey), Redis::RedisLockOptions{.iRenewMilliseconds = iRenewMilliseconds});
}

Middleware::Wrap Middleware::LoginLock(LockKey fnKey, Redis::RedisLockOptions stOptions)
{
	if (!fnKey || !stOptions.IsValid())
	{
		throw std::invalid_argument("invalid HTTP login lock");
	}
	return [fnKey = std::move(fnKey), stOptions](Handler fnNext) -> Handler
	{
		return std::bind_front(&Middleware::RunLoginLock, fnKey, stOptions, std::move(fnNext));
	};
}

Coro::Task Middleware::RunLoginLock(const LockKey& fnKey, Redis::RedisLockOptions stOptions, const Handler& fnNext, Context& stContext)
{
	const auto sKey = fnKey(stContext);
	if (sKey.empty())
	{
		stContext.stReply.iStatus = Status::HTTP_BAD_REQUEST;
		co_return;
	}
	Redis::RedisLock stLock(sKey, stOptions);
	const auto iAcquire = co_await stLock.TryAcquire();
	if (iAcquire != OI_OK)
	{
		stContext.stReply.iStatus = iAcquire == OI_ERR_EXIST ? Status::HTTP_CONFLICT : Status::HTTP_SERVICE_UNAVAILABLE;
		co_return;
	}
	std::exception_ptr stError;
	try
	{
		co_await fnNext(stContext);
	}
	catch (...)
	{
		stError = std::current_exception();
	}
	const auto iRelease = co_await stLock.Release();
	if (iRelease != OI_OK)
	{
		std::fprintf(stderr, "HTTP login lock release failed or lease expired code=%d\n", iRelease);
	}
	if (stError)
	{
		std::rethrow_exception(stError);
	}
}

Middleware::Wrap Middleware::LogTrace(TraceLog fnLog)
{
	return [fnLog = std::move(fnLog)](Handler fnNext) -> Handler
	{
		return std::bind_front(&Middleware::RunTrace, fnLog, std::move(fnNext));
	};
}

Coro::Task Middleware::RunTrace(const TraceLog& fnLog, const Handler& fnNext, Context& stContext)
{
	stContext.sTraceId = RandomId();
	const auto stStart = std::chrono::steady_clock::now();
	try
	{
		co_await fnNext(stContext);
	}
	catch (...)
	{
		if (stContext.stReply.pBodySource)
		{
			stContext.stReply.pBodySource->Cancel();
		}
		stContext.stReply = {};
		stContext.stReply.iStatus = Status::HTTP_INTERNAL_SERVER_ERROR;
		std::fprintf(stderr, "HTTP handler exception trace=%s\n", stContext.sTraceId.c_str());
	}
	stContext.stReply.vHeaders.emplace_back("X-Trace-Id", stContext.sTraceId);
	stContext.iElapsedMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stStart).count();
	if (fnLog)
	{
		try
		{
			fnLog(stContext);
		}
		catch (...)
		{
			std::fprintf(stderr, "HTTP trace logger failed\n");
		}
	}
	else
	{
		std::fprintf(stderr, "http trace=%s status=%d handler_us=%lld\n", stContext.sTraceId.c_str(), stContext.stReply.iStatus, static_cast<long long>(stContext.iElapsedMicroseconds));
	}
}
}
