#pragma once
#include "oi_coro.h"
#include "oi_net_session.h"
#include <functional>
#include <memory>
#include <string>

namespace OI::Http
{
struct WebSocketMessage
{
	bool bBinary = false;
	std::string sData;
};

class WebSocketSession : public Net::NetSession
{
	struct Frames;
	std::unique_ptr<Frames> m_pFrames;
	bool m_bClosePosted = false;
	Net::Poll::QueuedCall m_stCloseCall;

  public:
	using Handler = std::function<Coro::Task(WebSocketSession&)>;
	~WebSocketSession() override;
	const std::string& GetIdentity() const noexcept;
	// 同时只允许一个 Receive；输出需保活到等待结束。
	// Allow only one pending Receive. Keep the output alive until the wait completes.
	Coro::TaskResult<int32_t> Receive(WebSocketMessage& stOutput);
	// OI_OK 表示框架接纳了整条消息。额度不足返回 OI_ERR_BUSY，不消费消息。
	// OI_OK accepts the whole message. OI_ERR_BUSY signals insufficient capacity and leaves the message unconsumed.
	int32_t SendText(const std::string& sText);
	int32_t SendBinary(const std::string& sBytes);
	void Close();

  protected:
	explicit WebSocketSession(Net::SessionManager* pManager);
	bool InitWebSocket(std::string sIdentity);
	void StartWebSocket(Handler fnHandler);
	bool IsWebSocket() const noexcept;
	bool ClosingWebSocket() const;
	void PumpWebSocket();
	void PostClose();
	void OnBytesSend(size_t iBytes) override;
	void OnClose() override;
	bool HasStopOutput() override;

  private:
	Coro::Task Run(const Handler& fnHandler);
};
}
