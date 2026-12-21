#pragma once
#include "oi_bytes.h"
#include "oi_net_os.h"
#include <vector>
struct addrinfo;
namespace OI
{
namespace Net
{
class SessionManager;

// IPv4 地址。文本、sockaddr、未指定地址都在这里判断。
// IPv4 address handling, including text, sockaddr and unspecified addresses.
class Ipv4Addr
{
	sockaddr_in m_stAddr;

  public:
	Ipv4Addr();
	// 点分文本。不是 IPv4 返回 false。
	// Parse dotted decimal text. Return false for invalid IPv4.
	bool Init(const std::string& sAddress, uint16_t iPort);
	// 拷进一条 IPv4 sockaddr。族不对返回 false。
	// Copy an IPv4 sockaddr. Return false if the family differs.
	bool Init(const sockaddr* pAddr, socklen_t iLength);
	std::string Host() const;
	uint16_t Port() const;
	// 端点格式为 ip:port。
	// Endpoint format: ip:port.
	std::string Endpoint() const;
	bool IsUnspecified() const;
	sockaddr* NetAttrPtr();
	socklen_t NetAttrLen() const;
	// 链表里第一条 IPv4。没有返回空。
	// First IPv4 address in the list, or empty if none.
	static const addrinfo* Find(const addrinfo* pList);
};

// IPv6 地址。方括号、文本、sockaddr、未指定地址都在这里判断。
// IPv6 address handling, including brackets, text, sockaddr and unspecified addresses.
class Ipv6Addr
{
	sockaddr_in6 m_stAddr;

  public:
	Ipv6Addr();
	// IPv6 文本。两端方括号会先去掉。不是 IPv6 返回 false。
	// Strip enclosing brackets before parsing IPv6 text. Return false for invalid IPv6.
	bool Init(const std::string& sAddress, uint16_t iPort);
	// 拷进一条 IPv6 sockaddr。族不对返回 false。
	// Copy an IPv6 sockaddr. Return false if the family differs.
	bool Init(const sockaddr* pAddr, socklen_t iLength);
	std::string Host() const;
	uint16_t Port() const;
	// 端点格式为 [ip]:port。
	// Endpoint format: [ip]:port.
	std::string Endpoint() const;
	bool IsUnspecified() const;
	sockaddr* NetAttrPtr();
	socklen_t NetAttrLen() const;
	// 链表里第一条 IPv6。没有返回空。
	// First IPv6 address in the list, or empty if none.
	static const addrinfo* Find(const addrinfo* pList);
};

// 按地址族选用 Ipv4Addr 或 Ipv6Addr。本身不解析地址。
// Select Ipv4Addr or Ipv6Addr by family. Parsing is delegated to that class.
class NetAddr
{
	// 当前选用的地址族。还没填是 AF_UNSPEC。
	// Selected address family, initially AF_UNSPEC.
	int32_t m_iProtocolType;
	Ipv4Addr m_stV4;
	Ipv6Addr m_stV6;

  public:
	NetAddr();
	// 先试 IPv4，再试 IPv6。都不是返回 false。
	// Try IPv4, then IPv6. Return false if neither matches.
	bool Init(const std::string& sIp, const std::string& sPort);
	// 用管理器里的 ip 和端口填地址。
	// Use the manager's IP address and port.
	bool Init(SessionManager* pMgr);
	// 解析结果里有 IPv4 就用 IPv4，否则用 IPv6。
	// Prefer IPv4 when present in the results, otherwise use IPv6.
	bool Init(const addrinfo* pList);
	// 拷进一条系统地址，比如 recvfrom 带回来的来源。族不认识返回 false。
	// Copy a system address such as the sender returned by recvfrom. Return false for an unknown family.
	bool Init(const sockaddr* pAddr, socklen_t iLength);
	// AF_INET、AF_INET6，还没填是 AF_UNSPEC。
	// AF_INET or AF_INET6, initially AF_UNSPEC.
	int32_t Family() const
	{
		return m_iProtocolType;
	}
	// 不带方括号的地址文本。
	// Address text without brackets.
	std::string Host() const;
	uint16_t Port() const;
	// 端点文本。交给当前地址族去拼。
	// Let the selected address family format the endpoint.
	std::string Endpoint() const;
	// 认得出就用 Endpoint()，认不出就按原文字拼 ip:port。
	// Use Endpoint() for recognized addresses, otherwise combine the original text and port as ip:port.
	static std::string Endpoint(const std::string& sIp, const std::string& sPort);
	// 0.0.0.0 或 ::。这种地址不能拿去登记。
	// 0.0.0.0 or ::. These addresses cannot be registered.
	bool IsUnspecified() const;
	// 字面地址是 0.0.0.0、:: 或 [::]。域名和 * 返回 false，不打日志。
	// Match the literals 0.0.0.0, :: or [::]. Return false without logging for hostnames and *.
	static bool IsUnspecifiedLiteral(const std::string& sIp, const std::string& sPort);
	static bool ValidServicePort(const std::string& sPort);
	// 按当前地址族建 TCP 套接字。
	// Create a TCP socket for the current family.
	net_socket_t CreateTcp(bool bNonblock) const;
	// 按当前地址族建 UDP 套接字。
	// Create a UDP socket for the current family.
	net_socket_t CreateUdp(bool bNonblock) const;
	// 字面 IPv4 / IPv6 在返回前回调。域名在 poll 线程解析，有 IPv4 用 IPv4，否则用 IPv6。
	// 只在 poll 线程调用。成功失败都回调一次。
	// For IP literals the callback runs before return. Resolve names on the poll thread, preferring IPv4 over IPv6.
	// Call only on the poll thread. The callback runs once on either success or failure.
	static void Resolve(const std::string& sHost, const std::string& sPort, void (*fnDone)(void* pArgument, bool bOk, NetAddr stAddr), void* pArgument);
	static void ResolveAll(const std::string& sHost, const std::string& sPort, void (*fnDone)(void*, std::vector<NetAddr>), void* pArgument);
	// 地址已经填过。
	// Whether the address is set.
	bool IsValidAttr() const;
	// 交给系统调用的地址指针。
	// Address pointer for system calls.
	sockaddr* NetAttrPtr();
	// 地址长度。
	// Address length.
	socklen_t NetAttrLen();

