#pragma once
#include "oi_bytes.h"
#include "oi_header.h"
#include "oi_lock.h"
#include "oi_singleton.h"
#include <ctime>
#include <deque>
#include <fstream>
#include <thread>

namespace OI::Log
{
// 框架启动时配置，停止业务线程后排空。文件只由本进程的写线程使用。
// Configure during framework startup and drain after application threads stop. Only this process's writer accesses the file.
class LogOutput
{
	DECLARE_SINGLETON(LogOutput)
	LogOutput() = default;
	struct Entry
	{
		LOG_LEVEL iLevel;
		time_t iTimestamp;
		Base::Bytes stLine;
	};
	LOG_LEVEL m_iMinLevel = LOG_DEBUG;
	bool m_bConfigured = false;
	bool m_bLocal = false;
	std::string m_sTitle;
	std::string m_sPath;
	std::ofstream m_stFile;
	Thread::NativeMutex m_stLock;
	Thread::NativeMutexCond m_stReady;
	std::deque<Entry> m_vQueue;
	std::thread m_stWorker;
	size_t m_iLimit = 64 * 1024 * 1024;
	size_t m_iPending = 0;
	bool m_bStopping = false;
	int32_t m_iStatus = OI_OK;
	void Run();

  public:
	~LogOutput();
	int32_t Configure();
	int32_t Stop();
	int32_t Append(LOG_LEVEL iLevel, Base::Bytes&& stLine);
	bool Enabled(int iLevel) const noexcept
	{
		return iLevel >= m_iMinLevel;
	}
	bool IsLocal() const noexcept
	{
		return m_bLocal;
	}
	const std::string& Title() const noexcept
	{
		return m_sTitle;
	}
};
}
