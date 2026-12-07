#include "web_server.h"
#include "oi_config.h"
#include "oi_redis.h"
#include "oi_redis_lock.h"
#include <cstdio>
#include <stdexcept>

namespace
{
using namespace OI::Http;

OI::Coro::TaskResult<int32_t> Verify(Context& stContext)
{
	const auto* pToken = stContext.stRequest.GetHeader("Authorization");
	if (pToken && *pToken == "Bearer fixture-unavailable")
	{
		co_return OI_ERR_CONNECT;
	}
	if (!pToken || (*pToken != "Bearer fixture-a" && *pToken != "Bearer fixture-b"))
	{
		co_return OI_ERR_NOT_FOUND;
	}
	stContext.sIdentity = pToken->back();
	co_return OI_OK;
}

OI::Coro::TaskResult<int32_t> VerifyAccount(Context& stContext)
{
	co_await OI::Coro::yield(30);
	if (stContext.sTraceId.empty() || !stContext.sIdentity.empty())
	{
		co_return OI_ERR_FAIL;
	}
	if (stContext.stRequest.sBody == "empty")
	{
		co_return OI_OK;
	}
	stContext.sIdentity = "account";
	if (stContext.stRequest.sBody == "reject")
	{
		co_return OI_ERR_NOT_FOUND;
	}
	if (stContext.stRequest.sBody == "throw")
	{
		throw std::runtime_error("fixture account verification failure");
	}
	co_return OI_OK;
}

void Trace(const Context& stContext)
{
	std::fprintf(stderr, "fixture trace=%s status=%d handler_us=%lld identity=%s\n", stContext.sTraceId.c_str(),
	    stContext.stReply.iStatus, static_cast<long long>(stContext.iElapsedMicroseconds), stContext.sIdentity.c_str());
}

std::string LockKey(const Context& stContext)
{
	return "oi:test:login:" + stContext.sIdentity;
}

OI::Coro::Task Login(Context& stContext)
{
	if (stContext.stRequest.sBody == "throw")
	{
		throw std::runtime_error("fixture login failure");
	}
	if (stContext.stRequest.sBody == "hold-a" || stContext.stRequest.sBody == "hold-b")
	{
		std::printf("middleware entered %s\n", stContext.stRequest.sBody.c_str());
		std::fflush(stdout);
		const std::string sGate = "oi:test:gate:" + stContext.stRequest.sBody;
		for (int iAttempt = 0; iAttempt < 500; ++iAttempt)
		{
			std::vector<std::string> vCommand{"EXISTS", sGate};
			auto stResult = co_await OI::Redis::CallRedis(std::move(vCommand));
			if (!stResult || !stResult.pReply || stResult.pReply->type != REDIS_REPLY_INTEGER)
			{
				throw std::runtime_error("fixture gate unavailable");
			}
			if (stResult.pReply->integer == 1)
			{
				break;
			}
			if (iAttempt == 499)
			{
				throw std::runtime_error("fixture gate timed out");
			}
			co_await OI::Coro::yield(20);
		}
	}
	stContext.stReply.sBody = stContext.sIdentity + ":" + stContext.sTraceId;
}
}

