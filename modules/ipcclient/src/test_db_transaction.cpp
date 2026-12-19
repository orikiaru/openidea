#include "test_db.h"
#include "oi_db_table.h"
#include "oi_db_driver.h"
#include "oi_duration.h"
#include "oi_log.h"
#include <limits>

namespace
{
using OI::RpcData::DbSample;
struct ControlTrace
{
	std::string sFail;
	bool bThrow = false;
	std::vector<std::string> vCommands;
};

class ControlConnection final : public OI::Db::Connection
{
	std::shared_ptr<ControlTrace> m_pTrace;

  public:
	explicit ControlConnection(std::shared_ptr<ControlTrace> pTrace)
	    : m_pTrace(std::move(pTrace))
	{
	}
	bool Healthy() const override
	{
		return true;
	}
	bool Reset(OI::Db::Error&) override
	{
		return true;
	}
	int32_t Execute(const OI::Db::BoundSql& stSql, OI::Db::Result&, OI::Db::Error& stError) override
	{
		m_pTrace->vCommands.push_back(stSql.sSql);
		if (stSql.sSql != m_pTrace->sFail)
		{
			return OI_OK;
		}
		stError.iNativeCode = 9001;
		if (m_pTrace->bThrow)
		{
			throw std::runtime_error("oi_private_exception_probe");
		}
		return OI_ERR_DB;
	}
};

class ControlDriver final : public OI::Db::Driver
{
	std::shared_ptr<ControlTrace> m_pTrace;

