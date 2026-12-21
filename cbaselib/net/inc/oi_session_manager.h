#pragma once
#include "oi_lock.h"
#include "oi_coro.h"
#include "oi_header.h"
#include "oi_bytes.h"
#include "oi_net_os.h"
#include "oi_session.h"
#include <map>
#include <unordered_map>
#include <string>
#include <memory>
#include <vector>
#include <coroutine>
#include <set>
namespace OI
{
namespace Base
{
struct ServiceInstance;
}
namespace Net
{

class Session;
enum SESSION_TYPE
{
	SESSION_TYPE_INVALID,
	SESSION_TYPE_TCP,
	// 一个绑好的口。套接字是 UDP_Channel，按对端地址分会话。服务端和客户端都绑定本地地址，主动发送先用 OpenPeer。
	// A UDP_Channel socket binds one local port and separates sessions by peer address. Both clients and servers bind locally. Call OpenPeer to initiate a send.
	SESSION_TYPE_UDP,
	// 进程内非阻塞通知通道。
	// Nonblocking in-process notification channel.
	SESSION_TYPE_FIFO,
};
class SessionManager;
class AcceptChannel;
class ConnectChannel;
class TCP_Channel;
class UDP_Channel;
class NetAddr;

class SessionManager
{
	struct ConnectWait;
	static OI::Coro::TaskResult<int32_t> WaitForConnect(std::shared_ptr<ConnectWait> pWait);
	// 正在等这一代连接结果的协程。完成或失败时一次唤醒。
	// Coroutines waiting for this connection generation. Wake them together on success or failure.
	std::vector<std::shared_ptr<ConnectWait>> m_vConnectWaiters;
	// 把这一代等待者全部唤醒。iResult 是本次连接的错误码。
	// Wake all waiters for this generation with the connection status in iResult.
	void FinishConnectWaiters(int32_t iResult);
	// 在 poll 线程上登记等待者并发起连接。已经连上就直接成功。
	// Register the waiter and start connecting on the poll thread. Succeed immediately if already connected.
	void StartConnect(const std::shared_ptr<ConnectWait>& pWait);
	// 切到 poll 线程再调用 StartConnect。停止中直接失败。
	// Dispatch StartConnect to the poll thread. Fail immediately during shutdown.
	void BeginConnect(const std::shared_ptr<ConnectWait>& pWait);

	// 按 UDP 来源去重。锁内可以登记 sid，发送和关闭会话不反向取得此锁。
	// Deduplicate by UDP source. Session IDs may be registered under this lock. Sending and closing never reacquire it in reverse order.
	::OI::Thread::Mutex m_stUdpPeerLock;
	std::unordered_map<std::string, UDP_Channel*> m_mUdpPeers;
	int32_t SendToSession(sid_t iSessionId, const ::OI::Base::Bytes& stData, bool bFramed);
	Session* OpenUdpPeerLocked(const NetAddr& stAddr);
	void RecycleUdpPeer(Session* pSession);
	void CloseIdleUdpPeers();

