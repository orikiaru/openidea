#include "test_db.h"
#include "oi_db_table.h"
#include "oi_log.h"
#include "framework_protocol/oi_rpcdata_servicelease.h"
#include "oi_duration.h"
#include <cstdlib>
#include <cstring>

namespace
{
class QueryFixture
{
  public:
	template <typename C>
	static OI::Coro::TaskResult<int32_t> Create(OI::Db::Client stMysql, const std::string& sTable, OI::Db::Error& stError)
	{
		OI::Db::BoundSql stSql;
		const int32_t iCode = OI::Db::BuildCreateTable<C>(sTable, stSql);
		const std::string sPrefix = "CREATE TABLE IF NOT EXISTS ";
		if (iCode != OI_OK || !stSql.sSql.starts_with(sPrefix))
		{
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		// 碰到同名表必须让 CREATE 失败，只有本次创建成功的表才能在退出时删除。
		stSql.sSql.replace(0, sPrefix.size(), "CREATE TABLE ");
		OI::Db::Result stResult;
		co_return co_await stMysql.Call(std::move(stSql.sSql), {}, stResult, stError);
	}

	static OI::Coro::TaskResult<int32_t> Drop(OI::Db::Client stMysql, const std::string& sTable)
	{
		OI::Db::Error stError;
		try
		{
			OI::Db::Result stResult;
			int32_t iCode = co_await stMysql.Call("DROP TABLE " + OI::Db::QuoteName(sTable), {}, stResult, stError);
			if (iCode == OI_OK)
			{
				uint64_t iFound = 1;
				std::vector<OI::Db::Parameter> vParams{sTable};
				iCode = co_await stMysql.Scalar("SELECT COUNT(*) FROM information_schema.tables WHERE table_schema=DATABASE() AND table_name=?", std::move(vParams), iFound, stError);
				if (iCode == OI_OK && iFound == 0)
				{
					co_return 0;
				}
			}
		}
		catch (const std::exception&)
		{
			stError.sStage = "exception";
		}
		LOG_ERROR("mysql query fixture cleanup failed stage=%s native=%u", stError.sStage.c_str(), stError.iNativeCode);
		co_return 1;
	}
};

// 独立事务连接。所有同步 SDK 调用在阻塞池逐次执行，释放行锁后再回收两个写任务。
class QueryRowLock
{
	std::unique_ptr<OI::Db::Connection> m_pConnection;

  public:
	int32_t Acquire(const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable, OI::Db::Error& stError)
	{
		auto pConnection = pDriver->Connect(stError);
		if (!pConnection)
		{
			return OI_ERR_CONNECT;
		}
		int32_t iCode = pConnection->ExecuteControl("START TRANSACTION", stError);
		if (iCode != OI_OK)
		{
			return iCode;
		}
		OI::Db::Result stResult;
		iCode = pConnection->Execute({"SELECT id FROM " + OI::Db::QuoteName(sTable) + " WHERE id=? FOR UPDATE", {7101}}, stResult, stError);
		if (iCode != OI_OK)
		{
			return iCode;
		}
		if (stResult.vRows.size() != 1 || stResult.vRows.front().at("id").as_int64() != 7101)
		{
			return OI_ERR_NOT_FOUND;
		}
		m_pConnection = std::move(pConnection);
		return OI_OK;
	}

	int32_t WaiterCount(const std::string& sTable, uint64_t& iCount, OI::Db::Error& stError)
	{
		OI::Db::BoundSql stSql{"SELECT COUNT(DISTINCT w.REQUESTING_ENGINE_TRANSACTION_ID) AS n FROM performance_schema.data_lock_waits w "
		                       "JOIN performance_schema.data_locks l ON l.ENGINE=w.ENGINE AND l.ENGINE_LOCK_ID=w.REQUESTING_ENGINE_LOCK_ID "
		                       "WHERE l.OBJECT_SCHEMA=DATABASE() AND l.OBJECT_NAME=? AND l.INDEX_NAME='PRIMARY'",
		    {sTable}};
		OI::Db::Result stResult;
		const int32_t iCode = m_pConnection->Execute(stSql, stResult, stError);
		if (iCode == OI_OK && stResult.vRows.size() == 1)
		{
			iCount = stResult.vRows.front().at("n").as_uint64();
			return OI_OK;
		}
		return iCode == OI_OK ? OI_ERR_DECODE : iCode;
	}

