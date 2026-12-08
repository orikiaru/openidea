#include "oi_module_components.h"
#include <stdio.h>
#include <cstring>
#include <thread>
#include <uv.h>
#include "oi_channel.h"
#include "oi_poll.h"
#include "oi_socket.h"
#include "oi_udp_channel.h"
#include "oi_net.h"
#include "oi_base.h"
#include "ipcclient.h"
#include "test_hold.h"
#include "test_log.h"
#include "test_connect.h"
#include "oi_rpc_session_manager.h"
#include "oi_timer_manager.h"
#include "test_timer.h"
#include "test_rpc_pending.h"

#ifdef _SINGLE_THREAD_
class PollWrongThreadProbe : public ::OI::Net::Channel
{
  public:
	explicit PollWrongThreadProbe(net_socket_t iDescriptor)
	    : Channel(::OI::Net::NetSocket(), nullptr)
	{
		stSocket.Attach(iDescriptor);
	}
	void DataIn() override
	{
	}
	void DataOut() override
	{
	}
	bool TryClose() override
	{
		return false;
	}
};
#endif

static int32_t CheckPollWrongThread()
{
#ifdef _SINGLE_THREAD_
	::OI::Net::NetAddr stAddress;
	if (!stAddress.Init("127.0.0.1", "0"))
	{
		return OI_ERR_FAIL;
	}
	const net_socket_t iDescriptor = stAddress.CreateUdp(true);
	if (iDescriptor == INVALID_SOCKET_ID)
	{
		return OI_ERR_SOCKET;
	}
	auto* pProbe = new PollWrongThreadProbe(iDescriptor);
	if (NetOs_BindDatagram(iDescriptor, stAddress.NetAttrPtr(), stAddress.NetAttrLen()) != 0 ||
	    ::OI::Net::Poll::GetInstance().IOEventRegister(pProbe, true, false) != OI_OK)
	{
		delete pProbe;
		return OI_ERR_FAIL;
	}
	std::fprintf(stderr, "poll wrong thread probe registered=1\n");
	std::fflush(stderr);
	std::thread stForeign([pProbe]()
	{
		delete pProbe;
	});
	stForeign.join();
	std::fprintf(stderr, "poll wrong thread probe unexpectedly survived\n");
	return OI_ERR_FAIL;
#else
	std::printf("poll wrong thread probe mt skipped=1\n");
	return OI_OK;
#endif
}

class PollUdpCloseProbe : public ::OI::Rpc::ProtoSessionManager
{
  public:
	int32_t Pause()
	{
		return ::OI::Net::Poll::GetInstance().StartListener([](void* pArgument) -> int32_t
		{
			auto* pProbe = static_cast<PollUdpCloseProbe*>(pArgument);
			if (!pProbe->pUdpChannel || pProbe->pUdpChannel->iEventMask == 0)
			{
				return OI_ERR_FAIL;
			}
			::OI::Net::Poll::GetInstance().PauseEvents(pProbe->pUdpChannel, 60000);
			return pProbe->pUdpChannel->iEventMask == 0 ? OI_OK : OI_ERR_FAIL;
		}, this);
	}
};

static int32_t CheckPollUdpClose()
{
	static PollUdpCloseProbe stManager;
	stManager.DefaultInit("127.0.0.1", "0", ::OI::Net::SESSION_TYPE_UDP);
	const int32_t iStart = stManager.StartServer();
	const uint16_t iPort = stManager.LocalPort();
	if (iStart != OI_OK || iPort == 0)
	{
		std::fprintf(stderr, "poll udp close setup start=%d port=%u\n", iStart, (unsigned)iPort);
		return OI_ERR_FAIL;
	}
	const int32_t iPause = stManager.Pause();
	const int32_t iClose = ::OI::Net::Poll::GetInstance().StopAndJoin();
	std::printf("poll udp close bound=1 paused=%d loop=%d\n", iPause == OI_OK ? 1 : 0, iClose);
	std::fflush(stdout);
	if (iPause == OI_OK && iClose == 0)
	{
		return OI_OK;
	}
	return OI_ERR_FAIL;
}

static int32_t CheckPollLoopBusy()
{
	// 留一个不属于 watch 的活跃句柄，loop 关闭必须失败，且状态要能传回调用方。
	const int32_t iArmed = ::OI::Net::Poll::GetInstance().StartListener([](void*) -> int32_t
	{
		auto* pTimer = new uv_timer_t();
		if (uv_timer_init(::OI::Net::Poll::GetInstance().Loop(), pTimer) != 0)
		{
			delete pTimer;
			return OI_ERR_FAIL;
		}
		auto fnIdleTimer = [](uv_timer_t*)
		{
		};
		if (uv_timer_start(pTimer, fnIdleTimer, 60000, 60000) != 0)
		{
			return OI_ERR_FAIL;
		}
		return OI_OK;
	}, nullptr);
	if (iArmed != OI_OK)
	{
		std::fprintf(stderr, "poll loop busy arm=%d\n", iArmed);
		return OI_ERR_FAIL;
	}
	const int32_t iClose = ::OI::Net::Poll::GetInstance().StopAndJoin();
	const bool bBusy = iClose != 0;
	std::printf("poll loop busy code=%d bad=%d\n", iClose, bBusy ? 0 : 1);
	std::fflush(stdout);
	return bBusy ? OI_OK : OI_ERR_FAIL;
}