  protected:
	int32_t LoadSessionLimits();
	typedef std::map<sid_t, Session*> SessionMap;
	// 会话号到会话。
	// Map session IDs to sessions.
	SessionMap mSessionMap;
	// 仅 poll 线程访问；旧连接完成/失败不能改变新一代连接状态。
	// Poll thread only. Completions and failures from older attempts cannot affect the current connection.
	uint64_t iConnectGeneration = 0;
	// 这一代连接还没完成。
	// The current connection attempt is pending.
	bool bConnectPending = false;
	// 新建会话的发送队列上限。
	// Send queue limit for new sessions.
	size_t iMaxSendQueueBytes = 64 * 1024 * 1024;
	// 新建会话的接收缓冲上限。
	// Receive buffer limit for new sessions.
	size_t iMaxReceiveBufferBytes = kDefaultReceiveBufferBytes;
	// 单帧上限。再大的帧直接关掉会话。
	// Maximum frame size. Close the session on a larger frame.
	size_t iMaxFrameBytes = kDefaultReceiveBufferBytes - kFrameHeaderBytes;
	// 半帧超过这么久就关掉会话。
	// Close the session if a partial frame remains incomplete this long.
	uint64_t iIncompleteFrameTimeoutMilliseconds = 10000;
	// UDP 会话这么久没收没发就关掉。
	// Close a UDP session after this interval with no sends or receives.
	uint64_t iIdleTimeoutMilliseconds = 60000;
	// UDP 的本端口。客户端或服务端绑定成功后可用。
	// Local UDP port available after either a client or server binds successfully.
	UDP_Channel* pUdpChannel = NULL;
	// 监听通道。StartServer 成功后才有；登记失败时用 StopAccept 回滚。
	// Listener available after StartServer succeeds. Use StopAccept to roll back a failed registration.
	AcceptChannel* pAcceptChannel = nullptr;
	// 下一个要分配的会话号。
	// Next session ID to assign.
	sid_t iCurrentSessionId;
	// 保护会话表和连接状态。
	// Protect the session table and connection state.
	::OI::Thread::Mutex stLocker;
	// 监听或要连接的地址。客户端保留配置域名，每次新拨号时解析。
	// Address to listen on or connect to. Clients keep the configured hostname and resolve it for each dial.
	std::string sIpAddress;
	std::string sPort;
	SESSION_TYPE iSessionType; // 管理的会话类型。TCP 或 UDP。 / Managed session type, TCP or UDP
	// 在注册表里的服务名。空表示地址来自配置，不走发现。
	// Registered service name. An empty name selects the configured address directly.
	std::string sServiceName;
	// 当前端点文本。IPv4 是 ip:port，IPv6 是 [ip]:port。
	// Current endpoint as ip:port for IPv4 or [ip]:port for IPv6.
	std::string sEndpoint;
	// 服务名已经从列表消失，不再连接。
	// Stop reconnecting when the service name disappears from the list.
	bool bServiceDown;
	// 曾经在列表里见过这个名字。
	// The name has previously appeared in the service list.
	bool bServiceSeen;