	int32_t Release(OI::Db::Error& stError)
	{
		auto pConnection = std::move(m_pConnection);
		return pConnection->ExecuteControl("ROLLBACK", stError);
	}
	OI::Coro::TaskResult<int32_t> WaitForCount(const std::string& sTable, uint64_t iExpected, uint64_t& iWaiters, OI::Db::Error& stError)
	{
		using OI::Thread::BlockingType;
		const auto iDeadline = OI::Timer::SteadyMilliseconds() + 8000;
		int32_t iCode = OI_ERR_FAIL;
		try
		{
			do
			{
				iCode = co_await OI::Coro::RunBlocking(BlockingType::Mysql, &QueryRowLock::WaiterCount, *this, sTable, iWaiters, stError);
				if (iCode != OI_OK || iWaiters == iExpected)
				{
					break;
				}
				co_await OI::Coro::yield(5);
			} while (OI::Timer::SteadyMilliseconds() < iDeadline);
		}
		catch (const std::exception&)
		{
			iCode = OI_ERR_FAIL;
		}
		if (iCode == OI_OK && iWaiters != iExpected)
		{
			co_return OI_ERR_TIMEOUT;
		}
		co_return iCode;
	}
	OI::Coro::TaskResult<int32_t> WaitAndRelease(const std::string& sTable, uint64_t& iWaiters, OI::Db::Error& stError)
	{
		const int32_t iCode = co_await WaitForCount(sTable, 2, iWaiters, stError);
		OI::Db::Error stRelease;
		const int32_t iRelease = co_await OI::Coro::RunBlocking(OI::Thread::BlockingType::Mysql, &QueryRowLock::Release, *this, stRelease);
		if (iRelease != OI_OK)
		{
			stError = std::move(stRelease);
			co_return iRelease;
		}
		co_return iCode;
	}
};

// 只调整这个测试客户端的新连接，事务的提交、回滚和连接池回收均走正式入口。
class QueryTimeoutDriver final : public OI::Db::Driver
{
	std::shared_ptr<OI::Db::Driver> m_pDriver;