static int32_t CheckRpcCloseBatch()
{
	return ::OI::Net::Poll::GetInstance().StartListener([](void*) -> int32_t
	{
		int iCounts[2] = {0, 0};
		for (int iMode = 0; iMode < 2; ++iMode)
		{
			::OI::Rpc::ProtoSessionManager stManager;
			::OI::Rpc::ProtoSession stSession(&stManager);
			stSession.SetSessionID(1);
			auto fnCloseFirstSession = [pSession = &stSession, pCount = &iCounts[iMode], iMode](::OI::Base::BytesStream&, ::OI::Rpc::RpcDelivery&&)
			{
				++*pCount;
				if (iMode == 0)
				{
					pSession->ActiveClose();
				}
			};
			stManager.BindRpcHandler(999999, std::move(fnCloseFirstSession));
			::OI::Base::BytesStream stBody;
			stBody << uint64_t(0);
			auto stFrame = ::OI::Rpc::EncodePbFrame(999999, stBody);
			::OI::Base::Bytes stBatch;
			stBatch.Append(stFrame.GetMutableBuff());
			stBatch.Append(stFrame.GetMutableBuff());
			stSession.SwapInBuff(stBatch);
		}
		const bool bPassed = iCounts[0] == 1 && iCounts[1] == 2;
		std::printf("rpc close batch closed=%d open=%d bad=%d\n", iCounts[0], iCounts[1], bPassed ? 0 : 1);
		std::fflush(stdout);
		return bPassed ? OI_OK : OI_ERR_FAIL;
	}, nullptr);
}

int main(int iArgumentCount, char* vArguments[])
{
	const char* pConfigPath = "../config/ipcclient.toml";
	int32_t iCode = ::OI::Base::ParseConfigArgument(iArgumentCount, vArguments, pConfigPath);
	if (iCode != OI_OK)
	{
		return iCode;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--thread-mode") == 0)
	{
#ifdef _SINGLE_THREAD_
		const char* pMode = "thread_mode=st";
#else
		const char* pMode = "thread_mode=mt";
#endif
		if (std::puts(pMode) == EOF || std::fflush(stdout) == EOF)
		{
			return OI_ERR_FAIL;
		}
		return 0;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--test-hooks") == 0)
	{
#ifdef OI_ENABLE_BLOCKING_WAKE_TRACE
		constexpr int iEnabled = 1;
#else
		constexpr int iEnabled = 0;
#endif
		if (std::printf("blocking_wake_trace=%d\n", iEnabled) < 0 || std::fflush(stdout) == EOF)
		{
			return OI_ERR_FAIL;
		}
		return 40 + iEnabled;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--timer-before-init") == 0)
	{
		bool bCalled = false;
		const int32_t iStatus = ::OI::Timer::BaseTimerManager::GetInstance().AddTimer([&bCalled]()
		{
			bCalled = true;
		}, 1);
		const bool bPassed = iStatus != OI_OK && !bCalled;
		std::printf("timer before init code=%d called=%d bad=%d\n", iStatus, bCalled ? 1 : 0, bPassed ? 0 : 1);
		std::fflush(stdout);
		return bPassed ? 0 : 1;
	}
	iCode = ::OI::Base::StartFramework(pConfigPath);
	if (iCode != OI_OK)
	{
		fprintf(stderr, "StartFramework failed: code=%d\n", iCode);
		return iCode;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--regression-ready") == 0)
	{
		std::fprintf(stderr, "ipcclient framework ready\n");
		std::fflush(stderr);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--test-log-output") == 0)
	{
		return ::OI::Base::RunFramework(TestLog::WriteLevelSample);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--test-log-backpressure") == 0)
	{
		return ::OI::Base::RunFramework(TestLog::CheckLocalBackpressure);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--tcp-session-shutdown") == 0)
	{
		return TestConnect::CheckShutdown(false);
	}
	if (iArgumentCount == 3 && std::strcmp(vArguments[1], "--rpc-pending-shutdown") == 0)
	{
		return TestRpcPending::CheckShutdown(vArguments[2]);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--tcp-session-shutdown-init-failure") == 0)
	{
		return TestConnect::CheckShutdown(true);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--poll-udp-close") == 0)
	{
		return CheckPollUdpClose();
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--rpc-close-batch") == 0)
	{
		iCode = CheckRpcCloseBatch();
		::OI::Base::StopFramework();
		return iCode;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--timer-shutdown") == 0)
	{
		return TestTimer::CheckShutdown(false);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--timer-shutdown-init-failure") == 0)
	{
		return TestTimer::CheckShutdown(true);
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--timer-backlog") == 0)
	{
		iCode = TestTimer::CheckBacklog();
		::OI::Base::StopFramework();
		return iCode;
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--poll-loop-busy") == 0)
	{
		return CheckPollLoopBusy();
	}
	if (iArgumentCount == 2 && std::strcmp(vArguments[1], "--poll-wrong-thread") == 0)
	{
		iCode = CheckPollWrongThread();
		::OI::Base::StopFramework();
		return iCode;
	}
	return ::OI::Base::RunFramework([]() -> int32_t
	{
		int32_t iStatus = ::OI::Log::Init();
		if (iStatus != OI_OK)
		{
			fprintf(stderr, "Log Init failed: code=%d\n", iStatus);
			return iStatus;
		}
		iStatus = IpcClient::GetInstance().Init();
		if (iStatus != OI_OK)
		{
			fprintf(stderr, "IpcClient Init failed: code=%d\n", iStatus);
			return iStatus;
		}
		if (TestHold::GetInstance().RunsWithoutIpc())
		{
			TestHold::GetInstance().Start(INVALID_SID);
		}
		else
		{
			IpcClient::GetInstance().StartClient();
		}
		return ModuleComponents::Start();
	});
}
