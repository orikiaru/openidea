#include "test_log.h"
#include "oi_config.h"
#include "oi_log.h"
#include "oi_log_client.h"
#include "test_board.h"
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <stdexcept>
#include <string>
#include <vector>

static_assert(LOG_TRACE == LOG_DEBUG);

namespace
{
struct StreamValue
{
	int& iFormats;
};

std::ostream& operator<<(std::ostream& stOutput, const StreamValue& stValue)
{
	++stValue.iFormats;
	return stOutput << "custom";
}

std::ostream& ThrowDuringLog(std::ostream&)
{
	throw std::runtime_error("test log insertion failed");
}
}

TestLog::TestLog()
    : m_bEnabled(false), m_iTaskCount(8), m_iLineBytes(64 * 1024), m_iTargetBytes(1024LL * 1024 * 1024),
      m_iDrainSeconds(15), m_iSent(0)
{
}

int32_t TestLog::CheckLocalBackpressure()
{
	const std::string sBlock(2 * 1024 * 1024, 'X');
	const int32_t iFirst = LOG_WARNING("test-log-first %s", sBlock.c_str());
	const int32_t iSecond = LOG_WARNING("test-log-second " << sBlock);
	const int32_t iFiltered = LOG_INFO("test-log-filtered %s", sBlock.c_str());
	std::printf("log pressure first=%d second=%d filtered=%d\n", iFirst, iSecond, iFiltered);
	std::fflush(stdout);
	if (iFirst != OI_OK || iSecond != OI_ERR_BUSY || iFiltered != OI_OK)
	{
		return OI_ERR_FAIL;
	}
	return OI_OK;
}

int32_t TestLog::WriteLevelSample()
{
	std::string sMode = "remote";
	OI::Base::Config::GlobalConfig().GetAs("Log.mode", sMode);
	if (sMode == "remote" && LOG_WARNING("test-log-before-init") != OI_ERR_CONNECT)
	{
		return OI_ERR_FAIL;
	}
	const int32_t iInit = OI::Log::Init();
	if (iInit != OI_OK)
	{
		return iInit;
	}
	if (sMode == "remote")
	{
		OI::Log::InitLocal([](LOG_LEVEL, const char*, size_t) -> int32_t
		{
			return OI_ERR_BUSY;
		});
		const int32_t iOverride = LOG_WARNING("test-log-override");
		OI::Log::InitLocal(nullptr);
		if (iOverride != OI_ERR_BUSY || LOG_WARNING("test-log-restored") != OI_OK)
		{
			return OI_ERR_FAIL;
		}
	}
	for (int iIndex = LOG_DEBUG; iIndex < LOG_LEVEL_COUNT; ++iIndex)
	{
		const int32_t iCode = OI::Log::Log(static_cast<LOG_LEVEL>(iIndex), "test-log-level %d", iIndex);
		if (iCode != OI_OK)
		{
			return iCode;
		}
	}
	const int32_t iAlias = LOG_TRACE("test-log-level alias");
	const std::string sRaw = "test-log-level raw-info\n";
	const int32_t iRaw = OI::Log::LogClient::GetInstance().SendLog(LOG_INFO, sRaw.data(), sRaw.size());
	if (iAlias != OI_OK || iRaw != OI_OK)
	{
		return OI_ERR_FAIL;
	}
	int iFormats = 0;
	LOG_DEBUG("test-log-stream debug " << StreamValue{iFormats});
	std::ostringstream stSource;
	stSource << "source-" << 23;
	const auto iStream = LOG_WARNING("test-log-stream " << std::hex << std::setfill('0') << std::setw(4) << 42 << "/"
	                                                    << stSource << "/" << StreamValue{iFormats} << std::endl);
	const char* pLiteral = "test-log-percent 100% %% %s";
	const auto iLiteral = LOG_WARNING(pLiteral);
	std::ostringstream stMessage;
	stMessage << "test-log-source " << 17;
	const auto iMessage = LOG_WARNING(stMessage);
	const auto iFormatted = LOG_WARNING("test-log-printf %s %d %%", "value", 17);
	if (iStream != OI_OK || iLiteral != OI_OK || iMessage != OI_OK || iFormatted != OI_OK)
	{
		return OI_ERR_FAIL;
	}
	LOG_ERROR("test-log-bytes " << std::string_view("a\0b", 3));
	try
	{
		LOG_ERROR("test-log-abandoned" << ThrowDuringLog);
	}
	catch (const std::runtime_error&)
	{
	}
	std::printf("log stream formats=%d\n", iFormats);
	const std::string sBarrier(8192, 'B');
	const int32_t iBarrier = LOG_ERROR("test-log-barrier %s", sBarrier.c_str());
	if (iBarrier != OI_OK)
	{
		return iBarrier;
	}
	std::puts("log level sample accepted");
	std::fflush(stdout);
	return OI_OK;
}

void TestLog::Load()
{
	TryGetConfig("Test.log", m_bEnabled);
	TryGetConfig("TestLog.tasks", m_iTaskCount);
	TryGetConfig("TestLog.line", m_iLineBytes);
	TryGetConfig("TestLog.bytes", m_iTargetBytes);
	TryGetConfig("TestLog.drain_sec", m_iDrainSeconds);
}

void TestLog::Start()
{
	if (!m_bEnabled || m_iTaskCount <= 0 || m_iLineBytes <= 0 || m_iTargetBytes <= 0)
	{
		return;
	}
	m_stStart = std::chrono::steady_clock::now();
	TestBoard::GetInstance().Arm();
	OI::Coro::StartTask([]()
	{
		return TestLog::GetInstance().Run();
	});
}