  public:
	SessionManager()
	    : iCurrentSessionId(0), iSessionType(SESSION_TYPE_TCP), bServiceDown(false), bServiceSeen(false)
	{
	}
	virtual ~SessionManager();
	// 管理器常驻；入站任务仅持有连接的业务租约。
	// The manager lives for the process lifetime. Inbound tasks retain only the connection's application lease.
	std::shared_ptr<void> HoldSessionTask(sid_t iSessionId);
	size_t MaxSendQueueBytes() const
	{
		return iMaxSendQueueBytes;
	}
	size_t MaxReceiveBufferBytes() const
	{
		return iMaxReceiveBufferBytes;
	}
	void DefaultInit(const std::string& sSip, const std::string& sPortLocal, SESSION_TYPE iSessionTypeLocal = SESSION_TYPE_TCP)
	{
		sIpAddress = sSip;
		sPort = sPortLocal;
		iSessionType = iSessionTypeLocal;
		sEndpoint = NetAddr::Endpoint(sSip, sPortLocal);
	}
	size_t MaxFrameBytes() const
	{
		return iMaxFrameBytes;
	}
	uint64_t IncompleteFrameTimeoutMilliseconds() const
	{
		return iIncompleteFrameTimeoutMilliseconds;
	}
	uint64_t IdleTimeoutMilliseconds() const
	{
		return iIdleTimeoutMilliseconds;
	}
	// UDP：实际绑上的本端端口。绑定前返回 0。
	// Actual local UDP port, or zero before binding.
	uint16_t LocalPort() const;
	// UDP：找到或新建到这个字面地址的会话，成功写入会话号。不解析域名，失败返回具体错误码。
	// Find or create a UDP session for a literal address without resolving hostnames. Set the session ID on success or return the specific error.
	int32_t OpenPeer(const std::string& sIp, const std::string& sPortLocal, sid_t& iSessionId);
	// UDP：会话的对端地址。会话不在返回 OI_ERR_NOT_FOUND。
	// Get a UDP session's peer address. Return OI_ERR_NOT_FOUND if the session is absent.
	int32_t GetPeerAddr(sid_t iSessionId, NetAddr& stAddr);
	const std::string& GetStrIP()
	{
		return sIpAddress;
	}
	const std::string& GetStrPort()
	{
		return sPort;
	}
	SESSION_TYPE GetSessionType()
	{
		return iSessionType;
	}
	// 调用即启动；co_await 取得 TCP 连接或 UDP 本地绑定的结果。
	// Start on invocation. Await the TCP connection or local UDP bind result.
	OI::Coro::TaskResult<int32_t> StartClient();
	int32_t StartServer(bool bAsync = true); // 目前不支持同步操作 / Synchronous operations are currently unsupported
	// 定期拉到的服务列表。online 为假表示这个名字已经从列表里消失。
	// Periodically refreshed service list. When online is false, the name has disappeared.
	void ApplyService(const std::string& sIp, const std::string& sPortLocal, bool bOnline);
	// 关注整份名单的管理器收这个名字下的全部实例，名单有变化时才调用。默认什么都不做。
	// Managers tracking the full list receive all instances of this service on changes. The default implementation does nothing.
	virtual void ApplyServiceList(const std::vector<::OI::Base::ServiceInstance>&)
	{
	}
	// 关掉当前所有会话。
	// Close all current sessions.
	int32_t CloseAllSessions();
	// 关掉这个地址上的会话。
	// Close sessions at this address.
	int32_t CloseEndpoint(const std::string& sEndpoint);
	// 是否已经有连到这个地址的会话。
	// Whether a session to this address already exists.
	bool HasEndpoint(const std::string& sEndpoint);

	// 按会话号发送。成功返回 OI_OK。
	// Send by session ID. Return OI_OK on success.
	int32_t SendBytes(sid_t iSessionId, const ::OI::Base::Bytes& stData);
	// 按会话号发送。会话不在或队列满时返回错误码。
	// Send by session ID. Return an error if the session is missing or the queue is full.
	int32_t SendBytesResult(sid_t iSessionId, const ::OI::Base::Bytes& stData);
	// 协议层交付一条已编码的完整帧。UDP 可与同一对端相邻的完整帧合发。
	// Submit one fully encoded protocol frame. UDP may combine adjacent complete frames for the same peer.
	int32_t SendFrame(sid_t iSessionId, const ::OI::Base::Bytes& stData);

	// 把配置里的类型字符串换成枚举。认不出返回 SESSION_TYPE_INVALID。
	// Convert the configured type string to an enum or return SESSION_TYPE_INVALID if unknown.
	static SESSION_TYPE GetSessionTypeByString(const std::string& sType);

  public:
	//主动关闭会话
	// 按会话号主动关闭。
	// Initiate session closure.
	// Initiate closure by session ID.
	int32_t CloseSession(sid_t iSessionId);

