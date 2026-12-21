#pragma once
#include "oi_channel.h"
namespace OI
{
namespace Net
{

class SessionManager;
// 监听套接字。可读时 accept，不承载业务数据。
// Listening socket. Accept on readability. No application payload travels on this socket.
class AcceptChannel : public Channel
{
	// 新连接交给它建会话。
	// Hand new connections to this manager for session creation.
	SessionManager* m_pSessionManager;

  public:
	AcceptChannel(NetSocket stText, SessionManager* pMgr)
	    : Channel(stText, 0), m_pSessionManager(pMgr)
	{
	}
	// 有新连接时 accept，并交给管理器建会话。
	// Accept new connections and let the manager create sessions.
	void DataIn() override;
	// 被报成可写时同样去 accept。监听套接字不写业务数据。
	// Also try accept on a writable event. Listening sockets send no application data.
	void DataOut() override;
	// 监听通道不从这里回收，始终返回 false。
	// Listening channels are reclaimed elsewhere. Always return false.
	bool TryClose() override;

  public:
	// 创建监听套接字并挂上 poll。失败返回 false。
	// Create a listening socket and register it with poll. Return false on failure.
	static int32_t StartAccept(SessionManager* pMgr, bool bAsync);
	// 关闭并释放本管理器已登记的监听口。用于 StartServer 登记失败时回滚。
	// Close and release registered listeners for this manager to roll back a failed StartServer registration.
	static void StopAccept(SessionManager* pMgr);

  private:
	static int32_t StartTcpAccept(SessionManager* pMgr, bool bAsync);
};
}
}