OI::Coro::Task TestLog::Run()
{
	const char* pRotationGate = std::getenv("OI_TEST_LOG_ROTATION_GATE");
	if (pRotationGate)
	{
		std::string sGate(pRotationGate);
		int32_t iBad = 0;
		for (int iPhase = 0; iPhase < 4; ++iPhase)
		{
			for (;;)
			{
				fflush(stdout);
				FILE* pGate = fopen((sGate + "." + std::to_string(iPhase)).c_str(), "rb");
				if (pGate)
				{
					fclose(pGate);
					break;
				}
				co_await OI::Coro::yield(10);
			}
			for (int iSequence = 0; iSequence < 10; ++iSequence)
			{
				int32_t iCode = ::OI::Log::Log(LOG_INFO, "log-rotation phase=%d seq=%d", iPhase, iSequence);
				if (iCode != OI_OK)
				{
					++iBad;
				}
			}
			printf("log-rotation phase=%d bad=%d\n", iPhase, iBad);
			fflush(stdout);
		}
		for (;;)
		{
			FILE* pGate = fopen((sGate + ".done").c_str(), "rb");
			if (pGate)
			{
				fclose(pGate);
				break;
			}
			co_await OI::Coro::yield(10);
		}
		TestBoard::GetInstance().Done(iBad);
		co_return;
	}
	const char* pContractGate = std::getenv("OI_TEST_LOG_CONTRACT_GATE");
	if (pContractGate)
	{
		std::string sGate(pContractGate);
		for (;;)
		{
			fflush(stdout);
			FILE* pGate = fopen((sGate + ".disconnected").c_str(), "rb");
			if (pGate)
			{
				fclose(pGate);
				break;
			}
			co_await OI::Coro::yield(10);
		}
		int iBusySequence = -1;
		for (int iSequence = 0; iSequence < 10000; ++iSequence)
		{
			int32_t iReturnCode = ::OI::Log::Log(LOG_INFO, "log-contract seq=%d", iSequence);
			printf("log-contract result seq=%d code=%d\n", iSequence, iReturnCode);
			if (iReturnCode != OI_OK)
			{
				iBusySequence = iSequence;
				break;
			}
		}
		printf("log-contract pending complete busy=%d\n", iBusySequence);
		fflush(stdout);
		for (;;)
		{
			fflush(stdout);
			FILE* pGate = fopen((sGate + ".connected").c_str(), "rb");
			if (pGate)
			{
				fclose(pGate);
				break;
			}
			co_await OI::Coro::yield(10);
		}
		int32_t iReturnCode = OI_ERR_BUSY;
		for (int iAttempt = 0; iAttempt < 1000 && iReturnCode == OI_ERR_BUSY; ++iAttempt)
		{
			iReturnCode = ::OI::Log::Log(LOG_INFO, "log-contract final");
			printf("log-contract final code=%d\n", iReturnCode);
			if (iReturnCode == OI_ERR_BUSY)
			{
				co_await OI::Coro::yield(10);
			}
		}
		fflush(stdout);
		for (;;)
		{
			FILE* pGate = fopen((sGate + ".drained").c_str(), "rb");
			if (pGate)
			{
				fclose(pGate);
				break;
			}
			co_await OI::Coro::yield(10);
		}
		TestBoard::GetInstance().Done(iBusySequence < 0 || iReturnCode != OI_OK ? 1 : 0);
		co_return;
	}
	std::vector<OI::Coro::Task> vPumps;
	for (int iIndexLocal = 0; iIndexLocal < m_iTaskCount; ++iIndexLocal)
	{
		vPumps.push_back(Pump());
	}
	co_await OI::Coro::WhenAll(std::move(vPumps));
	long long iMillisecondsLocal = std::chrono::duration_cast<std::chrono::milliseconds>(
	    std::chrono::steady_clock::now() - m_stStart)
	                                   .count();
	if (iMillisecondsLocal < 1)
	{
		iMillisecondsLocal = 1;
	}
	long long iSentLocal = m_iSent.load();
	LOG_TRACE("log tasks=%d sent=%lld ms=%lld enqueue_rate=%lldMB/s",
	    m_iTaskCount, iSentLocal, iMillisecondsLocal, iSentLocal / iMillisecondsLocal * 1000 / (1024 * 1024));
	fflush(stdout);
	if (m_iDrainSeconds > 0)
	{
		// 单线程只有这一条线程。sleep 会把 poll 冻住，套接字里的日志发不出去。
		co_await OI::Coro::yield(m_iDrainSeconds * 1000);
	}
	TestBoard::GetInstance().Done(0);
}

OI::Coro::Task TestLog::Pump()
{
	std::vector<char> vPayload((size_t)m_iLineBytes, 'L');
	if (!vPayload.empty())
	{
		vPayload.back() = '\n';
	}
	for (;;)
	{
		int64_t iPrevious = m_iSent.fetch_add(m_iLineBytes);
		if (iPrevious >= m_iTargetBytes)
		{
			// 结束探测也要归还额度，不能把未发送的占位计入成功字节数。
			m_iSent.fetch_sub(m_iLineBytes);
			break;
		}
		if (::OI::Log::LogClient::GetInstance().SendLog(LOG_INFO, vPayload.data(), vPayload.size()) != OI_OK)
		{
			m_iSent.fetch_sub(m_iLineBytes);
		}
		// 同一协程复用 payload；每条后让出，让 poll 排空缓冲并给其他业务运行机会。
		co_await OI::Coro::yield(0);
	}
}
