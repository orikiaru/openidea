#include "test_http.h"
#include "hold_test.h"
#include "oi_rpc_coro.h"
#include "oi_http.h"
#include "oi_log_client.h"
#include "oi_log.h"
#include "oi_registry.h"
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include "oi_rpcdata_jsonall.h"
#include <limits>
#include "oi_config.h"
#include "oi_rpcdata_allechoreq.h"
#include "oi_rpcdata_allechores.h"
#include "oi_rpcdata_holdreq.h"
#include "oi_rpcdata_holdres.h"
#include "ipcclient.h"
#include "rpc_ids.h"
#include "oi_redis.h"
#include "oi_poll.h"
#include "oi_net_session.h"
#include "oi_timer_manager.h"
#include <uv.h>
#include "test_board.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(OI_HTTP_RELEASE_TEST_HOOK)
namespace OI::Http
{
void ResetReleaseProbe();
void ReadReleaseProbe(size_t& iCount, size_t& iRetained);
}
#endif

OI::Coro::TaskResult<int> TestHttp::CheckHttpFraming(int32_t iHttpPort)
{
	int iBadLocal = 0;
	OI::Http::Client stHttp("127.0.0.1", iHttpPort, 1000);
	struct HttpCase
	{
		const char* pPath;
		int iStatus;
		int32_t iCode;
		const char* pBody;
	};
	const std::vector<HttpCase> vCases{
	    {"good", 200, OI_OK, "ok"},
	    {"interim", 200, OI_OK, "ok"},
	    {"fragmented", 200, OI_OK, "ok"},
	    {"204", 204, OI_OK, ""},
	    {"304", 304, OI_OK, ""},
	    {"chunk-good", 200, OI_OK, "ok"},
	    {"size-1023", 200, OI_OK, "ok"},
	    {"size-1024", 200, OI_OK, "ok"},
	    {"size-1025", 200, OI_ERR_PROTOCOL, ""},
	    {"length-junk", 200, OI_ERR_PROTOCOL, ""},
	    {"length-overflow", 200, OI_ERR_PROTOCOL, ""},
	    {"length-conflict", 200, OI_ERR_PROTOCOL, ""},
	    {"length-duplicate", 200, OI_ERR_PROTOCOL, ""},
	    {"te-cl", 200, OI_ERR_PROTOCOL, ""},
	    {"chunk-separator", 200, OI_ERR_PROTOCOL, ""},
	    {"chunk-junk", 200, OI_ERR_PROTOCOL, ""},
	    {"truncated", 200, OI_ERR_PROTOCOL, ""},
	    {"only-interim", 100, OI_ERR_PROTOCOL, ""},
	    {"tail", 200, OI_OK, "ok"},
	    {"good", 200, OI_OK, "ok"},
	    {"chunk-tail", 200, OI_OK, "ok"},
	    {"good", 200, OI_OK, "ok"},
	    {"empty-tail", 204, OI_OK, ""},
	    {"good", 200, OI_OK, "ok"},
	};
	for (const auto& stCase : vCases)
	{
		auto stResult = co_await stHttp.Get(std::string("/") + stCase.pPath, {});
		if (stResult.iCode != stCase.iCode || (stCase.iCode == OI_OK && (stResult.iStatus != stCase.iStatus || stResult.sBody != stCase.pBody)))
		{
			++iBadLocal;
			LOG_TRACE("http regression path=%s status=%d code=%d error=%s", stCase.pPath, stResult.iStatus, stResult.iCode, stResult.sError.c_str());
		}
	}
	for (const auto& sPath : std::vector<std::string>{"/connection-close-first", "/connection-close-last"})
	{
		auto stBefore = co_await stHttp.Get("/connection-id", {});
		auto stClose = co_await stHttp.Get(sPath, {});
		auto stAfter = co_await stHttp.Get("/connection-id", {});
		if (stBefore.iCode != OI_OK || stClose.iCode != OI_OK || stAfter.iCode != OI_OK ||
		    stBefore.sBody.empty() || stBefore.sBody != stClose.sBody || stClose.sBody == stAfter.sBody)
		{
			++iBadLocal;
			LOG_TRACE("http connection close path=%s before=%s close=%s after=%s", sPath.c_str(), stBefore.sBody.c_str(), stClose.sBody.c_str(), stAfter.sBody.c_str());
		}
	}
	LOG_TRACE("hold http framing bad=%d", iBadLocal);
	co_return iBadLocal;
}

// 不复用时每条请求都重新连。夹具按 TCP 连接编号回包，两次编号必须不同，不看客户端写的 Connection 头。
OI::Coro::TaskResult<int> TestHttp::CheckHttpNoReuse(int32_t iHttpPort)
{
	int iBadLocal = 0;
	OI::Http::Client stHttp("127.0.0.1", iHttpPort, 1000, false);
	std::vector<std::string> vConnections;
	for (int iIndex = 0; iIndex < 2; ++iIndex)
	{
		auto stResult = co_await stHttp.Get("/connection-id", {});
		if (stResult.iCode != OI_OK || stResult.iStatus != 200 || stResult.sBody.empty())
		{
			++iBadLocal;
			LOG_TRACE("http no reuse index=%d status=%d code=%d error=%s", iIndex, stResult.iStatus, stResult.iCode, stResult.sError.c_str());
		}
		vConnections.push_back(stResult.sBody);
	}
	if (vConnections[0] == vConnections[1])
	{
		++iBadLocal;
		LOG_TRACE("http no reuse same connection=%s", vConnections[0].c_str());
	}
	LOG_TRACE("hold http no reuse bad=%d", iBadLocal);
	co_return iBadLocal;
}

