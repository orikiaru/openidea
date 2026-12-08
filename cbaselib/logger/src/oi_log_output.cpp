#include "oi_log_output.h"
#include "oi_config.h"
#include "oi_file.h"
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <system_error>

namespace OI::Log
{
namespace
{
constexpr std::array<const char*, LOG_LEVEL_COUNT> vLevels{"debug", "info", "warning", "error"};
}

int32_t LogOutput::Configure()
{
	if (m_bConfigured)
	{
		return OI_OK;
	}
	const auto& stConfig = Base::Config::GlobalConfig();
	std::string sMode = "remote";
	std::string sLevel = "debug";
	if ((stConfig.Contains("Log.mode") && !stConfig.GetAs("Log.mode", sMode)) ||
	    (sMode != "local" && sMode != "remote"))
	{
		std::fprintf(stderr, "invalid Log.mode (expected local or remote)\n");
		return OI_ERR_INVALID_ARGUMENT;
	}
	if (stConfig.Contains("Log.min_level") && !stConfig.GetAs("Log.min_level", sLevel))
	{
		std::fprintf(stderr, "invalid Log.min_level (expected a level name)\n");
		return OI_ERR_INVALID_ARGUMENT;
	}
	for (auto& iChar : sLevel)
	{
		if (iChar >= 'A' && iChar <= 'Z')
		{
			iChar = static_cast<char>(iChar - 'A' + 'a');
		}
	}
	if (sLevel == "trace")
	{
		sLevel = "debug";
	}
	const auto it = std::find(vLevels.begin(), vLevels.end(), sLevel);
	if (it == vLevels.end())
	{
		std::fprintf(stderr, "invalid Log.min_level (expected debug, info, warning or error)\n");
		return OI_ERR_INVALID_ARGUMENT;
	}
	m_iMinLevel = static_cast<LOG_LEVEL>(it - vLevels.begin());
	if (sMode == "local" || stConfig.Contains("LogClient") || stConfig.Contains("LogServer"))
	{
		std::string sName = "UnKnownService";
		int iId = 1;
		stConfig.GetAs("Service.name", sName);
		stConfig.GetAs("Service.id", iId);
		m_sTitle = sName + "-" + std::to_string(iId) + ":";
	}
	if (sMode == "local")
	{
		std::string sDirectory = ".";
		if ((stConfig.Contains("Log.root_path") && !stConfig.GetAs("Log.root_path", sDirectory)) || sDirectory.empty() ||
		    (stConfig.Contains("Log.max_pending_bytes") && !stConfig.GetAs("Log.max_pending_bytes", m_iLimit)) || !m_iLimit)
		{
			std::fprintf(stderr, "invalid Log.root_path or Log.max_pending_bytes\n");
			return OI_ERR_INVALID_ARGUMENT;
		}
		if (File::MakeDirs(sDirectory) != OI_OK)
		{
			return OI_ERR_FAIL;
		}
		m_sPath = sDirectory + "/local.log.txt";
		m_stFile.open(m_sPath, std::ios::binary | std::ios::app);
		if (!m_stFile)
		{
			std::fprintf(stderr, "local log open failed path=%s errno=%d\n", m_sPath.c_str(), errno);
			return OI_ERR_FAIL;
		}
		m_bStopping = false;
		m_iStatus = OI_OK;
		try
		{
			m_stWorker = std::thread(&LogOutput::Run, this);
		}
		catch (const std::system_error& stError)
		{
			std::fprintf(stderr, "local log worker failed: %s\n", stError.what());
			m_stFile.close();
			return OI_ERR_FAIL;
		}
	}
	m_bLocal = sMode == "local";
	m_bConfigured = true;
	return OI_OK;
}

int32_t LogOutput::Append(LOG_LEVEL iLevel, Base::Bytes&& stLine)
{
	if (iLevel < LOG_DEBUG || iLevel >= LOG_LEVEL_COUNT)
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	const size_t iCharge = sizeof(Entry) + stLine.Size();
	Thread::NativeMutexGuard stGuard(m_stLock);
	if (m_iStatus != OI_OK)
	{
		return m_iStatus;
	}
	if (!m_bLocal || m_bStopping)
	{
		return OI_ERR_CONNECT;
	}
	if (iCharge > m_iLimit - m_iPending)
	{
		return OI_ERR_BUSY;
	}
	m_vQueue.emplace_back(iLevel, std::time(nullptr), std::move(stLine));
	m_iPending += iCharge;
	if (m_vQueue.size() == 1)
	{
		m_stReady.Signal();
	}
	return OI_OK;
}

void LogOutput::Run()
{
	std::deque<Entry> vBatch;
	for (;;)
	{
		{
			Thread::NativeMutexGuard stGuard(m_stLock);
			while (m_vQueue.empty() && !m_bStopping)
			{
				m_stReady.Wait(m_stLock);
			}
			if (m_vQueue.empty())
			{
				break;
			}
			m_vQueue.swap(vBatch);
		}
		size_t iWritten = 0;
		for (const auto& stEntry : vBatch)
		{
			tm stTime{};
			localtime_r(&stEntry.iTimestamp, &stTime);
			char vTime[32]{};
			std::strftime(vTime, sizeof(vTime), "%Y-%m-%d %H:%M:%S", &stTime);
			m_stFile << vTime << " [" << vLevels[stEntry.iLevel] << "] ";
			m_stFile.write(stEntry.stLine.Data(), static_cast<std::streamsize>(stEntry.stLine.Size()));
			iWritten += sizeof(Entry) + stEntry.stLine.Size();
		}
		m_stFile.flush();
		vBatch.clear();
		if (!m_stFile)
		{
			const int iError = errno;
			{
				Thread::NativeMutexGuard stGuard(m_stLock);
				m_iStatus = OI_ERR_FAIL;
				m_vQueue.clear();
				m_iPending = 0;
			}
			std::fprintf(stderr, "local log write failed path=%s errno=%d\n", m_sPath.c_str(), iError);
			break;
		}
		Thread::NativeMutexGuard stGuard(m_stLock);
		m_iPending -= iWritten;
	}
}

int32_t LogOutput::Stop()
{
	if (m_stWorker.joinable())
	{
		{
			Thread::NativeMutexGuard stGuard(m_stLock);
			m_bStopping = true;
			m_stReady.Signal();
		}
		m_stWorker.join();
		m_stFile.close();
		Thread::NativeMutexGuard stGuard(m_stLock);
		if (!m_stFile && m_iStatus == OI_OK)
		{
			std::fprintf(stderr, "local log close failed path=%s errno=%d\n", m_sPath.c_str(), errno);
			m_iStatus = OI_ERR_FAIL;
		}
	}
	return m_iStatus;
}

LogOutput::~LogOutput()
{
	Stop();
}
}
