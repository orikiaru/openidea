#include "oi_http_server.h"
#include <wslay/wslay.h>
#include <deque>
#include "oi_http_header_fields.h"
#include <openssl/evp.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace OI::Http
{
namespace
{
constexpr size_t kMessageLimit = 1024 * 1024;
constexpr size_t kQueueBytes = 4 * kMessageLimit;
constexpr size_t kQueueMessages = 128;

bool HasToken(std::string_view sList, std::string_view sToken)
{
	while (!sList.empty())
	{
		const auto iComma = sList.find(',');
		auto sItem = sList.substr(0, iComma);
		const auto iFirst = sItem.find_first_not_of(" \t");
		if (iFirst != sItem.npos && HeaderFields::NameEqual(sItem.substr(iFirst, sItem.find_last_not_of(" \t") - iFirst + 1), sToken))
		{
			return true;
		}
		if (iComma == sList.npos)
		{
			break;
		}
		sList.remove_prefix(iComma + 1);
	}
	return false;
}

bool ValidText(std::string_view sText)
{
	size_t iOffset = 0;
	while (iOffset < sText.size())
	{
		const auto iFirst = static_cast<uint8_t>(sText[iOffset++]);
		if (iFirst < 0x80)
		{
			continue;
		}
		if (iFirst < 0xc2 || iFirst > 0xf4)
		{
			return false;
		}
		unsigned iExtra = 1;
		if (iFirst >= 0xe0)
		{
			iExtra = iFirst < 0xf0 ? 2 : 3;
		}
		if (sText.size() - iOffset < iExtra)
		{
			return false;
		}
		const auto iSecond = static_cast<uint8_t>(sText[iOffset]);
		if ((iFirst == 0xe0 && iSecond < 0xa0) || (iFirst == 0xed && iSecond >= 0xa0) ||
		    (iFirst == 0xf0 && iSecond < 0x90) || (iFirst == 0xf4 && iSecond >= 0x90))
		{
			return false;
		}
		while (iExtra-- > 0)
		{
			if ((static_cast<uint8_t>(sText[iOffset++]) & 0xc0) != 0x80)
			{
				return false;
			}
		}
	}
	return true;
}
}

Coro::Task ServerManager::AcceptWebSocket(Context& stContext)
{
	const std::string* pKey = nullptr;
	const std::string* pVersion = nullptr;
	bool bConnection = false, bUpgrade = false;
	stContext.stReply.iStatus = Status::HTTP_BAD_REQUEST;
	for (const auto& [sName, sValue] : stContext.stRequest.vHeaders)
	{
		if (HeaderFields::NameEqual(sName, "Sec-WebSocket-Key"))
		{
			if (pKey)
			{
				co_return;
			}
			pKey = &sValue;
		}
		else if (HeaderFields::NameEqual(sName, "Sec-WebSocket-Version"))
		{
			if (pVersion)
			{
				co_return;
			}
			pVersion = &sValue;
		}
		else if (HeaderFields::NameEqual(sName, "Connection"))
		{
			bConnection |= HasToken(sValue, "upgrade");
		}
		else if (HeaderFields::NameEqual(sName, "Upgrade"))
		{
			bUpgrade |= HasToken(sValue, "websocket");
		}
	}
	if (!bUpgrade || !bConnection || !pVersion || !pKey || pKey->size() != 24 || !pKey->ends_with("=="))
	{
		co_return;
	}
	unsigned char vKey[18], vCanonical[25];
	if (EVP_DecodeBlock(vKey, reinterpret_cast<const unsigned char*>(pKey->data()), 24) != 18 ||
	    EVP_EncodeBlock(vCanonical, vKey, 16) != 24 || std::memcmp(vCanonical, pKey->data(), 24) != 0)
	{
		co_return;
	}
	if (*pVersion != "13")
	{
		stContext.stReply.vHeaders.emplace_back("Sec-WebSocket-Version", "13");
		co_return;
	}
	const auto sInput = *pKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	unsigned char vDigest[EVP_MAX_MD_SIZE], vAccept[29];
	unsigned int iSize = 0;
	if (EVP_Digest(sInput.data(), sInput.size(), vDigest, &iSize, EVP_sha1(), nullptr) != 1 || iSize != 20 ||
	    EVP_EncodeBlock(vAccept, vDigest, 20) != 28)
	{
		stContext.stReply.iStatus = Status::HTTP_INTERNAL_SERVER_ERROR;
		co_return;
	}
	stContext.stReply.vHeaders.emplace_back("Sec-WebSocket-Accept", reinterpret_cast<const char*>(vAccept));
	stContext.stReply.iStatus = Status::HTTP_SWITCHING_PROTOCOLS;
}

struct WebSocketSession::Frames
{
	WebSocketSession& stSession;
	const std::string sIdentity;
	Net::Poll::QueuedCall stWake;
	bool bWakePosted = false;
	explicit Frames(WebSocketSession& stOwner, std::string sIdentityLocal)
	    : stSession(stOwner), sIdentity(std::move(sIdentityLocal))
	{
		stWake.fnCall = OnWake;
		stWake.pArgument = this;
	}
	wslay_event_context_ptr m_pCodec = nullptr;
	Thread::Mutex m_stMutex;
	std::deque<WebSocketMessage> m_vInput;
	std::deque<WebSocketMessage> m_vOutput;
	size_t m_iInputBytes = 0;
	size_t m_iOutputBytes = 0;
	uint16_t m_iCloseCode = 0;
	bool m_bEnded = false;
	bool m_bCleanClose = false;
	bool m_bClosing = false;
	bool m_bFailed = false;
	struct Reader
	{
		Frames& stPeer;
		WebSocketMessage& stOutput;
		int32_t iCode = OI_OK;
		std::coroutine_handle<> stWaiter{};
		bool await_ready() const noexcept;
		bool await_suspend(std::coroutine_handle<> stHandle);
		int32_t await_resume() const noexcept;
	};
	Reader* m_pReader = nullptr;
	int32_t Queue(const std::string& sData, bool bBinary);
	void BeginClose(uint16_t iCode);
	void EndReadLocked(bool bDiscard = true);
	void Deliver(const wslay_event_on_msg_recv_arg& stMessage);
	static ssize_t ReadBytes(wslay_event_context_ptr pCodec, uint8_t* pData, size_t iSize, int iFlags, void* pOwner);
	static ssize_t WriteBytes(wslay_event_context_ptr pCodec, const uint8_t* pData, size_t iSize, int iFlags, void* pOwner);
	static void MessageReceived(wslay_event_context_ptr pCodec, const wslay_event_on_msg_recv_arg* pMessage, void* pOwner);

	~Frames()
	{
		if (m_pCodec)
		{
			wslay_event_context_free(m_pCodec);
		}
	}
	void WakeLocked();
	static void OnWake(void* pArgument);
	bool Init();
	bool Pump();
	bool HasOutput() const;
	void Disconnect();
};

bool WebSocketSession::Frames::Init()
{
	wslay_event_callbacks stCallbacks{};
	stCallbacks.recv_callback = ReadBytes;
	stCallbacks.send_callback = WriteBytes;
	stCallbacks.on_msg_recv_callback = MessageReceived;
	wslay_event_context_ptr pCodec = nullptr;
	if (wslay_event_context_server_init(&pCodec, &stCallbacks, this) != 0)
	{
		return false;
	}
	m_pCodec = pCodec;
	wslay_event_config_set_max_recv_msg_length(m_pCodec, kMessageLimit);
	return true;
}

WebSocketSession::WebSocketSession(Net::SessionManager* pManager)
    : NetSession(pManager)
{
}

WebSocketSession::~WebSocketSession() = default;

bool WebSocketSession::InitWebSocket(std::string sIdentity)
{
	auto pFrames = std::make_unique<Frames>(*this, std::move(sIdentity));
	if (!pFrames->Init())
	{
		return false;
	}
	m_pFrames = std::move(pFrames);
	return true;
}

const std::string& WebSocketSession::GetIdentity() const noexcept
{
	return m_pFrames->sIdentity;
}

bool WebSocketSession::Frames::Reader::await_ready() const noexcept
{
	return false;
}

bool WebSocketSession::Frames::Reader::await_suspend(std::coroutine_handle<> stHandle)
{
	Thread::MutexGuard stGuard(stPeer.m_stMutex);
	if (stPeer.m_pReader)
	{
		iCode = OI_ERR_BUSY;
	}
	else if (!stPeer.m_vInput.empty())
	{
		stOutput = std::move(stPeer.m_vInput.front());
		stPeer.m_iInputBytes -= stOutput.sData.size();
		stPeer.m_vInput.pop_front();
	}
	else if (stPeer.m_bEnded || stPeer.m_iCloseCode)
	{
		iCode = OI_ERR_CONNECT;
	}
	else
	{
		stWaiter = stHandle;
		stPeer.m_pReader = this;
		return true;
	}
	return false;
}

int32_t WebSocketSession::Frames::Reader::await_resume() const noexcept
{
	return iCode;
}

Coro::TaskResult<int32_t> WebSocketSession::Receive(WebSocketMessage& stOutput)
{
	co_return co_await Frames::Reader{*m_pFrames, stOutput};
}

void WebSocketSession::Frames::EndReadLocked(bool bDiscard)
{
	if (bDiscard)
	{
		m_vInput.clear();
		m_iInputBytes = 0;
	}
	if (auto* pReader = std::exchange(m_pReader, nullptr))
	{
		pReader->iCode = OI_ERR_CONNECT;
		Coro::ScheduleCompletion(pReader->stWaiter);
	}
}

void WebSocketSession::Frames::Disconnect()
{
	Thread::MutexGuard stGuard(m_stMutex);
	m_bEnded = true;
	m_vOutput.clear();
	m_iOutputBytes = 0;
	EndReadLocked(!m_bCleanClose);
	// 连接断开后即使业务仍握有句柄，也要立即释放帧与分片缓冲。
	if (m_pCodec)
	{
		wslay_event_context_free(std::exchange(m_pCodec, nullptr));
	}
}

int32_t WebSocketSession::Frames::Queue(const std::string& sData, bool bBinary)
{
	if (sData.size() > kMessageLimit || (!bBinary && !ValidText(sData)))
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	Thread::MutexGuard stGuard(m_stMutex);
	if (m_bEnded || m_iCloseCode || stSession.IsClosed())
	{
		return OI_ERR_CONNECT;
	}
	if (m_vOutput.size() >= kQueueMessages || sData.size() > kQueueBytes - m_iOutputBytes)
	{
		return OI_ERR_BUSY;
	}
	if (m_vOutput.empty())
	{
		WakeLocked();
	}
	m_vOutput.push_back({bBinary, sData});
	m_iOutputBytes += sData.size();
	return OI_OK;
}

int32_t WebSocketSession::SendText(const std::string& sText)
{
	return m_pFrames->Queue(sText, false);
}

int32_t WebSocketSession::SendBinary(const std::string& sBytes)
{
	return m_pFrames->Queue(sBytes, true);
}

void WebSocketSession::Frames::BeginClose(uint16_t iCode)
{
	Thread::MutexGuard stGuard(m_stMutex);
	if (!m_bEnded && !m_iCloseCode && !stSession.IsClosed())
	{
		WakeLocked();
		m_iCloseCode = iCode;
		EndReadLocked();
	}
}

void WebSocketSession::Close()
{
	m_pFrames->BeginClose(WSLAY_CODE_NORMAL_CLOSURE);
}

ssize_t WebSocketSession::Frames::ReadBytes(wslay_event_context_ptr pCodec, uint8_t* pData, size_t iSize, int, void* pOwner)
{
	auto& stPeer = *static_cast<Frames*>(pOwner);
	const auto iTake = std::min(iSize, stPeer.stSession.stInputBuffer.Size());
	if (!iTake || stPeer.m_bFailed)
	{
		wslay_event_set_error(pCodec, WSLAY_ERR_WOULDBLOCK);
		return -1;
	}
	std::memcpy(pData, stPeer.stSession.stInputBuffer.Begin(), iTake);
	stPeer.stSession.stInputBuffer.Erase(0, iTake);
	return static_cast<ssize_t>(iTake);
}

ssize_t WebSocketSession::Frames::WriteBytes(wslay_event_context_ptr pCodec, const uint8_t* pData, size_t iSize, int, void* pOwner)
{
	auto& stPeer = *static_cast<Frames*>(pOwner);
	const auto iTake = std::min(stPeer.stSession.SendCapacity(), iSize);
	try
	{
		if (iTake)
		{
			const auto iCode = stPeer.stSession.SendResult(Base::Bytes(reinterpret_cast<const char*>(pData), iTake));
			if (iCode == OI_OK)
			{
				return static_cast<ssize_t>(iTake);
			}
			stPeer.m_bFailed = iCode != OI_ERR_BUSY;
		}
	}
	catch (...)
	{
		stPeer.m_bFailed = true;
	}
	wslay_event_set_error(pCodec, stPeer.m_bFailed ? WSLAY_ERR_CALLBACK_FAILURE : WSLAY_ERR_WOULDBLOCK);
	return -1;
}

void WebSocketSession::Frames::Deliver(const wslay_event_on_msg_recv_arg& stMessage)
{
	Thread::MutexGuard stGuard(m_stMutex);
	if (m_bEnded || m_iCloseCode || wslay_is_ctrl_frame(stMessage.opcode))
	{
		return;
	}
	if (m_vInput.size() >= kQueueMessages || stMessage.msg_length > kQueueBytes - m_iInputBytes)
	{
		m_iCloseCode = 1009;
		m_vOutput.clear();
		m_iOutputBytes = 0;
		EndReadLocked();
		return;
	}
	WebSocketMessage stReceived;
	stReceived.bBinary = stMessage.opcode == WSLAY_BINARY_FRAME;
	if (stMessage.msg_length)
	{
		stReceived.sData.assign(reinterpret_cast<const char*>(stMessage.msg), stMessage.msg_length);
	}
	if (auto* pReader = std::exchange(m_pReader, nullptr))
	{
		pReader->stOutput = std::move(stReceived);
		Coro::ScheduleCompletion(pReader->stWaiter);
	}
	else
	{
		m_vInput.push_back(std::move(stReceived));
		m_iInputBytes += stMessage.msg_length;
	}
}

void WebSocketSession::Frames::MessageReceived(wslay_event_context_ptr pCodec, const wslay_event_on_msg_recv_arg* pMessage, void* pOwner)
{
	auto& stPeer = *static_cast<Frames*>(pOwner);
	try
	{
		stPeer.Deliver(*pMessage);
		// 自动 Pong 同样占用内存，慢读端不能无限累积控制帧。
		if (wslay_event_get_queued_msg_count(pCodec) > kQueueMessages)
		{
			stPeer.m_bFailed = true;
		}
	}
	catch (...)
	{
		stPeer.m_bFailed = true;
	}
}

bool WebSocketSession::Frames::Pump()
{
	if (!m_pCodec || (stSession.stInputBuffer.Size() && wslay_event_recv(m_pCodec) != 0) || m_bFailed)
	{
		return false;
	}
	if (!wslay_event_want_read(m_pCodec))
	{
		Thread::MutexGuard stGuard(m_stMutex);
		m_bEnded = true;
		m_bClosing = true;
		m_vOutput.clear();
		m_iOutputBytes = 0;
		m_bCleanClose = wslay_event_get_close_received(m_pCodec) != 0;
		EndReadLocked(!m_bCleanClose);
	}
	for (;;)
	{
		if (wslay_event_send(m_pCodec) != 0 || m_bFailed)
		{
			return false;
		}
		if (HasOutput())
		{
			break;
		}
		WebSocketMessage stNext;
		uint16_t iClose = 0;
		{
			Thread::MutexGuard stGuard(m_stMutex);
			if (m_bEnded || m_bClosing)
			{
				break;
			}
			if (!m_vOutput.empty())
			{
				stNext = std::move(m_vOutput.front());
				m_vOutput.pop_front();
				m_iOutputBytes -= stNext.sData.size();
			}
			else if (m_iCloseCode)
			{
				iClose = m_iCloseCode;
				m_bClosing = true;
			}
			else
			{
				break;
			}
		}
		if (iClose)
		{
			if (wslay_event_queue_close(m_pCodec, iClose, nullptr, 0) != 0)
			{
				return false;
			}
		}
		else
		{
			wslay_event_msg stMessage{};
			stMessage.opcode = stNext.bBinary ? WSLAY_BINARY_FRAME : WSLAY_TEXT_FRAME;
			stMessage.msg = reinterpret_cast<const uint8_t*>(stNext.sData.data());
			stMessage.msg_length = stNext.sData.size();
			if (wslay_event_queue_msg(m_pCodec, &stMessage) != 0)
			{
				return false;
			}
		}
	}
	return wslay_event_want_read(m_pCodec) || HasOutput() || stSession.PendingSendBytes() != 0;
}

bool WebSocketSession::Frames::HasOutput() const
{
	return m_pCodec && wslay_event_want_write(m_pCodec);
}

void WebSocketSession::Frames::WakeLocked()
{
	if (!bWakePosted)
	{
		bWakePosted = true;
		stSession.AddRef();
		Net::Poll::GetInstance().PostOnLoop(stWake);
	}
}

void WebSocketSession::Frames::OnWake(void* pArgument)
{
	auto& stFrames = *static_cast<Frames*>(pArgument);
	{
		Thread::MutexGuard stGuard(stFrames.m_stMutex);
		stFrames.bWakePosted = false;
	}
	auto& stSession = stFrames.stSession;
	stSession.PumpWebSocket();
	stSession.Release();
}

bool WebSocketSession::IsWebSocket() const noexcept
{
	return bool(m_pFrames);
}

bool WebSocketSession::ClosingWebSocket() const
{
	return m_pFrames && m_pFrames->m_bClosing;
}

void WebSocketSession::PumpWebSocket()
{
	if (!m_bClosePosted && !IsClosed() && m_pFrames && !m_pFrames->Pump())
	{
		m_pFrames->Disconnect();
		PostClose();
	}
}

void WebSocketSession::PostClose()
{
	if (m_bClosePosted)
	{
		return;
	}
	m_bClosePosted = true;
	AddRef();
	m_stCloseCall.fnCall = [](void* pArgument)
	{
		auto* pSession = static_cast<WebSocketSession*>(pArgument);
		pSession->pSessionManager->CloseSession(pSession->GetSessionID());
		pSession->Release();
	};
	m_stCloseCall.pArgument = this;
	Net::Poll::GetInstance().PostOnLoop(m_stCloseCall);
}

void WebSocketSession::OnBytesSend(size_t iBytes)
{
	NetSession::OnBytesSend(iBytes);
	if (iBytes && m_pFrames)
	{
		PumpWebSocket();
	}
}

bool WebSocketSession::HasStopOutput()
{
	if (PendingSendBytes())
	{
		return true;
	}
	if (!m_pFrames)
	{
		return false;
	}
	Thread::MutexGuard stGuard(m_pFrames->m_stMutex);
	return m_pFrames->HasOutput() || !m_pFrames->m_vOutput.empty();
}

void WebSocketSession::OnClose()
{
	if (m_pFrames)
	{
		m_pFrames->Disconnect();
	}
	NetSession::OnClose();
}

void WebSocketSession::StartWebSocket(Handler fnHandler)
{
	AddRef();
	std::shared_ptr<WebSocketSession> pSession(this, [](WebSocketSession* pOwner)
	{
		pOwner->Release();
	});
	auto fnOpen = [pSession = std::move(pSession), fnHandler = std::move(fnHandler)]()
	{
		return pSession->Run(fnHandler);
	};
	Coro::StartTask(std::move(fnOpen));
}

Coro::Task WebSocketSession::Run(const Handler& fnHandler)
{
	try
	{
		co_await fnHandler(*this);
		Close();
	}
	catch (...)
	{
		std::fprintf(stderr, "websocket handler exception sid=%d\n", GetSessionID());
		m_pFrames->BeginClose(WSLAY_CODE_INTERNAL_SERVER_ERROR);
	}
}
}
