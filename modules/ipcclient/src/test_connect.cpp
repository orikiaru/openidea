#include "test_connect.h"
#include "oi_app.h"
#include "oi_rpc_session_manager.h"
#include "hold_test.h"
#include "oi_rpc_coro.h"
#include "oi_http.h"
#include "oi_log_client.h"
#include "oi_log.h"
#include "oi_registry.h"
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include "oi_rpcdata_jsonall.h"
#include <limits>
#include "oi_config.h"
#include "oi_rpcdata_allechoreq.h"
#include "oi_rpcdata_allechores.h"
#include "oi_rpcdata_holdreq.h"
#include "oi_rpcdata_holdres.h"
#include "ipcclient.h"
#include "rpc_ids.h"
#include "oi_redis.h"
#include "oi_poll.h"
#include "oi_net_session.h"
#include "oi_timer_manager.h"
#include <uv.h>
#include "test_board.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

class TcpShutdownProbe : public OI::Rpc::ProtoSessionManager
{
	class ProbeSession : public OI::Rpc::ProtoSession
	{
		TcpShutdownProbe& m_stOwner;

	  public:
		explicit ProbeSession(TcpShutdownProbe& stOwner)
		    : ProtoSession(&stOwner), m_stOwner(stOwner)
		{
		}
		~ProbeSession()
		{
			++m_stOwner.m_iDestroyed;
		}
		void OnDataIn() override
		{
			ProtoSession::OnDataIn();
			if (stInputBuffer.Size() == 1 && *stInputBuffer.Begin() == 'x')
			{
				auto& stOwner = m_stOwner;
				++stOwner.m_iPartial;
				stOwner.m_bReading = true;
				OI::Thread::ThreadPool::GetInstance().RequestStop(OI_OK);
				stOwner.m_bReading = false;
			}
		}
		void DisableEvents()
		{
			OI::Net::Poll::GetInstance().ChangeEvents(pChannel, 0, OI::Net::IO_EV_REG);
		}
	};
	net_socket_t m_vPeers[2] = {INVALID_SOCKET_ID, INVALID_SOCKET_ID};
	ProbeSession* m_pHeld = nullptr;
	bool m_bReading = false;
	bool m_bClosedDuringRead = false;
	bool m_bFailInit;
	int32_t m_iPartial = 0;
	int32_t m_iRemoved = 0;
	int32_t m_iDestroyed = 0;
	OI::Net::Session* CloneSession() override
	{
		return new ProbeSession(*this);
	}
	void OnAddSession(OI::Net::Session* pSession) override
	{
		if (mSessionMap.size() == 2)
		{
			m_pHeld = static_cast<ProbeSession*>(pSession);
			m_pHeld->AddRef();
		}
	}
	void OnDelSession(const OI::Net::Session*) override
	{
		++m_iRemoved;
		if (m_bReading)
		{
			m_bClosedDuringRead = true;
		}
	}

  public:
	explicit TcpShutdownProbe(bool bFailInit)
	    : m_bFailInit(bFailInit)
	{
	}
	~TcpShutdownProbe()
	{
		for (auto iPeer : m_vPeers)
		{
			NetOs_Close(iPeer);
		}
		if (m_pHeld)
		{
			m_pHeld->Release();
		}
	}
	int32_t Open()
	{
		for (auto& iPeer : m_vPeers)
		{
			uv_os_sock_t vPair[2];
			if (uv_socketpair(SOCK_STREAM, 0, vPair, 0, 0) != 0)
			{
				return OI_ERR_SOCKET;
			}
			iPeer = vPair[1];
			const int32_t iOpen = AddSession(vPair[0]);
			if (iOpen != OI_OK)
			{
				return iOpen;
			}
		}
		if (!m_pHeld || CloseSession(m_pHeld->GetSessionID()) != OI_OK)
		{
			return OI_ERR_FAIL;
		}
		// 第二条已从会话表摘掉，尚未发生下一次 IO。第一条的残帧触发停服。
		m_pHeld->DisableEvents();
		if (m_bFailInit)
		{
			return OI_ERR_INVALID_ARGUMENT;
		}
		if (NetOs_Send(m_vPeers[0], "x", 1) != 1)
		{
			return OI_ERR_SOCKET;
		}
		return OI_OK;
	}
	int32_t Check(int32_t iRun)
	{
		const int32_t iLoop = OI::Net::Poll::GetInstance().StopAndJoin();
		const int32_t iExpectedRun = m_bFailInit ? OI_ERR_INVALID_ARGUMENT : OI_OK;
		if (iRun != iExpectedRun || !m_pHeld)
		{
			std::fprintf(stderr, "tcp shutdown setup failed code=%d loop=%d\n", iRun, iLoop);
			return OI_ERR_FAIL;
		}
		const int32_t iBeforeRelease = m_iDestroyed;
		m_pHeld->Release();
		m_pHeld = nullptr;
		const int32_t iExpectedPartial = m_bFailInit ? 0 : 1;
		const bool bReleased = m_iPartial == iExpectedPartial && !m_bClosedDuringRead && mSessionMap.empty() &&
		                       m_iRemoved == 2 && iBeforeRelease == 1 && m_iDestroyed == 2;
		int32_t iEof = 0;
		if (bReleased)
		{
			for (auto iPeer : m_vPeers)
			{
				char cByte;
				if (NetOs_Recv(iPeer, &cByte, 1) == 0)
				{
					++iEof;
				}
			}
		}
		const bool bPassed = bReleased && iLoop == 0 && iEof == 2;
		std::printf("tcp shutdown partial=%d live=%zu removed=%d destroyed=%d/%d eof=%d loop=%d bad=%d\n",
		    m_iPartial, mSessionMap.size(), m_iRemoved, iBeforeRelease, m_iDestroyed, iEof, iLoop, bPassed ? 0 : 1);
		return bPassed ? OI_OK : OI_ERR_FAIL;
	}
};

