#include "oi_net_channel.h"
#include "oi_session.h"
#include "oi_session_manager.h"
#include "oi_thread.h"
#include "oi_net_os.h"
namespace OI
{
namespace Net
{

NetChannel::NetChannel(NetSocket stText, Session* pSession)
    : Channel(stText, pSession)
{
	NetOs_SetNonblock(stSocket.GetSocket());
	NetOs_SetNoDelay(stSocket.GetSocket());
}

NetChannel::~NetChannel()
{
}

bool NetChannel::TryClose()
{
	if (pSession->IsClosed())
	{
		// 发送方可能还持着会话。先断开，它拿到会话锁后就看不到这个通道，不会再改已注销的事件。
		pSession->DetachChannel();
		Poll::GetInstance().IOEventUnRegister(this);
		Destroy();
		return true;
	}
	return false;
}

void NetChannel::CloseOnStop()
{
	// 先撤销事件，再由管理器关闭会话；关闭通知重入时不会再次派发这个通道。
	Poll::GetInstance().IOEventUnRegister(this);
	try
	{
		// 已主动关闭的会话不在表中，但通道仍持有初始引用。
		pSession->pSessionManager->CloseSession(pSession->GetSessionID());
	}
	catch (...)
	{
		::OI::Thread::ReportTaskError(std::current_exception());
	}
	pSession->DetachChannel();
	Destroy();
}

void NetChannel::Destroy()
{
	if (pSession)
	{
		// 会话已经从管理器解绑，在销毁前通知客户端清理等待并安排重连。
		try
		{
			pSession->OnClose();
		}
		catch (...)
		{
			::OI::Thread::ReportTaskError(std::current_exception());
		}
		pSession->Release();
	}
	delete this;
}
}
}