  private:
	// 填字面地址。端口不合法时 bBadPort 为真。域名返回 false，不打日志。
	// Parse a literal and set bBadPort for invalid ports. Return false without logging for hostnames.
	bool Fill(const std::string& sIp, const std::string& sPort, bool& bBadPort);
};

// 一个套接字加上它已经做过的 bind / listen / connect。
// A socket and its bind, listen and connect state.
class NetSocket
{
	// 本套接字使用的地址。
	// Address used by this socket.
	NetAddr m_stAddress;
	// 系统套接字。无效时是 INVALID_SOCKET_ID。
	// Native socket, or INVALID_SOCKET_ID if invalid.
	net_socket_t m_iSocketDescriptor;
	// 状态位：已初始化、异步、已 bind、已 listen、已 connect、accept 出来的。
	// Flags for initialization, asynchronous mode, bind, listen, connect and acceptance.
	uint32_t m_iMask;

  public:
	NetSocket();
	virtual ~NetSocket()
	{
	}
	// 接过一个已有套接字，并按管理器填地址。
	// Adopt an existing socket and set its address from the manager.
	bool Init(net_socket_t iSessionId, SessionManager* pMgr);

	// 是否已经 bind。重复 SetBind 会断言。
	// Whether bind has run. Calling SetBind twice triggers an assertion.
	bool IsBind();
	void SetBind();

	// 是否已经 listen。
	// Whether listen has run.
	bool IsListen();
	void SetListen();

	// 是否已经发起 connect。
	// Whether connect has started.
	bool IsConnect();
	void SetConnect();

	// 是否是 accept 出来的连接。
	// Whether accept returned this connection.
	bool IsAccept();
	void SetAccept();

	// 是否非阻塞。
	// Whether the socket is nonblocking.
	bool IsAsync();
	void SetAsync(bool bAsync);

  public:
	// 按管理器的类型新建套接字。bAsync 为真时设成非阻塞。
	// Create a socket of the manager's type. Set nonblocking mode if bAsync is true.
	int32_t CreateSocket(SessionManager* pMgr, bool bAsync);
	// 绑到管理器的地址。失败返回 false。
	// Bind to the manager's address. Return false on failure.
	int32_t SocketBind(SessionManager* pMgr);
	// 开始监听。还没 bind 时失败。
	// Start listening. Fail if the socket is unbound.
	int32_t SocketListen(SessionManager* pMgr);
	// 先 bind 再 listen。
	// Bind, then listen.
	int32_t SocketListenAndBind(SessionManager* pMgr);
	// 向管理器的地址发起连接。非阻塞时可能还没连上就返回 true。
	// Connect to the manager's address. A nonblocking call can return true while still connecting.
	int32_t SocketConnect(SessionManager* pMgr);
	//accept一个套接字,返回-1失败,返回0说明没有可接受的了
	// Accept one socket. Return -1 on failure or 0 when no more connections are pending.
	int SocketAcceptOne(SessionManager* pMgr);
	NetAddr GetNetAddr(SessionManager* pMgr);

  public:
	// 系统套接字号。
	// Native socket descriptor.
	net_socket_t GetSocket() const
	{
		return m_iSocketDescriptor;
	}
	// 接过一个描述符，不关原来的。
	// Adopt a descriptor without closing the old one.
	void Attach(net_socket_t iSessionId)
	{
		m_iSocketDescriptor = iSessionId;
	}
	// 只丢掉描述符，不关闭。调用方负责关。
	// Release the descriptor without closing it. The caller must close it.
	void Detach()
	{
		m_iSocketDescriptor = INVALID_SOCKET_ID;
	}
	bool IsValidAttr() const
	{
		return m_stAddress.IsValidAttr();
	}
	NetAddr& GetAddr()
	{
		return m_stAddress;
	}
};
}
}