  public:
	explicit ControlDriver(std::shared_ptr<ControlTrace> pTrace)
	    : m_pTrace(std::move(pTrace))
	{
	}
	std::unique_ptr<OI::Db::Connection> Connect(OI::Db::Error&) override
	{
		return std::make_unique<ControlConnection>(m_pTrace);
	}
};

OI::Coro::TaskResult<int32_t> CheckManagedControls()
{
	int32_t iBad = 0;
	for (const std::string sFail : {"BEGIN", "COMMIT", "ROLLBACK"})
	{
		for (const bool bThrow : {false, true})
		{
			auto pTrace = std::make_shared<ControlTrace>();
			pTrace->sFail = sFail;
			pTrace->bThrow = bThrow;
			OI::Db::Client stClient(std::make_shared<ControlDriver>(pTrace), 1);
			auto fnWork = [bReject = sFail == "ROLLBACK"](OI::Db::Client stContext) -> OI::Coro::TaskResult<int32_t>
			{
				OI::Db::Result stResult;
				OI::Db::Error stError;
				stError.ThrowIfFailed(co_await stContext.Call("work", {}, stResult, stError));
				co_return bReject ? 701 : OI_OK;
			};
			const auto iCode = co_await stClient.ExecuteTransaction(fnWork);
			const auto iClose = co_await stClient.Close();
			std::vector<std::string> vExpected{"BEGIN"};
			int32_t iExpected = bThrow ? OI_ERR_FAIL : OI_ERR_DB;
			if (sFail != "BEGIN")
			{
				vExpected.push_back("work");
				if (sFail == "COMMIT")
				{
					vExpected.push_back("COMMIT");
				}
				else
				{
					iExpected = 701;
				}
			}
			if (sFail != "BEGIN" || bThrow)
			{
				vExpected.push_back("ROLLBACK");
			}
			if (iClose != OI_OK || iCode != iExpected || pTrace->vCommands != vExpected)
			{
				LOG_ERROR("managed control %s throw=%d code=%d commands=%zu", sFail.c_str(), bThrow, iCode, pTrace->vCommands.size());
				++iBad;
			}
		}
	}
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> ApplyCredit(OI::Db::Client& stClient, const std::string& sTable, const OI::Db::Predicate<DbSample>& stKey, const OI::Db::UpdateSet<DbSample>& stCredit, uint64_t& iAffected, OI::Db::Error& stError)
{
	OI::Db::Transaction stTx;
	int32_t iCode = co_await stClient.BeginTransaction(stTx, stError);
	if (iCode == OI_OK)
	{
		iCode = co_await stTx.Set<DbSample>(sTable).Where(stKey).ExecuteUpdate(stCredit, iAffected, stError);
	}
	if (iCode != OI_OK)
	{
		co_return iCode;
	}
	co_return co_await stTx.Commit(stError);
}
}

OI::Coro::TaskResult<int32_t> TestDb::CheckExplicitTransaction(OI::Db::Client& stMysql, OI::Db::Client& stObserver, const std::string& sTable)
{
	using OI::Db::Cond;
	using Row = OI::RpcData::DbSample;
	OI::Db::Error stError;
	auto stSeed = MakeFullRow();
	stSeed.iId = 8105;
	stSeed.iCount = 5;
	int32_t iManagedBad = co_await CheckManagedControls();
	auto fnInsert = [&sTable, &stSeed](OI::Db::Client stContext) -> OI::Coro::TaskResult<int32_t>
	{
		OI::Db::Error stInsertError;
		co_return co_await stContext.Insert(sTable, stSeed, stInsertError);
	};
	if (co_await stMysql.ExecuteTransaction(fnInsert) != OI_OK)
	{
		co_return 1;
	}
	const auto stKey = Cond(&Row::iId) == stSeed.iId;
	const auto stTable = stMysql.Set<Row>(sTable);
	const auto stObserverRows = stObserver.Set<Row>(sTable).Where(stKey);
	const auto sLockedRead = "SELECT iCount FROM " + OI::Db::QuoteName(sTable) + " WHERE id=8105 FOR UPDATE NOWAIT";
	uint32_t iObserved = 0;
	auto iRead = co_await stObserver.Scalar(sLockedRead, {}, iObserved, stError);
	Expect(iManagedBad, iRead == OI_OK && iObserved == 5, "managed commit visible to independent connection");
	const auto iEmpty = co_await stMysql.ExecuteTransaction({});
	Expect(iManagedBad, iEmpty == OI_ERR_INVALID_ARGUMENT, "empty callback rejected");
	const int32_t vFailures[] = {702, OI_ERR_DECODE, OI_ERR_FAIL, OI_ERR_EXIST, OI_ERR_INVALID_ARGUMENT};
	for (const int32_t iFailure : vFailures)
	{
		bool bWritten = false;
		auto fnFail = [&sTable, &stSeed, &stKey, &bWritten, iFailure](OI::Db::Client stContext) -> OI::Coro::TaskResult<int32_t>
		{
			OI::Db::Error stWriteError;
			uint64_t iChanged = 0;
			OI::Db::UpdateSet<Row> stChange;
			stChange.SetProperty(&Row::iCount, 8);
			stWriteError.ThrowIfFailed(co_await stContext.Set<Row>(sTable).Where(stKey).ExecuteUpdate(stChange, iChanged, stWriteError));
			bWritten = iChanged == 1;
			co_await OI::Coro::yield(1);
			switch (iFailure)
			{
			case OI_ERR_DECODE:
				throw OI::Db::SqlError(OI_ERR_DECODE, "oi_private_exception_probe");
			case OI_ERR_FAIL:
				throw std::runtime_error("oi_private_exception_probe");
			case OI_ERR_EXIST:
			{
				const auto iDuplicate = co_await stContext.Insert(sTable, stSeed, stWriteError);
				if (iDuplicate != OI_ERR_EXIST || stWriteError.iNativeCode != 1062)
				{
					co_return OI_ERR_FAIL;
				}
				co_return OI_OK; // Deliberately swallow the error: a closed transaction cannot commit.
			}
			case OI_ERR_INVALID_ARGUMENT:
			{
				auto fnNested = [](OI::Db::Client) -> OI::Coro::TaskResult<int32_t>
				{
					co_return OI_OK;
				};
				co_return co_await stContext.ExecuteTransaction(fnNested);
			}
			default:
				co_return iFailure;
			}
		};
		const auto iFailureCode = co_await stMysql.ExecuteTransaction(fnFail);
		Expect(iManagedBad, bWritten && iFailureCode == iFailure, "managed failure preserves code after write");
		iRead = co_await stObserver.Scalar(sLockedRead, {}, iObserved, stError);
		Expect(iManagedBad, iRead == OI_OK && iObserved == 5, "managed rollback complete and lock released before return");
	}
	LOG_TRACE("mysql managed transaction bad=%d", iManagedBad);
	int32_t iBad = 0;
	OI::Db::Transaction stTx;
	int32_t iCode = co_await stMysql.BeginTransaction(stTx, stError);
	if (iCode != OI_OK)
	{
		co_return 1;
	}
	uint64_t iTxId = 0;
	uint64_t iObserverId = 0;
	iCode = co_await stTx.Context().Scalar("SELECT CONNECTION_ID()", {}, iTxId, stError);
	Expect(iBad, iCode == OI_OK && iTxId > 0, "transaction has physical connection");
	iCode = co_await stObserver.Scalar("SELECT CONNECTION_ID()", {}, iObserverId, stError);
	Expect(iBad, iCode == OI_OK && iObserverId > 0 && iTxId != iObserverId, "observer uses a different physical connection");
	const auto stScoped = stTx.Set<Row>(sTable).Where(stKey);
	OI::Db::Transaction stNested;
	iCode = co_await stTx.Context().BeginTransaction(stNested, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT, "nested transaction rejected");
	iCode = co_await stTx.Context().CreateTable<Row>(sTable, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT, "typed DDL cannot implicitly commit");
	uint64_t iPoolValue = 0;
	iCode = co_await stMysql.Scalar("SELECT 1", {}, iPoolValue, stError);
	Expect(iBad, iCode == OI_ERR_BUSY && stError.sStage == "pool", "pinned connection counts towards pool limit");
	std::vector<std::pair<int64_t, int64_t>> vMixed;
	iCode = co_await stScoped.Join(stTable, &Row::iId, &Row::iId).Select(&Row::iId, &Row::iId).ToList(vMixed, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement", "join rejects pooled and transaction-bound sources");
	const auto stCount = stScoped.Select(&Row::iCount);
	std::vector<uint32_t> vCounts;
	const auto stLocked = stScoped.ForUpdate();
	Expect(iBad, stTable.ForUpdate().ToSql().sSql.empty() && stLocked.ToCountSql().sSql.empty() && stLocked.ToDeleteSql().sSql.empty(),
	    "locking requires transaction and direct reads");
	Expect(iBad, stLocked.Take(1).Where(stKey).ToSql().sSql.empty(), "locking a derived page rejected");
	Expect(iBad, stLocked.Take(1).ToSql().sSql.ends_with("LIMIT ? FOR UPDATE"), "locking clause follows limit");
	iCode = co_await stLocked.Select(&Row::iCount).ToList(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts == std::vector<uint32_t>{5}, "typed locking read before any writes");
	uint32_t iBlocked = 71;
	iCode = co_await stObserver.Scalar(sLockedRead, {}, iBlocked, stError);
	Expect(iBad, iCode != OI_OK && stError.iNativeCode == 3572 && iBlocked == 71, "independent NOWAIT rejected by read lock before debit");
	iCode = co_await stCount.ToList(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts == std::vector<uint32_t>{5}, "typed read supplies business branch input");
	OI::Db::UpdateSet<Row> stDebit;
	stDebit.SetProperty(&Row::iCount, Cond(&Row::iCount) - 2);
	uint64_t iAffected = 0;
	if (iCode == OI_OK && vCounts.size() == 1 && vCounts.front() >= 2)
	{
		iCode = co_await stScoped.Where(Cond(&Row::iCount) >= 2).ExecuteUpdate(stDebit, iAffected, stError);
	}
	Expect(iBad, iCode == OI_OK && iAffected == 1, "read then write affected one row");
	iCode = co_await stCount.ToList(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts == std::vector<uint32_t>{3}, "same transaction reads its own update");
	uint64_t iSameId = 0;
	iCode = co_await stTx.Context().Scalar("SELECT CONNECTION_ID()", {}, iSameId, stError);
	Expect(iBad, iCode == OI_OK && iSameId == iTxId, "same connection across awaits");
	iCode = co_await stObserverRows.Select(&Row::iCount).ToList(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts == std::vector<uint32_t>{5}, "uncommitted debit isolated from observer");
	uint32_t iStored = 0;
	OI::Db::Transaction stProbe;
	iCode = co_await stObserver.BeginTransaction(stProbe, stError);
	Expect(iBad, iCode == OI_OK, "begin independent locking probe");
	iCode = co_await stProbe.Context().Scalar(sLockedRead, {}, iStored, stError);
	Expect(iBad, iCode != OI_OK && stError.iNativeCode == 3572, "observer NOWAIT detects row lock before duplicate");
	iCode = co_await stTx.Context().Insert(sTable, stSeed, stError);
	Expect(iBad, iCode == OI_ERR_EXIST && stError.iNativeCode == 1062 && !stError.stCleanup.bFailed, "duplicate primary key triggered automatic rollback");
	iCode = co_await stObserver.BeginTransaction(stProbe, stError);
	Expect(iBad, iCode == OI_OK, "begin independent probe after failure");
	iCode = co_await stProbe.Context().Scalar(sLockedRead, {}, iStored, stError);
	Expect(iBad, iCode == OI_OK && iStored == 5, "observer locked original row immediately after failure, previous debit rolled back");
	iCode = co_await stProbe.Rollback(stError);
	Expect(iBad, iCode == OI_OK, "release independent locking probe");
	iCode = co_await stTx.Commit(stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "transaction_closed", "failed transaction cannot commit");

	iCode = co_await stMysql.BeginTransaction(stTx, stError);
	Expect(iBad, iCode == OI_OK, "begin next transaction on same handle");
	iCode = co_await stCount.ToList(vCounts, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "transaction_closed", "stale query cannot join new transaction");
	iCode = co_await stTx.Set<Row>(sTable).Where(stKey).ExecuteUpdate(stDebit, iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 1, "second debit executed");
	iCode = co_await stTx.Commit(stError);
	Expect(iBad, iCode == OI_OK, "explicit commit succeeded");
	iCode = co_await stObserver.Scalar(sLockedRead, {}, iStored, stError);
	Expect(iBad, iCode == OI_OK && iStored == 3, "independent connection reads committed debit");
	iCode = co_await stMysql.BeginTransaction(stTx, stError);
	Expect(iBad, iCode == OI_OK, "begin explicit rollback");
	iCode = co_await stTx.Set<Row>(sTable).Where(stKey).ExecuteDelete(iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 1, "transaction deleted row before rollback");
	iCode = co_await stTx.Rollback(stError);
	Expect(iBad, iCode == OI_OK, "explicit rollback succeeded");
	iCode = co_await stObserver.Scalar(sLockedRead, {}, iStored, stError);
	Expect(iBad, iCode == OI_OK && iStored == 3, "observer reads row restored by explicit rollback");
	std::optional<OI::Coro::TaskResult<int32_t>> stSavedTask;
	{
		OI::Db::Transaction stAbandoned;
		stSavedTask.emplace(stMysql.BeginTransaction(stAbandoned, stError));
		iCode = co_await *stSavedTask;
		Expect(iBad, iCode == OI_OK, "begin scope-exit rollback");
		iCode = co_await stAbandoned.Set<Row>(sTable).Where(stKey).ExecuteDelete(iAffected, stError);
		Expect(iBad, iCode == OI_OK && iAffected == 1, "scope-exit transaction removed row");
	}
	const auto iDeadline = OI::Timer::SteadyMilliseconds() + 5000;
	do
	{
		iCode = co_await stObserver.Scalar(sLockedRead + " /* scope-exit probe */", {}, iStored, stError);
		if (iCode == OI_OK || stError.iNativeCode != 3572)
		{
			break;
		}
		co_await OI::Coro::yield(1);
	} while (OI::Timer::SteadyMilliseconds() < iDeadline);
	Expect(iBad, iCode == OI_OK && iStored == 3, "scope exit rolls back and releases the row lock");
	const auto iPoolDeadline = OI::Timer::SteadyMilliseconds() + 5000;
	do
	{
		iCode = co_await stMysql.BeginTransaction(stTx, stError);
		if (iCode != OI_ERR_BUSY || stError.sStage != "pool")
		{
			break;
		}
		co_await OI::Coro::yield(1);
	} while (OI::Timer::SteadyMilliseconds() < iPoolDeadline);
	Expect(iBad, iCode == OI_OK, "scope exit returns the single pooled connection for competing debit");
	iCode = co_await stObserver.BeginTransaction(stProbe, stError);
	Expect(iBad, iCode == OI_OK, "begin transaction holding row for busy test");
	iCode = co_await stProbe.Context().Scalar(sLockedRead, {}, iStored, stError);
	Expect(iBad, iCode == OI_OK && iStored == 3, "observer owns row before competing debit");
	OI::Db::Error stPendingError;
	auto stPending = stTx.Set<Row>(sTable).Where(stKey).ExecuteUpdate(stDebit, iAffected, stPendingError);
	iCode = co_await stTx.Commit(stError);
	Expect(iBad, iCode == OI_ERR_BUSY && stError.sStage == "transaction_busy", "overlapping commit rejected while debit waits");
	iCode = co_await stProbe.Rollback(stError);
	Expect(iBad, iCode == OI_OK, "release blocker for pending debit");
	iCode = co_await stPending;
	Expect(iBad, iCode == OI_OK && iAffected == 1, "pending debit survives rejected overlapping operation");
	iCode = co_await stTx.Rollback(stError);
	Expect(iBad, iCode == OI_OK, "rollback after busy rejection");
	LOG_TRACE("mysql explicit transaction bad=%d", iBad);

	int32_t iWriteBad = 0;
	OI::Db::UpdateSet<Row> stCredit;
	stCredit.SetProperty(&Row::iCount, Cond(&Row::iCount) + 1).SetProperty(&Row::sName, std::string("credit"));
	uint64_t iOtherAffected = 0;
	OI::Db::Error stOtherError;
	// 写后的表快照要和本次加一处在同一事务内，避免在取证前就看到了另一笔加一。
	auto stFirst = ApplyCredit(stMysql, sTable, stKey, stCredit, iAffected, stError);
	auto stSecond = ApplyCredit(stObserver, sTable, stKey, stCredit, iOtherAffected, stOtherError);
	iCode = co_await stFirst;
	const auto iOtherCode = co_await stSecond;
	Expect(iWriteBad, iCode == OI_OK && iOtherCode == OI_OK && iAffected == 1 && iOtherAffected == 1, "two database-side increments applied");
	std::vector<std::tuple<uint32_t, std::string>> vValues;
	iCode = co_await stObserverRows.Select(&Row::iCount, &Row::sName).ToList(vValues, stError);
	const std::vector<std::tuple<uint32_t, std::string>> vExpected{{5, "credit"}};
	Expect(iWriteBad, iCode == OI_OK && vValues == vExpected, "increments and bound literal persisted");
	iCode = co_await stObserverRows.Where(Cond(&Row::iCount) >= 6).ExecuteUpdate(stDebit, iAffected, stError);
	Expect(iWriteBad, iCode == OI_OK && iAffected == 0, "guard rejects insufficient balance");
	OI::Db::UpdateSet<Row> stInvalid;
	stInvalid.SetProperty(&Row::iCount, Cond(&Row::iCount) + 1).SetProperty(&Row::iCount, 0U);
	iAffected = 55;
	iCode = co_await stObserverRows.ExecuteUpdate(stInvalid, iAffected, stError);
	Expect(iWriteBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 55, "duplicate assignment rejected before execution");
	iCode = co_await stTable.ExecuteUpdate(stDebit, iAffected, stError);
	Expect(iWriteBad, iCode == OI_ERR_INVALID_ARGUMENT && iAffected == 55, "unfiltered arithmetic rejected");
	iCode = co_await stObserver.Scalar(sLockedRead, {}, iStored, stError);
	Expect(iWriteBad, iCode == OI_OK && iStored == 5, "rejected writes preserve last committed balance");
	OI::Db::UpdateSet<Row> stBoundary;
	stBoundary.SetProperty(&Row::iMask, 255U).SetProperty(&Row::iCount, 0LL).SetProperty(&Row::iFlag, -128.0);
	iCode = co_await stObserverRows.ExecuteUpdate(stBoundary, iAffected, stError);
	Expect(iWriteBad, iCode == OI_OK && iAffected == 1, "in-range cross-type assignments succeed");
	auto fnReject = [this, &stObserverRows, &iWriteBad](auto pMember, auto stValue)
	{
		OI::Db::UpdateSet<Row> stInvalidNumber;
		stInvalidNumber.SetProperty(&Row::sName, "must not be written").SetProperty(pMember, stValue);
		Expect(iWriteBad, stObserverRows.ToUpdateSql(stInvalidNumber).sSql.empty(), "invalid value rejects the entire statement");
		return stInvalidNumber;
	};
	auto stOverflow = fnReject(&Row::iMask, 300U);
	auto stNegative = fnReject(&Row::iCount, -1);
	fnReject(&Row::iMask, 256U);
	fnReject(&Row::iFlag, -129);
	fnReject(&Row::iFlag, UINT64_MAX);
	fnReject(&Row::bActive, 2);
	fnReject(&Row::iToken, 0x1p64);
	fnReject(&Row::iBalance, 0x1p63);
	fnReject(&Row::iCount, 1.5);
	fnReject(&Row::fRatio, (std::numeric_limits<double>::max)());
	fnReject(&Row::dScore, std::numeric_limits<double>::quiet_NaN());
	const OI::Db::UpdateSet<Row>* const vInvalid[] = {&stOverflow, &stNegative};
	for (const auto* pInvalid : vInvalid)
	{
		iAffected = 99;
		iCode = co_await stObserverRows.ExecuteUpdate(*pInvalid, iAffected, stError);
		Expect(iWriteBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && iAffected == 99, "out of range before binding");
	}
	std::vector<std::tuple<uint8_t, uint32_t, int8_t, std::string>> vReadBack;
	iCode = co_await stTable.Where(stKey).Select(&Row::iMask, &Row::iCount, &Row::iFlag, &Row::sName).ToList(vReadBack, stError);
	const decltype(vReadBack) vUnchanged{{255, 0, -128, "credit"}};
	Expect(iWriteBad, iCode == OI_OK && vReadBack == vUnchanged, "independent connection confirms no partial writes or integer wrap");
	iCode = co_await stObserverRows.ExecuteDelete(iAffected, stError);
	Expect(iWriteBad, iCode == OI_OK && iAffected == 1, "remove only the transaction fixture row");
	LOG_TRACE("mysql atomic field update bad=%d", iWriteBad);
	co_return iBad + iWriteBad + iManagedBad;
}
