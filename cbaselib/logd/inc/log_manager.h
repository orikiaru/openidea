#pragma once
#include <map>
#include <deque>
#include "oi_base.h"
#include "oi_singleton.h"

class LogFileInstance;
class LogServerSession;

class LogManager : public ::OI::Timer::BaseTimer
{
	DECLARE_SINGLETON(LogManager)
	LogManager() = default;
	// 日志前缀示例：12:09:08 service_type-service_id:
	// Sample log prefix: 12:09:08 service_type-service_id:
	enum
	{
		LOG_TITLE_BUFF_SIZE = 128,
	};
	//上一次创建log文件的时间戳,跨天重新建立
	// Last log file creation time. Open a new file when the date changes.
	struct tm m_stLastCalendarTime;
	time_t m_iLastTimestamp;

	::OI::Thread::Mutex m_stTitleLocker;
	std::string m_sLogTitle;

	//日志lv对应的文件和缓存包装
	// Per-severity file and buffer wrapper.
	typedef std::map<LOG_LEVEL, LogFileInstance*> LogFileMap;
	LogFileMap m_mLogFileMap;
	::OI::Thread::Mutex m_stBacklogLocker;
	::OI::Thread::MutexCond m_stBacklogCondition;
	size_t m_iMaxPendingBytes = 64 * 1024 * 1024;
	size_t m_iPendingBytes = 0;
	size_t m_iPeakPendingBytes = 0;
	size_t m_iPauseCount = 0;
	struct WaitingLog
	{
		LogServerSession* pSession;
		size_t iBytes;
	};
	std::deque<WaitingLog> m_vWaitingSessions;
	LogServerSession* m_pResumingSession = nullptr;
	bool m_bResumePosted = false;
	bool m_bStopping = false;

	std::string m_sLogRootPath;

  public:
	~LogManager()
	{
	}
	int32_t Init();
	// StartWork 返回后调用。join 各级写线程，返回时日志都已落盘。
	// Call after StartWork returns. Join the writers for all severity levels and wait for the log records to reach disk.
	void Stop();

	// 满时不消费正文；网络会话登记恢复，本地调用返回 OI_ERR_BUSY。
	// Leave the body unconsumed when full. Network sessions register for resumption and local calls return OI_ERR_BUSY.
	int32_t WriteLog(LOG_LEVEL iLevel, const char* pText, size_t iLength,
	    LogServerSession* pSession = nullptr);
	// poll 单次解析达到预算，保留下一帧并排到等待队列尾部。
	// On reaching the per-poll parsing budget, retain the next frame and move to the back of the wait queue.
	int32_t DeferWrite(LogServerSession* pSession, size_t iLength);

  private:
	friend class LogFileInstance;
	void CompleteWrite(size_t iBytes);
	void QueueWaiter(LogServerSession* pSession, size_t iBytes);
	void ScheduleResume();
	static void ResumeOnLoop(void* pArgument);
	void ResumeWaiting(bool bShutdown);
	int32_t StartLogInstanceWork();
	static time_t ReadLogTime(tm& stCalendarTime);
	std::string LogFilePath(LOG_LEVEL iLevel) const;
	void OnCrossDay();
	bool OnTimer() override;
	std::string GetLogTitle();
};
