#pragma once
#include "oi_coro.h"
#include "oi_mysql.h"
#include "test_db_script.h"
#include "oi_singleton.h"
#include "oi_rpcdata_dbsample.h"
#include <string>

class TestDb
{
	DECLARE_SINGLETON(TestDb)
	TestDb() = default;
	bool m_bEnabled = false;
	std::string m_sWakeCase;
	OI::Coro::Task Run();
	static OI::Coro::TaskResult<int32_t> RunWakeBenchmark(bool bBlockingOnly);
	// 不连库：字段表、按成员指针取列、PB 往返和固定小端字节、JSON。
	int32_t CheckRowMapping();
	int32_t CheckCellPredicates();
	// 真表：生成语句建表、写入、按主键读改删、upsert，NULL 和坏值不改对象。
	OI::Coro::TaskResult<int32_t> CheckMysqlRows(OI::Db::Client& stMysql, const std::string& sBaseTable, const std::string& sDatabase);
	OI::Coro::TaskResult<int32_t> CheckQueryFixture(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckQueryOperators(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::string& sTable, const std::vector<OI::RpcData::DbSample>& vSeed);
	OI::Coro::TaskResult<int32_t> CheckQueryMapping(OI::Db::Client& stMysql);
	OI::Coro::TaskResult<int32_t> CheckNullable(OI::Db::Client& stMysql);
	OI::Coro::TaskResult<int32_t> CheckSelectExpressions(OI::Db::Client& stMysql, const std::string& sTable, const std::string& sPeers);
	OI::Coro::TaskResult<int32_t> CheckQueryFailures(OI::Db::Client& stMysql, const std::string& sTable, const std::vector<OI::RpcData::DbSample>& vSeed);
	OI::Coro::TaskResult<int32_t> CheckQueryRelations(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::string& sTable, const std::string& sPeers);
	OI::Coro::TaskResult<int32_t> CheckJoinedFilters(OI::Db::Client& stMysql, const std::string& sTable, const std::string& sPeers);
	OI::Coro::TaskResult<int32_t> CheckGroupFilters(OI::Db::Client& stMysql, const std::string& sPeers);
	OI::Coro::TaskResult<int32_t> CheckVersionedUpdate(OI::Db::Client& stMysql, OI::Db::Client& stObserver, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckExplicitTransaction(OI::Db::Client& stMysql, OI::Db::Client& stObserver, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckSqlExport(OI::Db::Client& stMysql, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckQueryWrites(OI::Db::Client& stMysql, OI::Db::Client& stOther, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckQueryDeadlock(OI::Db::Client& stMysql, OI::Db::Client& stOther, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckDefaultTable(OI::Db::Client& stMysql, const std::string& sExplicitTable);
	OI::Coro::TaskResult<int32_t> CheckQuery(OI::Db::Client& stMysql, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckBatchRead(OI::Db::Client& stMysql, const std::string& sTable, const std::vector<OI::RpcData::DbSample>& vExpected);
	OI::Coro::TaskResult<int32_t> CheckBatchCrud(OI::Db::Client& stMysql, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> CheckColumnTypes(OI::Db::Client& stMysql, const std::string& sTable);
	OI::Coro::TaskResult<int32_t> ReadRequiredId(OI::Db::Client& stMysql, std::string sSql, uint32_t& iId);
#ifdef OI_ENABLE_MYSQL
	std::shared_ptr<TestDbScript> m_pScriptTrace;
	bool m_bScriptReplay = false;
	OI::Coro::TaskResult<int32_t> CheckAffectedRows(OI::Db::Client& stMysql, OI::Db::Client& stObserver, const std::string& sQuotedTable);
	OI::Coro::TaskResult<int32_t> CheckNativeFloat(OI::Db::Client& stMysql, const std::string& sQuotedTable);
	OI::Coro::TaskResult<int32_t> CheckDbErrors(OI::Db::Client& stMysql, const OI::Mysql::Config& stConfig);
#endif
	void Expect(int32_t& iBad, bool bOk, const char* pLabel);
	::OI::RpcData::DbSample MakeFullRow();
	::OI::RpcData::DbSample MakeEdgeRow();
	bool SameRow(const ::OI::RpcData::DbSample& stFirst, const ::OI::RpcData::DbSample& stSecond);

  public:
	void Load();
	void Start();
};
