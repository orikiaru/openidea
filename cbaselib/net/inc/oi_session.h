#pragma once
#include <atomic>
#include <memory>
#include "oi_lock.h"
#include "oi_bytes.h"
#include "oi_socket.h"
#include <errno.h>
#include <string>
#include "oi_poll.h"
namespace OI
{
namespace Net
{
// 默认按内网可信对端放宽；对外入口在组件段配 max_receive_buffer_bytes 收紧。
// The default assumes trusted internal peers. Set max_receive_buffer_bytes in the component section for stricter public entry points.
inline constexpr size_t kFrameHeaderBytes = 2 * sizeof(uint32_t);
inline constexpr size_t kDefaultReceiveBufferBytes = 64 * 1024 * 1024 + kFrameHeaderBytes;

enum
{
	// 可以收发。
	// Ready to send and receive.
	IO_ST_CONNECTED,
	// 正在关。发送只会被拒绝，通道还可能再触发一次 IO 来回收。
	// Closing. Reject sends, but allow one more I/O event to reclaim the connection.
	IO_ST_WILL_CLOSE,
	// 已关闭。当前关闭路径上对象已经销毁，这个值很少用到。
	// Closed. Rarely observed because the current close path destroys the object.
	IO_ST_CLOSED,
};

class SessionManager;

class Session
{
	friend class Poll;
	friend class NetChannel;
	friend class UDP_Channel;
	friend class SessionManager;
	int32_t SendBuffered(const ::OI::Base::Bytes& stBytes, bool bFramed);
	friend class TCP_Channel;

  protected:
	// 连接状态，取 IO_ST_*。
	// Connection state, one of IO_ST_*.
	std::atomic<int32_t> iStatus;
	// 关闭原因。还没记错时是 0。
	// Reason for closure. Zero until an error is recorded.
	std::atomic<int32_t> iErrorCode;

	// 输出缓冲里还没写到套接字的字节。
	// Bytes in the output buffer awaiting a socket write.
	size_t iQueuedBytes = 0;
	// 发送队列上限。再写就会返回忙。
	// Send queue limit. Further writes return busy when full.
	size_t iMaxSendQueueBytes = 64 * 1024 * 1024;
	// TCP 在交付最后一批字节前标记，只在 poll 线程读写。
	// TCP sets this before delivering the final bytes. Only the poll thread accesses it.
	bool bReadEnded = false;
	// 接收缓冲上限。会话发布前设置，之后只由 poll 线程看。
	// Receive buffer limit. Set before publishing the session and read only by the poll thread afterward.
	size_t iMaxReceiveBufferBytes = kDefaultReceiveBufferBytes;
	// 待写到套接字的字节。
	// Bytes awaiting transmission to the socket.
	::OI::Base::Bytes stOutputBuffer;
	// 已读入、还没交给协议解析的字节。
	// Received bytes awaiting protocol parsing.
	::OI::Base::Bytes stInputBuffer;
	// 保护缓冲、状态和通道指针。
	// Protect the buffers, state and channel pointer.
	::OI::Thread::Mutex stLocker;

	// 管理器分配的会话号。
	// Session ID assigned by the manager.
	sid_t iSessionId;
	// 底下的套接字通道。DetachChannel 之后为空，Send 只追加缓冲。
	// Underlying socket channel. After DetachChannel the pointer is null and Send only appends to the buffer.
	Channel* pChannel;
	// 所属管理器。关闭时用它把会话从表里摘掉。
	// Owning manager. Remove the session from its table on close.
	SessionManager* pSessionManager;
	// 对端地址文本，按地址关闭时用。
	// Peer address text used to close sessions by address.
	std::string sEndpoint;
	// UDP 会话的对端地址，发布前写好，之后只读。
	// UDP peer address. Set before publication and read-only thereafter.
	NetAddr stPeerAddr;
	std::atomic<uint64_t> iPeerActive{0};
	bool bPeerIdleExpired = false; // 会话锁 / Session lock
	bool bPeerClosing = false;     // 会话锁 / Session lock
	// 通道持有一份，SendBytes 在锁外发送时临时再持一份。最后一份释放时 delete。
	// The channel owns one reference. SendBytes takes a temporary reference when sending outside the lock. The last release deletes the object.
	std::atomic<int32_t> iReferences;

  public:
	Session(SessionManager* pMgr);
	virtual ~Session();
	// 入站任务持有的业务租约。默认没有，子类需要时返回一份共享状态。
	// Application lease held by an inbound task. By default there is none. Subclasses may return shared state.
	virtual std::shared_ptr<void> HoldTask()
	{
		return {};
	}
	// 增加一份引用。和 Release 配对。
	// Acquire a reference. Pair with Release.
	void AddRef()
	{
		iReferences.fetch_add(1, std::memory_order_relaxed);
	}
	// 引用减到 0 时删除自己。
	// Delete this object when the reference count reaches zero.
	void Release();