namespace
{
OI::Coro::Task LateGrant(const Request&, Response& stReply)
{
	OI::Redis::RedisLock stLock("oi:test:late-grant", 10000);
	const auto iCode = co_await stLock.TryAcquire(150);
	stReply.sBody = std::to_string(iCode);
}

OI::Coro::Task HoldCapped(Context& stContext)
{
	std::puts("middleware capped owner entered");
	std::fflush(stdout);
	co_await OI::Coro::yield(60000);
	stContext.stReply.sBody = "owner resumed";
}

OI::Coro::Task WaitForCapped(const Request&, Response& stReply)
{
	OI::Redis::RedisLock stLock("oi:test:capped", 1000);
	const auto iCode = co_await stLock.TryAcquire(60000);
	if (iCode != OI_OK)
	{
		stReply.sBody = std::to_string(iCode);
		co_return;
	}
	const auto iRelease = co_await stLock.Release();
	stReply.sBody = "acquired release=" + std::to_string(iRelease);
}

OI::Coro::Task MarkScope(const std::string& sName, const Middleware::Handler& fnNext, Context& stContext)
{
	stContext.stReply.vHeaders.emplace_back("X-Test-Scope", sName + "-in");
	co_await fnNext(stContext);
	stContext.stReply.vHeaders.emplace_back("X-Test-Scope", sName + "-out");
}

Middleware::Wrap Scope(std::string sName)
{
	return [sName = std::move(sName)](Middleware::Handler fnNext) -> Middleware::Handler
	{
		return std::bind_front(MarkScope, sName, std::move(fnNext));
	};
}

OI::Coro::Task GroupIdentity(Context& stContext)
{
	stContext.stReply.sBody = stContext.sIdentity;
	co_return;
}

OI::Coro::Task StatusFixture(Context& stContext)
{
	if (stContext.stRequest.sBody == "created")
	{
		stContext.stReply.iStatus = Status::HTTP_CREATED;
	}
	else if (stContext.stRequest.sBody == "limited")
	{
		stContext.stReply.iStatus = Status::HTTP_TOO_MANY_REQUESTS;
	}
	else
	{
		stContext.stReply.iStatus = 499;
	}
	co_return;
}

OI::Coro::Task WebSocketEcho(WebSocketSession& stSession)
{
	if (stSession.SendText("ready:" + stSession.GetIdentity()) != OI_OK)
	{
		co_return;
	}
	WebSocketMessage stMessage;
	std::string sCase;
	int32_t iResult = OI_OK;
	while ((iResult = co_await stSession.Receive(stMessage)) == OI_OK)
	{
		if (!stMessage.bBinary && stMessage.sData == "last-before-close")
		{
			const auto iSid = stSession.GetSessionID();
			if (stSession.SendText("armed") != OI_OK)
			{
				co_return;
			}
			for (int iWait = 0; !stSession.IsClosed() && iWait < 500; ++iWait)
			{
				co_await OI::Coro::yield(10);
			}
			if (!stSession.IsClosed() || stSession.GetSessionID() != iSid)
			{
				throw std::runtime_error("fixture did not observe original session close");
			}
			const auto iLast = co_await stSession.Receive(stMessage);
			if (iLast == OI_OK && !stMessage.bBinary && stMessage.sData == "last-message")
			{
				const auto iEnd = co_await stSession.Receive(stMessage);
				std::printf("websocket last complete message before close end=%d\n", iEnd);
				std::fflush(stdout);
			}
			co_return;
		}
		if (!stMessage.bBinary && stMessage.sData == "server-close")
		{
			stSession.SendText("goodbye");
			co_return;
		}
		if (!stMessage.bBinary && (stMessage.sData == "slow" || stMessage.sData == "reset-output"))
		{
			sCase = stMessage.sData;
			for (int iFrame = 0; iFrame < 3; ++iFrame)
			{
				std::string sPayload(1024 * 1024, '\0');
				for (size_t iOffset = 0; iOffset < sPayload.size(); ++iOffset)
				{
					sPayload[iOffset] = static_cast<char>((iOffset + iFrame) % 251);
				}
				if (stSession.SendBinary(sPayload) != OI_OK)
				{
					throw std::runtime_error("WebSocket fixture could not enqueue burst");
				}
			}
			if (stSession.SendText("burst-end") != OI_OK)
			{
				throw std::runtime_error("WebSocket fixture could not enqueue end marker");
			}
			std::printf("websocket queued %s\n", sCase.c_str());
			std::fflush(stdout);
			continue;
		}
		if (!stMessage.bBinary && stMessage.sData == "reset-input")
		{
			sCase = stMessage.sData;
		}
		else if (sCase == "reset-input")
		{
			throw std::runtime_error("incomplete WebSocket input reached application");
		}
		if (stMessage.bBinary)
		{
			iResult = stSession.SendBinary(stMessage.sData);
		}
		else
		{
			iResult = stSession.SendText(stMessage.sData);
		}
		if (iResult != OI_OK)
		{
			co_return;
		}
	}
	if (!sCase.empty())
	{
		const auto iSend = stSession.SendText("after-close");
		std::printf("websocket ended %s receive=%d send=%d\n", sCase.c_str(), iResult, iSend);
		std::fflush(stdout);
	}
}
}

void WebServer::RegisterMiddlewareTest()
{
	using OI::Http::Middleware;
	Register("POST", "/test-late-grant", LateGrant);
	const OI::Redis::RedisLockOptions stCapped{.iRenewMilliseconds = 1000, .iLeaseMilliseconds = 10000, .iMaxHoldMilliseconds = 30000};
	Register("POST", "/test-hold-capped", HoldCapped, {Middleware::LoginLock("oi:test:capped", stCapped)});
	Register("POST", "/test-wait-capped", WaitForCapped);
	Register("POST", "/test-login", Login, {Middleware::Authenticate(Verify), Middleware::LoginLock(LockKey, 500)});
	Register("GET", "/v1/admin/who", GroupIdentity, {Scope("route")});
	Register("GET", "/v1/admin/profile", GroupIdentity);
	Register("POST", "/test-http-status", StatusFixture);
	RegisterWebSocket("/v1/admin/socket", WebSocketEcho, {Scope("socket")});
	RegisterWebSocket("/v1/admin/socket-queue", TestWebSocketQueue, {Scope("socket")});
	Register("POST", "/v1/admin/account", GroupIdentity, {Middleware::Authenticate(VerifyAccount)});
	Use("/v1/admin", {Scope("admin"), Middleware::Authenticate(Verify)});
	bool bCustomTrace = false;
	TryGetConfig("WebServer.test_custom_trace", bCustomTrace);
	Use({Middleware::LogTrace(bCustomTrace ? Trace : nullptr), Scope("global")});
	Use("/v1/", Scope("v1"));
	Use("/v1", Scope("v1-second"));
	Register("POST", "/test-login-fixed", Login, {Middleware::Authenticate(Verify), Middleware::LoginLock("oi:test:login:a", 500)});
}
