#include "oi_http_server.h"
#include "oi_http_stream.h"
#include "oi_http_header_fields.h"
#include "oi_net_session.h"
#include "oi_timer_manager.h"
#include "oi_thread.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace OI::Http
{
namespace
{
constexpr size_t kHeaderLimit = 64 * 1024;
constexpr size_t kBodyLimit = 8 * 1024 * 1024;
using View = std::string_view;

bool EqualName(View sLeft, View sRight)
{
	return sLeft.size() == sRight.size() && std::equal(sLeft.begin(), sLeft.end(), sRight.begin(), [](char iLeft, char iRight)
	{
		if (iLeft >= 'A' && iLeft <= 'Z')
		{
			iLeft += 'a' - 'A';
		}
		return iLeft == iRight;
	});
}

View Trim(View sText)
{
	const auto iFirst = sText.find_first_not_of(" \t");
	if (iFirst == View::npos)
	{
		return View{};
	}
	return sText.substr(iFirst, sText.find_last_not_of(" \t") - iFirst + 1);
}

bool Token(View sText)
{
	return !sText.empty() && std::all_of(sText.begin(), sText.end(), [](unsigned char iChar)
	{
		return (iChar >= 'a' && iChar <= 'z') || (iChar >= 'A' && iChar <= 'Z') ||
		       (iChar >= '0' && iChar <= '9') || View("!#$%&'*+-.^_|`~").find(iChar) != View::npos;
	});
}

bool Number(View sText, size_t& iValue, int iBase)
{
	if (sText.empty())
	{
		return false;
	}
	const auto stResult = std::from_chars(sText.data(), sText.data() + sText.size(), iValue, iBase);
	return stResult.ec == std::errc{} && stResult.ptr == sText.data() + sText.size();
}

bool Decode(View sText, std::string& sOutput, bool bQuery)
{
	for (size_t i = 0; i < sText.size(); ++i)
	{
		if (sText[i] == '%')
		{
			size_t iByte = 0;
			if (sText.size() - i < 3 || !Number(sText.substr(i + 1, 2), iByte, 16))
			{
				return false;
			}
			sOutput.push_back(static_cast<char>(iByte));
			i += 2;
		}
		else
		{
			sOutput.push_back(bQuery && sText[i] == '+' ? ' ' : sText[i]);
		}
	}
	return true;
}

bool ParseTarget(View sTarget, Request& stRequest)
{
	const auto iQuery = sTarget.find('?');
	if (sTarget.empty() || sTarget.front() != '/' || !Decode(sTarget.substr(0, iQuery), stRequest.sPath, false))
	{
		return false;
	}
	if (iQuery == View::npos)
	{
		return true;
	}
	sTarget.remove_prefix(iQuery + 1);
	while (!sTarget.empty())
	{
		auto iEnd = sTarget.find('&');
		auto sParam = sTarget.substr(0, iEnd);
		auto iEquals = sParam.find('=');
		std::string sKey, sValue;
		if (!Decode(sParam.substr(0, iEquals), sKey, true) ||
		    (iEquals != View::npos && !Decode(sParam.substr(iEquals + 1), sValue, true)))
		{
			return false;
		}
		stRequest.mQuery.Add(std::move(sKey), std::move(sValue));
		if (iEnd == View::npos)
		{
			break;
		}
		sTarget.remove_prefix(iEnd + 1);
	}
	return true;
}

struct RequestFrame
{
	Detail::StreamBody stStream;
	size_t iStreamConsumed = 0;
	Request stRequest;
	size_t iRemaining = 0;
	size_t iScan = 0;
	bool bHeaders = false;
	bool bHttp10 = false;
	bool bClose = false;
	bool bExpectContinue = false;
	bool bChunked = false;
	bool bTrailer = false;
	bool bChunkTerminator = false;

	int ParseHeaders(View sText)
	{
		const auto iLine = sText.find("\r\n");
		const auto sLine = sText.substr(0, iLine);
		const auto iSpace = sLine.find(' ');
		const auto iLast = sLine.rfind(' ');
		if (iSpace == View::npos || iSpace == iLast || !Token(sLine.substr(0, iSpace)) ||
		    !ParseTarget(sLine.substr(iSpace + 1, iLast - iSpace - 1), stRequest))
		{
			return Status::HTTP_BAD_REQUEST;
		}
		stRequest.sMethod = sLine.substr(0, iSpace);
		const auto sVersion = sLine.substr(iLast + 1);
		bHttp10 = sVersion == "HTTP/1.0";
		if (sVersion != "HTTP/1.1" && sVersion != "HTTP/1.0")
		{
			return Status::HTTP_BAD_REQUEST;
		}
		HeaderFields::ConnectionTokens stConnection;
		bool bLength = false, bHost = false;
		sText.remove_prefix(iLine + 2);
		while (!sText.empty())
		{
			const auto iEnd = sText.find("\r\n");
			const auto sHeader = sText.substr(0, iEnd);
			const auto iColon = sHeader.find(':');
			if (iColon == View::npos || !Token(sHeader.substr(0, iColon)))
			{
				return Status::HTTP_BAD_REQUEST;
			}
			const auto sName = sHeader.substr(0, iColon);
			auto sValue = Trim(sHeader.substr(iColon + 1));
			if (std::any_of(sValue.begin(), sValue.end(), [](unsigned char iChar)
			{
				return (iChar < 32 && iChar != 9) || iChar == 127;
			}))
			{
				return Status::HTTP_BAD_REQUEST;
			}
			stRequest.vHeaders.emplace_back(sName, sValue);
			if (EqualName(sName, "content-type"))
			{
				stRequest.sContentType = sValue;
			}
			else if (EqualName(sName, "content-length"))
			{
				if (bLength || !Number(sValue, iRemaining, 10))
				{
					return Status::HTTP_BAD_REQUEST;
				}
				bLength = true;
			}
			else if (EqualName(sName, "transfer-encoding"))
			{
				if (bChunked || !EqualName(sValue, "chunked"))
				{
					return Status::HTTP_BAD_REQUEST;
				}
				bChunked = true;
			}
			else if (EqualName(sName, "host"))
			{
				if (bHost || sValue.empty())
				{
					return Status::HTTP_BAD_REQUEST;
				}
				bHost = true;
			}
			else if (EqualName(sName, "expect"))
			{
				if (!EqualName(sValue, "100-continue"))
				{
					return Status::HTTP_EXPECTATION_FAILED;
				}
				bExpectContinue = !bHttp10;
			}
			else if (EqualName(sName, "connection"))
			{
				stConnection.Read(sValue);
			}
			sText.remove_prefix(iEnd + 2);
		}
		bClose = stConnection.ShouldClose(bHttp10);
		if ((bChunked && bLength) || (!bHost && sVersion == "HTTP/1.1"))
		{
			return Status::HTTP_BAD_REQUEST;
		}
		return 0;
	}

	// 0 等后续字节，200 为完整请求，其余为应返回的 HTTP 错误。
	int Read(Base::Bytes& stBytes, const ServerManager& stServer)
	{
		iStreamConsumed = 0;
		auto fnView = [&stBytes]()
		{
			return View(stBytes.Begin(), stBytes.Size());
		};
		if (!bHeaders)
		{
			const auto iEnd = fnView().find("\r\n\r\n", iScan);
			if (iEnd == View::npos)
			{
				iScan = stBytes.Size() > 3 ? stBytes.Size() - 3 : 0;
				return stBytes.Size() > kHeaderLimit ? Status::HTTP_REQUEST_HEADER_FIELDS_TOO_LARGE : 0;
			}
			const int iCode = iEnd > kHeaderLimit ? Status::HTTP_REQUEST_HEADER_FIELDS_TOO_LARGE : ParseHeaders(fnView().substr(0, iEnd + 2));
			if (iCode != 0)
			{
				return iCode;
			}
			stBytes.Erase(0, iEnd + 4);
			bHeaders = true;
			if (stServer.FindWebSocket(stRequest) && (bHttp10 || bClose || bChunked || iRemaining || bExpectContinue))
			{
				return Status::HTTP_BAD_REQUEST;
			}
			if (auto fnFactory = stServer.FindSink(stRequest))
			{
				try
				{
					stRequest.pBodySink = fnFactory(stRequest);
				}
				catch (...)
				{
					return Status::HTTP_INTERNAL_SERVER_ERROR;
				}
				if (!stRequest.pBodySink)
				{
					return Status::HTTP_BAD_REQUEST;
				}
				stStream.Begin(bChunked, true, iRemaining);
			}
			else if (iRemaining > kBodyLimit)
			{
				return Status::HTTP_CONTENT_TOO_LARGE;
			}
		}
		if (stRequest.pBodySink)
		{
			const int32_t iRet = stStream.Consume(fnView(), *stRequest.pBodySink, iStreamConsumed);
			stBytes.Erase(0, iStreamConsumed);
			if (iRet == OI_ERR_BUSY)
			{
				return iRet;
			}
			if (iRet != OI_OK)
			{
				return Status::HTTP_BAD_REQUEST;
			}
			return stStream.Done() ? Status::HTTP_OK : 0;
		}
		if (!bChunked)
		{
			const size_t iTake = std::min(stBytes.Size(), iRemaining);
			stRequest.sBody.append(stBytes.Begin(), iTake);
			stBytes.Erase(0, iTake);
			iRemaining -= iTake;
			return iRemaining ? 0 : Status::HTTP_OK;
		}
		while (!bTrailer)
		{
			if (bChunkTerminator)
			{
				if (stBytes.Size() < 2)
				{
					return 0;
				}
				if (fnView().substr(0, 2) != "\r\n")
				{
					return Status::HTTP_BAD_REQUEST;
				}
				stBytes.Erase(0, 2);
				bChunkTerminator = false;
			}
			if (iRemaining == 0)
			{
				const auto sRest = fnView();
				const auto iEnd = sRest.find("\r\n");
				if (Detail::ChunkLineTooLong(sRest, iEnd))
				{
					return Status::HTTP_BAD_REQUEST;
				}
				if (iEnd == View::npos)
				{
					return 0;
				}
				const auto sLine = fnView().substr(0, iEnd);
				if (!Number(sLine.substr(0, sLine.find(';')), iRemaining, 16))
				{
					return Status::HTTP_BAD_REQUEST;
				}
				if (iRemaining > kBodyLimit - stRequest.sBody.size())
				{
					return Status::HTTP_CONTENT_TOO_LARGE;
				}
				stBytes.Erase(0, iEnd + 2);
				if (iRemaining == 0)
				{
					bTrailer = true;
					break;
				}
			}
			const size_t iTake = std::min(stBytes.Size(), iRemaining);
			stRequest.sBody.append(stBytes.Begin(), iTake);
			stBytes.Erase(0, iTake);
			iRemaining -= iTake;
			if (iRemaining)
			{
				return 0;
			}
			bChunkTerminator = true;
		}
		if (fnView().substr(0, 2) == "\r\n")
		{
			stBytes.Erase(0, 2);
			return Status::HTTP_OK;
		}
		const auto iEnd = fnView().find("\r\n\r\n");
		if (iEnd == View::npos || iEnd > kHeaderLimit)
		{
			return stBytes.Size() > kHeaderLimit ? Status::HTTP_REQUEST_HEADER_FIELDS_TOO_LARGE : 0;
		}
		stBytes.Erase(0, iEnd + 4);
		return Status::HTTP_OK;
	}
};

std::string StatusLine(int32_t iStatus, bool bHttp10 = false)
{
	return std::string(bHttp10 ? "HTTP/1.0 " : "HTTP/1.1 ") + std::to_string(iStatus) + " " + Response::ReasonPhrase(iStatus) + "\r\n";
}

class ServerSession final : public WebSocketSession
{
	ServerManager& m_stServer;
	RequestFrame m_stFrame;
	bool m_bBusy = false;
	bool m_bCloseAfter = false;
	uint64_t m_iFrameGeneration = 0;
	bool m_bPartial = false;
	Detail::StreamPump m_stPump;
	Detail::StreamPump m_stIdlePump;
	Detail::StreamBody m_stOutputBody;
	std::shared_ptr<BodySource> m_pSource;
	bool m_bStreamClose = false;
	bool m_bStreamChunked = true;
	bool m_bReadPaused = false;
	uint64_t m_iProgress = 0;
	uint64_t m_iIdleSince = 0;

	bool StartPump()
	{
		return m_stPump.Start(this, [](uv_timer_t* pTimer)
		{
			static_cast<ServerSession*>(pTimer->data)->PumpStream();
		});
	}

	void PumpStream()
	{
		const auto iNow = uv_now(Net::Poll::GetInstance().Loop());
		if (iNow - m_iProgress >= m_stServer.IdleTimeoutMilliseconds())
		{
			m_stServer.CloseSession(GetSessionID());
			return;
		}
		if (m_pSource)
		{
			bool bDone = false, bProgress = false;
			if (m_stOutputBody.Produce(*this, *m_pSource, bDone, bProgress, m_bStreamChunked) != OI_OK)
			{
				m_stServer.CloseSession(GetSessionID());
				return;
			}
			if (bProgress)
			{
				m_iProgress = iNow;
			}
			if (bDone)
			{
				m_pSource.reset();
				m_stPump.Stop();
				m_bCloseAfter = m_bStreamClose || (bReadEnded && stInputBuffer.Size() == 0);
				m_bBusy = false;
				m_iIdleSince = iNow;
				if (m_bCloseAfter && PendingSendBytes() == 0)
				{
					m_stServer.CloseSession(GetSessionID());
					return;
				}
				OnDataIn();
			}
		}
		else if (m_stFrame.stRequest.pBodySink && m_stFrame.stRequest.pBodySink->IsCancelled())
		{
			m_stServer.CloseSession(GetSessionID());
		}
		else if (m_bReadPaused)
		{
			OnDataIn();
		}
	}

	struct Completion
	{
		ServerManager* pServer;
		sid_t iSessionId;
		Response stReply;
		const WebSocketSession::Handler* pWebHandler = nullptr;
		std::string sIdentity;
		bool bClose;
		bool bHttp10;
		bool bHead;
		Net::Poll::QueuedCall stCall;
		~Completion()
		{
			if (stReply.pBodySource)
			{
				stReply.pBodySource->Cancel();
			}
		}
	};

	static Coro::Task Dispatch(std::unique_ptr<Completion> pDone, Request stRequest)
	{
		try
		{
			Context stContext(stRequest, pDone->stReply);
			co_await pDone->pServer->HandleContext(stContext);
			if (pDone->pWebHandler && pDone->stReply.iStatus == Status::HTTP_SWITCHING_PROTOCOLS)
			{
				pDone->sIdentity = std::move(stContext.sIdentity);
			}
		}
		catch (...)
		{
			std::fprintf(stderr, "web handler exception\n");
			if (pDone->stReply.pBodySource)
			{
				pDone->stReply.pBodySource->Cancel();
			}
			pDone->stReply = {};
			pDone->stReply.iStatus = Status::HTTP_INTERNAL_SERVER_ERROR;
		}
		auto* pPending = pDone.release();
		Net::Poll::GetInstance().PostOnLoop(pPending->stCall);
	}

	void Reply(Response& stReply, bool bClose, bool bHttp10, bool bHead)
	{
		if (IsClosed() || ::OI::Thread::ThreadPool::GetInstance().StopRequested())
		{
			return;
		}
		const bool bValid = stReply.iStatus >= Status::HTTP_OK && stReply.iStatus <= 599 &&
		                    HeaderFields::ValidForSend(stReply) && (!stReply.pBodySource || stReply.sBody.empty());
		// FIN 后仍按序处理已经收全的流水请求，只在最后一响排空后关连接。
		bClose = bClose || (bReadEnded && stInputBuffer.Size() == 0);
		const int iStatusLocal = bValid ? stReply.iStatus : Status::HTTP_INTERNAL_SERVER_ERROR;
		std::string sWire = StatusLine(iStatusLocal, bHttp10);
		const bool bBody = iStatusLocal != Status::HTTP_NO_CONTENT && iStatusLocal != Status::HTTP_NOT_MODIFIED;
		if (bBody)
		{
			if (bValid && stReply.pBodySource)
			{
				if (!bHead && bHttp10)
				{
					bClose = true;
				}
				else if (!bHead)
				{
					sWire += "Transfer-Encoding: chunked\r\n";
				}
			}
			else
			{
				sWire += "Content-Length: " + std::to_string(bValid ? stReply.sBody.size() : 0) + "\r\n";
			}
			if (bValid && !stReply.sContentType.empty())
			{
				sWire += "Content-Type: " + stReply.sContentType + "\r\n";
			}
		}
		if (bValid)
		{
			for (const auto& [sName, sValue] : stReply.vHeaders)
			{
				sWire += sName + ": " + sValue + "\r\n";
			}
		}
		sWire += bClose ? "Connection: close\r\n\r\n" : "Connection: keep-alive\r\n\r\n";
		const bool bSendBody = bBody && bValid && !bHead;
		if (bSendBody)
		{
			sWire += stReply.sBody;
		}
		m_pSource = bSendBody ? std::move(stReply.pBodySource) : nullptr;
		m_stOutputBody.ResetOutput();
		m_bStreamClose = bClose;
		m_bStreamChunked = !bHttp10;
		m_bCloseAfter = bClose && !m_pSource;
		if (SendResult(Base::Bytes(sWire.data(), sWire.size())) != OI_OK)
		{
			m_stServer.CloseSession(GetSessionID());
			return;
		}
		if (m_pSource)
		{
			m_iProgress = uv_now(Net::Poll::GetInstance().Loop());
			if (!StartPump())
			{
				m_stServer.CloseSession(GetSessionID());
			}
			return;
		}
		m_bBusy = false;
		m_iIdleSince = uv_now(Net::Poll::GetInstance().Loop());
		if (!bClose)
		{
			OnDataIn();
		}
	}

	void Upgrade(Completion& stDone)
	{
		if (IsClosed() || bReadEnded || Thread::ThreadPool::GetInstance().StopRequested())
		{
			PostClose();
			return;
		}
		auto& stReply = stDone.stReply;
		if (stReply.pBodySource || !stReply.sBody.empty() || !HeaderFields::ValidForSend(stReply) ||
		    !stReply.GetHeader("Sec-WebSocket-Accept") || stReply.GetHeader("Sec-WebSocket-Extensions") ||
		    stReply.GetHeader("Sec-WebSocket-Protocol") || !InitWebSocket(std::move(stDone.sIdentity)))
		{
			if (stReply.pBodySource)
			{
				stReply.pBodySource->Cancel();
			}
			stReply = {};
			stReply.iStatus = Status::HTTP_INTERNAL_SERVER_ERROR;
			Reply(stReply, true, false, false);
			return;
		}
		std::string sWire = StatusLine(Status::HTTP_SWITCHING_PROTOCOLS) + "Upgrade: websocket\r\nConnection: Upgrade\r\n";
		for (const auto& [sName, sValue] : stReply.vHeaders)
		{
			sWire += sName + ": " + sValue + "\r\n";
		}
		sWire += "\r\n";
		if (SendResult(Base::Bytes(sWire.data(), sWire.size())) != OI_OK)
		{
			PostClose();
			return;
		}
		m_bBusy = false;
		m_iIdleSince = uv_now(Net::Poll::GetInstance().Loop());
		StartWebSocket(*stDone.pWebHandler);
		PumpWebSocket();
	}

	bool HasStopOutput() override
	{
		return m_pSource || WebSocketSession::HasStopOutput();
	}

	void OnDataIn() override
	{
		if (::OI::Thread::ThreadPool::GetInstance().StopRequested())
		{
			ForbidRead();
			return;
		}
		if (m_bBusy || m_bCloseAfter || IsClosed() || !stInputBuffer.Size())
		{
			return;
		}
		m_iIdleSince = uv_now(Net::Poll::GetInstance().Loop());
		if (IsWebSocket())
		{
			PumpWebSocket();
			return;
		}
		const bool bHadSink = bool(m_stFrame.stRequest.pBodySink);
		const int iCode = m_stFrame.Read(stInputBuffer, m_stServer);
		if ((iCode == 0 || iCode == OI_ERR_BUSY) && m_stFrame.bHeaders && std::exchange(m_stFrame.bExpectContinue, false) && !bReadEnded)
		{
			static const std::string sContinue = StatusLine(Status::HTTP_CONTINUE) + "\r\n";
			if (SendResult(Base::Bytes(sContinue.data(), sContinue.size())) != OI_OK)
			{
				m_stServer.CloseSession(GetSessionID());
				return;
			}
		}
		if (m_stFrame.stRequest.pBodySink)
		{
			m_bPartial = false;
			m_stServer.ClearIncomplete(GetSessionID());
			if (!bHadSink || m_stFrame.iStreamConsumed)
			{
				m_iProgress = uv_now(Net::Poll::GetInstance().Loop());
			}
			if (iCode == OI_ERR_BUSY && !m_bReadPaused)
			{
				m_bReadPaused = true;
				ForbidRead();
			}
			else if (iCode != OI_ERR_BUSY && m_bReadPaused)
			{
				m_bReadPaused = false;
				AllowRead();
			}
			if (iCode == OI_ERR_BUSY || (iCode == 0 && !bReadEnded))
			{
				if (!StartPump())
				{
					m_stServer.CloseSession(GetSessionID());
				}
				return;
			}
			m_stPump.Stop();
		}
		if (iCode == 0)
		{
			if (bReadEnded)
			{
				PassiveClose(0);
				return;
			}
			if (!m_bPartial)
			{
				m_bPartial = true;
				const uint64_t iGeneration = ++m_iFrameGeneration;
				const sid_t iSessionId = GetSessionID();
				ServerManager* pServer = &m_stServer;
				m_stServer.ArmIncomplete(iSessionId, iGeneration);
				const auto iTimeout = std::min<uint64_t>(m_stServer.IncompleteFrameTimeoutMilliseconds(), INT32_MAX);
				if (Timer::BaseTimerManager::GetInstance().AddTimer([pServer, iSessionId, iGeneration]()
				{
					pServer->CloseIncomplete(iSessionId, iGeneration);
				}, static_cast<int>(iTimeout)) != OI_OK)
				{
					m_stServer.ClearIncomplete(iSessionId);
					m_stServer.CloseSession(iSessionId);
				}
			}
			return;
		}
		m_bPartial = false;
		m_stServer.ClearIncomplete(GetSessionID());
		if (iCode != Status::HTTP_OK)
		{
			Response stReply;
			stReply.iStatus = iCode;
			Reply(stReply, true, m_stFrame.bHttp10, m_stFrame.stRequest.sMethod == "HEAD");
			return;
		}
		m_bBusy = true;
		auto pDone = std::make_unique<Completion>();
		pDone->stReply.iStatus = Status::HTTP_OK;
		pDone->stReply.iCode = OI_OK;
		pDone->stReply.sContentType = "text/plain";
		pDone->pServer = &m_stServer;
		pDone->iSessionId = GetSessionID();
		pDone->pWebHandler = m_stServer.FindWebSocket(m_stFrame.stRequest);
		pDone->bClose = m_stFrame.bClose;
		pDone->bHttp10 = m_stFrame.bHttp10;
		pDone->bHead = m_stFrame.stRequest.sMethod == "HEAD";
		pDone->stCall.fnCall = [](void* pArg)
		{
			std::unique_ptr<Completion> pFinished(static_cast<Completion*>(pArg));
			auto fnReply = [&pFinished](Net::Session& stSession)
			{
				auto& stHttp = static_cast<ServerSession&>(stSession);
				if (pFinished->pWebHandler && pFinished->stReply.iStatus == Status::HTTP_SWITCHING_PROTOCOLS)
				{
					stHttp.Upgrade(*pFinished);
					return;
				}
				stHttp.Reply(pFinished->stReply, pFinished->bClose || pFinished->pWebHandler, pFinished->bHttp10, pFinished->bHead);
			};
			pFinished->pServer->UseSession(pFinished->iSessionId, fnReply);
		};
		pDone->stCall.pArgument = pDone.get();
		auto stRequest = std::move(m_stFrame.stRequest);
		m_stFrame = {};
		Coro::StartTask([pDone = std::move(pDone), stRequest = std::move(stRequest)]() mutable
		{
			return Dispatch(std::move(pDone), std::move(stRequest));
		});
	}

	void PassiveClose(int iError) override
	{
		if (IsWebSocket())
		{
			if (!iError && ClosingWebSocket() && WebSocketSession::HasStopOutput())
			{
				ForbidRead();
				m_bCloseAfter = true;
				return;
			}
			NetSession::PassiveClose(iError);
			return;
		}
		if (iError == 0 && bReadEnded && !IsClosed())
		{
			ForbidRead();
			if (m_bBusy || m_bReadPaused)
			{
				return;
			}
			m_bCloseAfter = true;
			if (PendingSendBytes() != 0)
			{
				return;
			}
		}
		NetSession::PassiveClose(iError);
	}

	void OnDataOut() override
	{
		if (m_bCloseAfter && iQueuedBytes == 0)
		{
			// OnDataOut 持会话锁，到下一轮再通过管理器摘表并关闭。
			PostClose();
		}
	}

	void OnBytesSend(size_t iBytes) override
	{
		WebSocketSession::OnBytesSend(iBytes);
		if (iBytes && IsWebSocket())
		{
			m_iIdleSince = uv_now(Net::Poll::GetInstance().Loop());
		}
		if (iBytes && m_pSource)
		{
			m_iProgress = uv_now(Net::Poll::GetInstance().Loop());
		}
	}

	void OnClose() override
	{
		m_stPump.Stop();
		m_stIdlePump.Stop();
		if (m_pSource)
		{
			m_pSource->Cancel();
		}
		if (m_stFrame.stRequest.pBodySink)
		{
			m_stFrame.stRequest.pBodySink->Cancel();
		}
		WebSocketSession::OnClose();
	}

  public:
	explicit ServerSession(ServerManager* pManager)
	    : WebSocketSession(pManager), m_stServer(*pManager)
	{
	}
	bool StartIdleTimer()
	{
		m_iIdleSince = uv_now(Net::Poll::GetInstance().Loop());
		const uint64_t iIntervalMilliseconds = std::min<uint64_t>(m_stServer.IdleTimeoutMilliseconds(), 1000);
		return m_stIdlePump.Start(this, [](uv_timer_t* pTimer)
		{
			auto* pSession = static_cast<ServerSession*>(pTimer->data);
			const auto iNow = uv_now(Net::Poll::GetInstance().Loop());
			if (pSession->PendingSendBytes() != 0)
			{
				if (!pSession->IsWebSocket())
				{
					pSession->m_iIdleSince = iNow;
					return;
				}
			}
			if (!pSession->m_bBusy && !pSession->m_bPartial && !pSession->m_bReadPaused &&
			    iNow - pSession->m_iIdleSince >= pSession->m_stServer.IdleTimeoutMilliseconds())
			{
				pSession->m_stServer.CloseSession(pSession->GetSessionID());
			}
		}, iIntervalMilliseconds);
	}
	using WebSocketSession::PostClose;
};
}

void ServerManager::OnAddSession(Net::Session* pSession)
{
	if (!static_cast<ServerSession*>(pSession)->StartIdleTimer())
	{
		static_cast<ServerSession*>(pSession)->PostClose();
	}
}

namespace
{
Middleware::Handler AdaptHandler(ServerManager::Handler fnHandler)
{
	if (!fnHandler)
	{
		throw std::invalid_argument("empty HTTP handler");
	}
	return [fnHandler = std::move(fnHandler)](Context& stContext)
	{
		return fnHandler(stContext.stRequest, stContext.stReply);
	};
}

Coro::Task NotFound(Context& stContext)
{
	stContext.stReply.iStatus = Status::HTTP_NOT_FOUND;
	co_return;
}

Middleware::Handler WrapHandler(const Middleware::Wrap& fnWrap, Middleware::Handler fnNext)
{
	if (!fnWrap)
	{
		throw std::invalid_argument("empty HTTP middleware");
	}
	auto fnHandler = fnWrap(std::move(fnNext));
	if (!fnHandler)
	{
		throw std::invalid_argument("empty wrapped HTTP handler");
	}
	return fnHandler;
}
}

void ServerManager::AddRoute(std::string sMethod, std::string sPath, Middleware::Handler fnHandler, SinkFactory fnFactory)
{
	if (!m_mRoutes.emplace(std::make_pair(std::move(sMethod), std::move(sPath)), Route{std::move(fnHandler), fnFactory, {}}).second)
	{
		throw std::logic_error("duplicate HTTP route");
	}
}

void ServerManager::Register(std::string sMethod, std::string sPath, Handler fnHandler)
{
	AddRoute(std::move(sMethod), std::move(sPath), AdaptHandler(std::move(fnHandler)), nullptr);
}

ServerManager::Handler ServerManager::Find(const Request& stRequest) const
{
	if (!m_mRoutes.contains({stRequest.sMethod, stRequest.sPath}))
	{
		return nullptr;
	}
	return std::bind_front(&ServerManager::Handle, this);
}

void ServerManager::Register(std::string sMethod, std::string sPath, Middleware::Handler fnHandler,
    std::initializer_list<Middleware::Wrap> vMiddleware)
{
	if (!fnHandler)
	{
		throw std::invalid_argument("empty HTTP handler");
	}
	for (auto it = std::rbegin(vMiddleware); it != std::rend(vMiddleware); ++it)
	{
		fnHandler = WrapHandler(*it, std::move(fnHandler));
	}
	AddRoute(std::move(sMethod), std::move(sPath), std::move(fnHandler), nullptr);
}

void ServerManager::RegisterStream(std::string sMethod, std::string sPath, SinkFactory fnFactory, Handler fnHandler)
{
	if (!fnFactory)
	{
		throw std::invalid_argument("empty HTTP streaming sink factory");
	}
	AddRoute(std::move(sMethod), std::move(sPath), AdaptHandler(std::move(fnHandler)), fnFactory);
}

void ServerManager::RegisterWebSocket(std::string sPath, WebSocketSession::Handler fnHandler, std::initializer_list<Middleware::Wrap> vMiddleware)
{
	if (!fnHandler)
	{
		throw std::invalid_argument("empty WebSocket handler");
	}
	Register("GET", sPath, AcceptWebSocket, vMiddleware);
	m_mRoutes.at({"GET", sPath}).fnWebSocket = std::move(fnHandler);
}

const WebSocketSession::Handler* ServerManager::FindWebSocket(const Request& stRequest) const
{
	auto it = m_mRoutes.find({stRequest.sMethod, stRequest.sPath});
	if (it == m_mRoutes.end() || !it->second.fnWebSocket)
	{
		return nullptr;
	}
	return &it->second.fnWebSocket;
}

void ServerManager::Use(Middleware::Wrap fnWrap)
{
	Use("/", {std::move(fnWrap)});
}

void ServerManager::Use(std::initializer_list<Middleware::Wrap> vMiddleware)
{
	Use("/", vMiddleware);
}

void ServerManager::Use(std::string sPrefix, Middleware::Wrap fnWrap)
{
	Use(std::move(sPrefix), {std::move(fnWrap)});
}

void ServerManager::Use(std::string sPrefix, std::initializer_list<Middleware::Wrap> vMiddleware)
{
	if (sPrefix.empty() || sPrefix.front() != '/' || sPrefix.find("//") != std::string::npos ||
	    sPrefix.find_first_of("?#") != std::string::npos)
	{
		throw std::invalid_argument("invalid HTTP middleware prefix");
	}
	if (sPrefix.back() == '/')
	{
		sPrefix.pop_back();
	}
	auto& stGroup = m_mGroups.try_emplace(sPrefix, Group{sPrefix.size(), {}}).first->second;
	const size_t iPrevious = stGroup.vHandlers.size();
	try
	{
		for (const auto& fnWrap : vMiddleware)
		{
			auto fnNext = std::bind_front(&ServerManager::NextLayer, this, std::cref(stGroup), stGroup.vHandlers.size() + 1);
			stGroup.vHandlers.push_back(WrapHandler(fnWrap, std::move(fnNext)));
		}
	}
	catch (...)
	{
		stGroup.vHandlers.resize(iPrevious);
		throw;
	}
}

Coro::Task ServerManager::Handle(const Request& stRequest, Response& stReply) const
{
	Context stContext(stRequest, stReply);
	co_await HandleContext(stContext);
}

Coro::Task ServerManager::HandleContext(Context& stContext) const
{
	co_await NextGroup(0, stContext);
}

Coro::Task ServerManager::NextGroup(size_t iLength, Context& stContext) const
{
	const std::string_view sPath = stContext.stRequest.sPath;
	while (!m_mGroups.empty() && iLength <= sPath.size())
	{
		auto it = m_mGroups.find(sPath.substr(0, iLength));
		if (it != m_mGroups.end() && !it->second.vHandlers.empty())
		{
			return it->second.vHandlers.front()(stContext);
		}
		if (iLength == sPath.size())
		{
			break;
		}
		iLength = std::min(sPath.find('/', iLength + 1), sPath.size());
	}
	auto it = m_mRoutes.find({stContext.stRequest.sMethod, stContext.stRequest.sPath});
	if (it == m_mRoutes.end())
	{
		return NotFound(stContext);
	}
	return it->second.fnHandler(stContext);
}

Coro::Task ServerManager::NextLayer(const Group& stGroup, size_t iIndex, Context& stContext) const
{
	if (iIndex < stGroup.vHandlers.size())
	{
		return stGroup.vHandlers[iIndex](stContext);
	}
	const std::string_view sPath = stContext.stRequest.sPath;
	const auto iLength = stGroup.iPrefixLength;
	const auto iNext = iLength == sPath.size() ? sPath.npos : std::min(sPath.find('/', iLength + 1), sPath.size());
	return NextGroup(iNext, stContext);
}

ServerManager::SinkFactory ServerManager::FindSink(const Request& stRequest) const
{
	auto it = m_mRoutes.find({stRequest.sMethod, stRequest.sPath});
	return it == m_mRoutes.end() ? nullptr : it->second.fnFactory;
}

Net::Session* ServerManager::CloneSession()
{
	return new ServerSession(this);
}

void ServerManager::ArmIncomplete(sid_t iSessionId, uint64_t iGeneration)
{
	::OI::Thread::MutexGuard stLock(stLocker);
	m_mIncomplete[iSessionId] = iGeneration;
}

void ServerManager::ClearIncomplete(sid_t iSessionId)
{
	::OI::Thread::MutexGuard stLock(stLocker);
	m_mIncomplete.erase(iSessionId);
}

void ServerManager::CloseIncomplete(sid_t iSessionId, uint64_t iGeneration)
{
	{
		::OI::Thread::MutexGuard stLock(stLocker);
		auto it = m_mIncomplete.find(iSessionId);
		if (it == m_mIncomplete.end() || it->second != iGeneration)
		{
			return;
		}
		if (mSessionMap.find(iSessionId) == mSessionMap.end())
		{
			m_mIncomplete.erase(it);
			return;
		}
		m_mIncomplete.erase(it);
	}
	CloseSession(iSessionId);
}

void ServerManager::OnSessionClosed(sid_t iSessionId)
{
	ClearIncomplete(iSessionId);
}
}
