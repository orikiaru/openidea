#pragma once

#include "oi_socket.h"
namespace OI
{
namespace Net
{

class SessionManager;

// 套接字系统调用的集中实现。NetSocket 的同名方法转到这里。
// Central implementation of socket system calls. NetSocket delegates its corresponding methods here.
class NetHelper
{
  public:
	// 按管理器类型新建套接字。bAsync 为真时设成非阻塞。
	// Create a socket for the manager type. Use nonblocking mode when bAsync is true.
	static int32_t CreateSocket(NetSocket& stSocket, SessionManager* pMgr, bool bAsync);
	static int32_t SocketBind(NetSocket& stSessionId, SessionManager* pMgr);
	static int32_t SocketListen(NetSocket& stSessionId, SessionManager* pMgr);
	static int32_t SocketListenAndBind(NetSocket& stSessionId, SessionManager* pMgr);
	static int32_t SocketConnect(NetSocket& stSessionId, SessionManager* pMgr);
	//accept一个套接字,返回-1失败,返回0说明没有可接受的了
	// Accept a socket. Return -1 on error or 0 if no connection is pending.
	static int SocketAcceptOne(NetSocket& stSessionId, SessionManager* pMgr);
	static NetAddr GetNetAddr(SessionManager* pMgr);
};
}
}