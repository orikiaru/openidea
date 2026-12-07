#include "web_server.h"
#include "oi_redis_string.h"
#include <cstdio>
#include <stdexcept>

namespace
{
using OI::Http::WebSocketMessage;
using OI::Http::WebSocketSession;

constexpr size_t kMessageBytes = 1024 * 1024;

std::string Payload(bool bLarge, size_t iIndex)
{
	if (!bLarge)
	{
		return "item-" + std::to_string(iIndex);
	}
	std::string sPayload(kMessageBytes, '\0');
	for (size_t iOffset = 0; iOffset < sPayload.size(); ++iOffset)
	{
		sPayload[iOffset] = static_cast<char>((iOffset + iIndex) % 251);
	}
	return sPayload;
}

struct SendBatch
{
	sid_t iSid;
	bool bLarge;
	std::vector<std::string> vPayloads;
	OI::Net::Poll::QueuedCall stCall;

	void operator()(OI::Net::Session& stSocket) const
	{
		auto& stSession = static_cast<WebSocketSession&>(stSocket);
		size_t iAccepted = 0;
		for (const auto& sPayload : vPayloads)
		{
			if (stSession.SendBinary(sPayload) != OI_OK)
			{
				break;
			}
			++iAccepted;
		}
		const auto iExtra = stSession.SendBinary("R");
		std::printf("websocket send-%s accepted=%zu extra=%d\n", bLarge ? "bytes" : "count", iAccepted, iExtra);
		std::fflush(stdout);
	}

	static void OnLoop(void* pArgument)
	{
		std::unique_ptr<SendBatch> pBatch(static_cast<SendBatch*>(pArgument));
		WebServer::GetInstance().UseSession(pBatch->iSid, std::cref(*pBatch));
	}
};

void QueueBatch(WebSocketSession& stSession, bool bLarge)
{
	auto pBatch = std::make_unique<SendBatch>();
	pBatch->iSid = stSession.GetSessionID();
	pBatch->bLarge = bLarge;
	const size_t iCount = bLarge ? 4 : 128;
	for (size_t iIndex = 0; iIndex < iCount; ++iIndex)
	{
		pBatch->vPayloads.push_back(Payload(bLarge, iIndex));
	}
	// 同一个 poll 回调内投递已准备好的消息，精确测到边界，不受并发排空速度影响。
	pBatch->stCall.fnCall = SendBatch::OnLoop;
	pBatch->stCall.pArgument = pBatch.get();
	OI::Net::Poll::GetInstance().PostOnLoop(pBatch.release()->stCall);
}

OI::Coro::Task CheckInput(WebSocketSession& stSession, std::string sCase)
{
	const std::string sGate = "oi:test:ws:" + sCase;
	if (stSession.SendText("armed") != OI_OK)
	{
		co_return;
	}
	for (;;)
	{
		int64_t iOpen = 0;
		if (co_await OI::Redis::RedisExists(sGate, iOpen) != OI_OK)
		{
			throw std::runtime_error("WebSocket input gate unavailable");
		}
		if (iOpen || stSession.IsClosed())
		{
			break;
		}
		co_await OI::Coro::yield(10);
	}
	WebSocketMessage stMessage;
	if (sCase.ends_with("-over"))
	{
		const auto iResult = co_await stSession.Receive(stMessage);
		std::printf("websocket %s ended receive=%d\n", sCase.c_str(), iResult);
		std::fflush(stdout);
		co_return;
	}
	const bool bLarge = sCase == "in-bytes-exact";
	const size_t iCount = bLarge ? 4 : 128;
	for (size_t iIndex = 0; iIndex < iCount; ++iIndex)
	{
		const auto iCode = co_await stSession.Receive(stMessage);
		if (iCode != OI_OK || !stMessage.bBinary || stMessage.sData != Payload(bLarge, iIndex))
		{
			throw std::runtime_error("WebSocket input queue content or order mismatch");
		}
	}
	stSession.SendText("received:" + std::to_string(iCount));
}
}

OI::Coro::Task WebServer::TestWebSocketQueue(WebSocketSession& stSession)
{
	WebSocketMessage stCommand;
	if (stSession.SendText("ready:" + stSession.GetIdentity()) != OI_OK)
	{
		co_return;
	}
	if (co_await stSession.Receive(stCommand) != OI_OK || stCommand.bBinary)
	{
		co_return;
	}
	if (stCommand.sData == "in-count-exact" || stCommand.sData == "in-count-over" ||
	    stCommand.sData == "in-bytes-exact" || stCommand.sData == "in-bytes-over")
	{
		co_await CheckInput(stSession, stCommand.sData);
		co_return;
	}
	if (stCommand.sData != "send-bytes" && stCommand.sData != "send-count")
	{
		co_return;
	}
	if (stSession.SendBinary(std::string(kMessageBytes + 1, 'X')) != OI_ERR_INVALID_ARGUMENT)
	{
		throw std::runtime_error("WebSocket accepted oversized output");
	}
	QueueBatch(stSession, stCommand.sData == "send-bytes");
	// 对端逐条读完所有已接纳消息后才允许重试满队列时被拒绝的这一个字节。
	if (co_await stSession.Receive(stCommand) == OI_OK && !stCommand.bBinary && stCommand.sData == "retry")
	{
		stSession.SendBinary("R");
	}
}
