#pragma once
#include "oi_mysql.h"
#include "oi_lock.h"
#include <fstream>
#include <memory>

#ifdef OI_ENABLE_MYSQL
// 一次真库验收的逐语句记录，仅在夹具拥有的临时数据库上开启。
class TestDbScript
{
	OI::Thread::NativeMutex m_stMutex;
	std::ofstream m_stFile;

  public:
	explicit TestDbScript(const char* pPath);
	void Append(const std::string& sRecord);
	static std::shared_ptr<OI::Db::Driver> Driver(const OI::Mysql::Config& stConfig, const std::shared_ptr<TestDbScript>& pTrace, bool bReplay);
};
#endif