  public:
	explicit QueryTimeoutDriver(std::shared_ptr<OI::Db::Driver> pDriver)
	    : m_pDriver(std::move(pDriver))
	{
	}
	std::unique_ptr<OI::Db::Connection> Connect(OI::Db::Error& stError) override
	{
		auto pConnection = m_pDriver->Connect(stError);
		if (pConnection && pConnection->ExecuteControl("SET SESSION innodb_lock_wait_timeout=1", stError) != OI_OK)
		{
			return {};
		}
		return pConnection;
	}
};
}

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryFixture(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable)
{
	using OI::RpcData::DbSample;
	using OI::RpcData::ServiceLease;
	OI::Db::Error stError;
	const std::string sPeers = sTable + "_peer";
	bool bOwnRows = false;
	bool bOwnPeers = false;
	int32_t iBad = 0;
	try
	{
		int32_t iCode = co_await QueryFixture::Create<DbSample>(stMysql, sTable, stError);
		bOwnRows = iCode == OI_OK;
		if (bOwnRows)
		{
			iCode = co_await QueryFixture::Create<ServiceLease>(stMysql, sPeers, stError);
			bOwnPeers = iCode == OI_OK;
		}
		if (bOwnRows && bOwnPeers)
		{
			const std::array<std::string, 4> vNames{"Q%_!alpha", "Qx_!alpha", "Q%X!alpha", "Q%_!beta"};
			std::vector<DbSample> vRead;
			std::vector<DbSample> vWrite;
			for (size_t iIndex = 0; iIndex < vNames.size(); ++iIndex)
			{
				auto stRow = MakeFullRow();
				stRow.iId = 6101 + static_cast<int64_t>(iIndex);
				stRow.bActive = stRow.iId != 6102;
				stRow.iCount = iIndex < 2 ? 5 : 7;
				stRow.sName = vNames[iIndex];
				stRow.sArticle.assign(65536, 'x');
				vRead.push_back(stRow);
				stRow.iId += 1000;
				vWrite.push_back(std::move(stRow));
			}
			iCode = co_await stMysql.Insert(sTable, vRead, stError);
			if (iCode == OI_OK)
			{
				iCode = co_await stMysql.Insert(sTable, vWrite, stError);
			}
			if (iCode == OI_OK)
			{
				iBad += co_await CheckQueryOperators(stMysql, stSmall, sTable, vRead);
				iBad += co_await CheckQueryFailures(stMysql, sTable, vRead);
				iBad += co_await CheckQueryRelations(stMysql, stSmall, sTable, sPeers);
				iBad += co_await CheckJoinedFilters(stMysql, sTable, sPeers);
				iBad += co_await CheckSelectExpressions(stMysql, sTable, sPeers);
				iBad += co_await CheckGroupFilters(stMysql, sPeers);
				iBad += co_await CheckSqlExport(stMysql, sTable);
				iBad += co_await CheckExplicitTransaction(stMysql, stSmall, sTable);
				iBad += co_await CheckQueryWrites(stMysql, stSmall, pDriver, sTable);
				iBad += co_await CheckVersionedUpdate(stMysql, stSmall, sTable);
			}
		}
		if (iCode != OI_OK)
		{
			LOG_ERROR("mysql query fixture setup code=%d stage=%s native=%u", iCode, stError.sStage.c_str(), stError.iNativeCode);
			++iBad;
		}
	}
	catch (const std::exception&)
	{
		LOG_ERROR("mysql query fixture exception");
		++iBad;
	}
	if (bOwnPeers)
	{
		iBad += co_await QueryFixture::Drop(stMysql, sPeers);
	}
	if (bOwnRows)
	{
		iBad += co_await QueryFixture::Drop(stMysql, sTable);
	}
	LOG_TRACE("mysql query fixture bad=%d", iBad);
	co_return iBad;
}
OI::Coro::TaskResult<int32_t> TestDb::CheckQueryWrites(OI::Db::Client& stMysql, OI::Db::Client& stOther, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable)
{
	using OI::Db::Cond;
	using OI::RpcData::DbSample;
	int32_t iBad = 0;
	OI::Db::Error stError;
	const auto stTable = stMysql.Set<DbSample>(sTable);
	const auto stIds = Cond(&DbSample::iId).In({7101, 7102, 7103, 7104});
	const auto stGroup = stTable.Where(stIds);
	DbSample stChanges{};
	stChanges.sName = "claimed";
	stChanges.bActive = false;
	uint64_t iAffected = 88;
	int32_t iCode = co_await stTable.ExecuteUpdate(stChanges, iAffected, stError, &DbSample::sName);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && iAffected == 88, "unfiltered update rejected");
	iCode = co_await stTable.ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "unfiltered delete rejected");
	iCode = co_await stGroup.Take(1).ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "paged delete rejected");
	iCode = co_await stGroup.OrderBy(&DbSample::iId).ExecuteUpdate(stChanges, iAffected, stError, &DbSample::bActive);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "ordered update rejected");
	iCode = co_await stGroup.ExecuteUpdate(stChanges, iAffected, stError, &DbSample::iId);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "key update rejected");
	iCode = co_await stGroup.ExecuteUpdate(stChanges, iAffected, stError, &DbSample::sName, &DbSample::sName);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "duplicate update member rejected");

	stChanges.mJsonFlags = {{std::string(1, static_cast<char>(0xff)), 1}};
	iCode = co_await stGroup.ExecuteUpdate(stChanges, iAffected, stError, &DbSample::sName, &DbSample::mJsonFlags);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 88, "invalid JSON in second assignment preserves affected output");
	uint64_t iUnchanged = 0;
	iCode = co_await stGroup.Where(Cond(&DbSample::sName) == stChanges.sName).Count(iUnchanged, stError);
	Expect(iBad, iCode == OI_OK && iUnchanged == 0, "failed multi-column write persisted no first assignment");
	const auto stReady = (Cond(&DbSample::iId) == 7101) && (Cond(&DbSample::bActive) == true);
	DbSample stOtherChanges{};
	stOtherChanges.sName = "other";
	stOtherChanges.bActive = false;
	OI::Db::Error stOtherError;
	uint64_t iOtherAffected = 99;
	const char* pIsolated = std::getenv("OI_TEST_MYSQL_ISOLATED");
	const bool bProbeWaiters = pIsolated && std::strcmp(pIsolated, "1") == 0;
	QueryRowLock stGate;
	OI::Db::Error stGateError;
	using OI::Thread::BlockingType;
	if (bProbeWaiters)
	{
		iCode = co_await OI::Coro::RunBlocking(BlockingType::Mysql, &QueryRowLock::Acquire, stGate, pDriver, sTable, stGateError);
		if (iCode != OI_OK)
		{
			LOG_ERROR("mysql query row lock setup code=%d stage=%s native=%u", iCode, stGateError.sStage.c_str(), stGateError.iNativeCode);
			co_return iBad + 1;
		}
		OI::Db::Client stTimeout(std::make_shared<QueryTimeoutDriver>(pDriver), 1);
		const std::string sUpdate = "UPDATE " + OI::Db::QuoteName(sTable) + " SET sName=? WHERE id=?";
		OI::Db::Batch stBatch;
		stBatch.AddExpectAffected(1, sUpdate, {"should-rollback", 7102});
		stBatch.AddExpectAffected(1, sUpdate, {"should-timeout", 7101});
		std::vector<OI::Db::Result> vResults(1);
		vResults.front().iAffected = 49;
		iCode = co_await stTimeout.Transaction(std::move(stBatch), vResults, stGateError);
		const bool bTimedOut = iCode == OI_ERR_TIMEOUT && stGateError.iNativeCode == 1205 && stGateError.sStage == "execute" && !stGateError.stCleanup.bFailed &&
		                       vResults.size() == 1 && vResults.front().iAffected == 49;
		Expect(iBad, bTimedOut, "native lock timeout rolls back transaction and preserves output");
		iCode = co_await stTimeout.Close();
		Expect(iBad, iCode == OI_OK, "timeout client closes");
		const auto stOriginal = stTable.Where(Cond(&DbSample::iId).In({7101, 7102})).OrderBy(&DbSample::iId);
		std::vector<std::string> vOriginal;
		const int32_t iRead = co_await stOriginal.Select(&DbSample::sName).ToList(vOriginal, stError);
		const bool bRestored = iRead == OI_OK && vOriginal == std::vector<std::string>{"Q%_!alpha", "Qx_!alpha"};
		Expect(iBad, bRestored, "both original names remain after rolling back the partially executed transaction");
		if (bTimedOut && bRestored)
		{
			LOG_TRACE("mysql query lock timeout=%u", stGateError.iNativeCode);
		}
	}
	auto stFirstTask = stTable.Where(stReady).ExecuteUpdate(stChanges, iAffected, stError, &DbSample::bActive, &DbSample::sName);
	if (bProbeWaiters)
	{
		uint64_t iFirstWaiter = 0;
		iCode = co_await stGate.WaitForCount(sTable, 1, iFirstWaiter, stGateError);
		Expect(iBad, iCode == OI_OK, "first claimant queued before the second claimant");
	}
	auto stSecondTask = stOther.Set<DbSample>(sTable).Where(stReady).ExecuteUpdate(stOtherChanges, iOtherAffected, stOtherError, &DbSample::bActive, &DbSample::sName);
	if (bProbeWaiters)
	{
		uint64_t iWaiters = 0;
		iCode = co_await stGate.WaitAndRelease(sTable, iWaiters, stGateError);
		Expect(iBad, iCode == OI_OK, "release lock after observing both waiters");
		LOG_TRACE("mysql query observed waiters=%llu", static_cast<unsigned long long>(iWaiters));
	}
	iCode = co_await stFirstTask;
	const int32_t iOtherCode = co_await stSecondTask;
	Expect(iBad, iCode == OI_OK && iOtherCode == OI_OK && iAffected <= 1 && iOtherAffected <= 1 && iAffected + iOtherAffected == 1, "two independent clients exactly one transition");
	std::optional<DbSample> stWon;
	iCode = co_await stTable.Where(Cond(&DbSample::iId) == 7101).SingleOrDefault(stWon, stError);
	const auto& sWinner = iAffected == 1 ? stChanges.sName : stOtherChanges.sName;
	Expect(iBad, iCode == OI_OK && stWon && !stWon->bActive && stWon->sName == sWinner && stWon->iCount == 5 && stWon->sArticle.size() == 65536, "winner persisted both assignments and preserved other columns");
	if (bProbeWaiters)
	{
		iBad += co_await CheckQueryDeadlock(stMysql, stOther, pDriver, sTable);
	}

	const auto stPair = stGroup.Where(Cond(&DbSample::iCount) == 7);
	iCode = co_await stPair.ExecuteUpdate(stChanges, iAffected, stError, &DbSample::sName);
	Expect(iBad, iCode == OI_OK && iAffected == 2, "filtered update affects two matching rows");
	uint64_t iCount = 0;
	iCode = co_await stPair.Where(Cond(&DbSample::sName) == stChanges.sName).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 2, "both matched rows changed");
	const auto stEmpty = stGroup.Where(Cond(&DbSample::iId).In({}));
	iCode = co_await stEmpty.ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 0, "empty IN delete matches no rows");
	iCode = co_await stGroup.ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 4, "delete affected precisely the four fixture rows");
	iCode = co_await stGroup.ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 0, "repeat delete matches zero");
	iCode = co_await stTable.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 4, "all four independent read fixtures survive conditional writes");

	LOG_TRACE("mysql query writes bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryDeadlock(OI::Db::Client& stMysql, OI::Db::Client& stOther, const std::shared_ptr<OI::Db::Driver>& pDriver, const std::string& sTable)
{
	using OI::RpcData::DbSample;
	QueryRowLock stGate;
	OI::Db::Error stGateError;
	int32_t iCode = co_await OI::Coro::RunBlocking(OI::Thread::BlockingType::Mysql, &QueryRowLock::Acquire, stGate, pDriver, sTable, stGateError);
	if (iCode != OI_OK)
	{
		LOG_ERROR("mysql deadlock gate setup code=%d stage=%s", iCode, stGateError.sStage.c_str());
		co_return 1;
	}
	// 各自先改一行，再在第三行等待同一把共享锁。放行时两边都已持有对方下一步要写的行。
	const std::string sQuoted = OI::Db::QuoteName(sTable);
	const std::string sUpdate = "UPDATE " + sQuoted + " SET sName=? WHERE id=?";
	const std::string sShared = "SELECT id FROM " + sQuoted + " WHERE id=? FOR SHARE";
	auto fnBatch = [&sUpdate, &sShared](const std::string& sName, int64_t iFirst, int64_t iSecond)
	{
		OI::Db::Batch stBatch;
		if (iFirst == 7103)
		{
			// 让两笔事务回滚成本不同，同一组输入可在绑定与脚本两路重现相同的死锁胜者。
			stBatch.AddExpectAffected(1, sUpdate, {"first-pending", iFirst});
		}
		stBatch.AddExpectAffected(1, sUpdate, {sName, iFirst});
		stBatch.Add(sShared, {7101});
		stBatch.AddExpectAffected(1, sUpdate, {sName, iSecond});
		return stBatch;
	};
	std::vector<OI::Db::Result> vFirst(1), vSecond(1);
	vFirst.front().iAffected = 49;
	vSecond.front().iAffected = 49;
	OI::Db::Error stFirstError, stSecondError;
	auto stFirst = stMysql.Transaction(fnBatch("first-tx", 7103, 7104), vFirst, stFirstError);
	auto stSecond = stOther.Transaction(fnBatch("second-tx", 7104, 7103), vSecond, stSecondError);
	uint64_t iWaiters = 0;
	iCode = co_await stGate.WaitAndRelease(sTable, iWaiters, stGateError);
	const int32_t iFirst = co_await stFirst;
	const int32_t iSecond = co_await stSecond;
	int32_t iBad = 0;
	Expect(iBad, iCode == OI_OK && iWaiters == 2, "both transactions acquired different rows before creating deadlock");
	const bool bFirstWon = iFirst == OI_OK;
	const auto& vWon = bFirstWon ? vFirst : vSecond;
	const auto& vLost = bFirstWon ? vSecond : vFirst;
	const auto& stLost = bFirstWon ? stSecondError : stFirstError;
	const int32_t iLost = bFirstWon ? iSecond : iFirst;
	Expect(iBad, (iFirst == OI_OK || iSecond == OI_OK) && iLost == OI_ERR_BUSY && stLost.iNativeCode == 1213 && stLost.sSqlState == "40001" && stLost.sStage == "execute" && !stLost.stCleanup.bFailed, "exactly one native deadlock victim");
	const size_t iWinnerSteps = bFirstWon ? 4 : 3;
	Expect(iBad, vWon.size() == iWinnerSteps && vWon.front().iAffected == 1 && vWon.back().iAffected == 1 && vLost.size() == 1 && vLost.front().iAffected == 49, "winner output complete, victim output untouched");
	const auto stRows = stMysql.Set<DbSample>(sTable).Where(OI::Db::Cond(&DbSample::iId).In({7103, 7104})).OrderBy(&DbSample::iId);
	std::vector<std::string> vNames;
	iCode = co_await stRows.Select(&DbSample::sName).ToList(vNames, stGateError);
	const std::string sWinner = bFirstWon ? "first-tx" : "second-tx";
	Expect(iBad, iCode == OI_OK && vNames == std::vector<std::string>{sWinner, sWinner}, "only winner committed, both row values persisted");
	if (iBad == 0)
	{
		LOG_TRACE("mysql query deadlock=%u", stLost.iNativeCode);
	}
	co_return iBad;
}
