#pragma once
#include <stdint.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
typedef intptr_t net_socket_t;
#ifndef EINPROGRESS
#define EINPROGRESS 112
#endif
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
typedef int net_socket_t;
#endif

#define INVALID_SOCKET_ID ((net_socket_t) - 1)

void NetOs_Startup();
// IPv4 TCP 套接字。
// IPv4 TCP socket.
net_socket_t NetOs_CreateTcp4(bool bNonblock);
// IPv6 TCP 套接字。打开 IPV6_V6ONLY，不接 IPv4 映射地址。
// IPv6 TCP socket with IPV6_V6ONLY enabled to reject IPv4-mapped addresses.
net_socket_t NetOs_CreateTcp6(bool bNonblock);
// IPv4 UDP 套接字。Windows 上关掉 ICMP 端口不可达引起的 WSAECONNRESET。
// IPv4 UDP socket. On Windows, suppress WSAECONNRESET from ICMP port-unreachable errors.
net_socket_t NetOs_CreateUdp4(bool bNonblock);
// IPv6 UDP 套接字。打开 IPV6_V6ONLY。
// IPv6 UDP socket with IPV6_V6ONLY enabled.
net_socket_t NetOs_CreateUdp6(bool bNonblock);
int NetOs_SetNonblock(net_socket_t iDescriptor);
// 关掉 Nagle。小包一来一回的请求不等凑包
// Disable Nagle's algorithm so small requests and replies need not wait for batching.
int NetOs_SetNoDelay(net_socket_t iDescriptor);
int NetOs_Close(net_socket_t iDescriptor);
int NetOs_Recv(net_socket_t iDescriptor, void* pBuffer, size_t iLength);
int NetOs_Send(net_socket_t iDescriptor, const void* pBuffer, size_t iLength);
// 收一包，带回来源地址。没有包时返回 -1，errno 为 EAGAIN。
// Receive a datagram and its source address. Return -1 with errno set to EAGAIN if none is available.
int NetOs_RecvFrom(net_socket_t iDescriptor, void* pBuffer, size_t iLength, sockaddr* pAddr, socklen_t* pAddrLength);
// 发一包到这个地址。
// Send one datagram to this address.
int NetOs_SendTo(net_socket_t iDescriptor, const void* pBuffer, size_t iLength, const sockaddr* pAddr, socklen_t iAddrLength);
// 套接字绑上的本端地址。
// Local address bound to the socket.
int NetOs_GetSockName(net_socket_t iDescriptor, sockaddr* pAddr, socklen_t* pAddrLength);
net_socket_t NetOs_Accept(net_socket_t iDescriptor);
net_socket_t NetOs_Dup(net_socket_t iDescriptor);
int NetOs_Bind(net_socket_t iDescriptor, const sockaddr* pAddr, int iLength);
// UDP 绑定。UDP 没有 TIME_WAIT，不开 SO_REUSEADDR，免得两个进程绑上同一个口、包被后来的抢走。
// Bind UDP without SO_REUSEADDR. UDP has no TIME_WAIT, and a second process binding the same port could take the datagrams.
int NetOs_BindDatagram(net_socket_t iDescriptor, const sockaddr* pAddr, int iLength);
int NetOs_Listen(net_socket_t iDescriptor, int iBacklog);
int NetOs_Connect(net_socket_t iDescriptor, const sockaddr* pAddr, int iLength);
int NetOs_GetSocketError(net_socket_t iDescriptor);

inline const char* NetOs_StrError(int iError)
{
	static thread_local char vBuffer[128];
#ifdef _WIN32
	if (iError >= WSABASEERR)
	{
		const DWORD iSize = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(iError),
		    MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), vBuffer, sizeof(vBuffer), nullptr);
		if (iSize == 0)
		{
			snprintf(vBuffer, sizeof(vBuffer), "Winsock error %d", iError);
		}
		else
		{
			vBuffer[strcspn(vBuffer, "\r\n")] = '\0';
		}
		return vBuffer;
	}
	if (strerror_s(vBuffer, sizeof(vBuffer), iError) != 0)
	{
		vBuffer[0] = '\0';
	}
#else
	const char* pText = strerror(iError);
	if (!pText)
	{
		pText = "";
	}
	size_t iNumber = 0;
	while (pText[iNumber] && iNumber + 1 < sizeof(vBuffer))
	{
		vBuffer[iNumber] = pText[iNumber];
		iNumber++;
	}
	vBuffer[iNumber] = '\0';
#endif
	return vBuffer;
}