int32_t TestConnect::CheckShutdown(bool bFailInit)
{
	TcpShutdownProbe stProbe(bFailInit);
	auto fnOpen = [](void* pArgument) -> int32_t
	{
		return static_cast<TcpShutdownProbe*>(pArgument)->Open();
	};
	auto fnInit = [&stProbe, fnOpen]()
	{
		return OI::Net::Poll::GetInstance().StartListener(fnOpen, &stProbe);
	};
	const int32_t iRun = OI::Base::RunFramework(fnInit);
	return stProbe.Check(iRun);
}

class TestConnect::ClientConnectProbe : public OI::Net::SessionManager
{
	class ProbeSession : public OI::Net::NetSession
	{
	  public:
		explicit ProbeSession(ClientConnectProbe* pOwner)
		    : NetSession(pOwner)
		{
		}
		void OnDataIn() override
		{
			stInputBuffer.Clear();
		}
		void OnDataOut() override
		{
		}
	};
	std::atomic<int> m_iConnections{0};
	std::atomic<int> m_iFailures{0};
	std::atomic<bool> m_bFailureEmpty{false};
	std::optional<OI::Coro::TaskResult<int32_t>> m_stFailure;
	bool m_bReconnectInCallback;
	std::optional<OI::Coro::TaskResult<int32_t>> m_stRetry;
	OI::Net::Session* CloneSession() override
	{
		return new ProbeSession(this);
	}
	void OnAddSession(OI::Net::Session* pSession) override
	{
		if (++m_iConnections == 1 && m_bReconnectInCallback)
		{
			CloseSession(pSession->GetSessionID());
			DefaultInit("127.0.0.1", "0");
			m_stRetry.emplace(StartClient());
		}
	}
	void OnConnectFailed() override
	{
		++m_iFailures;
	}
	void OnDelSession(const OI::Net::Session*) override
	{
	}

  public:
	explicit ClientConnectProbe(const std::string& sPortLocal, bool bReconnect = false)
	    : m_bReconnectInCallback(bReconnect)
	{
		DefaultInit("127.0.0.1", sPortLocal);
	}
	int32_t InjectRegisterFailure()
	{
		return OI::Net::Poll::GetInstance().StartListener([](void* pArgument)
		{
			auto* pProbe = static_cast<ClientConnectProbe*>(pArgument);
			pProbe->bConnectPending = true;
			const uint64_t iGeneration = ++pProbe->iConnectGeneration;
			pProbe->m_stFailure.emplace(pProbe->StartClient());
			pProbe->CompleteConnect(INVALID_SOCKET_ID, iGeneration);
			pProbe->m_bFailureEmpty.store(pProbe->mSessionMap.empty());
			return int32_t{OI_OK};
		}, this);
	}
	OI::Coro::TaskResult<int32_t>& Failure()
	{
		return m_stFailure.value();
	}
	int Failures() const
	{
		return m_iFailures.load();
	}
	bool FailureEmpty() const
	{
		return m_bFailureEmpty.load();
	}
	OI::Coro::TaskResult<int32_t>& Retry()
	{
		return m_stRetry.value();
	}
	int Connections() const
	{
		return m_iConnections.load();
	}
};

OI::Coro::TaskResult<int32_t> TestConnect::AwaitClientConnect(ClientConnectProbe* pProbe)
{
	co_return co_await pProbe->StartClient();
}