  public: // 提供给Channel的调用 / Channel-facing operations
	// 绑上通道。
	// Attach a channel.
	void SetChannel(Channel* pChannelLocal)
	{
		pChannel = pChannelLocal;
	}
	// 通道销毁前调用。之后 Send 只追加缓冲，不再碰通道。
	// Called before destroying the channel. Subsequent Send calls only append to the buffer.
	void DetachChannel();
	//从Channel的inBuff提取数据到_ibuff
	// Transfer bytes from the channel's input buffer to the session.
	virtual void SwapInBuff(::OI::Base::Bytes& stInputBuffer);
	//将会话输出数据处理后追加到outBuff
	// Process session output and append it to outBuff.
	virtual void SwapOutBuff(::OI::Base::Bytes& stOutputBuffer);
	//Channel写空了。会话这边也没有待发数据才关写事件
	// Once the channel drains, disable writable events only if the session also has no pending data.
	void SendDrained();
	//会话是否已经失效关闭
	// Whether the session has closed and become invalid.
	virtual bool IsClosed();
	//IO线程被动关闭调用,会回调Mgr->CloseSession
	// Passive closure on the I/O thread calls back into the manager's CloseSession.
	virtual void PassiveClose(int iError) = 0;

  public:
	//Session自实现
	// Implemented by the session.
	virtual bool HasStopOutput()
	{
		return false;
	}
	virtual void OnDataIn() = 0;
	virtual void OnDataOut() = 0;

  public:
	//向外SessionManager暴露的接口
	// Interface exposed to SessionManager.
	inline int32_t GetError() const
	{
		return iErrorCode.load(std::memory_order_acquire);
	}
	inline void SetSessionID(int iSessionIdLocal)
	{
		iSessionId = iSessionIdLocal;
	}
	inline int GetSessionID() const
	{
		return iSessionId;
	}
	void SetEndpoint(const std::string& sEndpointLocal)
	{
		sEndpoint = sEndpointLocal;
	}
	const std::string& GetEndpoint() const
	{
		return sEndpoint;
	}

	// 追加到发送队列并打开写事件。成功返回 OI_OK，失败返回具体错误码。
	// Append to the send queue and enable writable events. Return OI_OK or the specific error code.
	int32_t Send(const ::OI::Base::Bytes& stBytes);
	// 和 Send 一样。已关闭返回连接错误，队列放不下返回忙。发送失败且输出缓冲被取走时，退回未写出的额度。
	// As with Send, return a connection error after closure or busy if full. On failure after taking the output buffer, restore capacity for unwritten bytes.
	virtual int32_t SendResult(const ::OI::Base::Bytes& stBytes);
	// 改发送队列上限。
	// Change the send queue limit.
	void SetSendQueueLimit(size_t iBytes);
	// 接收缓冲仅 poll 线程访问；会话发布前设置限制。
	// Only the poll thread accesses the receive buffer. Set its limit before publishing the session.
	void SetReceiveQueueLimit(size_t iBytes)
	{
		iMaxReceiveBufferBytes = iBytes;
	}
	size_t ReceiveAllowance() const
	{
		const size_t iSize = stInputBuffer.Size();
		if (iSize < iMaxReceiveBufferBytes)
		{
			return iMaxReceiveBufferBytes - iSize;
		}
		return 0;
	}
	// 还没写出去的字节数。
	// Number of bytes still awaiting transmission.
	size_t PendingSendBytes();
	// 当前发送队列剩余额度；实际入队仍以 SendResult 的返回码为准。
	// Remaining send capacity. SendResult reports whether the actual enqueue succeeded.
	size_t SendCapacity();
	// 通道写出这么多字节后扣掉排队计数。
	// Deduct bytes written by the channel from the queued byte count.
	virtual void OnBytesSend(size_t iBytes);
	virtual void ActiveClose() = 0; // 外部Mgr主动关闭调用,有锁,不会回调Mgr->CloseSession / Manager-initiated close under the lock, without a CloseSession callback

  protected:
	// 转给通道打开或关掉对应事件。
	// Forward event enable and disable requests to the channel.
	int32_t AllowSend();
	int32_t ForbidSend();
	int32_t AllowRead();
	int32_t ForbidRead();
	// 子类完成关闭，并记下错误码。
	// Subclasses finish closure and record the error code.
	virtual void Close(int iError) = 0;
	virtual void OnClose()
	{
	}
};

}
}
