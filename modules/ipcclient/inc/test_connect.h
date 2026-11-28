#pragma once
#include "oi_rpc_coro.h"
#include "oi_singleton.h"

class TestConnect
{
	DECLARE_SINGLETON(TestConnect)
	TestConnect() = default;
	class ClientConnectProbe;
	// 等这一条探测连接的 StartClient 结束。
	OI::Coro::TaskResult<int32_t> AwaitClientConnect(ClientConnectProbe* pProbe);
	// 协程建连、拒绝，32 个等待者共用一条连接，回调里重入时新一代收不到旧连接的成功。
	OI::Coro::TaskResult<int> CheckClientConnect();

  public:
	static int32_t CheckShutdown(bool bFailInit);
	// 协程建连、拒绝，以及 32 个等待者共用一条连接。回调里再次 StartClient 时，新一代收不到旧连接的成功。
	OI::Coro::TaskResult<int> Run();
};