  protected:
	friend class NetSession;
	friend class AcceptChannel;
	friend class ConnectChannel;
	friend class UDP_Channel;
	friend class NetHelper;
	//AcceptSession调用,必然由IO线程触发
	// poll 线程上用连上的 TCP 套接字建一条会话并纳入表。监听口不是会话。挂 poll 失败就关掉这条，不通知业务。
	// Called by AcceptSession on the I/O thread.
	// On the poll thread, create and register a session for a connected TCP socket. A listener has no session. On poll registration failure, close silently before notifying the application.
	int32_t AddSession(net_socket_t iNewDescriptor);
	// 登记框架接管的已连接 TCP 通道，未等到关闭事件时由停服路径回收。
	// Track a connected TCP channel owned by the framework so shutdown can reclaim it if the close event never arrives.
	static int32_t RegisterTcpSession(TCP_Channel* pChannel);
	// poll 线程上纳入一条已经建好的会话。
	// Register an existing session on the poll thread.
	void AddSession(Session* pSession);
	// 同上，并带上对端地址和这条会话自己的收发上限。
	// Also supply the peer address and the session's own send and receive limits.
	void AddSession(Session* pSession, const std::string& sEndpoint, size_t iSendBytes, size_t iReceiveBytes);
	// 这一代连接失败。代次对不上就忽略，避免旧连接改掉新连接。
	// Report connection failure for this generation. Ignore stale generations.
	void AbortSession(uint64_t iGeneration, int32_t iCode = OI_ERR_CONNECT);
	// 放弃还没完成的这一代。晚到的解析或连接结果作废。
	// Abandon this pending generation and discard late resolution or connection results.
	void CancelConnect();
	// 这一代连接成功，装上新套接字。代次对不上就关掉新描述符。
	// Install the connected socket if the generation matches. Otherwise close the new descriptor.
	void CompleteConnect(net_socket_t iDescriptor, uint64_t iGeneration);
	//不用怕重入,必然由IO线程触发
	// Called only on the I/O thread, so reentrancy is not expected.
	void DelSession(const Session* pSession);

	/*---------------以下是需要重写的内容--------------*/
	/* Subclass override points */
  public:
	// 子类读自己的配置。默认成功。
	// Read subclass-specific configuration. Succeeds by default.
	virtual int32_t Init();
	// 日志里用的管理器名字。
	// Manager name used in logs.
	virtual const std::string GetIDString();

  protected:
	// 配了 service 时在 Init 里调用。默认按名字查一台，查到就改写 ip/port。
	// Called by Init when service is configured. By default, look up one instance by name and update ip and port if found.
	virtual void BindService(const std::string& sService, std::string& sIpLocal, std::string& sPortLocal);
	// Init 末尾调用。默认跟着名单里选中的那一台切换地址。
	// Called at the end of Init. By default, track the address of the selected instance.
	virtual void WatchService(const std::string& sService);
	// 为真时 Init 不要求配 ip/port，地址由子类自己的配置给出。默认为假。
	// If true, the subclass supplies the address and Init does not require ip or port. Defaults to false.
	virtual bool AddressOptional()
	{
		return false;
	}
	// 按本模块的会话类型新建一条。
	// Create a session of the type used by this module.
	virtual Session* CloneSession() = 0;
	// 会话进表时通知子类。
	// Notify the subclass when a session enters the table.
	virtual void OnAddSession(Session* pSession) = 0;
	// 会话出表时通知子类。
	// Notify the subclass when a session leaves the table.
	virtual void OnDelSession(const Session* pSession) = 0;
	// 会话号关闭后的通知。默认什么都不做。
	// Notification after closing a session ID. No action by default.
	virtual void OnSessionClosed(sid_t)
	{
	}
	// 连接失败。默认什么都不做。
	// Connection failure notification. No action by default.
	virtual void OnConnectFailed()
	{
	}
	// 服务名从列表消失。默认什么都不做。
	// Service name removed from the list. No action by default.
	virtual void OnServiceDown()
	{
	}

  public:
	// 会话还没建立过时把调用先挂上。返回 false 表示调用方照常发送。
	// Queue a call while awaiting the first session. Return false to let the caller send as usual.
	virtual int32_t UnavailableCode()
	{
		return OI_ERR_FAIL;
	}
	virtual bool TryPendCall(uint64_t, const ::OI::Base::Bytes&)
	{
		return false;
	}
	virtual void DropPendingCall(uint64_t)
	{
	}

  private:
	void RegisterSession(Session* pSession, const std::string& sEndpoint, size_t iSendBytes, size_t iReceiveBytes);
};
}
}