OI::Coro::TaskResult<int> TestConnect::CheckClientConnect()
{
	static ClientConnectProbe stGood(HoldTest::IpcServerPort()), stRefused("0"), stRegisterFailure("0");
	int iBad = 0;
	const int32_t iInject = stRegisterFailure.InjectRegisterFailure();
	int32_t iFailure = OI_ERR_FAIL;
	if (iInject == OI_OK)
	{
		iFailure = co_await stRegisterFailure.Failure();
	}
	const bool bRegisterFailure = iInject == OI_OK && iFailure == OI_ERR_SOCKET && stRegisterFailure.FailureEmpty() &&
	                              stRegisterFailure.Connections() == 0 && stRegisterFailure.Failures() == 1;
	LOG_TRACE("hold connect register failure code=%d empty=%d added=%d failed=%d bad=%d", iFailure,
	    stRegisterFailure.FailureEmpty(), stRegisterFailure.Connections(), stRegisterFailure.Failures(), bRegisterFailure ? 0 : 1);
	if (!bRegisterFailure)
	{
		++iBad;
	}
	static ClientConnectProbe stEager(HoldTest::IpcServerPort()), stDelayedAwait(HoldTest::IpcServerPort());
	stEager.StartClient();
	auto stConnecting = stDelayedAwait.StartClient();
	const int64_t iDeadline = ::OI::Timer::SteadyMilliseconds() + ::OI::Timer::MS(::OI::Timer::Seconds(3)).iMilliseconds;
	while ((stEager.Connections() != 1 || stDelayedAwait.Connections() != 1) && ::OI::Timer::SteadyMilliseconds() < iDeadline)
	{
		co_await OI::Coro::yield(1);
	}
	if (stEager.Connections() != 1 || stDelayedAwait.Connections() != 1 || (co_await stConnecting) != OI_OK)
	{
		++iBad;
	}
	if ((co_await stConnecting) != OI_OK)
	{
		++iBad;
	}
	stEager.CloseAllSessions();
	stDelayedAwait.CloseAllSessions();
	if ((co_await stGood.StartClient()) != OI_OK || stGood.Connections() != 1)
	{
		++iBad;
	}
	if ((co_await stGood.StartClient()) != OI_OK || stGood.Connections() != 1)
	{
		++iBad;
	}
	if ((co_await stRefused.StartClient()) == OI_OK)
	{
		++iBad;
	}
	struct Result
	{
		std::atomic<bool> bDone{false};
		int iBad = 0;
		bool bReturned = false;
	};
	auto pResult = std::make_shared<Result>();
	OI::Net::Poll::GetInstance().PostOnLoop([](void* pArgument)
	{
		auto* pState = static_cast<Result*>(pArgument);
		auto fnCheckDeferred = [](void* pNestedLocal)
		{
			auto* pNested = static_cast<Result*>(pNestedLocal);
			if (!pNested->bReturned)
			{
				++pNested->iBad;
			}
			pNested->bDone = true;
		};
		OI::Net::Poll::GetInstance().PostOnLoop(fnCheckDeferred, pState);
		pState->bReturned = true;
	}, pResult.get());
	while (!pResult->bDone.load())
	{
		co_await OI::Coro::yield(1);
	}
	static ClientConnectProbe stAwait(HoldTest::IpcServerPort()), stAwaitRefused("0");
	std::vector<OI::Coro::TaskResult<int32_t>> vConnects;
	for (int iIndex = 0; iIndex < 32; ++iIndex)
	{
		vConnects.push_back(AwaitClientConnect(&stAwait));
	}
	for (const auto& stConnect : vConnects)
	{
		const int32_t iCode = co_await stConnect;
		if (iCode != OI_OK)
		{
			++iBad;
		}
	}
	if (stAwait.Connections() != 1 || (co_await stAwait.StartClient()) != OI_OK)
	{
		++iBad;
	}
	if ((co_await stAwaitRefused.StartClient()) == OI_OK)
	{
		++iBad;
	}
	static ClientConnectProbe stReentrant(HoldTest::IpcServerPort(), true);
	const bool bFirst = (co_await stReentrant.StartClient()) == OI_OK;
	const bool bRetry = (co_await stReentrant.Retry()) == OI_OK;
	const int iReentrantBad = (!bFirst || bRetry || stReentrant.Connections() != 1) ? 1 : 0;
	iBad += iReentrantBad;
	LOG_TRACE("hold reentrant connect first=%d retry=%d connections=%d bad=%d", bFirst, bRetry, stReentrant.Connections(), iReentrantBad);
	stAwait.CloseAllSessions();
	stGood.CloseAllSessions();
	iBad += pResult->iBad;
	LOG_TRACE("hold coroutine connect bad=%d", iBad);
	co_return iBad;
}

// 协程建连、拒绝，以及 32 个等待者共用一条连接。回调里再次 StartClient 时，新一代收不到旧连接的成功。
OI::Coro::TaskResult<int> TestConnect::Run()
{
	co_return co_await CheckClientConnect();
}