size_t TestHttp::AllocatedBytes()
{
#if defined(__GLIBC__)
#if __GLIBC_PREREQ(2, 33)
	const auto stMemory = mallinfo2();
#else
	const auto stMemory = mallinfo();
#endif
	return static_cast<size_t>(stMemory.uordblks) + static_cast<size_t>(stMemory.hblkhd);
#else
	return 0;
#endif
}

// 长超时期间连续成功的大响应，不应把已完成的收包容量留到超时。
OI::Coro::TaskResult<int> TestHttp::CheckHttpRelease(int32_t iHttpPort)
{
	int iBadLocal = 0;
	OI::Http::Client stLargeHttp("127.0.0.1", iHttpPort, 30000);
#if defined(OI_HTTP_RELEASE_TEST_HOOK)
	OI::Http::ResetReleaseProbe();
#endif
	const size_t iBefore = AllocatedBytes();
	for (int iIndex = 0; iIndex < 32; ++iIndex)
	{
		auto stResult = co_await stLargeHttp.Get("/large", {});
		if (stResult.iCode != OI_OK || stResult.sBody != std::string(1024 * 1024, 'x'))
		{
			++iBadLocal;
		}
	}
	const size_t iAfter = AllocatedBytes();
#if defined(OI_HTTP_RELEASE_TEST_HOOK)
	size_t iCount = 0;
	size_t iRetained = 0;
	OI::Http::ReadReleaseProbe(iCount, iRetained);
	if (iCount != 32 || iRetained != 0)
	{
		++iBadLocal;
	}
	LOG_TRACE("hold http release probe count=%zu retained=%zu bad=%d", iCount, iRetained, iBadLocal);
#elif !defined(__GLIBC__)
	// 没有可用的探针时不能把这项当成已覆盖。
	++iBadLocal;
	LOG_TRACE("hold http release probe unavailable");
#endif
#if defined(__GLIBC__)
	if (iAfter > iBefore + 8 * 1024 * 1024)
	{
		++iBadLocal;
	}
#endif
	LOG_TRACE("hold http release before=%zu after=%zu bad=%d", iBefore, iAfter, iBadLocal);
	co_return iBadLocal;
}

// 分帧、中间响应、204、连接不复用，以及大响应释放后的堆增量。调用方在端口大于 0 时才跑。
OI::Coro::TaskResult<int> TestHttp::Run(int32_t iHttpPort)
{
	int iBad = 0;
	using Client = OI::Http::Client;
#if defined(__linux__)
	std::string sSocket;
	TryGetConfig("Regression.http_socket", sSocket);
	const std::vector<std::string> vInvalid{"", "relative", "/tmp/../socket", "/./socket", "/" + std::string(110, 'x'), sSocket + '\0' + "x"};
	for (const auto& sInvalid : vInvalid)
	{
		const auto stInvalid = co_await Client::Unix(sInvalid).Get("/");
		if (stInvalid.iCode != OI_ERR_INVALID_ARGUMENT)
		{
			++iBad;
		}
	}
	auto stLocal = Client::Unix(sSocket, "unit.invalid", 1000);
	const std::string sBody("a\0b", 3);
	const auto stFirst = co_await stLocal.Post("/echo", sBody, "application/octet-stream");
	const auto stMissing = co_await Client::Unix(sSocket + ".missing", "unit.invalid").Get("/id");
	const auto stSecond = co_await stLocal.Get("/id");
	if (stFirst.iCode != OI_OK || stFirst.iStatus != 201 || stFirst.sBody != sBody || stMissing.iCode != OI_ERR_CONNECT ||
	    stSecond.iCode != OI_OK || stSecond.sBody != "reused")
	{
		++iBad;
	}
	const auto stDrop = co_await stLocal.Post("/drop", "once", "text/plain");
	const auto stSlow = co_await Client::Unix(sSocket, "unit.invalid", 250).Post("/slow", "once", "text/plain");
	const auto stAfter = co_await stLocal.Get("/id");
	if (stDrop.iCode != OI_ERR_CONNECT || stSlow.iCode != OI_ERR_TIMEOUT || stAfter.iCode != OI_OK || stAfter.sBody != "fresh")
	{
		++iBad;
	}
#else
	const auto stUnsupported = co_await Client::Unix("/test.sock").Get("/");
	if (stUnsupported.iCode != OI_ERR_INVALID_ARGUMENT || stUnsupported.sError.find("unsupported") == std::string::npos)
	{
		++iBad;
	}
#endif
	LOG_TRACE("hold http unix bad=%d", iBad);
	iBad += co_await CheckHttpFraming(iHttpPort);
	iBad += co_await CheckHttpNoReuse(iHttpPort);
	iBad += co_await CheckHttpRelease(iHttpPort);
	co_return iBad;
}
