#pragma once
#include "oi_channel.h"
#include <memory>
namespace OI
{
namespace Net
{
class SessionManager;
// 一次出向连接。可写表示连接有结果了。
// One outbound connection attempt. Writability signals that a result is available.
class ConnectChannel : public Channel
{
	// 已经决定放弃这次连接。
	// This connection attempt has been abandoned.
	bool m_bClose;
	// 属于哪一代。旧连接完成不能改新一代的状态。
	// Attempt generation. A late completion must not change the state of a newer attempt.
	uint64_t m_iGeneration;
	// 成功后把套接字交给它。
	// Receives the socket on successful connection.
	SessionManager* m_pSessionManager;

  public:
	ConnectChannel(NetSocket stText, SessionManager* pMgr, uint64_t iGeneration);
	// POLLERR 收口。libuv 已停掉 poll，返回还在连也要作废这一代。
	// Handle POLLERR. Since libuv has stopped polling, invalidate the attempt even if it still appears to be connecting.
	void DataIn() override;
	// 可写后看连接结果。还在连就留着；成功把套接字交给管理器，失败作废这一代。
	// Check for completion on writability. Retain pending attempts, hand successful sockets to the manager and invalidate failed attempts.
	void DataOut() override;
	// 已经放弃后摘掉事件并删除自己。还在连接中返回 false。
	// After abandonment, unregister events and delete this object. Return false while still connecting.
	bool TryClose() override;

  private:
	void Close()
	{
		m_bClose = true;
	}
	bool IsClosed()
	{
		return m_bClose;
	}
	// 读 SO_ERROR。false 还在连，非零是失败，0 是连上。
	// Check SO_ERROR. False means pending. On completion, zero indicates success and a nonzero error indicates failure.
	bool CheckTcpConnect();

  public:
	// 使用本次解析得到的地址发起非阻塞 TCP 连接。
	// Start a nonblocking TCP connection to the address resolved for this attempt.
	static int32_t StartConnect(SessionManager* pMgr, const NetAddr& stAddr);
};
}
}
